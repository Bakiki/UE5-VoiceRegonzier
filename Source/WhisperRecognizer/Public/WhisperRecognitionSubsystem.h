#pragma once

#include "CoreMinimal.h"
#include "Subsystems/GameInstanceSubsystem.h"
#include "Delegates/DelegateCombinations.h"
#include "WhisperRecognitionSubsystem.generated.h"

// BP-Event: Transkript
DECLARE_DYNAMIC_MULTICAST_DELEGATE_OneParam(FOnTranscriptionReceived, const FString&, Text);

/**
 * WhisperSubsystem:
 * - nimmt 16kHz/Mono-Samples an
 * - drain-loop mit Überlappung
 * - Worker-Thread für whisper_full
 * - AutoGain + SoftLimiter
 * - ModelPath setzbar (Reload)
 */
UCLASS()
class WHISPERRECOGNIZER_API UWhisperRecognitionSubsystem : public UGameInstanceSubsystem
{
    GENERATED_BODY()
public:
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Whisper|Model")
    FString ModelPath = TEXT("Plugins/WhisperRecognizer/models/ggml-base.bin");

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Whisper|Model")
    FString LanguageISO6391 = TEXT("de");

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Whisper|Input")
    bool bAutoGain = true;

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Whisper|Input", meta=(ClampMin="-60.0", ClampMax="60.0"))
    float InputGainDb = 6.0f;

    UPROPERTY(BlueprintAssignable, Category="Whisper|Output")
    FOnTranscriptionReceived OnTranscriptionReceived;

    // Lifecycle
    virtual void Initialize(FSubsystemCollectionBase& Collection) override;
    virtual void Deinitialize() override;

    UFUNCTION(BlueprintCallable, Category="Whisper|Run")
    void StartRecognition();

    UFUNCTION(BlueprintCallable, Category="Whisper|Run")
    void StopRecognition();

    // Daten-Annahme (16kHz/Mono bevorzugt)
    void OnAudioCapture(const float* AudioData, int32 NumFrames, int32 NumChannels, int32 SampleRate);

    UFUNCTION(BlueprintCallable, Category="Whisper|Model")
    bool SetModelPathAndReload(const FString& NewPath);

private:
    struct whisper_context* WhisperContext = nullptr;

    // Hauptpuffer: frische 16kHz/Mono Samples
    FCriticalSection BufferMutex;
    TArray<float> AudioBuffer;

    // Drain-Loop Puffer: akkumuliert zwischen Jobs
    TArray<float> PendingForInference;

    // Fenstergrößen
    int32 MinWindowSamples = 16000 * 12 / 10; // ~1.2 s
    int32 HopSamples       = 16000 * 4  / 10; // ~0.4 s

    // Steuerung
    FTimerHandle RecognitionTimerHandle;
    bool bIsRecognizing = false;
    FThreadSafeBool bIsTranscribing = false;

    // intern
    bool LoadModel();
    void FreeModel();

    void KickInferenceIfPossible(); // Drain-Loop Trigger
    void PreprocessInPlace(TArray<float>& Data) const; // DC, Gate, AutoGain+Limiter
};
