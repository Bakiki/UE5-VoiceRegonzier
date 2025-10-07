using UnrealBuildTool;
using System.IO;

public class WhisperRecognizer : ModuleRules
{
    public WhisperRecognizer(ReadOnlyTargetRules Target) : base(Target)
    {
        PCHUsage = ModuleRules.PCHUsageMode.UseExplicitOrSharedPCHs;
#if UE_5_3_OR_LATER
        MinCpuArchX64 = MinimumCpuArchitectureX64.AVX;
#endif
        PrivateIncludePaths.Add(Path.Combine(ModuleDirectory, "..", "ThirdParty", "whisper.cpp"));

        PublicDependencyModuleNames.AddRange(new string[] {
            "Core", "CoreUObject", "Engine",
            "AudioMixer", "AudioCaptureCore",
            "AudioCapture"
        });

        PrivateDependencyModuleNames.AddRange(new string[] {
            "Projects"
        });


        // ggml/whisper sind C/CPP-Einheiten; Unity off hilft beim Debuggen
        bUseUnity = false;
    }
}