"""Strict audit of 100% UND dynamic symbols in ELF .so files against actual import tables."""
import pathlib
import re
import struct
import sys

def parse_und_symbols(path: pathlib.Path) -> list[str]:
    data = path.read_bytes()
    e_shoff = struct.unpack_from("<Q", data, 40)[0]
    e_shentsize, e_shnum, _ = struct.unpack_from("<HHH", data, 58)
    sections = [struct.unpack_from("<IIQQQQIIQQ", data, e_shoff + i * e_shentsize) for i in range(e_shnum)]
    und = []
    for s in sections:
        if s[1] == 11:
            strtab = sections[s[6]]
            strdata = data[strtab[4] : strtab[4] + strtab[5]]
            entsize = s[9] or 24
            for off in range(s[4], s[4] + s[5], entsize):
                st_name, _, _, st_shndx, _, _ = struct.unpack_from("<IBBHQQ", data, off)
                if st_name == 0:
                    continue
                end = strdata.find(b"\x00", st_name)
                name = strdata[st_name:end].decode("utf-8", errors="replace")
                if st_shndx == 0:
                    und.append(name)
    return sorted(set(und))

def strip_c_comments(txt: str) -> str:
    txt = re.sub(r"/\*.*?\*/", "", txt, flags=re.S)
    txt = re.sub(r"//.*", "", txt)
    return txt

def collect_import_table_symbols(src_dir: pathlib.Path) -> set[str]:
    syms = set()
    # Strict: match { "sym", or S("sym") / IMP("sym") / FN(sym) / X(sym) / SYM(sym) / F(sym) / D(sym)
    pat_pair = re.compile(r'\{\s*"([^"]+)"\s*,')
    pat_macro = re.compile(r'\b(?:SYM|IMP|HOOK|STUB|ENTRY|WRAP|FN|ADD)\s*\(\s*"?([A-Za-z_][A-Za-z0-9_]*)"?')
    for fname in ("imports.c", "unity_imports.c", "sd2_imports.c", "mb_imports.c", "imports_audio.inc", "so_util.c"):
        f = src_dir / fname
        if not f.exists():
            continue
        txt = strip_c_comments(f.read_text(encoding="utf-8", errors="replace"))
        for m in pat_pair.finditer(txt):
            syms.add(m.group(1))
        for m in pat_macro.finditer(txt):
            syms.add(m.group(1))
    # Also check unity_imports.c / imports.c for bare symbol entries in lookup chains
    for fname in ("imports.c", "unity_imports.c", "sd2_imports.c", "mb_imports.c"):
        f = src_dir / fname
        if not f.exists():
            continue
        txt = strip_c_comments(f.read_text(encoding="utf-8", errors="replace"))
        for m in re.finditer(r'strcmp\s*\([^,]+,\s*"([^"]+)"\)', txt):
            syms.add(m.group(1))
    return syms

def main():
    root = pathlib.Path(r"e:\!port\Megabonk")
    analysis = root / "temp" / "analysis"
    src_dir = pathlib.Path(sys.argv[1]) if len(sys.argv) > 1 else (root / "source")
    provided = collect_import_table_symbols(src_dir)
    print(f"[audit] Collected {len(provided)} distinct import-table symbols from {src_dir}")
    total_missing = 0
    for so_name in ("libunity.so", "libil2cpp.so", "libmegabonk_lua.so"):
        p = analysis / so_name
        if not p.exists():
            continue
        und = parse_und_symbols(p)
        missing = [s for s in und if s not in provided]
        total_missing += len(missing)
        print(f"=== {so_name}: UND={len(und)}, resolved={len(und)-len(missing)}, missing={len(missing)} ===")
        for s in missing:
            print(f"  MISSING: {s}")
    print(f"TOTAL MISSING: {total_missing}")
    sys.exit(0 if total_missing == 0 else 2)

if __name__ == "__main__":
    main()
