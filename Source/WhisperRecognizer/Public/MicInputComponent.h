#pragma once

#include "CoreMinimal.h"
#include "Components/ActorComponent.h"
#include "MicInputComponent.generated.h"

namespace Audio {
    class FAudioCapture;
    struct FCaptureDeviceInfo;
}

/**
 * MicInputComponent:
 *  - FAudioCapture (Callback)
 *  - optional Monitoring (USoundWaveProcedural)
 *  - Downmix+Resample auf 16kHz/Mono
 *  - Chunks an WhisperRecognitionSubsystem
 */
UCLASS(ClassGroup=(Audio), meta=(BlueprintSpawnableComponent))
class WHISPERRECOGNIZER_API UMicInputComponent : public UActorComponent
{
    GENERATED_BODY()

public:
    UMicInputComponent();

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Mic")
    bool bAutoStart = true;

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Mic", meta=(ClampMin="10", ClampMax="500"))
    int32 ChunkMs = 100; // Chunk-Länge zu Whisper

    UFUNCTION(BlueprintCallable, Category="Mic")
    void SetMonitoringEnabled(bool bEnable);

    UFUNCTION(BlueprintCallable, Category="Mic")
    bool GetMonitoringEnabled() const { return bMonitoring; }

    // explizite Gerätewahl (-1 = Default)
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Mic")
    int32 DeviceIndex = INDEX_NONE;

    UFUNCTION(BlueprintCallable, Category="Mic")
    void StartCapture();

    UFUNCTION(BlueprintCallable, Category="Mic")
    void StopCapture();

    Audio::FCaptureDeviceInfo DeviceInfo;

protected:
    virtual void BeginPlay() override;
    virtual void EndPlay(const EEndPlayReason::Type EndPlayReason) override;
    virtual void TickComponent(float DeltaTime, ELevelTick TickType, FActorComponentTickFunction* ThisTickFunction) override;

private:
    // Capture
    TUniquePtr<Audio::FAudioCapture> AudioCapture;
    
    bool bHasDeviceInfo = false;

    // Rohpuffer (Gerätesamplerate, interleaved)
    TArray<float> CaptureAudioData;
    FCriticalSection CaptureMutex;

    // 16kHz Reste zwischen Ticks
    TArray<float> Pending16k;

    // Monitoring
    bool bMonitoring = false;
    UPROPERTY(Transient) class USoundWaveProcedural* MonitorWave = nullptr;
    UPROPERTY(Transient) class UAudioComponent*      MonitorAC   = nullptr;

    // Geräteeigenschaften zur Laufzeit
    int32 DeviceSampleRate = 48000;
    int32 DeviceNumChannels = 1;

    // Helpers
    void EnsureCaptureCreated();
    void SetupMonitoring();
    void TeardownMonitoring();
    void DownmixAndResampleTo16k(const TArray<float>& InInterleaved, int32 InChannels, int32 InSampleRate, TArray<float>& OutMono16k);
};
