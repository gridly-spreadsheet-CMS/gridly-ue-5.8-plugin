// Copyright (c) 2021 LocalizeDirect AB

using UnrealBuildTool;

public class GridlyEditor : ModuleRules
{
	public GridlyEditor(ReadOnlyTargetRules Target) : base(Target)
	{
        PCHUsage = ModuleRules.PCHUsageMode.UseExplicitOrSharedPCHs;
        //PCHUsage = ModuleRules.PCHUsageMode.NoPCHs;
		//bUseUnity = false;

        PrivateDependencyModuleNames.AddRange(
			new string[]
			{
				"Core",
				"CoreUObject",
				"Projects",
				"InputCore",
				"UnrealEd",
				"ToolMenus",
				"Engine",
				"Slate",
				"SlateCore",
				"EditorStyle",
				"LocalizationService",
				"Json",
				"JsonUtilities",
				"HTTP",
				"Serialization",
				"Localization",
				"LocalizationCommandletExecution",
				"MainFrame",
				"DesktopPlatform",
				"PropertyEditor",
				"Gridly"
			}
		);
	}
}