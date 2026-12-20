#pragma once
#include "EditorCommands.h"
#include "LanguageConfiguration.h"
const LanguageDefinition* GetDocumentLexer(const EditorDocument& document);
std::wstring DocumentGlobalStyleOverrides(const EditorDocument& document, unsigned index);
const LanguageDefinition& DocumentLanguage(const EditorDocument& document, const std::string& id);
bool SelectDocumentScheme(EditorDocument& document, const std::wstring& name);
void ApplyDocumentAutoCloseTag(EditorDocument& document);
void ApplyDocumentAutoPair(EditorDocument& document, int character, int option);
void ApplyDocumentAutoIndent(EditorDocument& document);
void ApplyDocumentWrapSettings(EditorDocument& document);
void SetDefaultTabsAsSpaces(bool spaces);
void DetectDocumentIndentation(EditorDocument& document);
void ConfigureDocumentStyle(EditorDocument& document);
void MarkDocumentStylePending(EditorDocument& document);
void EnsureDocumentStyleConfigured(EditorDocument& document, bool forceFullColourise = false);
void SetDocumentEdgeMode(EditorDocument& document, int mode);
CommandState StyleCommandState(const EditorDocument* document, UINT id);
bool ExecuteStyleCommand(HWND owner, EditorDocument& document, UINT id);
void HandleStyleNotification(EditorDocument& document, const SCNotification& notification);
void ClearBlockHighlight(EditorDocument& document);
void ProcessStyleBackground(EditorDocument& document, unsigned budgetMilliseconds = 8);
void ForgetDocumentStyle(EditorDocument& document);
size_t DocumentSchemeCount();
class AppSettings;
void LoadStylePreferences(const std::filesystem::path& path);
void SaveStylePreferences(const std::filesystem::path& path);
void LoadStylePreferences(const AppSettings& settings);
bool SaveStylePreferences(AppSettings& settings, bool onlyIfDirty = true);
#ifdef MULTIPAD4_TESTING
void SetCustomColorForTest(COLORREF color);
#endif
