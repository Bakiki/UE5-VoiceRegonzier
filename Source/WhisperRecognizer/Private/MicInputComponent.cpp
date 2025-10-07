#include "MicInputComponent.h"
#include "AudioCaptureCore.h"
#include "WhisperRecognitionSubsystem.h"
#include "Engine/World.h"
#include "Sound/SoundWaveProcedural.h"
#include "AudioCaptureDeviceInterface.h"
#include "Components/AudioComponent.h"

UMicInputComponent::UMicInputComponent()
{
    PrimaryComponentTick.bCanEverTick = true;
}

void UMicInputComponent::BeginPlay()
{
    Super::BeginPlay();
    EnsureCaptureCreated();
    if (bAutoStart) StartCapture();
}

void UMicInputComponent::EndPlay(const EEndPlayReason::Type EndPlayReason)
{
    StopCapture();
    TeardownMonitoring();

    {
        FScopeLock L(&CaptureMutex);
        CaptureAudioData.Reset();
    }
    Pending16k.Reset();

    AudioCapture.Reset();
    Super::EndPlay(EndPlayReason);
}

void UMicInputComponent::SetMonitoringEnabled(bool bEnable)
{
    bMonitoring = bEnable;
    if (bMonitoring) SetupMonitoring();
    else             TeardownMonitoring();
}

void UMicInputComponent::EnsureCaptureCreated()
{
    if (!AudioCapture.IsValid())
    {
        AudioCapture = MakeUnique<Audio::FAudioCapture>();
		
    }
    

    if (!bHasDeviceInfo)
    {
        Audio::FCaptureDeviceInfo DeviceInfo;
        if (AudioCapture->GetCaptureDeviceInfo(DeviceInfo))
        {
            DeviceSampleRate  = DeviceInfo.PreferredSampleRate > 0 ? DeviceInfo.PreferredSampleRate : 48000;
            DeviceNumChannels = FMath::Max(1, DeviceInfo.InputChannels);
            bHasDeviceInfo = true;
            UE_LOG(LogTemp, Log, TEXT("Default Mic: %s (%d Hz, %d ch)"),
                   *DeviceInfo.DeviceName, DeviceSampleRate, DeviceNumChannels);
        }

        // zur Orientierung alle Devices loggen
        /*
        TArray<Audio::FCaptureDeviceInfo> Devs;
        Audio::FAudioCapture::GetCaptureDevicesAvailable(Devs);
        for (int32 i=0;i<Devs.Num();++i)
        {
            UE_LOG(LogTemp, Log, TEXT(" [%d] %s (%d Hz, %d ch)"), i, *Devs[i].DeviceName, Devs[i].SampleRate, Devs[i].NumInputChannels);
        }
        */
    }
}

void UMicInputComponent::SetupMonitoring()
{
    if (MonitorAC || MonitorWave) return;

    MonitorWave = NewObject<USoundWaveProcedural>(this);
    //MonitorWave->SampleRate  = DeviceSampleRate;
    MonitorWave->NumChannels = DeviceNumChannels;
    MonitorWave->bLooping    = false;
    MonitorWave->SoundGroup  = SOUNDGROUP_Voice;
    //MonitorWave->bCanProcessAsyncAudio = true;

    MonitorAC = NewObject<UAudioComponent>(GetOwner());
    MonitorAC->RegisterComponent();
    MonitorAC->SetSound(MonitorWave);
    MonitorAC->Play();
}

void UMicInputComponent::TeardownMonitoring()
{
    if (MonitorAC)
    {
        MonitorAC->Stop();
        MonitorAC->DestroyComponent();
        MonitorAC = nullptr;
    }
    MonitorWave = nullptr;
}

void UMicInputComponent::StartCapture()
{
    EnsureCaptureCreated();
    if (!AudioCapture.IsValid())
    {
        UE_LOG(LogTemp, Error, TEXT("AudioCapture not available"));
        return;
    }

    if (AudioCapture->IsStreamOpen())
    {
        if (!AudioCapture->IsCapturing())
        {
            AudioCapture->StartStream();
            UE_LOG(LogTemp, Log, TEXT("Mic: capture started"));
        }
        return;
    }

    Audio::FAudioCaptureDeviceParams Params;
    Params.DeviceIndex = DeviceIndex; // -1 = Default

    Audio::FOnAudioCaptureFunction OnCapture =
        [this](const void* InAudio, int32 NumFrames, int32 InNumChannels, int32 InSampleRate, double /*StreamTime*/, bool /*bOverflow*/)
        {
            const float* In = static_cast<const float*>(InAudio);
            const int32 NumSamples = NumFrames * InNumChannels;

            {
                FScopeLock L(&CaptureMutex);
                CaptureAudioData.Append(In, NumSamples);
            }

            if (bMonitoring && MonitorWave)
            {
                TArray<int16> PCM16; PCM16.SetNumUninitialized(NumSamples);
                for (int32 i=0;i<NumSamples;++i)
                {
                    const float s = FMath::Clamp(In[i], -1.f, 1.f);
                    PCM16[i] = (int16)FMath::RoundToInt(s * 32767.f);
                }
                MonitorWave->QueueAudio(reinterpret_cast<const uint8*>(PCM16.GetData()), PCM16.Num()*sizeof(int16));
            }

            DeviceSampleRate  = InSampleRate;
            DeviceNumChannels = InNumChannels;
        };

    const uint32 NumFramesDesired = 1024;
    if (AudioCapture->OpenAudioCaptureStream(Params, OnCapture, NumFramesDesired))
    {
        if (AudioCapture->StartStream())
        {
            UE_LOG(LogTemp, Log, TEXT("Mic: stream open & started"));
        }
        else
        {
            UE_LOG(LogTemp, Error, TEXT("StartStream() failed"));
        }
    }
    else
    {
        UE_LOG(LogTemp, Error, TEXT("OpenAudioCaptureStream() failed"));
    }
}

void UMicInputComponent::StopCapture()
{
    if (AudioCapture.IsValid())
    {
        if (AudioCapture->IsCapturing())
            AudioCapture->StopStream();
        if (AudioCapture->IsStreamOpen())
            AudioCapture->CloseStream();
        UE_LOG(LogTemp, Log, TEXT("Mic: capture stopped"));
    }
}

void UMicInputComponent::TickComponent(float DeltaTime, ELevelTick TickType, FActorComponentTickFunction* ThisTickFunction)
{
    Super::TickComponent(DeltaTime, TickType, ThisTickFunction);

    if (!AudioCapture.IsValid() || !AudioCapture->IsCapturing())
        return;

    // lokale Rohdatenkopie
    TArray<float> LocalRaw;
    {
        FScopeLock L(&CaptureMutex);
        if (CaptureAudioData.Num()==0) return;
        LocalRaw = MoveTemp(CaptureAudioData);
        CaptureAudioData.Reset();
    }

    // Downmix + Resample -> 16kHz Mono
    TArray<float> Mono16k;
    DownmixAndResampleTo16k(LocalRaw, DeviceNumChannels, DeviceSampleRate, Mono16k);

    // Reste anhängen
    if (Pending16k.Num() > 0)
    {
        Pending16k.Append(Mono16k);
        Mono16k = MoveTemp(Pending16k);
        Pending16k.Reset();
    }
    if (Mono16k.Num()==0) return;

    // Subsystem holen
    UWorld* World = GetWorld();
    if (!World) return;
    UGameInstance* GI = World->GetGameInstance();
    if (!GI) return;
    UWhisperRecognitionSubsystem* Whisper = GI->GetSubsystem<UWhisperRecognitionSubsystem>();
    if (!Whisper) return;

    // Chunks schneiden (z. B. 100 ms)
    const int32 TargetRate = 16000;
    const int32 SamplesPerChunk = FMath::Max(1, (TargetRate * ChunkMs) / 1000);
    int32 Offset = 0;
    while (Mono16k.Num() - Offset >= SamplesPerChunk)
    {
        Whisper->OnAudioCapture(Mono16k.GetData()+Offset, SamplesPerChunk, 1, TargetRate);
        Offset += SamplesPerChunk;
    }
    const int32 Rem = Mono16k.Num() - Offset;
    if (Rem > 0)
    {
        Pending16k.Append(Mono16k.GetData()+Offset, Rem);
    }
}

void UMicInputComponent::DownmixAndResampleTo16k(const TArray<float>& InInterleaved, int32 InChannels, int32 InSampleRate, TArray<float>& OutMono16k)
{
    OutMono16k.Reset();
    if (InInterleaved.Num()==0 || InSampleRate<=0) return;

    const int32 Frames = InInterleaved.Num() / FMath::Max(1, InChannels);
    TArray<float> Mono; Mono.SetNumUninitialized(Frames);

    if (InChannels==1)
    {
        FMemory::Memcpy(Mono.GetData(), InInterleaved.GetData(), sizeof(float)*Frames);
    }
    else
    {
        for (int32 i=0;i<Frames;++i)
        {
            float acc=0.f;
            for (int32 c=0;c<InChannels;++c) acc += InInterleaved[i*InChannels+c];
            Mono[i] = acc / float(InChannels);
        }
    }

    const int32 TargetSR = 16000;
    if (InSampleRate == TargetSR)
    {
        OutMono16k.Append(Mono);
        return;
    }

    const double Ratio = double(TargetSR)/double(InSampleRate);
    const int32 OutN = FMath::Max(1, int32(FMath::FloorToDouble(Mono.Num()*Ratio)));
    OutMono16k.Reserve(OutN);
    for (int32 n=0;n<OutN;++n)
    {
        const double src = double(n)/Ratio;
        const int32 i0 = FMath::Clamp(int32(FMath::FloorToDouble(src)),0,Mono.Num()-1);
        const int32 i1 = FMath::Min(i0+1, Mono.Num()-1);
        const float t = float(src - double(i0));
        OutMono16k.Add(FMath::Lerp(Mono[i0], Mono[i1], t));
    }
}
