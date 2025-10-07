#include "WhisperRecognitionSubsystem.h"
#include "WhisperPrivate.h"              // dein Helper, zieht whisper.cpp/ggml.* rein
#include "HAL/PlatformProcess.h"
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

    // Absoluten Pfad bilden, falls relativ
    FString AbsPath = ModelPath;
    if (!FPaths::IsRelative(AbsPath))
    {
        // already absolute
    }
    else
    {
        // von Projektwurzeln aus probieren
        const FString PluginsDir = FPaths::ProjectPluginsDir();
        AbsPath = FPaths::ConvertRelativePathToFull(FPaths::Combine(PluginsDir, AbsPath));
    }

    whisper_context_params CtxParams = whisper_context_default_params();
    CtxParams.use_gpu = false; // zum Start stabil; später true setzen, wenn GPU-Backend passt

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

    // alle 0.5 s versuchen (kleines Fenster, reaktiver)
    GetWorld()->GetTimerManager().SetTimer(
        RecognitionTimerHandle, this,
        &UWhisperRecognitionSubsystem::RunWhisperOnBuffer,
        0.5f, true
    );
}

void UWhisperRecognitionSubsystem::StopRecognition()
{
    bIsRecognizing = false;
    GetWorld()->GetTimerManager().ClearTimer(RecognitionTimerHandle);
}

void UWhisperRecognitionSubsystem::OnAudioCapture(const float* AudioData, int32 NumFrames, int32 NumChannels, int32 SampleRate)
{
    if (!AudioData || NumFrames <= 0) return;

    FScopeLock Lock(&BufferMutex);

    // wenn bereits 16k/mono → direkt kopieren
    if (SampleRate == 16000 && NumChannels == 1)
    {
        AudioBuffer.Append(AudioData, NumFrames);
    }
    else
    {
        // safety: naiver Downmix & Downsample (nur falls mal was anderes kommt)
        const int32 InputSampleRate = SampleRate;
        const int32 OutputSampleRate = 16000;
        const float ResampleRatio = (float)InputSampleRate / OutputSampleRate;

        for (int32 i = 0; i < NumFrames; i += FMath::Max(1, FMath::RoundToInt(ResampleRatio)))
        {
            float s = 0.f;
            for (int32 ch = 0; ch < NumChannels; ++ch)
                s += AudioData[i * NumChannels + ch];
            s /= float(NumChannels);
            AudioBuffer.Add(s);
        }
    }

    // clamp auf max 30 s
    const int32 MaxSamples = 16000 * 30;
    if (AudioBuffer.Num() > MaxSamples)
    {
        AudioBuffer.RemoveAt(0, AudioBuffer.Num() - MaxSamples, false);
    }
}

void UWhisperRecognitionSubsystem::RunWhisperOnBuffer()
{
    if (!WhisperContext || !bIsRecognizing) return;
    if (bIsTranscribing) return;

    // mindestens ~1.0 s sammeln
    TArray<float> LocalCopy;
    {
        FScopeLock Lock(&BufferMutex);
        if (AudioBuffer.Num() < 16000) return;
        LocalCopy = MoveTemp(AudioBuffer);
        AudioBuffer.Reset();
    }

    // leichte Vorverarbeitung (DC-Offset, Gate, dezente Normalisierung)
    {
        double mean = 0.0; for (float v : LocalCopy) mean += v;
        mean /= double(LocalCopy.Num());
        for (float& v : LocalCopy) v -= float(mean);

        for (float& v : LocalCopy) if (FMath::Abs(v) < 0.004f) v = 0.0f;

        float peak = 0.f; for (float v : LocalCopy) peak = FMath::Max(peak, FMath::Abs(v));
        if (peak > 0.f && peak < 0.08f)
        {
            const float g = FMath::Clamp(0.25f / peak, 1.f, 12.f);
            for (float& v : LocalCopy) v = FMath::Clamp(v * g, -1.f, 1.f);
        }
    }

    bIsTranscribing = true;

    Async(EAsyncExecution::ThreadPool, [this, Data = MoveTemp(LocalCopy)]() mutable
    {
        whisper_full_params Params = whisper_full_default_params(WHISPER_SAMPLING_GREEDY);
        Params.print_progress = false;
        Params.print_special  = false;
        Params.print_realtime = false;
        Params.n_threads      = FMath::Max(1, FPlatformMisc::NumberOfCores() - 1);
        Params.no_timestamps  = true;
        Params.single_segment = true;
        Params.suppress_non_speech_tokens = true;
        Params.temperature    = 0.0f;

        // Sprache fest (kannst du in BP ändern)
        static FTCHARToUTF8 LangUtf8(*LanguageISO6391);
        Params.language   = LangUtf8.Get();   // Achtung: Lebenszeit! Wir erstellen neu pro Run:
        // Besser: konvertiere hier frisch:
        FTCHARToUTF8 Lang(*LanguageISO6391);
        Params.language = Lang.Get();

        FString Result;
        int rc = whisper_full(WhisperContext, Params, Data.GetData(), Data.Num());

        if (rc == 0)
        {
            const int n_segments = whisper_full_n_segments(WhisperContext);
            for (int i = 0; i < n_segments; ++i)
            {
                Result += UTF8_TO_TCHAR(whisper_full_get_segment_text(WhisperContext, i));
            }
        }
        else
        {
            UE_LOG(LogTemp, Error, TEXT("whisper_full failed: rc=%d, samples=%d"), rc, Data.Num());
        }

        AsyncTask(ENamedThreads::GameThread, [this, Result = MoveTemp(Result)]()
        {
            OnTranscriptionReceived.Broadcast(Result);
            bIsTranscribing = false;
        });
    });
}

void UWhisperRecognitionSubsystem::KickInferenceIfPossible()
{
    if (!WhisperContext || !bIsRecognizing) return;

    // wenn bereits transkribiert wird, verschiebe frische Daten in PendingForInference und raus hier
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

    // lokales Fenster bauen: zuerst Pending, dann frische Buffer
    TArray<float> Window;
    {
        FScopeLock L(&BufferMutex);

        // min. 1.0 s? -> erst Pending auffüllen, dann frisches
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
            // 1 s Fenster entnehmen
            Window.Append(PendingForInference.GetData(), MinWindowSamples);

            // Überlapp: die letzten HopSamples stehen lassen, Rest entfernen
            const int32 Keep = HopSamples;
            const int32 Remove = MinWindowSamples - Keep;
            PendingForInference.RemoveAt(0, Remove, false);
        }
        else
        {
            // noch nicht genug Material
            return;
        }
    }

    // jetzt asynchron transkribieren
    bIsTranscribing = true;
    Async(EAsyncExecution::ThreadPool, [this, Data = MoveTemp(Window)]() mutable
    {
        // (deine Preprocess + Params wie schon laufen)
        whisper_full_params P = whisper_full_default_params(WHISPER_SAMPLING_GREEDY);
        P.language = "de";
        P.no_timestamps = true;
        P.single_segment = true;
        P.suppress_non_speech_tokens = true;
        P.temperature = 0.0f;
        P.beam_search.beam_size = 1;     // schnell
        P.max_tokens = 64;               // begrenzen = schneller
        P.n_threads = FMath::Max(1, FPlatformMisc::NumberOfCores() - 1);
        // Optional für noch weniger Kontext-Last:
        P.no_context = true;             // keine „historische“ Konditionierung

        FString Result;
        const int rc = whisper_full(WhisperContext, P, Data.GetData(), Data.Num());
        if (rc == 0)
        {
            const int n = whisper_full_n_segments(WhisperContext);
            for (int i = 0; i < n; ++i)
                Result += UTF8_TO_TCHAR(whisper_full_get_segment_text(WhisperContext, i));
        }

        AsyncTask(ENamedThreads::GameThread, [this, R = MoveTemp(Result)]()
        {
            OnTranscriptionReceived.Broadcast(R);
            bIsTranscribing = false;

            // 🚀 WICHTIG: gleich wieder „kicken“, falls schon genug Material da ist.
            KickInferenceIfPossible();
        });
    });
}
