using UnrealBuildTool;

public class FdProbe : ModuleRules
{
	public FdProbe(ReadOnlyTargetRules Target) : base(Target)
	{
		PCHUsage = PCHUsageMode.UseExplicitOrSharedPCHs;
		PrivateDependencyModuleNames.AddRange(new[] { "Core", "CoreUObject", "Engine", "Framedash", "RHI", "Json" });
	}
}
