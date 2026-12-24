"""Apple's interfaces as Objective-C headers, to type-check the Mac's sources where there is no Mac (tools/mac/check.sh).
They come from the descriptions in the `objc2` crates that the original's build has put into cargo's folder: every class,
selector, constant and function with its types. Not for compiling: no layouts are promised, only names and types.
Usage: headers.py OUT_DIR"""
import glob, os, re, sys

CRATES = ("core-foundation foundation core-graphics core-text core-video core-services io-surface quartz-core metal app-kit web-kit "
          "user-notifications uniform-type-identifiers security system-configuration avf-audio").split()
ROOT = glob.glob(os.path.expanduser("~/.cargo/registry/src/*/"))[0]
SCALARS = {
    "bool": "BOOL", "Bool": "BOOL", "c_void": "void", "c_int": "int", "c_uint": "unsigned int", "c_long": "long", "c_ulong": "unsigned long",
    "c_longlong": "long long", "c_ulonglong": "unsigned long long", "c_short": "short", "c_ushort": "unsigned short", "c_char": "char",
    "c_schar": "signed char", "c_uchar": "unsigned char", "c_float": "float", "c_double": "double", "f32": "float", "f64": "double",
    "u8": "uint8_t", "i8": "int8_t", "u16": "uint16_t", "i16": "int16_t", "u32": "uint32_t", "i32": "int32_t", "u64": "uint64_t", "i64": "int64_t",
    "usize": "size_t", "isize": "ssize_t", "AnyObject": "@id", "AnyClass": "@Class", "Sel": "SEL", "Self": "@Self", "NSObject": "@NSObject",
    "AnyProtocol": "@Protocol", "Imp": "IMP", "Ivar": "Ivar", "Method": "Method", "VaList": "va_list", "VaListImpl": "va_list", "FILE": "FILE",
    "DispatchQueue": "@dispatch_queue_t", "DispatchData": "@dispatch_data_t", "DispatchSource": "@dispatch_source_t",
    "DispatchSemaphore": "@dispatch_semaphore_t", "DispatchGroup": "@dispatch_group_t", "DispatchTime": "dispatch_time_t",
}

PLAIN = set("boolean_t cpu_type_t dev_t gid_t kern_return_t mach_port_t mode_t off_t pid_t uid_t socklen_t OSErr OSStatus OSType FourCharCode UniChar UniCharCount NSZone "
            "ByteCount ItemCount OptionBits Boolean CFIndex CFOptionFlags CFTypeID CFHashCode NSInteger NSUInteger NSRect NSPoint NSSize NSRange NSTimeInterval NSComparisonResult NSRectEdge NSDecimal NSFastEnumerationState UTF32Char SRefCon ConstStr255Param StringPtr ConstStringPtr RegionCode LangCode CGFloat CGRect CGPoint CGSize IOSurfaceRef AEEventClass AEEventID AEKeyword DescType".split())

def close(s, i):
    """The place after the bracket that closes the one at i."""
    a = s[i]; b = {"(": ")", "{": "}", "[": "]", "<": ">"}[a]; d = 0
    while i < len(s):
        c = s[i]
        if c == '"': i = s.index('"', i + 1)
        elif a == "<" and s.startswith("->", i): i += 1
        elif c == a: d += 1
        elif c == b:
            d -= 1
            if d == 0: return i + 1
        i += 1
    raise ValueError("no end: " + s[:60])
def split(s, by=","):
    out, d, last, i = [], 0, 0, 0
    while i < len(s):
        c = s[i]
        if s.startswith("->", i): i += 2; continue
        if c in "(<[{": d += 1
        elif c in ")>]}": d -= 1
        elif c == by and d == 0: out.append(s[last:i]); last = i + 1
        i += 1
    out.append(s[last:])
    return [x.strip() for x in out if x.strip()]

text = {}
for c in CRATES:
    for f in sorted(glob.glob(f"{ROOT}objc2-{c}-0.3.2/src/generated/*.rs")):
        s = open(f, encoding="utf-8").read()
        s = re.sub(r"^\s*//.*$", "", s, flags=re.M)
        text[c, os.path.basename(f)] = s
every = "\n".join(text.values())

classes, protos, cf, structs, enums, aliases, statics, funcs, consts = {}, {}, {}, {}, {}, {}, {}, {}, {}
for m in re.finditer(r"extern_class!\(", every):
    b = every[m.end():close(every, m.end() - 1) - 1]
    sup = re.search(r"unsafe\(super\(([^)]*)\)", b)
    n = re.search(r"pub struct (\w+)\s*(<.*?>)?\s*;", b, re.S)
    gen = [g.split(":")[0].strip() for g in split(n[2][1:-1])] if n[2] else []
    classes[n[1]] = dict(sup=(re.match(r"\w+", sup[1].strip())[0] if sup else "NSObject"), gen=gen, conf=[], methods=[])
for m in re.finditer(r"extern_protocol!\(", every):
    b = every[m.end():close(every, m.end() - 1) - 1]
    n = re.search(r"pub (?:unsafe )?trait (\w+)\s*:?([^{]*)\{", b)
    protos[n[1]] = dict(sup=[re.sub(r"\W.*", "", x.strip()) for x in n[2].split("+")], body=b[n.end():b.rindex("}")])
for m in re.finditer(r"cf_type!\(\s*(?:#\[[^\n]*\]\s*)*unsafe impl(?:<[^{]*?>)?\s+(\w+)", every): cf[m[1]] = 1
for m in re.finditer(r"unsafe impl(?:<[^{;]*?>)?\s+(\w+) for (\w+)(?:<[^{;]*?>)? \{\}", every):
    if m[2] in classes and (m[1] in protos or m[1] in ("NSCopying", "NSMutableCopying")): classes[m[2]]["conf"].append(m[1])
for c in list(cf): cf["CFType"] = 1

for m in re.finditer(r"pub struct (\w+)\(pub ([\w:]+)\);", every): enums[m[1]] = (m[2], [])
for m in re.finditer(r"#\[repr\((\w+)\)\][^;{]*?pub enum (\w+) \{", every): enums[m[2]] = (m[1], [])
short = {}
for m in re.finditer(r"(?:^impl (\w+) \{|^    impl (\w+): [\w:]+ \{|^pub enum (\w+) \{)", every, re.M):
    n = m[1] or m[2] or m[3]
    if n not in enums: continue
    b = every[m.end():close(every, m.end() - 1) - 1]
    for k in re.finditer(r'#\[doc\(alias = "(\w+)"\)\]\s*(?:#\[[^\n]*\]\s*)*(?:pub )?(?:const )?(\w+)(?:: Self)? = (.*?)[;,]\n', b + "\n", re.S):
        short[n, k[2]] = k[1]
        enums[n][1].append((k[1], k[3]))
def expr(n, e):
    e = re.sub(r"\s+as\s+\w+|\s+", " ", e.strip())
    e = re.sub(r"^Self\((.*)\)$", r"\1", e)
    e = re.sub(r"(\w+)::(\w+)(\(\))?(\.(0|bits\(\)))?", lambda m: short.get((n if m[1] == "Self" else m[1], m[2]), "0"), e)
    return e.replace("NSUIntegerMax", "(~0UL)").replace("NSIntegerMax", "0x7fffffffffffffffL").replace("NSIntegerMin", "(-0x7fffffffffffffffL-1)")

for m in re.finditer(r"^pub type (\w+)(?:<\w+>)?\s*=\s*([^;]*?(?:\[[^\]]*\][^;]*)?);", every, re.M | re.S): aliases[m[1]] = re.sub(r"\s+", " ", m[2])
for m in re.finditer(r"#\[repr\(C[^)]*\)\]\s*(?:#\[.*?\]\s*)*pub (struct|union) (\w+) \{(.*?)\n\}", every, re.S):
    if m[2] in cf or "PhantomPinned" in m[3]:
        if m[2] not in cf: structs[m[2]] = (m[1], None)
        continue
    structs[m[2]] = (m[1], [(a, t) for a, t in re.findall(r"(?:pub(?:\(crate\))? )?(\w+): (.*?),\n", m[3] + "\n")])
for m in re.finditer(r"^\s*pub static (\w+):\s+([^=;]*?);", every, re.M | re.S): statics[m[1]] = re.sub(r"\s+", " ", m[2])
for m in re.finditer(r"^pub (?:const|static) (\w+): ([\w:]+) = (.*?);", every, re.M | re.S): consts[m[1]] = (m[2], m[3])
for m in re.finditer(r'extern "C[^"]*" \{', every):
    b = every[m.end():close(every, m.end() - 1) - 1]
    for f in re.finditer(r"\bfn (\w+)\s*\(", b):
        e = close(b, f.end() - 1); r = re.match(r"\s*->\s*(.*?);", b[e:], re.S)
        funcs.setdefault(f[1], (b[f.end():e - 1], r[1] if r else ""))
for c in classes: aliases.pop(c, None)
for c in [c for c in classes if classes[c]["sup"] in ("NSProxy", "AUAudioUnit")]: del classes[c]
for n, v in dict(CPUCacheMode=0, StorageMode=4, HazardTrackingMode=8).items(): consts[f"MTLResource{n}Shift"] = ("NSUInteger", str(v))

unknown = set()
def target(t):
    """What a pointer to t is: an object's name, ("*", C type) or a ready pointer type."""
    m = re.match(r"(?:ProtocolObject<)?dyn (.*?)>?$", t)
    if t.startswith("ProtocolObject<"): return "id<" + ", ".join(pname(x) for x in t[len("ProtocolObject<dyn "):-1].split("+")) + ">"
    m = re.match(r"(?:\w+::)*(\w+)\s*(<.*>)?$", t)
    n = m[1] if m else ""
    if n == "DynBlock": return block(m[2][1:-1])
    if n in scope: return n
    if n == "Self": return own
    if n in ("Retained", "CFRetained", "Option", "ManuallyDrop"): return None
    s = SCALARS.get(n, "@id" if re.match(r"CI|CK|JS|NSManaged|NSEntity|NSFetch|NSAttributeDesc|CLRegion", n) else "")
    if s.startswith("@"): return s[1:] + (" *" if s in ("@NSObject", "@Protocol") else "")
    if n in classes:
        a = [ctype("&" + x.strip()) for x in split(m[2][1:-1])] if m[2] else []
        return n + ("<" + ", ".join(a) + ">" if a and classes[n]["gen"] else "") + " *"
    if n in cf: return n + "Ref"
    if n == "IOSurfaceRef": return n
    if n in aliases and kind(n) in ("class", "cf"): return n
    return None
def pname(p):
    p = p.strip()
    return "NSObject" if p == "NSObjectProtocol" else p
def block(d):
    d = d.strip().rstrip(",").strip(); e = close(d, d.index("("))
    m = [d, d[d.index("(") + 1:e - 1], d[e:].strip()[2:].split(" + ")[0]]
    return (ctype(m[2]) if m[2] else "void") + " (^)(" + (", ".join(ctype(x) for x in split(m[1])) or "void") + ")"
def kind(n):
    a = aliases.get(n)
    if not a: return ""
    b = re.match(r"\w+$", a)
    if not b: return "class" if re.match(r"\w+<", a) and a.split("<")[0] in classes else "other"
    return "class" if a in classes or a == "NSObject" else "cf" if a in cf else kind(a) if a in aliases else "other"
def ctype(t):
    t = re.sub(r"\s+", " ", t.strip().rstrip(","))
    t = re.sub(r"^&'static ", "&", t)
    t = re.sub(r"^libc::(\w+)$", lambda m: m[1], t)
    if t in PLAIN: return t
    for w in ("Option<", "CFRetained<", "Retained<", "Allocated<", "ManuallyDrop<", "UnsafeCell<"):
        if t.startswith(w) and t.endswith(">"):
            i = t[len(w):-1].strip()
            return ctype(i if w in ("Option<", "ManuallyDrop<", "UnsafeCell<") else "&" + i)
    if t in ("", "()"): return "void"
    if t == "!": return "void"
    m = re.match(r"\[(.*); (.*)\]$", t)
    if m: return ctype(m[1]) + " *"
    if re.match(r'(?:unsafe )?extern "C[^"]*" fn\(', t):
        i = t.index("("); e = close(t, i); r = t[e:].strip()[2:]
        a = [re.sub(r"^\w+: ", "", x) for x in split(t[i + 1:e - 1])]
        return (ctype(r) if r else "void") + " (*)(" + (", ".join(ctype(x) for x in a) or "void") + ")"
    m = re.match(r"(&mut |&|\*mut |\*const |NonNull<)(.*)$", t)
    if m:
        i = m[2][:-1].strip() if m[1] == "NonNull<" else m[2].strip()
        o = target(i)
        if o: return o
        c = ctype(i)
        if "(^)" in c or "(*)" in c: return "void *"
        if c in ("char", "void") and m[1] in ("*const ", "NonNull<", "&"): return ("const " if m[1] != "NonNull<" or c == "char" else "") + c + " *"
        return ("const " if m[1] in ("*const ",) and not c.endswith("*") else "") + c + (" *" if not c.endswith("*") else "*")
    n = re.sub(r"^(?:\w+::)+", "", t).split("<")[0]
    if n == "DynBlock": return block(t[t.index("<") + 1:-1])
    s = SCALARS.get(n)
    if s: return s.lstrip("@") if s != "@Self" else own
    if n in cf: return "struct __" + n
    if n in classes: return n
    if n in structs or n in enums or n in aliases: return n
    unknown.add(t)
    return "int"
def given(x):
    """An argument's type. The descriptions don't say which plain pointers are only read: all of them, then."""
    t = x.split(":", 1)[1].strip(); c = ctype(t)
    return "const " + c if t.startswith("NonNull<") and c.count("*") == 1 and "(" not in c and not re.match(r"const |id\b|NS|MTL|CA|WK|UN", c) or c in ("MTLViewport *", "NSRange *", "MTLRegion *", "MTLScissorRect *") else c
def declare(t, n):
    for p in ("(^)", "(*)"):
        if p in t: return t.replace(p, p[:-1] + n + ")", 1)
    return t + ("" if t.endswith("*") else " ") + n

scope, own, done_const = [], "id", set()
METHOD = re.compile(r"#\[unsafe\(method\(([^)]*)\)\)\]\s*((?:#\[[^\n]*\]\s*)*)(?:pub )?(?:unsafe )?fn (?:r#)?\w+(?:<[^(]*>)?\s*\(")
def methods(b, proto=False):
    out, last = [], 0
    for m in METHOD.finditer(b):
        opt = proto and "#[optional]" in b[last:m.start()].split(";")[-1] + m[2]
        e = close(b, m.end() - 1); last = e
        r = re.match(r"\s*->\s*(.*?)\s*(?:where[^;]*)?;", b[e:], re.S); r = r[1] if r else ""
        a = split(b[m.end():e - 1]); sel = m[1].replace(" ", "")
        inst = bool(a) and (a[0] in ("&self", "&mut self") or a[0].startswith("this:") or a[0].startswith("self"))
        if inst: a = a[1:]
        a = [x for x in a if "MainThreadMarker" not in x]
        ts = [given(x) for x in a]
        if sel.endswith("_"):
            sel = sel[:-1]; ts.append("NSError **")
            r = re.match(r"Result<(.*), .*>$", re.sub(r"\s+", " ", r))[1]
            r = "bool" if r == "()" else r
        ret = "instancetype" if re.search(r"<Self>", r) or r == "Self" else ctype(r)
        parts = sel.split(":")
        if ":" in sel:
            if len(parts) - 1 != len(ts): unknown.add(f"args of {sel}"); continue
            s = " ".join(f"{p}:({t.replace('NSError *__', 'NSError *')})a{i}" for i, (p, t) in enumerate(zip(parts, ts)))
        else: s = sel
        out.append((opt, inst, sel, ret, f"{'-' if inst else '+'} ({ret}){s};"))
    return out

for m in re.finditer(r"^impl(<[^{]*?>)?\s+(\w+)\s*(<[^{]*?>)?\s*\{\s*extern_methods!\(", every, re.M):
    n = m[2]
    b = every[m.end():close(every, m.end() - 1) - 1]
    if n not in classes and n != "NSObject": continue
    gen = classes[n]["gen"] if n in classes else []
    scope, own = gen, n + " *"
    classes.setdefault(n, dict(sup="", gen=[], conf=[], methods=[]))["methods"] += methods(b)
# What one framework adds to another's class: `pub unsafe trait NSStringDrawing: ClassType + ..`, `impl private_NSStringDrawing::Sealed for NSString {}`
owner = dict(re.findall(r"impl(?:<[^{]*?>)? private_(\w+)::Sealed for (\w+)", every))
for m in re.finditer(r"^pub unsafe trait (\w+)[^{;]*\{\s*extern_methods!\(", every, re.M):
    n = owner.get(m[1])
    if n not in classes and n != "NSObject": continue
    scope, own = classes.get(n, {}).get("gen", []), n + " *"
    classes.setdefault(n, dict(sup="", gen=[], conf=[], methods=[]))["methods"] += methods(every[m.end():close(every, m.end() - 1) - 1])

out = []
w = out.append
w("#pragma once\n#pragma clang system_header\n#include \"prelude.h\"")
for n in classes:
    if n != "NSObject": w(f"@class {n}{'<' + ', '.join(('__covariant ' if n in ('NSArray', 'NSDictionary', 'NSSet', 'NSOrderedSet', 'NSEnumerator', 'NSFetchRequest') else '') + g for g in classes[n]['gen']) + '>' if classes[n]['gen'] else ''};")
for n in protos:
    if n != "NSObjectProtocol": w(f"@protocol {n};")
for n in cf:
    const = (n.startswith("CF") and "Mutable" not in n and n not in ("CFRunLoop", "CFBundle", "CFRunLoopSource", "CFSocket")) or n.startswith("CT") or n.startswith("SC")
    w("typedef const void *CFTypeRef;" if n == "CFType" else f"typedef {'const ' if const else ''}struct __{n.replace('Mutable', '')} *{n}Ref;")

for n, (t, e) in consts.items():
    if re.match(r"^(c_u?int|[iu]\d+|NSU?Integer|usize)$", t) and n != "NSNotFound" and re.match(r"^-?(0x[0-9A-Fa-f_]+|[0-9_]+)$", e): w(f"enum : {ctype(t)} {{ {n} = {e.replace('_', '')} }};"); done_const.add(n)
# Types in the order they need each other.
done, busy = set(), set()
scope, own = [], "id"
def need(s):
    for n in re.findall(r"\w+", s):
        if n in structs or n in enums or n in aliases: emit(n)
def emit(n):
    if n in done or n in busy: return
    busy.add(n)
    if n in enums:
        t, items = enums[n]
        need(t)
        w(f"typedef {ctype(t)} {n};")
        for _, e in items:
            for k in re.findall(r"(\w+)::", e):
                if k in enums: emit(k)
        items = [(a, e) for a, e in items if "AUTH_TYPE" not in e and "WindowLevel" not in e]
        if items: w(f"enum : {ctype(t)} {{ " + ", ".join(f"{a} = ({n})({expr(n, e)})" for a, e in items) + " };")
    elif n in structs:
        k, f = structs[n]
        if f is None: w(f"typedef {k} {n} {n};")
        else:
            w(f"typedef {k} {n} {n};")
            for _, t in f: need(t)
            rows = []
            for a, t in f:
                m = re.match(r"\[(.*); (\d+)\]$", t)
                rows.append(declare(ctype(m[1]), a) + f"[{m[2]}];" if m else declare(ctype(t), a) + ";")
            w(f"{k} {n} {{ " + " ".join(rows) + " };")
    else:
        need(aliases[n])
        a = aliases[n]
        t = ctype("&" + a) if kind(n) in ("class", "cf") else ctype(a)
        w(f"typedef {declare(t, n)};")
    done.add(n)
for n in ("CFTimeInterval", *structs, *enums, *aliases):
    if n in structs or n in enums or n in aliases: emit(n)
for n, (t, e) in consts.items():
    if n in done_const: continue
    c = ctype(t)
    e = expr(n, re.sub(r"^\w+\((.*)\)$", r"\1", e.strip(), flags=re.S))
    if re.match(r"^[-\w\s().<>|+*]+$", e) and "::" not in e and n not in statics and n != "NSNotFound" and "WindowLevel" not in e: w(f"static const {c} {n} = ({c})({e.replace('_', '') if re.match(r'^[0-9_.xA-Fa-f]+$', e) else e});")
for n, t in statics.items():
    c = ctype(t)
    w(f"extern {c} const {n};" if "(" not in c else f"extern {declare(c, n)};")
w("#include \"extra.h\"")
if unknown: w("// not understood: " + ", ".join(sorted(unknown)).replace("\n", " "))

did = {"NSObjectProtocol"}
def proto(n):
    global scope, own
    if n in did or n not in protos: return
    did.add(n)
    for s in protos[n]["sup"]: proto(s)
    sup = [pname(s) for s in protos[n]["sup"] if s in protos]
    scope, own = [], "id"
    w(f"@protocol {n}{' <' + ', '.join(sup) + '>' if sup else ''}")
    for opt in (False, True):
        ms = [x for x in methods(protos[n]["body"], True) if x[0] == opt]
        if ms: w("@optional" if opt else "@required"); rows(ms)
    w("@end")
def rows(ms):
    seen = set(); have = {x[2] for x in ms}
    for opt, inst, sel, ret, line in ms:
        if (inst, sel) in seen: continue
        seen.add((inst, sel)); w(line)
        m = re.match(r"is([A-Z]\w*)$", sel)
        if m and inst and ret == "BOOL":
            p = m[1][0].lower() + m[1][1:]
            if m[1][:2].isupper(): p = m[1]
            if p not in have and p != "true": w(f"@property ({'' if f'set{m[1]}:' in have else 'readonly, '}getter={sel}) BOOL {p};")
for n in protos: proto(n)
made = {"NSObject"}
def klass(n):
    if n in made: return
    made.add(n)
    c = classes[n]
    if c["sup"] in classes: klass(c["sup"])
    gen = "<" + ", ".join(("__covariant " if n in ("NSArray", "NSDictionary", "NSSet", "NSOrderedSet", "NSEnumerator", "NSFetchRequest") else "") + g for g in c["gen"]) + ">" if c["gen"] else ""
    sup = c["sup"]
    if sup in classes and classes[sup]["gen"] and c["gen"]: sup += "<" + ", ".join(c["gen"][:len(classes[sup]["gen"])]) + ">"
    conf = [pname(p) for p in dict.fromkeys(c["conf"])]
    w(f"@interface {n}{gen} : {sup}{' <' + ', '.join(conf) + '>' if conf else ''}")
    rows(c["methods"]); w("@end")
for n in list(classes): klass(n)
w("@interface NSObject (All)"); rows([x for x in classes["NSObject"]["methods"]] if "NSObject" in classes else []); w("@end")
scope, own = [], "id"
extra = open(os.path.join(os.path.dirname(os.path.abspath(__file__)), "check", "extra.h"), encoding="utf-8").read()
for n, (a, r) in funcs.items():
    if re.search(rf"\b{n}\b", extra): continue
    try: w(f"extern {declare(ctype(r), n + '(' + (', '.join(given(x) for x in split(a)) or 'void') + ')')};")
    except Exception as e: unknown.add(f"{n}: {e}")
w("#include \"after.h\"")

dst = sys.argv[1]
os.makedirs(dst, exist_ok=True)
open(os.path.join(dst, "apple.h"), "w", encoding="utf-8", newline="\n").write("\n".join(out) + "\n")
def forward(name):
    p = os.path.join(dst, *name.split("/")); os.makedirs(os.path.dirname(p), exist_ok=True)
    open(p, "w", newline="\n").write('#include "apple.h"\n')
for m in ("AppKit/NSWindow.h AppKit/NSView.h AppKit/NSEvent.h AppKit/NSCursor.h AppKit/NSAccessibilityElement.h QuartzCore/CAMetalLayer.h QuartzCore/CATransaction.h "
          "QuartzCore/CADisplayLink.h IOSurface/IOSurfaceRef.h CommonCrypto/CommonDigest.h objc/runtime.h objc/message.h dispatch/dispatch.h mach/mach_time.h mach/mach.h os/lock.h "
          "crt_externs.h mach-o/dyld.h TargetConditionals.h sys/event.h sys/sysctl.h libproc.h sys/xattr.h sys/clonefile.h copyfile.h").split(): forward(m)
for f in "Cocoa AppKit Foundation Metal QuartzCore CoreText CoreGraphics CoreFoundation ImageIO CoreVideo IOSurface UniformTypeIdentifiers Carbon Security SystemConfiguration WebKit UserNotifications AVFoundation AVFAudio CoreServices CFNetwork ApplicationServices ServiceManagement".split(): forward(f"{f}/{f}.h")
print(f"{len(classes)} classes, {len(protos)} protocols, {len(funcs)} functions, {len(statics)} names; not understood: {len(unknown)}")
if "-v" in sys.argv: print("\n".join(sorted(unknown)))
