# MultiPad4 updates and recovery / 更新与恢复

## Before updating

Both x64 packages require SSE4.2 and the [Microsoft Visual C++ x64 runtime](https://aka.ms/vc14/vc_redist.x64.exe).
If you use an older MinGW build, install the runtime before accepting the update.
Save your documents, back up your settings and close other MultiPad4 windows.
Use **Help → Check for Updates** in a writable installation folder.

## If an update fails

1. If a plugin DLL is locked, the updater attempts to restore the previous files.
   Check the restarted version. Close the program holding the file and try again.
   If rollback is incomplete, keep the backup directory named in the error.
2. If the editor cannot start, check the runtime. Keep the old folder and extract
   a complete [release](https://github.com/missdeer/multipad4/releases) into a new writable folder.
   Choose `multipad4-x64.zip` or the optional oneAPI build `multipad4-x64-intel.zip`.
   Keep each package's executables and DLLs together.
3. Close all instances. For portable use, copy `.portable` and `data/` before first launch.
   Regular installations use `%APPDATA%\MultiPad4` by default.
   Restore `plugins/Config/` and check disabled plugins. Keep your backup
   until the editor, plugins and documents work as expected.

## 更新前

两个 x64 包均需 SSE4.2 和 [Microsoft Visual C++ x64 运行库](https://aka.ms/vc14/vc_redist.x64.exe)。
旧版 MinGW 用户请先安装运行库，再接受更新。保存文档、备份设置，关闭其他 MultiPad4 窗口。
确认安装目录可写，选择 **帮助 → 检查更新**。

## 更新失败时

1. 如果插件 DLL 被占用，更新器会尝试恢复原文件。重启后检查版本，关闭占用文件的程序再重试。
   若回退未完成，请保留错误提示中列出的备份目录。
2. 若编辑器无法启动，请检查运行库。保留原目录，将完整的[正式发布包](https://github.com/missdeer/multipad4/releases)
   解压到新的可写目录。可选 `multipad4-x64.zip` 或 oneAPI 版 `multipad4-x64-intel.zip`。
   同一包中的可执行文件和 DLL 必须配套使用。
3. 关闭所有实例。便携版请在首次启动前复制 `.portable` 和 `data/`。
   常规安装默认使用 `%APPDATA%\MultiPad4`。恢复 `plugins/Config/` 并检查禁用的插件。
   确认编辑器、插件和文档正常后再清理备份。
