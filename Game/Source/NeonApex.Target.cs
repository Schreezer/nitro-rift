using UnrealBuildTool;

public class NeonApexTarget : TargetRules
{
	public NeonApexTarget(TargetInfo Target) : base(Target)
	{
		Type = TargetType.Game;
		DefaultBuildSettings = BuildSettingsVersion.Latest;
		IncludeOrderVersion = EngineIncludeOrderVersion.Latest;
		ExtraModuleNames.Add("NeonApex");
	}
}
