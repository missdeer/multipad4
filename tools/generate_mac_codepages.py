"""Build round-trip tables from Unicode ICU data files windows-N-2000.ucm."""
from pathlib import Path
import hashlib
import re
import struct
import sys

hashes = {
    720: "6750f3069cc228e7c3ad1850f974e041cd4efd2d3c9bea3ea32a4587dbd0e150",
    1140: "30c19e45fcf0b1fc58fd3303015651680638bfe531ae314e59705a9103465901",
    38598: "0bbc89b4edfd50cc52b6e97814ecbe82e9d82995ff54cdc7fbaf41f738d1499d",
    20000: "96f32c475c5b01d22385c8861133437aaeca94eca12c38083ffc5ba2557837d6",
}


def generate(directory):
    result = bytearray()
    for page, expected in hashes.items():
        data = (directory / f"windows-{page}-2000.ucm").read_bytes()
        if hashlib.sha256(data).hexdigest() != expected:
            raise ValueError(f"Unexpected checksum for code page {page}")
        pairs = {}
        for line in data.decode("ascii").splitlines():
            match = re.fullmatch(r"<U([0-9A-F]+)> ((?:\\x[0-9A-F]{2}){1,2}) \|0", line)
            if match:
                pairs[int(match[2].replace("\\x", ""), 16)] = int(match[1], 16)
        if len(pairs) != (17464 if page == 20000 else 256) or len(set(pairs.values())) != len(pairs):
            raise ValueError(f"Invalid round-trip table for {page}")
        for code, scalar in pairs.items():
            result.extend(struct.pack("<HHH", page, code, scalar))
    (Path(__file__).resolve().parents[1] / "config" / "CodePages.bin").write_bytes(result)


if __name__ == "__main__":
    generate(Path(sys.argv[1]))
