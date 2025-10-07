#include "WhisperRecognitionSubsystem.h"
#include "WhisperPrivate.h"
#include "TimerManager.h"
#include "Misc/Paths.h"
#include "Async/Async.h"

void UWhisperRecognitionSubsystem::Initialize(FSubsystemCollectionBase& Collection)
{
    Super::Initialize(Collection);
    LoadModel();
}

void UWhisperRecognitionSubsystem::Deinitialize()
{
    StopRecognition();
    FreeModel();
    Super::Deinitialize();
}

bool UWhisperRecognitionSubsystem::LoadModel()
{
    FreeModel();

    FString AbsPath = ModelPath;
    if (FPaths::IsRelative(AbsPath))
    {
        AbsPath = FPaths::ConvertRelativePathToFull(FPaths::ProjectPluginsDir() / AbsPath);
    }

    whisper_context_params CtxParams = whisper_context_default_params();
    CtxParams.use_gpu = false; // später true, wenn GPU-Backend stimmt

    WhisperContext = whisper_init_from_file_with_params(TCHAR_TO_UTF8(*AbsPath), CtxParams);
    if (!WhisperContext)
    {
        UE_LOG(LogTemp, Error, TEXT("Failed to load Whisper model: %s"), *AbsPath);
        return false;
    }
    UE_LOG(LogTemp, Log, TEXT("Whisper model loaded: %s"), *AbsPath);
    return true;
}

void UWhisperRecognitionSubsystem::FreeModel()
{
    // warten, bis kein Job läuft
    while (bIsTranscribing)
    {
        FPlatformProcess::Sleep(0.005f);
    }
    if (WhisperContext)
    {
        whisper_free(WhisperContext);
        WhisperContext = nullptr;
    }
}

bool UWhisperRecognitionSubsystem::SetModelPathAndReload(const FString& NewPath)
{
    ModelPath = NewPath;
    return LoadModel();
}

void UWhisperRecognitionSubsystem::StartRecognition()
{
    if (bIsRecognizing) return;
    bIsRecognizing = true;

    GetWorld()->GetTimerManager().SetTimer(
        RecognitionTimerHandle, this,
        &UWhisperRecognitionSubsystem::KickInferenceIfPossible,
        0.5f, true
    );
}

void UWhisperRecognitionSubsystem::StopRecognition()
{
    bIsRecognizing = false;
    GetWorld()->GetTimerManager().ClearTimer(RecognitionTimerHandle);

    // sicherstellen, dass kein Job aktiv ist
    while (bIsTranscribing)
    {
        FPlatformProcess::Sleep(0.005f);
    }
}

void UWhisperRecognitionSubsystem::OnAudioCapture(const float* AudioData, int32 NumFrames, int32 NumChannels, int32 SampleRate)
{
    if (!AudioData || NumFrames <= 0) return;

    FScopeLock L(&BufferMutex);

    // bevorzugt 16k/Mono direkt übernehmen
    if (SampleRate == 16000 && NumChannels == 1)
    {
        AudioBuffer.Append(AudioData, NumFrames);
    }
    else
    {
        // einfacher Downmix+Resample (naiv linear)
        const int32 InFrames = NumFrames;
        TArray<float> Mono; Mono.SetNumUninitialized(InFrames);
        if (NumChannels == 1)
        {
            FMemory::Memcpy(Mono.GetData(), AudioData, sizeof(float) * InFrames);
        }
        else
        {
            for (int32 i=0;i<InFrames;++i)
            {
                float acc=0.f;
                for (int32 c=0;c<NumChannels;++c) acc += AudioData[i*NumChannels+c];
                Mono[i] = acc / float(NumChannels);
            }
        }

        if (SampleRate == 16000)
        {
            AudioBuffer.Append(Mono);
        }
        else
        {
            const double Ratio = 16000.0 / double(SampleRate);
            const int32 OutN = FMath::Max(1, int32(FMath::FloorToDouble(Mono.Num()*Ratio)));
            AudioBuffer.Reserve(AudioBuffer.Num()+OutN);
            for (int32 n=0;n<OutN;++n)
            {
                const double src = double(n)/Ratio;
                const int i0 = FMath::Clamp(int(FMath::FloorToDouble(src)),0,Mono.Num()-1);
                const int i1 = FMath::Min(i0+1, Mono.Num()-1);
                const float t = float(src - double(i0));
                AudioBuffer.Add(FMath::Lerp(Mono[i0], Mono[i1], t));
            }
        }
    }

    // clamp auf 30s
    const int32 MaxSamples = 16000*30;
    if (AudioBuffer.Num() > MaxSamples)
    {
        AudioBuffer.RemoveAt(0, AudioBuffer.Num()-MaxSamples, false);
    }
}

void UWhisperRecognitionSubsystem::PreprocessInPlace(TArray<float>& X) const
{
    if (X.Num()==0) return;

    // DC-Offset
    double mean=0.0; for (float v:X) mean+=v; mean/=double(X.Num());
    for (float& v:X) v -= float(mean);

    // mildes Gate (~ -60..-54 dBFS)
    for (float& v:X) if (FMath::Abs(v) < 0.001f) v = 0.0f;

    // Messung
    float peak=0.f; for (float v:X) peak = FMath::Max(peak, FMath::Abs(v));

    // fester Gain (dB)
    const float fixedGain = FMath::Pow(10.0f, InputGainDb/20.0f);

    // AutoGain auf ~0.3 Peak
    float autoGain = 1.0f;
    if (bAutoGain && peak > 0.0f)
    {
        autoGain = FMath::Clamp(0.30f/peak, 1.0f, 24.0f);
    }
    const float g = fixedGain * autoGain;

    // Soft-Limiter (tanh)
    for (float& v:X)
    {
        float y = v * g;
        y = FMath::Clamp(y, -3.0f, 3.0f);
        v = FMath::TanH(y);
    }
}

void UWhisperRecognitionSubsystem::KickInferenceIfPossible()
{
    if (!WhisperContext || !bIsRecognizing) return;

    // Sammle weiter, wenn gerade transkribiert wird
    if (bIsTranscribing)
    {
        FScopeLock L(&BufferMutex);
        if (AudioBuffer.Num() > 0)
        {
            PendingForInference.Append(AudioBuffer);
            AudioBuffer.Reset();
        }
        return;
    }

    // Fenster aus Pending/Buffer bauen
    TArray<float> Window;
    {
        FScopeLock L(&BufferMutex);

        // MinWindow aus Pending auffüllen
        if (PendingForInference.Num() < MinWindowSamples)
        {
            const int32 Need = MinWindowSamples - PendingForInference.Num();
            const int32 Take = FMath::Min(Need, AudioBuffer.Num());
            if (Take > 0)
            {
                PendingForInference.Append(AudioBuffer.GetData(), Take);
                AudioBuffer.RemoveAt(0, Take, false);
            }
        }

        if (PendingForInference.Num() >= MinWindowSamples)
        {
            Window.Append(PendingForInference.GetData(), MinWindowSamples);

            // Überlapp behalten (HopSamples), den Rest entfernen
            const int32 Keep = HopSamples;
            const int32 Remove = MinWindowSamples - Keep;
            PendingForInference.RemoveAt(0, Remove, false);
        }
        else
        {
            return; // noch nicht genug Material
        }
    }

    // Vorverarbeitung
    PreprocessInPlace(Window);

    bIsTranscribing = true;

    Async(EAsyncExecution::ThreadPool, [this, Data = MoveTemp(Window)]() mutable
    {
        whisper_full_params P = whisper_full_default_params(WHISPER_SAMPLING_GREEDY);
        P.print_progress = false;
        P.print_special  = false;
        P.print_realtime = false;
        P.n_threads      = FMath::Max(1, FPlatformMisc::NumberOfCores() - 1);

        P.no_timestamps  = true;
        P.single_segment = true;
        P.suppress_non_speech_tokens = true;
        P.temperature    = 0.0f;
        P.max_tokens     = 96;      // etwas großzügig, aber schnell
        P.beam_search.beam_size = 1;
        P.no_context     = false;   // stabiler

        FTCHARToUTF8 Lang(*LanguageISO6391);
        P.language = Lang.Get();

        FString Result;
        const int rc = whisper_full(WhisperContext, P, Data.GetData(), Data.Num());
        int nseg = 0;

        if (rc == 0)
        {
            nseg = whisper_full_n_segments(WhisperContext);
            for (int i=0;i<nseg;++i)
                Result += UTF8_TO_TCHAR(whisper_full_get_segment_text(WhisperContext, i));
        }
        const bool bEmpty = (rc != 0) || (nseg == 0) || Result.TrimStartAndEnd().IsEmpty();

        AsyncTask(ENamedThreads::GameThread, [this, Result = MoveTemp(Result), Data = MoveTemp(Data), bEmpty]()
        {
            if (bEmpty)
            {
                // leer -> Data wieder vor Pending hängen (mehr Kontext beim nächsten Versuch)
                FScopeLock L(&BufferMutex);
                TArray<float> Tmp;
                Tmp.Reserve(Data.Num() + PendingForInference.Num());
                Tmp.Append(Data);
                Tmp.Append(PendingForInference);
                PendingForInference = MoveTemp(Tmp);
            }
            else
            {
                OnTranscriptionReceived.Broadcast(Result);
            }

            bIsTranscribing = false;
            // gleich wieder kicken – falls schon genug Material vorhanden
            KickInferenceIfPossible();
        });
    });
}
