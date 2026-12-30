#pragma once
#include "EditorCommands.h"
#include "resource.h"
inline constexpr int EditorOptionIds[] = {IDC_AUTO_CLOSE_TAGS,
                                          IDC_AUTO_INSERT_SPACE_COMMA,
                                          IDC_AUTO_INSERT_SPACE_COMMENT,
                                          IDC_AUTO_INSERT_PARENTHESIS,
                                          IDC_AUTO_INSERT_BRACE,
                                          IDC_AUTO_INSERT_SQUARE_BRACKET,
                                          IDC_AUTO_INSERT_ANGLE_BRACKET,
                                          IDC_AUTO_INSERT_DOUBLE_QUOTE,
                                          IDC_AUTO_INSERT_SINGLE_QUOTE,
                                          IDC_AUTO_INSERT_BACKTICK,
                                          IDC_ASM_LINE_COMMENT_SEMICOLON,
                                          IDM_VIEW_MARKOCCURRENCES_CASE,
                                          IDM_VIEW_MARKOCCURRENCES_WORD,
                                          IDM_VIEW_MARKOCCURRENCES_BOOKMARK};
class MainFrame;
CommandState FrameCommandState(MainFrame& frame, UINT id);
bool ExecuteFrameCommand(MainFrame& frame, UINT id);
void InitializeFramePreferences(MainFrame& frame);
void ApplyDocumentPreferences(MainFrame& frame, EditorDocument& document, bool configure = true);
void RememberDocumentPreferences(MainFrame& frame, EditorDocument& document, UINT command);
void SaveFramePreferences(MainFrame& frame);
void CommitFramePreferences(MainFrame& frame, bool reportFailure = false);
void UpdateToolbarImages(MainFrame& frame);
void TickBackgroundWork(MainFrame& frame);
void CheckExternalChanges(MainFrame& frame, bool retryPendingChanges = true);
void SnapshotDocument(EditorDocument& document);
void BackupDocuments(MainFrame& frame, bool force = false);
void RemoveDocumentRecovery(MainFrame& frame, EditorDocument& document, bool keepBackup = false);
void SetFrameTransparency(MainFrame& frame, bool active);
void SetTrayVisible(MainFrame& frame, bool visible);
