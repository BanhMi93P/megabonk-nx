"""Generate Switch NRO icon (256x256 Baseline SOF0 JPEG) and startup splash blob (RGB565 raw deflate)."""
import os
import sys
import zlib
from pathlib import Path
from PIL import Image

ROOT = Path(__file__).resolve().parent.parent
ICON_SRC = ROOT / "icon.jpg"
ICON_DST = ROOT / "resources" / "icon_256.jpg"
ICON_TMP = ROOT / "temp" / "icon.jpg"
STARTUP_SRC = ROOT / "startup.png"
STARTUP_HDR = ROOT / "source" / "mb_startup_blob.h"

def verify_jpeg_sof0(path: Path) -> tuple[int, int, int]:
    data = path.read_bytes()
    i = 2
    while i < len(data) - 9:
        if data[i] != 0xFF:
            break
        marker = data[i + 1]
        length = int.from_bytes(data[i + 2 : i + 4], "big")
        if marker in (0xC0, 0xC1, 0xC2):
            _, h, w, comp = data[i + 4], int.from_bytes(data[i + 5 : i + 7], "big"), int.from_bytes(data[i + 7 : i + 9], "big"), data[i + 9]
            return marker, w, h, comp
        i += 2 + length
    raise RuntimeError(f"Could not find SOF marker in {path}")

def gen_icon():
    ICON_DST.parent.mkdir(parents=True, exist_ok=True)
    ICON_TMP.parent.mkdir(parents=True, exist_ok=True)
    img = Image.open(ICON_SRC).convert("RGB")
    if img.size != (256, 256):
        img = img.resize((256, 256), Image.Resampling.LANCZOS)
    img.save(ICON_DST, format="JPEG", quality=92, progressive=False, optimize=True, subsampling=0)
    ICON_TMP.write_bytes(ICON_DST.read_bytes())
    marker, w, h, comp = verify_jpeg_sof0(ICON_DST)
    assert marker == 0xC0 and w == 256 and h == 256 and comp == 3, f"Bad icon JPEG: 0x{marker:02X} {w}x{h} comp={comp}"
    print(f"[icon] Wrote {ICON_DST} ({ICON_DST.stat().st_size:,} B), SOF0 {w}x{h} comp={comp}")

def gen_startup():
    STARTUP_HDR.parent.mkdir(parents=True, exist_ok=True)
    img = Image.open(STARTUP_SRC).convert("RGB")
    if img.size != (1280, 720):
        img = img.resize((1280, 720), Image.Resampling.LANCZOS)
    w, h = img.size
    pixels = img.tobytes()
    raw = bytearray(w * h * 2)
    for i in range(w * h):
        r = pixels[i * 3] >> 3
        g = pixels[i * 3 + 1] >> 2
        b = pixels[i * 3 + 2] >> 3
        val = (r << 11) | (g << 5) | b
        raw[i * 2] = val & 0xFF
        raw[i * 2 + 1] = (val >> 8) & 0xFF
    comp = zlib.compressobj(level=9, wbits=-15)
    zdata = comp.compress(bytes(raw)) + comp.flush()
    lines = [
        "#ifndef __MB_STARTUP_BLOB_H__",
        "#define __MB_STARTUP_BLOB_H__",
        "#include <stdint.h>",
        f"#define MB_STARTUP_W {w}u",
        f"#define MB_STARTUP_H {h}u",
        f"#define MB_STARTUP_RAW_SIZE {len(raw)}u",
        f"#define MB_STARTUP_COMP_SIZE {len(zdata)}u",
        "static const uint8_t g_mb_startup_z[] = {",
    ]
    for off in range(0, len(zdata), 16):
        chunk = ",".join(f"0x{b:02x}" for b in zdata[off : off + 16])
        lines.append(f"  {chunk},")
    lines.append("};")
    lines.append("#endif")
    STARTUP_HDR.write_text("\n".join(lines) + "\n", encoding="utf-8")
    print(f"[startup] Wrote {STARTUP_HDR}: {w}x{h}, raw={len(raw):,} B, comp={len(zdata):,} B")

if __name__ == "__main__":
    gen_icon()
    if STARTUP_SRC.exists():
        gen_startup()
    else:
        print(f"[startup] Skipped (optional {STARTUP_SRC.name} not present)")
