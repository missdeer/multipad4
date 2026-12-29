"""Generate the macOS Hanja input table from the Unicode 16.0.0 Unihan.zip archive."""
import hashlib
from pathlib import Path
import sys
import zipfile


def main():
    archive = Path(sys.argv[1])
    expected = "b8f000df69de7828d21326a2ffea462b04bc7560022989f7cc704f10521ef3e0"
    if hashlib.sha256(archive.read_bytes()).hexdigest() != expected:
        raise ValueError("Expected Unicode 16.0.0 Unihan.zip")
    with zipfile.ZipFile(archive) as data:
        lines = data.read("Unihan_Readings.txt").decode("utf-8").splitlines()
    output = Path(__file__).resolve().parents[1] / "config" / "Hanja.txt"
    with output.open("w", encoding="utf-8", newline="\n") as table:
        table.write("# Unicode 16.0.0 kHangul, first reading. See Unicode-License.txt\n")
        for line in lines:
            if "\tkHangul\t" in line:
                code, _, readings = line.split("\t")
                table.write(chr(int(code[2:], 16)) + readings.split(":")[0] + "\n")


if __name__ == "__main__":
    main()
