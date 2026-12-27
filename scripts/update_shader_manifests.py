#!/usr/bin/env python3
"""Generate/update legally shareable NASCAR 09 shader recipe & .xpso manifests.

Produces:
  - data/shaders/n09_xsh_recipe.bin      (offsets into user's qkl_boot.ast / default.xex + XOR patches, NO raw ucode)
  - data/shaders/45410845.rtv.d3d12.xpso (hash-only D3D12 RTV PipelineStoredDescription records)
  - data/shaders/45410845.rov.d3d12.xpso (hash-only D3D12 ROV PipelineStoredDescription records)
  - data/shaders/45410845.fbo.vk.xpso    (hash-only Vulkan FBO PipelineStoredDescription records)
  - data/shaders/45410845.fsi.vk.xpso    (hash-only Vulkan FSI PipelineStoredDescription records)
"""

import argparse
import os
import struct
import sys

RECIPE_MAGIC = b"N09S"
RECIPE_VERSION = 1

XSH_MAGIC_LE = 0x48534558  # 'XESH'
XSH_VALID_VERSIONS_BE = (0x20201219, 0x20261017)

XPSO_MAGIC_LE = 0x53504558  # 'XEPS'
XPSO_SPECS = [
    ("45410845.rtv.d3d12.xpso", 0x54525844, 76),  # 'DXRT'
    ("45410845.rov.d3d12.xpso", 0x4F525844, 76),  # 'DXRO'
    ("45410845.fbo.vk.xpso", 0x00000000, 68),
    ("45410845.fsi.vk.xpso", 0x00000001, 68),
]

PE_LOAD_BASE = 0x82000000


def fnv1a_64(data: bytes) -> int:
    h = 0xCBF29CE484222325
    for b in data:
        h ^= b
        h = (h * 0x100000001B3) & 0xFFFFFFFFFFFFFFFF
    return h


def parse_xsh(path: str):
    if not os.path.exists(path):
        print(f"ERROR: .xsh not found: {path}", file=sys.stderr)
        sys.exit(1)
    shaders = []
    with open(path, "rb") as f:
        hdr = f.read(8)
        if len(hdr) != 8:
            raise ValueError(f"Truncated .xsh header: {path}")
        magic_le = struct.unpack_from("<I", hdr, 0)[0]
        ver_be = struct.unpack_from(">I", hdr, 4)[0]
        if magic_le != XSH_MAGIC_LE or ver_be not in XSH_VALID_VERSIONS_BE:
            raise ValueError(f"Unexpected .xsh header: magic=0x{magic_le:08X} ver=0x{ver_be:08X}")
        while True:
            shdr = f.read(12)
            if len(shdr) < 12:
                break
            ucode_hash, flags = struct.unpack("<QI", shdr)
            dw_count = flags & 0x7FFFFFFF
            stype = (flags >> 31) & 1
            data = f.read(dw_count * 4)
            if len(data) < dw_count * 4:
                break
            shaders.append((ucode_hash, stype, dw_count, data))
    return ver_be, shaders


def load_recipe(path: str):
    entries = {}
    if not os.path.exists(path):
        return entries
    with open(path, "rb") as f:
        hdr = f.read(16)
        if len(hdr) != 16:
            return entries
        magic, ver, count, _ = struct.unpack("<4sIII", hdr)
        if magic != RECIPE_MAGIC or ver != RECIPE_VERSION:
            print(f"WARNING: Ignoring incompatible existing recipe {path} (magic={magic!r} ver={ver})")
            return entries
        for _ in range(count):
            eh = f.read(28)
            if len(eh) != 28:
                break
            xxh3_h, fnv_h, offset, dw_count, stype, src, patch_count, _ = struct.unpack(
                "<QQIHBBHH", eh
            )
            patches = []
            for _ in range(patch_count):
                pr = f.read(8)
                if len(pr) != 8:
                    break
                dw_idx, _, xor_mask = struct.unpack("<HH4s", pr)
                patches.append((dw_idx, xor_mask))
            entries[xxh3_h] = {
                "xxh3": xxh3_h,
                "fnv1a": fnv_h,
                "offset": offset,
                "dword_count": dw_count,
                "type": stype,
                "source": src,
                "patches": patches,
            }
    return entries


def save_recipe(path: str, entries: dict):
    os.makedirs(os.path.dirname(path), exist_ok=True)
    keys = sorted(entries.keys())
    with open(path, "wb") as f:
        f.write(struct.pack("<4sIII", RECIPE_MAGIC, RECIPE_VERSION, len(keys), 0))
        for k in keys:
            e = entries[k]
            f.write(
                struct.pack(
                    "<QQIHBBHH",
                    e["xxh3"],
                    e["fnv1a"],
                    e["offset"],
                    e["dword_count"],
                    e["type"],
                    e["source"],
                    len(e["patches"]),
                    0,
                )
            )
            for dw_idx, xor_mask in e["patches"]:
                f.write(struct.pack("<HH4s", dw_idx, 0, xor_mask))


def match_shader(data: bytes, boot: bytes, pe: bytes):
    # 1. Exact match in qkl_boot.ast
    pos = boot.find(data)
    if pos != -1:
        return 0, pos, []

    # 2. Exact match in default_unpacked.pe
    pos = pe.find(data)
    if pos != -1:
        return 1, PE_LOAD_BASE + pos, []

    # 3. Multi-anchor search in qkl_boot.ast (for runtime-patched vertex declarations)
    n = len(data)
    anchors = []
    for raw_off in (0, n // 4, n // 2, max(0, n - 24), max(0, n - 32)):
        off = raw_off & ~3
        if off + 16 <= n and off not in anchors:
            anchors.append(off)
    if not anchors and n >= 4:
        anchors.append(0)

    best_diffs = None
    best_pos = -1
    seen_cands = set()

    for anchor_off in anchors:
        anc = data[anchor_off : anchor_off + min(16, n - anchor_off)]
        if len(anc) < 8:
            continue
        start = 0
        while True:
            p = boot.find(anc, start)
            if p == -1:
                break
            cand = p - anchor_off
            start = p + 4
            if cand < 0 or cand + n > len(boot) or cand in seen_cands:
                continue
            seen_cands.add(cand)
            diffs = 0
            for off in range(0, n, 4):
                if data[off : off + 4] != boot[cand + off : cand + off + 4]:
                    diffs += 1
                    if best_diffs is not None and diffs >= best_diffs:
                        break
            if best_diffs is None or diffs < best_diffs:
                best_diffs = diffs
                best_pos = cand
                if best_diffs == 0:
                    break
        if best_diffs == 0:
            break

    if best_pos == -1:
        return None, -1, []

    patches = []
    for off in range(0, n, 4):
        s_dw = data[off : off + 4]
        b_dw = boot[best_pos + off : best_pos + off + 4]
        if s_dw != b_dw:
            xor_mask = bytes(a ^ b for a, b in zip(s_dw, b_dw))
            patches.append((off // 4, xor_mask))
    return 0, best_pos, patches


def verify_recipe(recipe_path: str, boot: bytes, pe: bytes, expected_shaders: dict):
    entries = load_recipe(recipe_path)
    failures = 0
    matched_expected = 0
    for k, e in entries.items():
        byte_len = e["dword_count"] * 4
        if e["source"] == 0:
            off = e["offset"]
            if off + byte_len > len(boot):
                print(f"VERIFY FAIL (boot OOB) hash=0x{k:016X}")
                failures += 1
                continue
            buf = bytearray(boot[off : off + byte_len])
        elif e["source"] == 1:
            off = e["offset"] - PE_LOAD_BASE
            if off < 0 or off + byte_len > len(pe):
                print(f"VERIFY FAIL (PE OOB) hash=0x{k:016X} va=0x{e['offset']:08X}")
                failures += 1
                continue
            buf = bytearray(pe[off : off + byte_len])
        else:
            print(f"VERIFY FAIL (bad source={e['source']}) hash=0x{k:016X}")
            failures += 1
            continue

        for dw_idx, xor_mask in e["patches"]:
            if dw_idx >= e["dword_count"]:
                print(f"VERIFY FAIL (bad patch dw_idx={dw_idx}) hash=0x{k:016X}")
                failures += 1
                break
            base = dw_idx * 4
            for i in range(4):
                buf[base + i] ^= xor_mask[i]

        rebuilt = bytes(buf)
        got_fnv = fnv1a_64(rebuilt)
        if got_fnv != e["fnv1a"]:
            print(f"VERIFY FAIL (FNV mismatch) hash=0x{k:016X} got=0x{got_fnv:016X} exp=0x{e['fnv1a']:016X}")
            failures += 1
            continue
        if k in expected_shaders:
            if rebuilt != expected_shaders[k]:
                print(f"VERIFY FAIL (byte mismatch vs .xsh) hash=0x{k:016X}")
                failures += 1
                continue
            matched_expected += 1
    return len(entries), matched_expected, failures


def read_xpso(path: str, expected_api_le: int, record_size: int):
    if not os.path.exists(path):
        return None, {}
    with open(path, "rb") as f:
        data = f.read()
    if len(data) < 12:
        return None, {}
    magic_le, api_le = struct.unpack_from("<II", data, 0)
    ver_be = struct.unpack_from(">I", data, 8)[0]
    if magic_le != XPSO_MAGIC_LE or api_le != expected_api_le:
        return None, {}
    body = data[12:]
    count = len(body) // record_size
    recs = {}
    for i in range(count):
        rec = body[i * record_size : (i + 1) * record_size]
        desc_hash = struct.unpack_from("<Q", rec, 0)[0]
        recs[desc_hash] = rec
    return ver_be, recs


def write_xpso(path: str, api_le: int, ver_be: int, recs: dict):
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "wb") as f:
        f.write(struct.pack("<II", XPSO_MAGIC_LE, api_le))
        f.write(struct.pack(">I", ver_be))
        for k in sorted(recs.keys()):
            f.write(recs[k])


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument(
        "--cache-dir",
        default=r"H:\recomp\n09_rexglue\build\Release\user\cache\shaders\shareable",
    )
    ap.add_argument(
        "--game-root",
        default=r"E:\Apps\N09 modding stuff\game files",
    )
    ap.add_argument(
        "--pe",
        default=r"C:\Users\gdtt0\.gemini\antigravity\brain\290d59c4-00ea-40ca-afc3-b4dc5f607a80\scratch\default_unpacked.pe",
    )
    ap.add_argument(
        "--out-dir",
        default=r"E:\Apps\N09 modding stuff\recomp\nascar09-rexglue\data\shaders",
    )
    args = ap.parse_args()

    boot_path = os.path.join(args.game_root, "qkl_boot.ast")
    xsh_path = os.path.join(args.cache_dir, "45410845.xsh")
    recipe_path = os.path.join(args.out_dir, "n09_xsh_recipe.bin")

    print(f"Loading qkl_boot.ast from {boot_path}...")
    with open(boot_path, "rb") as f:
        boot = f.read()
    print(f"Loading unpacked PE from {args.pe}...")
    with open(args.pe, "rb") as f:
        pe = f.read()

    xsh_ver, shaders = parse_xsh(xsh_path)
    print(f"Loaded {len(shaders)} shaders from {xsh_path} (ver=0x{xsh_ver:08X})")

    entries = load_recipe(recipe_path)
    preserved = len(entries)
    added = 0
    unmatched = 0
    expected_map = {}

    for ucode_hash, stype, dw_count, data in shaders:
        expected_map[ucode_hash] = data
        if ucode_hash in entries:
            continue
        src, offset, patches = match_shader(data, boot, pe)
        if src is None:
            print(f"ERROR: Unmatched shader hash=0x{ucode_hash:016X} type={stype} dw={dw_count}")
            unmatched += 1
            continue
        entries[ucode_hash] = {
            "xxh3": ucode_hash,
            "fnv1a": fnv1a_64(data),
            "offset": offset,
            "dword_count": dw_count,
            "type": stype,
            "source": src,
            "patches": patches,
        }
        added += 1

    save_recipe(recipe_path, entries)
    total_entries, matched_expected, failures = verify_recipe(recipe_path, boot, pe, expected_map)

    src_boot = sum(1 for e in entries.values() if e["source"] == 0)
    src_pe = sum(1 for e in entries.values() if e["source"] == 1)
    patched = sum(1 for e in entries.values() if e["patches"])
    total_patches = sum(len(e["patches"]) for e in entries.values())
    recipe_sz = os.path.getsize(recipe_path)
    print(
        f"Recipe: {recipe_path} ({recipe_sz:,} bytes) | entries={total_entries} "
        f"(preserved={preserved}, added={added}, unmatched={unmatched}) | "
        f"boot={src_boot} pe={src_pe} patched_vs={patched} total_patch_dwords={total_patches}"
    )
    print(
        f"Self-verify: matched_xsh={matched_expected}/{len(shaders)} failures={failures}"
    )
    if unmatched != 0 or failures != 0 or matched_expected != len(shaders):
        sys.exit(1)

    print("\nMerging .xpso manifests:")
    for fname, api_le, rec_sz in XPSO_SPECS:
        out_path = os.path.join(args.out_dir, fname)
        cache_path = os.path.join(args.cache_dir, fname)
        out_ver, out_recs = read_xpso(out_path, api_le, rec_sz)
        cache_ver, cache_recs = read_xpso(cache_path, api_le, rec_sz)
        ver_be = cache_ver if cache_ver is not None else out_ver
        if ver_be is None:
            print(f"  {fname}: SKIP (missing in both out-dir and cache-dir)")
            continue
        merged = dict(out_recs)
        new_cnt = 0
        for h, rec in cache_recs.items():
            if h not in merged:
                merged[h] = rec
                new_cnt += 1
        write_xpso(out_path, api_le, ver_be, merged)
        print(
            f"  {fname}: ver=0x{ver_be:08X} total={len(merged)} "
            f"(prev={len(out_recs)}, added={new_cnt}, size={os.path.getsize(out_path):,} bytes)"
        )

    print("\nDONE: 100% verified.")


if __name__ == "__main__":
    main()
