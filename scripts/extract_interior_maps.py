#!/usr/bin/env python3
"""Extract the game's per-interior/cave orthographic map textures into
src/slim_interior_maps.pak for the slim minimap.

Requires (local, not build-time): UnityPy + Pillow (pip install UnityPy Pillow) and
the game's static_assets_all bundle. Run once when the game adds/changes interiors:

    python scripts/extract_interior_maps.py

Pak layout (little-endian): magic "NRFSMAP1", uint32 count, then count records of
  char name[48]; float cx, cz, sizeX, sizeZ; uint32 width, height, off, len
followed by JPEG bytes. All maps are downscaled to at most 1024 px per side.
"""
import glob, io, json, os, struct, sys
from PIL import Image

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
def resolve_bundle():
    if os.environ.get("NRFW_STATIC_BUNDLE"):
        return os.environ["NRFW_STATIC_BUNDLE"]
    game_dir = os.environ.get("NRFW_GAME_DIR",
                              r"C:/Program Files (x86)/Steam/steamapps/common/NoRestForTheWicked")
    aa_dir = os.path.join(game_dir, "NoRestForTheWicked_Data", "StreamingAssets", "aa", "StandaloneWindows64")
    # Bundle file names embed a content hash that changes across game patches.
    candidates = sorted(glob.glob(os.path.join(aa_dir, "static_assets_all_*.bundle")),
                        key=os.path.getmtime, reverse=True)
    if not candidates:
        raise SystemExit(f"No static_assets_all_*.bundle found under {aa_dir}")
    return candidates[0]

BUNDLE = resolve_bundle()
OUT = os.path.join(ROOT, "src", "slim_interior_maps.pak")
MAX_SIDE = 1024

def main():
    import UnityPy
    env = UnityPy.load(BUNDLE)
    by_id, tex_objs, mb_objs = {}, [], []
    for o in env.objects:
        by_id[o.path_id] = o
        if o.type.name == "Texture2D":
            tex_objs.append(o)
        elif o.type.name == "MonoBehaviour":
            try:
                nm = o.peek_name()
            except Exception:
                nm = ""
            if nm and nm.endswith("_ortho"):
                mb_objs.append((nm, o))

    def load_tex(path_id):
        o = by_id.get(path_id)
        if o is None:
            return None
        return o.read().image

    entries = []
    for name, o in sorted(mb_objs):
        d = o.read_typetree()
        seg = d.get("SegmentName") or name[:-6]
        if seg == "sewer":  # already shipped as MapBlackTrench
            continue
        cx, cz = float(d["BoundsCenter"]["x"]), float(d["BoundsCenter"]["z"])
        sx, sz = float(d["BoundsSize"]["x"]), float(d["BoundsSize"]["y"])
        nx, ny = int(d.get("SliceCountX", 1)), int(d.get("SliceCountY", 1))
        tex_size = int(d.get("TextureSize", 2048))
        slices = d.get("Slices") or []
        canvas = Image.new("RGB", (nx * tex_size, ny * tex_size), (0, 0, 0))
        ok = 0
        for s in slices:
            img = load_tex(s["Texture"]["m_PathID"])
            if img is None:
                continue
            img = img.convert("RGB")
            if img.size != (tex_size, tex_size):
                img = img.resize((tex_size, tex_size), Image.LANCZOS)
            canvas.paste(img, (int(s["X"]) * tex_size, int(s["Y"]) * tex_size))
            ok += 1
        if ok == 0:
            print("skip (no slices)", name, file=sys.stderr)
            continue
        w, h = canvas.size
        scale = min(1.0, MAX_SIDE / max(w, h))
        if scale < 1.0:
            canvas = canvas.resize((max(1, round(w * scale)), max(1, round(h * scale))), Image.LANCZOS)
        buf = io.BytesIO()
        canvas.save(buf, format="JPEG", quality=85, optimize=True)
        entries.append((seg, cx, cz, sx, sz, canvas.size[0], canvas.size[1], buf.getvalue()))
        print(f"{seg}: center=({cx:.1f},{cz:.1f}) size=({sx:.1f}x{sz:.1f}) slices={ok}/{len(slices)} -> {canvas.size[0]}x{canvas.size[1]} {len(buf.getvalue())//1024} KB")

    header = struct.pack("<8sI", b"NRFSMAP1", len(entries))
    rec_size = 48 + 16 + 16
    data_start = len(header) + rec_size * len(entries)
    recs, blobs, off = [], [], data_start
    for seg, cx, cz, sx, sz, w, h, data in entries:
        nb = seg.encode("utf-8")[:47]
        rec = struct.pack("<48sffffIIII", nb, cx, cz, sx, sz, w, h, off, len(data))
        recs.append(rec); blobs.append(data); off += len(data)
    with open(OUT, "wb") as f:
        f.write(header); f.write(b"".join(recs)); f.write(b"".join(blobs))
    print("wrote", OUT, os.path.getsize(OUT), "bytes,", len(entries), "maps")

if __name__ == "__main__":
    main()
