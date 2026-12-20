#pragma once
#include "EditorDocument.h"
class AppSettings;
bool ShowThemeDialog(HWND owner, EditorDocument& document);
bool ThemeScopeAll();
void ApplyDefaultDocumentTheme(EditorDocument& document);
void ApplyThemeEditorElements(EditorDocument& document);
void LoadThemePreferences(const std::filesystem::path& path);
void SaveThemePreferences(const std::filesystem::path& path);
void LoadThemePreferences(const AppSettings& settings);
void StageThemePreferences(AppSettings& settings, bool onlyIfDirty);
void MarkThemePreferencesSaved();
