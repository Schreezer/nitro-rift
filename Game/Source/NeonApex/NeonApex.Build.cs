using UnrealBuildTool;

public class NeonApex : ModuleRules
{
	public NeonApex(ReadOnlyTargetRules Target) : base(Target)
	{
		PCHUsage = PCHUsageMode.UseExplicitOrSharedPCHs;
		bUseUnity = false;

		PublicDependencyModuleNames.AddRange(new string[]
		{
			"Core", "CoreUObject", "Engine", "InputCore",
			"EnhancedInput", "PhysicsCore", "ProceduralMeshComponent",
			"UMG", "Slate", "SlateCore", "AudioMixer", "SignalProcessing"
		});

		PrivateDependencyModuleNames.AddRange(new string[]
		{ "Json", "WebSockets",
			"RenderCore", "RHI", "ApplicationCore", "AudioExtensions", "Renderer"
		});

		if (Target.Platform == UnrealTargetPlatform.Mac)
		{
			// ApexUpscaler.cpp: the MetalFX temporal scaler (weak: older systems keep Unreal's TSR). Headers only from
			// MetalRHI; everything is called through IMetalDynamicRHI and the Objective-C Metal API.
			PrivateIncludePathModuleNames.Add("MetalRHI");
			AddEngineThirdPartyPrivateStaticDependencies(Target, "MetalCPP");
			PublicWeakFrameworks.Add("MetalFX");
			// ApexPadMac.cpp: the DualSense trigger motors and light bar.
			PublicFrameworks.Add("GameController");
		}
	}
}
