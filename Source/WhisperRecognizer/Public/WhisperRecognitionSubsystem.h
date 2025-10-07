#pragma once

#include "CoreMinimal.h"
#include "Subsystems/GameInstanceSubsystem.h"
#include "WhisperRecognitionSubsystem.generated.h"

// BP-Event für Text-Output
DECLARE_DYNAMIC_MULTICAST_DELEGATE_OneParam(FOnTranscriptionReceived, const FString&, Text);

/**
 * Subsystem, das Whisper lädt, Audio entgegennimmt (16kHz/Mono) und transkribiert.
 * - Worker-Thread für Inferenz (friert den Editor nicht ein)
 * - ModelPath zur Laufzeit änderbar
 */
UCLASS()
class WHISPERRECOGNIZER_API UWhisperRecognitionSubsystem : public UGameInstanceSubsystem
{
    GENERATED_BODY()

public:
    // === Settings ===
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Whisper")
    FString ModelPath = TEXT("Plugins/WhisperRecognizer/models/ggml-base.bin");

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Whisper")
    FString LanguageISO6391 = TEXT("de"); // "de" fest, kann geändert werden

    UPROPERTY(BlueprintAssignable, Category="Whisper")
    FOnTranscriptionReceived OnTranscriptionReceived;

    // === Lifecycle ===
    virtual void Initialize(FSubsystemCollectionBase& Collection) override;
    virtual void Deinitialize() override;

    UFUNCTION(BlueprintCallable, Category="Whisper")
    void StartRecognition();

    UFUNCTION(BlueprintCallable, Category="Whisper")
    void StopRecognition();

    // MicInput schickt hier 16kHz-Mono Samples rein
    void OnAudioCapture(const float* AudioData, int32 NumFrames, int32 NumChannels, int32 SampleRate);

    // Model wechseln / Pfad setzen + reload
    UFUNCTION(BlueprintCallable, Category="Whisper")
    bool SetModelPathAndReload(const FString& NewPath);

private:
    // whisper context (aus WhisperPrivate.h)
    struct whisper_context* WhisperContext = nullptr;

    // Buffer 16kHz-Mono
    FCriticalSection BufferMutex;
    TArray<float> AudioBuffer;

    // Timer für regelmäßige Inferenz
    FTimerHandle RecognitionTimerHandle;
    bool bIsRecognizing = false;

    // verhindert Überlappungen
    FThreadSafeBool bIsTranscribing = false;

    // internes
    void RunWhisperOnBuffer();

    // Laden/Entladen
    bool LoadModel();
    void FreeModel();
};