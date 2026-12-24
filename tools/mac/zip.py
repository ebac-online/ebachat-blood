"""tools/mac/zip.py <folder> <zip>: the folder for the Mac as one file, its texts with the Mac's line ends or not at all."""
import os, sys, zipfile

top, to = sys.argv[1:]
os.makedirs(os.path.dirname(to), exist_ok=True)
with zipfile.ZipFile(to, "w", zipfile.ZIP_DEFLATED) as z:
    for folder, dirs, files in os.walk(top):
        dirs.sort()
        for f in sorted(files):
            path = os.path.join(folder, f)
            with open(path, "rb") as h:
                raw = h.read()
            assert b"\r" not in raw or not f.endswith((".sh", ".txt", ".py", ".m", ".c", ".h", ".inc")), path
            z.writestr("ebachat-mac/" + os.path.relpath(path, top).replace("\\", "/"), raw)
