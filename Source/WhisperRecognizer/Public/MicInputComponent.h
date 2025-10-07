#pragma once

#include "CoreMinimal.h"
#include "Components/ActorComponent.h"
#include "MicInputComponent.generated.h"

namespace Audio {
    class FAudioCapture;
    struct FCaptureDeviceInfo;
}

/**
 * MicInput:
 *  - FAudioCapture Callback -> float PCM (Gerätesamplerate)
 *  - optional Monitoring (USoundWaveProcedural + UAudioComponent)
 *  - Downmix + Resample 16 kHz Mono
 *  - Chunks an UWhisperRecognitionSubsystem
 */
UCLASS(ClassGroup=(Audio), meta=(BlueprintSpawnableComponent))
class WHISPERRECOGNIZER_API UMicInputComponent : public UActorComponent
{
    GENERATED_BODY()

public:
    UMicInputComponent();

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Mic")
    bool bAutoStart = true;

    // Chunkgröße in ms (z. B. 100 ms)
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Mic")
    int32 ChunkMs = 100;

    // Monitoring (Selbsthören) schaltbar
    UFUNCTION(BlueprintCallable, Category="Mic")
    void SetMonitoringEnabled(bool bEnable);

    UFUNCTION(BlueprintCallable, Category="Mic")
    bool GetMonitoringEnabled() const { return bMonitoring; }

    // optional: bestimmtes Eingabegerät wählen
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Mic")
    int32 DeviceIndex = INDEX_NONE; // -1 = Default

    UFUNCTION(BlueprintCallable, Category="Mic")
    void StartCapture();

    UFUNCTION(BlueprintCallable, Category="Mic")
    void StopCapture();

protected:
    virtual void BeginPlay() override;
    virtual void EndPlay(const EEndPlayReason::Type EndPlayReason) override;
    virtual void TickComponent(float DeltaTime, ELevelTick TickType, FActorComponentTickFunction* ThisTickFunction) override;

private:
    // Capture
    TUniquePtr<Audio::FAudioCapture> AudioCapture;
    Audio::FCaptureDeviceInfo* DeviceInfoPtr = nullptr;

    // Rohdaten (Gerätesamplerate, interleaved)
    TArray<float> CaptureAudioData;
    FCriticalSection CaptureMutex;

    // 16kHz Reste für saubere Chunks
    TArray<float> Pending16k;

    // Monitoring
    bool bMonitoring = false;
    UPROPERTY(Transient) class USoundWaveProcedural* MonitorWave = nullptr;
    UPROPERTY(Transient) class UAudioComponent* MonitorAC = nullptr;

    // Geräteeigenschaften
    int32 DeviceSampleRate = 48000;
    int32 DeviceNumChannels = 1;

    // Helpers
    void EnsureCaptureCreated();
    void SetupMonitoring();
    void TeardownMonitoring();
    void DownmixAndResampleTo16k(const TArray<float>& InInterleaved, int32 InChannels, int32 InSampleRate, TArray<float>& OutMono16k);
};
