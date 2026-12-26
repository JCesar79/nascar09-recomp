#!/usr/bin/env python3
"""Extract all Xbox 360 Xenos shader microcode blobs from NASCAR 09.

Sources scanned:
  1. game files/qkl_boot.ast -> shaders.ast (150 FX9 0xA3D70141 effects)
  2. game files/qkl_boot.ast (any other entries containing 0x102A11xx microcode)
  3. game files/qkl_misc.ast (any entries containing 0x102A11xx microcode)
  4. work/default_base.exe (embedded 0x102A11xx microcode containers)

Writes raw shader binaries + shader_manifest.json to the output directory.
"""

import argparse
import hashlib
import json
import os
import struct
import zlib
from pathlib import Path

XENOS_MAGIC_VS = b"\x10\x2a\x11\x01"  # vertex shader container (big-endian 0x102A1101)
XENOS_MAGIC_PS = b"\x10\x2a\x11\x00"  # pixel shader container (big-endian 0x102A1100)
FX9_MAGIC = b"\xa3\xd7\x01\x41"


def read_le_int(buf: bytes, off: int, width: int) -> int:
    val = 0
    for i in range(width):
        val |= buf[off + i] << (8 * i)
    return val


def parse_bgfa(data: bytes):
    """Yield (name, payload_bytes) for every entry in a BGFA1.05 archive."""
    if data[:8] != b"BGFA1.05":
        return
    entry_count = struct.unpack_from("<I", data, 0x0C)[0]
    toc_offset = struct.unpack_from("<Q", data, 0x10)[0]
    group_id_bytes = data[0x21]
    hash_bytes = data[0x22]
    offset_bytes = data[0x23]
    comp_size_bytes = data[0x24]
    delta_size_bytes = data[0x25]
    align_shift = data[0x26]
    group_count = struct.unpack_from("<I", data, 0x28)[0]
    name_len = struct.unpack_from("<I", data, 0x2C)[0]

    pos = toc_offset + group_count * 4
    stride = 1 + group_id_bytes + hash_bytes + offset_bytes + comp_size_bytes + delta_size_bytes + name_len

    for _ in range(entry_count):
        ep = pos
        pos += stride
        flags = data[ep]
        ep += 1 + group_id_bytes + hash_bytes
        off_shifted = read_le_int(data, ep, offset_bytes)
        ep += offset_bytes
        comp_size = read_le_int(data, ep, comp_size_bytes)
        ep += comp_size_bytes
        delta_size = read_le_int(data, ep, delta_size_bytes)
        ep += delta_size_bytes
        if name_len > 0:
            raw_name = data[ep : ep + name_len].split(b"\0", 1)[0]
            name = raw_name.decode("latin1", errors="replace")
        else:
            name = ""
        raw_off = off_shifted << align_shift
        blob = data[raw_off : raw_off + comp_size]
        if flags & 0x01:
            try:
                blob = zlib.decompress(blob)
            except zlib.error:
                continue
        yield name, blob


def parse_xenos_container(buf: bytes, start: int):
    """Validate and extract an Xbox 360 D3D shader container starting at `start`.

    Standard XDK shader container header (big-endian):
      +0x00 u32 type/magic: 0x102A1100 (PS) or 0x102A1101 (VS)
      +0x04 u32 physical_size (or total?)
      ...
    Specifically, Xenon/XDK microcode container header (24 bytes):
      +0x00 u32 id (0x102A1100 PS / 0x102A1101 VS)
      +0x04 u32 const_table_offset / header_size?
    In XenosRecomp / Xenia ShaderContainerHeader:
      +0x00 u32 version / flags (0x102A1100 or 0x102A1101)
      +0x04 u32 flags
      +0x08 u32 virtual_size
      +0x0C u32 physical_size
    Verify total_size = virtual_size + physical_size is sane.
    """
    if start + 24 > len(buf):
        return None
    magic = buf[start : start + 4]
    if magic not in (XENOS_MAGIC_VS, XENOS_MAGIC_PS):
        return None
    shader_type = "vs" if magic == XENOS_MAGIC_VS else "ps"
    # Xbox 360 ShaderContainerHeader layout (Xenia/XenosRecomp):
    #   +0x00: magic (0x102A1100 / 0x102A1101)
    #   +0x04: unknown/version (often 0x00000000 or flags)
    #   +0x08: virtual_size
    #   +0x0C: physical_size
    # Note: older/FX9 containers sometimes place physical_size at +0x0C or +0x08.
    # Use the actual layout check: virtual_size (header+reflection) and physical_size (ucode)
    w0, w1, w2, w3, w4, w5 = struct.unpack_from(">6I", buf, start)
    # Verified Xbox 360 XDK 2.0.6683.0 ShaderContainer layout (big-endian):
    #   +0x00 (w0): magic (0x102A1101 VS / 0x102A1100 PS)
    #   +0x04 (w1): virtual_size (header + reflection metadata)
    #   +0x08 (w2): physical_size (microcode instructions)
    #   +0x0C (w3): flags / reserved (0)
    #   +0x10 (w4): header_size (0x24)
    #   +0x14 (w5): constant_table / reflection offset
    total = w1 + w2
    if w1 >= 0x24 and w2 >= 0x10 and total <= (len(buf) - start) and total <= 0x40000:
        end = start + total
        return shader_type, buf[start:end], (w0, w1, w2, w3, w4, w5)
    return None


def scan_blob_for_shaders(blob: bytes, source: str, out_records: list, seen_sha: dict, out_dir: Path, raw_inspect: list):
    pos = 0
    found = 0
    while True:
        idx_vs = blob.find(XENOS_MAGIC_VS, pos)
        idx_ps = blob.find(XENOS_MAGIC_PS, pos)
        candidates = [i for i in (idx_vs, idx_ps) if i != -1]
        if not candidates:
            break
        idx = min(candidates)
        if len(raw_inspect) < 12:
            raw_inspect.append({
                "source": source,
                "offset": hex(idx),
                "header_words": [hex(x) for x in struct.unpack_from(">10I", blob, idx)] if idx + 40 <= len(blob) else [],
                "blob_len": len(blob),
            })
        parsed = parse_xenos_container(blob, idx)
        if parsed is not None:
            stype, sh_bytes, hdr = parsed
            sha = hashlib.sha256(sh_bytes).hexdigest()
            is_new = sha not in seen_sha
            if is_new:
                fname = f"{stype}_{len(seen_sha):04d}_{sha[:12]}.bin"
                (out_dir / fname).write_bytes(sh_bytes)
                seen_sha[sha] = fname
            out_records.append({
                "source": source,
                "offset": idx,
                "type": stype,
                "size": len(sh_bytes),
                "sha256": sha,
                "file": seen_sha[sha],
                "unique": is_new,
                "hdr": [hex(x) for x in hdr],
            })
            found += 1
            pos = idx + max(4, len(sh_bytes))
        else:
            pos = idx + 4
    return found


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--game-files", default=r"E:\Apps\N09 modding stuff\game files")
    ap.add_argument("--pe", default=r"E:\Apps\N09 modding stuff\work\default_base.exe")
    ap.add_argument("--out", default=r"H:\recomp\n09_rexglue\extracted_shaders")
    args = ap.parse_args()

    out_dir = Path(args.out)
    out_dir.mkdir(parents=True, exist_ok=True)
    bins_dir = out_dir / "bins"
    bins_dir.mkdir(exist_ok=True)

    records = []
    seen_sha = {}
    raw_inspect = []
    fx9_count = 0

    # 1. qkl_boot.ast (including nested shaders.ast)
    boot_path = Path(args.game_files) / "qkl_boot.ast"
    boot_data = boot_path.read_bytes()
    for name, payload in parse_bgfa(boot_data):
        if payload[:8] == b"BGFA1.05":
            for sname, spayload in parse_bgfa(payload):
                src = f"qkl_boot.ast::{name}::{sname}"
                if spayload[:4] == FX9_MAGIC:
                    fx9_count += 1
                scan_blob_for_shaders(spayload, src, records, seen_sha, bins_dir, raw_inspect)
        else:
            src = f"qkl_boot.ast::{name}"
            if payload[:4] == FX9_MAGIC:
                fx9_count += 1
            scan_blob_for_shaders(payload, src, records, seen_sha, bins_dir, raw_inspect)

    # 2. qkl_misc.ast
    misc_path = Path(args.game_files) / "qkl_misc.ast"
    misc_data = misc_path.read_bytes()
    for name, payload in parse_bgfa(misc_data):
        if payload[:8] == b"BGFA1.05":
            for sname, spayload in parse_bgfa(payload):
                scan_blob_for_shaders(spayload, f"qkl_misc.ast::{name}::{sname}", records, seen_sha, bins_dir, raw_inspect)
        else:
            scan_blob_for_shaders(payload, f"qkl_misc.ast::{name}", records, seen_sha, bins_dir, raw_inspect)

    # 3. default_base.exe
    pe_data = Path(args.pe).read_bytes()
    scan_blob_for_shaders(pe_data, "default_base.exe", records, seen_sha, bins_dir, raw_inspect)

    vs_unique = len({r["sha256"] for r in records if r["type"] == "vs"})
    ps_unique = len({r["sha256"] for r in records if r["type"] == "ps"})
    manifest = {
        "fx9_effects_seen": fx9_count,
        "total_occurrences": len(records),
        "unique_total": len(seen_sha),
        "unique_vs": vs_unique,
        "unique_ps": ps_unique,
        "sample_raw_headers": raw_inspect,
        "occurrences": records,
    }
    (out_dir / "shader_manifest.json").write_text(json.dumps(manifest, indent=2), encoding="utf-8")
    print(f"FX9 effects seen:   {fx9_count}")
    print(f"Total occurrences:  {len(records)}")
    print(f"Unique shaders:     {len(seen_sha)} (VS={vs_unique}, PS={ps_unique})")
    print(f"Sample headers:")
    for s in raw_inspect[:4]:
        print(f"  {s['source']} @ {s['offset']} (len={s['blob_len']}): {s['header_words'][:6]}")


if __name__ == "__main__":
    main()

