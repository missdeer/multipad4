#pragma once
#include "EditorCommands.h"
class AppSettings;
CommandState AdvancedEditState(const EditorDocument* document, UINT id);
bool ExecuteAdvancedEdit(EditorDocument& document, UINT id);

void LoadEditPreferences(const std::filesystem::path& path);
void SaveEditPreferences(const std::filesystem::path& path);
void LoadEditPreferences(const AppSettings& settings);
void SaveEditPreferences(AppSettings& settings, bool onlyIfDirty = true);
