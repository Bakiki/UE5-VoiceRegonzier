using UnrealBuildTool;
using System.IO;

public class WhisperRecognizer : ModuleRules
{
    public WhisperRecognizer(ReadOnlyTargetRules Target) : base(Target)
    {
        PCHUsage = PCHUsageMode.UseExplicitOrSharedPCHs;

        PublicDependencyModuleNames.AddRange(new string[] {
            "Core", "CoreUObject", "Engine",
            "AudioMixer", "AudioCaptureCore"
        });

        PrivateDependencyModuleNames.AddRange(new string[] {
            "Projects"
        });

        PublicIncludePaths.AddRange(new string[] {
            Path.Combine(ModuleDirectory, "Public")
        });

        PrivateIncludePaths.AddRange(new string[] {
            Path.Combine(ModuleDirectory, "Private"),
            Path.Combine(ModuleDirectory, "ThirdParty")
        });

        // ggml/whisper sind C/CPP-Einheiten; Unity off hilft beim Debuggen
        bUseUnity = false;
    }
}