"""Launch an isolated Windows package, edit and save a scratch file, and close."""

import ctypes as c
from ctypes import wintypes as w
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import time
from zipfile import ZipFile

from release_packages import PLUGINS

user = c.WinDLL("user32", use_last_error=True)
visit = c.WINFUNCTYPE(w.BOOL, w.HWND, w.LPARAM)
user.GetWindowThreadProcessId.argtypes = [w.HWND, c.POINTER(w.DWORD)]
user.GetClassNameW.argtypes = [w.HWND, w.LPWSTR, c.c_int]
user.EnumChildWindows.argtypes = [w.HWND, visit, w.LPARAM]
user.PostMessageW.argtypes = [w.HWND, w.UINT, w.WPARAM, w.LPARAM]
user.SendMessageTimeoutW.argtypes = [w.HWND, w.UINT, w.WPARAM, w.LPARAM, w.UINT, w.UINT, c.POINTER(c.c_size_t)]


def send(window, message, key=0):
    result = c.c_size_t()
    if not user.SendMessageTimeoutW(window, message, key, 0, 2, 10000, c.byref(result)):
        raise c.WinError(c.get_last_error())
    return result.value


def windows(parent, pid, kind):
    found = []

    @visit
    def collect(hwnd, _):
        owner = w.DWORD()
        user.GetWindowThreadProcessId(hwnd, c.byref(owner))
        name = c.create_unicode_buffer(128)
        if owner.value == pid and user.GetClassNameW(hwnd, name, len(name)) and name.value == kind:
            found.append(hwnd)
        return True

    user.EnumChildWindows(parent, collect, 0)
    return found


def smoke(package):
    with tempfile.TemporaryDirectory() as temporary:
        root = Path(temporary)
        if package.is_dir():
            shutil.copytree(package, root, dirs_exist_ok=True)
        else:
            with ZipFile(package) as archive:
                archive.extractall(root)
        (root / ".portable").touch()
        (root / "data").mkdir()
        (root / "data/MultiPad4.ini").write_text("[Options]\nCommand45166=0\n", encoding="utf-16")
        document = root / "校验.txt"
        original = b"Hello, MultiPad4!\r\n"
        document.write_bytes(original)
        system = os.environ["SystemRoot"]
        env = dict(os.environ, PATH=system + "\\System32;" + system)
        log = root / "plugins/Config/MultiPad4-plugin-load.log"
        startup = subprocess.STARTUPINFO()
        startup.dwFlags |= subprocess.STARTF_USESHOWWINDOW
        startup.wShowWindow = subprocess.SW_HIDE
        start = time.perf_counter()
        with subprocess.Popen([root / "multipad4.exe", "-n", document], env=env, cwd=root, startupinfo=startup) as proc:
            try:
                while proc.poll() is None and time.perf_counter() - start < 30:
                    frames = windows(None, proc.pid, "MultiPad4.MainFrame")
                    if len(frames) == 1 and log.exists():
                        editors = [hwnd for hwnd in windows(frames[0], proc.pid, "Scintilla")
                                   if send(hwnd, 2006) == len(original)]  # SCI_GETLENGTH
                        if len(editors) == 1:
                            break
                    time.sleep(0.01)
                else:
                    raise RuntimeError(f"Could not open document, process exit {proc.poll()}")
                elapsed = (time.perf_counter() - start) * 1000
                modules = {line.split()[1] for line in log.read_text(encoding="utf-8").splitlines()
                           if line.startswith("Loaded ")}
                if modules != {name + ".dll" for name in PLUGINS}:
                    raise RuntimeError(log.read_text(encoding="utf-8"))
                send(editors[0], 2025, 0)  # SCI_GOTOPOS
                send(editors[0], 0x102, ord("X"))  # WM_CHAR
                send(frames[0], 0x111, 40004)  # IDM_FILE_SAVE
                if document.read_bytes() != b"X" + original:
                    raise RuntimeError("Edited bytes or line endings differ")
                # Queue WM_CLOSE. The frame ignores a synchronous close during a nested operation.
                if not user.PostMessageW(frames[0], 0x10, 0, 0):
                    raise c.WinError(c.get_last_error())
                if proc.wait(timeout=20):
                    raise RuntimeError(f"Exit {proc.returncode}")
                return elapsed
            finally:
                if proc.poll() is None:
                    proc.kill()


if __name__ == "__main__":
    print(f"Verified startup, nine plugins, open, edit, save and exit. Ready in {smoke(Path(sys.argv[1])):.3f} ms")
