"""Offline Megabonk (OpenBonk 0.1.45 / Unity 2023.2.22f1) GLSL ES 3.x -> GLSL 460 -> uam.exe DKPK v3 packer.

Reuses the exact DKPK v3 format, fallback shaders, and GLSL 460 transpiler from
9dragons-nx's tools/build_9d_dksh_pack.py, extracting all GLES3 (platform == 9)
vertex & fragment shader variants from:
  1. megabonk_nx/base.apk (assets/bin/Data/*, incl. .splitN groups)
  2. megabonk_nx/obb/main.39.com.megabonk.nativeport.splittest.obb
  3. runtime_shaders/sh_*.glsl & megabonk_nx/logs/shaders/sh_*.glsl (optional runtime dumps)

Writes megabonk_nx/shaders.dkpack using the patched uam.exe (UAM_BANJO_FLAGS=0).
"""

import concurrent.futures
import glob
import io
import os
import re
import struct
import sys
import time
import zipfile
from collections import Counter, defaultdict

import lz4.block
import UnityPy

REPO_ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(REPO_ROOT, "temp"))
import ref_9d_build_dksh_pack as dk9

# Locate patched uam.exe (disables experimental dual-issue to prevent Switch 4x8 green flicker)
_PATCHED_UAM = r"E:\!port\Warhammer 40,000 - Space Marine\temp\uam_host_build\uam.exe"
_FALLBACK_UAM = r"C:\devkitPro\tools\bin\uam.exe"
UAM_EXE = _PATCHED_UAM if os.path.exists(_PATCHED_UAM) else _FALLBACK_UAM
dk9.UAM_EXE = UAM_EXE
dk9.UAM_ENV = dict(os.environ)
dk9.UAM_ENV["UAM_BANJO_FLAGS"] = "0"

# Always keep temporary build files inside the project folder (never C: temp!)
WORK_DIR = os.path.join(REPO_ROOT, "temp", "dksh_build")
dk9.WORK_DIR = WORK_DIR

BASE_APK = os.path.join(REPO_ROOT, "megabonk_nx", "base.apk")
OBB_PATH = os.path.join(REPO_ROOT, "megabonk_nx", "obb", "main.39.com.megabonk.nativeport.splittest.obb")
RUNTIME_DIR = os.path.join(REPO_ROOT, "runtime_shaders")
DUMP_DIR = os.path.join(REPO_ROOT, "megabonk_nx", "logs", "shaders")
OUT_PACK = os.path.join(REPO_ROOT, "megabonk_nx", "shaders.dkpack")


def parse_shader_blobs_mb(raw: bytes):
    out = []
    n = len(raw)
    for p in range(0, n - 40, 4):
        np_ = struct.unpack_from("<I", raw, p)[0]
        if not (1 <= np_ <= 12):
            continue
        plats = struct.unpack_from(f"<{np_}I", raw, p + 4)
        if 9 not in plats or any(x > 35 for x in plats):
            continue
        cur = p + 4 + np_ * 4

        def rv(pos):
            if pos + 4 > n:
                return None, pos
            outer = struct.unpack_from("<I", raw, pos)[0]
            pos += 4
            if outer != np_:
                return None, pos
            r = []
            for _ in range(outer):
                if pos + 4 > n:
                    return None, pos
                inner = struct.unpack_from("<I", raw, pos)[0]
                pos += 4
                if inner > 8192 or pos + inner * 4 > n:
                    return None, pos
                r.append(struct.unpack_from(f"<{inner}I", raw, pos))
                pos += inner * 4
            return r, pos

        offs, cur = rv(cur)
        if offs is None:
            continue
        clens, cur = rv(cur)
        if clens is None:
            continue
        dlens, cur = rv(cur)
        if dlens is None:
            continue
        if cur + 4 > n:
            continue
        bl = struct.unpack_from("<I", raw, cur)[0]
        cur += 4
        if bl == 0 or cur + bl > n:
            continue
        blob = raw[cur : cur + bl]
        pi = plats.index(9)
        ok = True
        for o, cl, dl in zip(offs[pi], clens[pi], dlens[pi]):
            if o + cl > bl or dl > 64 * 1024 * 1024:
                ok = False
                break
            try:
                out.append(lz4.block.decompress(blob[o : o + cl], uncompressed_size=dl))
            except Exception:
                ok = False
                break
        if ok and out:
            return out
    return out


def extract_subprograms_mb(env, source_tag: str, variants: dict):
    sh_objs = [o for o in env.objects if o.type.name == "Shader"]
    for o in sh_objs:
        try:
            raw_obj = bytes(o.get_raw_data())
        except Exception:
            continue
        blobs = parse_shader_blobs_mb(raw_obj)
        for dec in blobs:
            for kind, tag in (("vs", b"#ifdef VERTEX\n"), ("fs", b"#ifdef FRAGMENT\n")):
                pos = 0
                while True:
                    i = dec.find(tag, pos)
                    if i == -1:
                        break
                    s0 = i + len(tag)
                    depth = 1
                    cur = s0
                    end = -1
                    while cur < len(dec):
                        nl = dec.find(b"\n", cur)
                        if nl == -1:
                            nl = len(dec)
                        line = dec[cur:nl].strip()
                        if line.startswith(b"#if"):
                            depth += 1
                        elif line.startswith(b"#endif"):
                            depth -= 1
                            if depth == 0:
                                end = cur
                                break
                        cur = nl + 1
                    pos = (end + 1) if end != -1 else (s0 + 1)
                    if end == -1:
                        continue
                    raw_body = dec[s0:end].rstrip(b"\r\n")
                    if b"void main" not in raw_body:
                        continue
                    # Register exact raw body (e.g. #version 300 es / 310 es)
                    h_raw = dk9.fnv1a_64(raw_body)
                    if (h_raw, kind) not in variants:
                        variants[(h_raw, kind)] = (raw_body, source_tag)
                    # Also register canonical #version 320 es form if different
                    canon = re.sub(rb"^#version\s+3\d0\s+es", b"#version 320 es", raw_body, count=1)
                    if canon != raw_body:
                        h_can = dk9.fnv1a_64(canon)
                        if (h_can, kind) not in variants:
                            variants[(h_can, kind)] = (canon, source_tag + "_320")
    return len(sh_objs)


def scan_zip_archive(zip_path: str, label: str, variants: dict):
    skip_exts = (
        ".dat", ".json", ".config", ".resS", ".resource", ".xml", ".list",
        ".tsv", ".jpg", ".png", ".txt", ".bytes", ".bank", ".ogg", ".wav",
        ".mp3", ".mp4", ".ttf", ".otf",
    )
    sh_cnt = 0
    splits = defaultdict(list)
    singles = []
    with zipfile.ZipFile(zip_path, "r") as zf:
        for nm in zf.namelist():
            if not nm.startswith("assets/bin/Data/") or nm.endswith("/"):
                continue
            if nm.endswith(skip_exts):
                continue
            m = re.match(r"^(.+)\.split(\d+)$", nm)
            if m:
                splits[m.group(1)].append((int(m.group(2)), nm))
            else:
                singles.append(nm)

        for base, parts in sorted(splits.items()):
            parts.sort(key=lambda x: x[0])
            buf = b"".join(zf.read(nm) for _, nm in parts)
            try:
                env = UnityPy.load(io.BytesIO(buf))
                n = extract_subprograms_mb(env, f"{label}:{base}", variants)
                sh_cnt += n
                if n:
                    print(f"  {label} split {base} ({len(parts)} parts, {len(buf)/1048576:.1f} MB): {n} Shaders -> {len(variants)} variants")
            except Exception as ex:
                print(f"  {label} split {base} skipped: {ex}")

        for nm in singles:
            try:
                data = zf.read(nm)
                if len(data) < 512:
                    continue
                env = UnityPy.load(io.BytesIO(data))
                n = extract_subprograms_mb(env, f"{label}:{nm}", variants)
                sh_cnt += n
            except Exception:
                pass
    print(f"  {label}: {sh_cnt} Shader objs -> {len(variants)} unique (hash, stage) entries")
    return sh_cnt


def main():
    t0 = time.time()
    print(f"Using uam: {UAM_EXE} (UAM_BANJO_FLAGS={dk9.UAM_ENV['UAM_BANJO_FLAGS']})")
    print(f"Work dir : {WORK_DIR}")
    os.makedirs(WORK_DIR, exist_ok=True)

    variants = {}
    print(f"[1/4] Scanning {BASE_APK} ...")
    scan_zip_archive(BASE_APK, "base.apk", variants)

    print(f"[2/4] Scanning {OBB_PATH} ...")
    scan_zip_archive(OBB_PATH, "obb", variants)

    dumped = 0
    for ddir in (RUNTIME_DIR, DUMP_DIR):
        if not os.path.isdir(ddir):
            continue
        for p in sorted(glob.glob(os.path.join(ddir, "sh_*.glsl"))):
            bn = os.path.basename(p)
            m = re.match(r"sh_([0-9a-fA-F]{16})_(vs|fs)\.glsl$", bn)
            if not m:
                continue
            h = int(m.group(1), 16)
            kind = m.group(2)
            with open(p, "rb") as f:
                raw = f.read()
            lines = raw.splitlines(True)
            body_idx = 0
            for idx, ln in enumerate(lines):
                if ln.startswith((b"// type:", b"// hash:", b"// len:")):
                    body_idx = idx + 1
                else:
                    break
            body = b"".join(lines[body_idx:])
            if (h, kind) not in variants:
                variants[(h, kind)] = (body, f"dump:{bn}")
                dumped += 1
            # Also register trimmed form just in case
            trimmed = body.rstrip(b"\r\n")
            ht = dk9.fnv1a_64(trimmed)
            if (ht, kind) not in variants:
                variants[(ht, kind)] = (trimmed, f"dump_trim:{bn}")
                dumped += 1
    if dumped:
        print(f"  runtime dumps: merged {dumped} entries -> {len(variants)} total")

    # Deduplicate compilation by unique raw_body bytes so #version 300 es & 320 es compile ONCE!
    body_to_keys = defaultdict(list)
    for (h, kind), (raw, tag) in sorted(variants.items()):
        # Normalize compilation key ignoring the #version line digit (300/310/320)
        ckey = (kind, re.sub(rb"^#version\s+3\d0\s+es", b"#version 320 es", raw, count=1))
        body_to_keys[ckey].append((h, kind, tag))

    vs_u = sum(1 for k, _ in body_to_keys if k == "vs")
    fs_u = sum(1 for k, _ in body_to_keys if k == "fs")
    print(f"[3/4] Compiling {len(body_to_keys)} unique shader bodies ({vs_u} VS, {fs_u} FS) covering {len(variants)} hash aliases ...")

    entries = dk9.build_fallback_shaders()
    ok_bodies = 0
    fail_bodies = 0
    ok_aliases = 0
    fail_reasons = Counter()
    fail_samples = {}

    tasks = []
    for (kind, body_bytes), key_list in sorted(body_to_keys.items(), key=lambda x: (x[0][0], x[1][0][0])):
        h0, _, tag0 = key_list[0]
        tasks.append((h0, kind, body_bytes, tag0, key_list))

    def _run(t):
        h0, kind, body_bytes, tag0, key_list = t
        _, _, dksh, err, meta = dk9.compile_one((h0, kind, body_bytes, tag0))
        return key_list, dksh, err, meta

    with concurrent.futures.ThreadPoolExecutor(max_workers=8) as ex:
        for key_list, dksh, err, meta in ex.map(_run, tasks):
            if dksh is not None:
                ok_bodies += 1
                for h, kind, _ in key_list:
                    stage = 0 if kind == "vs" else 4
                    entries.append((h, stage, dksh, meta))
                    ok_aliases += 1
            else:
                fail_bodies += 1
                bucket = re.sub(r"\bline\s+\d+\b", "line N", err or "unknown")
                bucket = re.sub(r"^\d+\(\d+\)\s*:\s*", "", bucket)[:100]
                fail_reasons[bucket] += 1
                if bucket not in fail_samples:
                    fail_samples[bucket] = key_list[0]

    print(f"  Compile done: OK={ok_bodies} FAIL={fail_bodies} ({100.0*ok_bodies/max(1,ok_bodies+fail_bodies):.1f}%), aliases_packed={ok_aliases}")
    if fail_reasons:
        print("  Top failure reasons:")
        for r, c in fail_reasons.most_common(15):
            print(f"    {c:4d}x  {r}  (sample={fail_samples[r]})")

    tot_members = sum(len(m[4]) for _, _, _, m in entries)
    print(f"[4/4] Writing DKPK v3 to {OUT_PACK} ({len(entries)} entries incl. 2 fallbacks, {tot_members} UBO members) ...")
    dk9.write_dkpk_v3(entries, OUT_PACK)
    sz_mb = os.path.getsize(OUT_PACK) / (1024 * 1024)
    print(f"  DONE in {time.time() - t0:.1f}s -> {OUT_PACK} ({sz_mb:.2f} MB)")


if __name__ == "__main__":
    main()
