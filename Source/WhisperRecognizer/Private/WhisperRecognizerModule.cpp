#include "Modules/ModuleManager.h"

class FWhisperRecognizerModule : public IModuleInterface
{
public:
    virtual void StartupModule() override
    {
        UE_LOG(LogTemp, Log, TEXT("WhisperRecognizer module started"));
    }
    virtual void ShutdownModule() override
    {
        UE_LOG(LogTemp, Log, TEXT("WhisperRecognizer module shut down"));
    }
};

IMPLEMENT_MODULE(FWhisperRecognizerModule, WhisperRecognizer)
