"""Puts `assets` into a program: tools/pack.py <windows|linux> <program> [<where to, else the same file>]. app/native/pack.c reads it.
tools/pack.py mac <file>: a file of its own, for the bundle."""
import lzma, os, struct, sys

ROOT = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "assets")
# Only one system's: the other's program does without. The icons' sources are for people.
SKIP = {"windows": ("linux/", "spell/", "icon-src/", "icon.ico", "icon-unread.ico"), "linux": ("icon-src/", "icon.ico", "icon-unread.ico")}
SKIP["mac"] = SKIP["windows"]
LZMA = [{"id": lzma.FILTER_LZMA1, "preset": 9 | lzma.PRESET_EXTREME, "lc": 3, "lp": 0, "pb": 2}]


def pack(system):
    body, index, count = bytearray(), bytearray(), 0
    for folder, dirs, files in os.walk(ROOT):
        dirs.sort()
        for f in sorted(files):
            path = os.path.join(folder, f)
            name = os.path.relpath(path, ROOT).replace("\\", "/")
            if name.startswith(SKIP[system]):
                continue
            with open(path, "rb") as h:
                raw = h.read()
            small = lzma.compress(raw, lzma.FORMAT_RAW, filters=LZMA) if raw else b""
            data = small if len(small) < len(raw) else raw
            n = name.encode()
            index += struct.pack("<IIIH", len(body), len(data), len(raw), len(n)) + n
            body += data
            count += 1
    return bytes(body + index + struct.pack("<III", len(body) + len(index) + 16, len(body), count) + b"EBPK")


def main():
    system, program = sys.argv[1:3]
    if system == "mac":
        with open(program, "wb") as h:
            h.write(pack(system))
        return
    with open(program, "rb") as h:
        own = h.read()
    if own[-4:] == b"EBPK":  # packed before: that goes
        own = own[: -struct.unpack("<I", own[-16:-12])[0]]
    p = pack(system)
    with open(sys.argv[3] if len(sys.argv) > 3 else program, "wb") as h:
        h.write(own + p)
    print(f"{len(own):,} + {len(p):,} = {len(own) + len(p):,}")


if __name__ == "__main__":
    main()
