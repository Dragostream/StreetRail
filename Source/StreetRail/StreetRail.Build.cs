using UnrealBuildTool;

public class StreetRail : ModuleRules
{
    public StreetRail(ReadOnlyTargetRules Target) : base(Target)
    {
        PCHUsage = PCHUsageMode.UseExplicitOrSharedPCHs;
        PublicDependencyModuleNames.AddRange(new[] { "Core", "CoreUObject", "Engine", "FactoryGame", "SML", "AbstractInstance" });
    }
}
