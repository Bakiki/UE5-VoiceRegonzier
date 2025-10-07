#include "MicInputComponent.h"
#include "AudioCaptureCore.h"
#include "WhisperRecognitionSubsystem.h"
#include "Engine/World.h"
#include "Sound/SoundWaveProcedural.h"
#include "Components/AudioComponent.h"
#include "Kismet/GameplayStatics.h"

UMicInputComponent::UMicInputComponent()
{
    PrimaryComponentTick.bCanEverTick = true;
}

void UMicInputComponent::BeginPlay()
{
    Super::BeginPlay();
    EnsureCaptureCreated();
    if (bAutoStart)
    {
        StartCapture();
    }
}

void UMicInputComponent::EndPlay(const EEndPlayReason::Type EndPlayReason)
{
    StopCapture();
    TeardownMonitoring();

    if (DeviceInfoPtr) { delete DeviceInfoPtr; DeviceInfoPtr = nullptr; }
    AudioCapture.Reset();

    // Buffer leeren
    {
        FScopeLock L(&CaptureMutex);
        CaptureAudioData.Reset();
    }
    Pending16k.Reset();

    Super::EndPlay(EndPlayReason);
}

void UMicInputComponent::SetMonitoringEnabled(bool bEnable)
{
    bMonitoring = bEnable;
    if (bMonitoring) SetupMonitoring();
    else            TeardownMonitoring();
}

void UMicInputComponent::EnsureCaptureCreated()
{
    if (!AudioCapture.IsValid())
    {
        AudioCapture = MakeUnique<Audio::FAudioCapture>();
    }

    if (DeviceInfoPtr == nullptr)
    {
        DeviceInfoPtr = new Audio::FCaptureDeviceInfo();
        // nur info/log
        TArray<Audio::FCaptureDeviceInfo> Devices;
        Audio::FAudioCapture::GetCaptureDevicesAvailable(Devices);
        UE_LOG(LogTemp, Log, TEXT("Input devices:"));
        for (int32 i = 0; i < Devices.Num(); ++i)
        {
            UE_LOG(LogTemp, Log, TEXT("  [%d] %s (%d Hz, %d ch)"),
                i, *Devices[i].DeviceName, Devices[i].SampleRate, Devices[i].NumInputChannels);
        }

        if (AudioCapture->GetDefaultCaptureDeviceInfo(*DeviceInfoPtr))
        {
            DeviceSampleRate  = DeviceInfoPtr->SampleRate > 0 ? DeviceInfoPtr->SampleRate : 48000;
            DeviceNumChannels = FMath::Max(1, DeviceInfoPtr->NumInputChannels);
        }
    }
}

void UMicInputComponent::SetupMonitoring()
{
    if (MonitorAC || MonitorWave) return;

    MonitorWave = NewObject<USoundWaveProcedural>(this);
    MonitorWave->SampleRate  = DeviceSampleRate;
    MonitorWave->NumChannels = DeviceNumChannels;
    MonitorWave->bLooping    = false;
    MonitorWave->SoundGroup  = SOUNDGROUP_Voice;
    MonitorWave->bCanProcessAsyncAudio = true;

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

    Audio::FAudioCaptureDeviceParams DeviceParams;
    DeviceParams.DeviceIndex = DeviceIndex; // -1 = Default, sonst explizit

    Audio::FOnAudioCaptureFunction OnCapture =
        [this](const void* InAudio, int32 NumFrames, int32 InNumChannels, int32 InSampleRate, double /*StreamTime*/, bool /*bOverflow*/)
        {
            const float* In = static_cast<const float*>(InAudio);
            const int32 NumSamples = NumFrames * InNumChannels;

            // Rohdaten in Buffer (Thread-sicher)
            {
                FScopeLock L(&CaptureMutex);
                CaptureAudioData.Append(In, NumSamples);
            }

            // Monitoring: float -> int16 und in ProceduralWave pushen
            if (bMonitoring && MonitorWave)
            {
                TArray<int16> PCM16;
                PCM16.SetNumUninitialized(NumSamples);
                for (int32 i = 0; i < NumSamples; ++i)
                {
                    const float s = FMath::Clamp(In[i], -1.f, 1.f);
                    PCM16[i] = (int16)FMath::RoundToInt(s * 32767.f);
                }
                MonitorWave->QueuePCMData(reinterpret_cast<const uint8*>(PCM16.GetData()), PCM16.Num() * sizeof(int16));
            }

            // Gerätedaten aktuell halten
            DeviceSampleRate  = InSampleRate;
            DeviceNumChannels = InNumChannels;
        };

    const uint32 NumFramesDesired = 1024; // 512–2048
    if (AudioCapture->OpenAudioCaptureStream(DeviceParams, OnCapture, NumFramesDesired))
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

    // lokale Rohdatenkopie holen
    TArray<float> LocalRaw;
    {
        FScopeLock L(&CaptureMutex);
        if (CaptureAudioData.Num() == 0)
            return;
        LocalRaw = MoveTemp(CaptureAudioData);
        CaptureAudioData.Reset();
    }

    // Downmix + Resample -> 16kHz Mono
    TArray<float> Mono16k;
    DownmixAndResampleTo16k(LocalRaw, DeviceNumChannels, DeviceSampleRate, Mono16k);

    // Reste vom letzten Tick anhängen
    if (Pending16k.Num() > 0)
    {
        Pending16k.Append(Mono16k);
        Mono16k = MoveTemp(Pending16k);
        Pending16k.Reset();
    }

    if (Mono16k.Num() == 0) return;

    // Ziel-Subsystem holen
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
        Whisper->OnAudioCapture(Mono16k.GetData() + Offset, SamplesPerChunk, 1, TargetRate);
        Offset += SamplesPerChunk;
    }

    // Rest behalten (16kHz!)
    const int32 Rem = Mono16k.Num() - Offset;
    if (Rem > 0)
    {
        Pending16k.Append(Mono16k.GetData() + Offset, Rem);
    }
}

void UMicInputComponent::DownmixAndResampleTo16k(const TArray<float>& InInterleaved, int32 InChannels, int32 InSampleRate, TArray<float>& OutMono16k)
{
    OutMono16k.Reset();

    if (InInterleaved.Num() == 0 || InSampleRate <= 0)
        return;

    // 1) Downmix nach Mono
    const int32 NumFramesIn = InInterleaved.Num() / FMath::Max(1, InChannels);
    TArray<float> Mono;
    Mono.SetNumUninitialized(NumFramesIn);

    if (InChannels == 1)
    {
        FMemory::Memcpy(Mono.GetData(), InInterleaved.GetData(), sizeof(float) * NumFramesIn);
    }
    else
    {
        for (int32 i = 0; i < NumFramesIn; ++i)
        {
            float acc = 0.f;
            for (int32 c = 0; c < InChannels; ++c)
                acc += InInterleaved[i * InChannels + c];
            Mono[i] = acc / float(InChannels);
        }
    }

    // 2) Linear-Resample auf 16000 Hz
    const int32 TargetSR = 16000;
    if (InSampleRate == TargetSR)
    {
        OutMono16k.Append(Mono);
        return;
    }

    const double Ratio = double(TargetSR) / double(InSampleRate);
    const int32 NumOut = FMath::Max(1, int32(FMath::FloorToDouble(Mono.Num() * Ratio)));
    OutMono16k.Reserve(NumOut);

    for (int32 n = 0; n < NumOut; ++n)
    {
        const double src = double(n) / Ratio;
        const int32 i0 = FMath::Clamp(int32(FMath::FloorToDouble(src)), 0, Mono.Num() - 1);
        const int32 i1 = FMath::Min(i0 + 1, Mono.Num() - 1);
        const float  t = float(src - double(i0));
        OutMono16k.Add(FMath::Lerp(Mono[i0], Mono[i1], t));
    }
}
