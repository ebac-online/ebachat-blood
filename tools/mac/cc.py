#!/usr/bin/env python3
"""tools/clang-mac.c for a Mac: the compiler of tools/build-mac.sh there, as Blood's BLOOD_CC. Blood's own code becomes objects here;
a source of the packages gives an empty one, as tools/mac/build.sh compiles those itself. On a Mac Blood may ask clang which
linker it would call and call that itself: it is told of .blood/mac/ld, which is this file with --ld and puts all objects into one archive,
$EB_MAC_OUT. Blood gets no program out of it: no matter."""
import os, re, subprocess, sys

OLDEST = "13.0"  # macOS; Blood itself says 15.0
CLANG = "/usr/bin/clang"


def archive(args):
    if not any(a.endswith(".o") or a == "-filelist" or a[0] == "@" for a in args if a):  # a question (-v)
        os.execv("/usr/bin/ld", ["/usr/bin/ld"] + args)
    words, rest = [], iter(args)
    for a in rest:
        if a == "-filelist":
            words += open(next(rest).split(",")[0]).read().splitlines()
        elif a == "-o":
            next(rest)
        elif a[:1] == "@":
            words += open(a[1:]).read().split()
        else:
            words.append(a)
    objects = [w for w in (w.strip('"') for w in words) if w.endswith((".o", ".a")) and "libclang_rt" not in w]
    to = os.environ["EB_MAC_OUT"]
    if os.path.exists(to):
        os.remove(to)
    with open(to + ".list", "w") as f:
        f.write("\n".join(objects) + "\n")
    code = subprocess.call(["/usr/bin/libtool", "-static", "-no_warning_for_no_symbols", "-o", to, "-filelist", to + ".list"])
    print(f"{len(objects)} objects in {to}", file=sys.stderr)
    return code or 1  # there is no program, and Blood is not to look for it


def own_names(source, to):
    """What own_names in tools/clang-mac.c does, and why: each piece gets its own copy of a function's name."""
    with open(source, encoding="utf-8", errors="surrogateescape", newline="") as f:
        s = f.read()
    names = {}
    for m in re.finditer(r'@"blood\$([^"\n]*)\$([0-9a-f]{32})"', s):
        names.setdefault(m[2], re.sub(r"_[0-9a-f]{50,}.*$", "", m[1]))

    def own(m):
        name = names.get(m[2], "?")
        return f'{m[1]} = private unnamed_addr constant [{len(name.encode("utf-8", "surrogateescape")) + 1} x i8] c"{name}\\00", align 1'

    s = re.sub(r"^(@\.fn_([0-9a-f]{32})) = external hidden constant i8.*$", own, s, flags=re.M)
    with open(to, "w", encoding="utf-8", errors="surrogateescape", newline="") as f:
        f.write(s)


def compiler(args):
    if "-###" in args:
        r = subprocess.run([CLANG] + args, capture_output=True, text=True)
        ld = os.path.join(os.path.dirname(os.environ["EB_MAC_OUT"]), "ld")
        sys.stdout.write(r.stdout)
        sys.stderr.write(re.sub(r'"[^"]*/ld"', lambda _: f'"{ld}"', r.stderr))
        return r.returncode
    out = src = deps = None
    rest = iter(args)
    for a in rest:
        if a == "-o":
            out = next(rest, None)
        elif a == "-MF":
            deps = next(rest, None)
        elif a[:1] != "-" and a.endswith((".ll", ".m", ".c", ".S", ".mm")):
            src = a
    if src and "-E" in args:
        return 0  # which headers it reads: tools/mac/build.sh alone needs to know
    if not ("-c" in args and out and src):  # the link, when Blood leaves it to the compiler, or a question
        link = out and any(a.endswith(".o") or a == "-filelist" or a[:1] == "@" for a in args)
        return archive(args) if link else subprocess.call([CLANG] + args)
    intel = any(a.startswith("--target=x86_64") for a in args)
    target = f"--target={'x86_64' if intel else 'arm64'}-apple-macosx{OLDEST}"
    if not src.endswith(".ll"):
        empty = out + ".empty.c"
        open(empty, "w").close()
        if deps:
            with open(deps, "w") as f:
                f.write(f"{out}: {src}\n")
        code = subprocess.call([CLANG, target, "-c", "-o", out, empty])
        os.remove(empty)
        return code
    own = src + ".own.ll"
    if intel:
        own_names(src, own)
    code = subprocess.call([CLANG] + [target if a.startswith("--target=") else own if intel and a == src else a for a in args])
    if intel and not code:
        os.remove(own)
    return code


sys.exit(archive(sys.argv[2:]) if sys.argv[1:2] == ["--ld"] else compiler(sys.argv[1:]))
