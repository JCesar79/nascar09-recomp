# Audio, Music, Engine Loops, Commentary & FMV Video

This guide specifies every audio and video asset in **NASCAR 09 (Xbox 360)**: EA's `rbas` (`sabr`) sound containers, **EAAC (`SNR`/`SNS` v0)** payloads (`PCM16BE`, `XMA2`, `EALayer3 v1`), RAM vs. streamed sound banks, soundtrack manifests (`music_def.xml`), engine RPM curve tables (`ENGINE_*`), commentary/spotter banks (`EVENTS_CSI` `"MOIR"`, `EVENTS_EVT`, `*_HDR`/`*_STH`/`*_DAT`), and FMV video streams (`.vp6` `SCHl`, `.wmv`).

---

## 1. Audio Archive & XML Architecture

NASCAR 09 runs on **EA RenderWare Audio Core (RWAudioCore)** (whose codecs and DSP hot paths are natively lifted on x86-64 in `src/audio/rwac_codecs_native.cpp`). Audio assets are split between small **preloaded/header banks** in `qkl_boot.ast` and large **64 KiB-aligned stream banks** in `qkl_fe2ig.ast`:

| Archive | Parent | Size | Entries | Alignment | Role |
| :--- | :--- | ---: | ---: | :---: | :--- |
| `sfx_ui.ast` | `qkl_boot.ast` | `~1.8 MB` | `22` | `16 B` | Embedded UI sound effects (`SELECT_001`, `ERROR_07`, `WHOOSH_196`, `RANGE_001..003`, `VTV_*`), all `rbas` (`pyta=1`, `XMA2` `44.1 kHz` stereo). |
| `sfx_preload.ast` | `qkl_boot.ast` | `~150 KB` | `42` | `16 B` | `rbas` sound-group index tables (`GRPS`) & engine RPM curve tables (`ENGINE_RESTRICTED_ACCELERATION`, `09_FINAL_AUDIO_PIT_ANIMATION_STREAMS`). |
| `sfx_swap.ast` | `qkl_boot.ast` | `~45 MB` | `577` | `16 B` | `492` embedded SFX & looping engine samples (`R_ACL_LOOP_*`, `DCL_LOOP_*`, `W_010`) + `81` `200`-byte streamed track/music `rbas` stubs. |
| `sfx_stream.ast` | `qkl_fe2ig.ast` | `198.25 MB` | `85` | **`65,536 B`** (`align_shift=16`, uncompressed) | Full-length raw EAAC `SNS` audio streams (`*_SNS` music tracks, `VICTORY_01_SNS`, `NO_CARS_PIT_LOOP_SNS`, `ENGINE_SLIDER_SNS`, pit-stop `GAS_*`/`LEFT_*`/`BOTH_*_SNS`). |
| `commentary_preload.ast` | `qkl_boot.ast` | `~4.2 MB` | `512` | `16 B` | Commentary event tables (`EVENTS_CSI` `"MOIR"`, `EVENTS_EVT`) + `255` `*_HDR` and `255` `*_STH` EAAC stream header tables. |
| `commentary_stream.ast` | `qkl_fe2ig.ast` | `47.08 MB` | `255` | **`65,536 B`** (`align_shift=16`, uncompressed) | Streamed spotter (`XENON_SP_*_DAT`) and broadcast commentary (`XENON_CC_*_DAT`) EAAC payloads. |

### XML Audio Manifests (`qkl_misc.ast` & `qkl_boot.ast`)
- **`music_def.xml` (`qkl_misc.ast`):** Defines the `15` EA Trax soundtrack songs (artist, track title, album, and `rbas`/`_SNS` asset key — e.g., `Ether_EP3`, `Christian_Kane_Tal_RECALL_MASTERED`, `POD_Condescending`, `Rev_Theory_Tal_CLEAN_RECALL`).
- **`sound_def_common.xml` (`qkl_misc.ast`):** Maps logical game cue IDs (`SND_PRIMARY_SELECT`, `SND_VTV_MARKERPASS`, etc.) to `rbas` asset names (`SELECT_001`, `VTV_MarkerPass`).
- **`audio_constants.xml` / `audio_stage_race.xml`:** Global mixer constants and preloaded race sound groups.

---

## 2. `rbas` (`sabr`) Sound Asset Container (Little-Endian)

Every sound entry in `sfx_ui.ast`, `sfx_swap.ast`, and `sfx_preload.ast` uses EA's Little-Endian **`rbas`** (`sabr` reversed) tagged-property container:

### Header (`8` bytes)
| Offset | Size | Type | Value |
| :--- | :---: | :--- | :--- |
| `0x00` | 4 | ASCII | `"rbas"` (`sabr` reversed) |
| `0x04` | 2 | `u16 LE` | `version` (`0x0011` = `17`) |
| `0x06` | 2 | `u16 LE` | `asset_type` (`0x0002`) |

### Typed Property Stream (starts at `0x08`)
Each property is `16 + (elem_size * elem_count)` bytes:
| Rel. Offset | Size | Type | Field |
| :--- | :---: | :--- | :--- |
| `+0x00` | 4 | ASCII | Reversed 4-byte property tag |
| `+0x04` | 4 | `u32 LE` | `unk / flags` (`0`, `1`, `2`) |
| `+0x08` | 4 | `u32 LE` | `elem_size` (`4` or `8`) |
| `+0x0C` | 4 | `u32 LE` | `elem_count` (`1`) |
| `+0x10` | `elem_size * elem_count` | bytes | Property payload |

### Observed `rbas` Property Tags
| Tag | Reversed | Typical Value | Meaning |
| :--- | :--- | :--- | :--- |
| `cmun` | `numc` | `4` (`sfx_ui`), `9` (`sfx_swap` stubs) | Property count |
| `llaf` | `fall` | float/u32 | 3D distance falloff parameter |
| `mlov` | `volm` | float/u32 | Gain / volume scalar |
| `phbs` | `sbhp` | `"GRPS\x00..."` (`8 B`) | Sound bank group handle |
| `mrts` | `strm` | `0` (RAM) or `1` (streamed) | Stream mode flag |
| `dgps` | `spgd` | `"Musc\x00\x00\x00\x00"` (`8 B`) | Sound category group |
| `oirp` | `prio` | `0x63` (`99`) | Voice priority |
| `trps` | `sprt` | `0xAC44` (`44,100`) | Sample rate (Hz) |
| `rbav` | `vabr` | `0x5A` (`90`) | Bitrate / variation parameter |
| `fnit` | `tinf` | u32 | Track / cue metadata |
| `pyta` | `atyp` | `1` (embedded) or `0` (streamed) | Audio payload mode |

### Critical `pyta == 1` Edge Case (Fixed for `874` Entries)
When `pyta == 1` (embedded audio), **two layouts exist in retail archives**:
1. **With `"xxxx"` tag:** Immediately after the `pyta` property (`+20` bytes), a `4`-byte `"xxxx"` marker precedes the Big-Endian `SNR` header (`sfx_ui.ast` and some `sfx_swap.ast` entries).
2. **Without `"xxxx"` tag (`874` entries in `sfx_swap.ast`, e.g., `W_010`):** The `8`-byte Big-Endian `SNR` header (`03 04 AC 44 ...` or `05 04 AC 44 ...`) starts **immediately** after the `pyta` property with no `"xxxx"` marker.

Parsers must check `data[pos:pos+4] == b"xxxx"` and only skip `4` bytes when present; otherwise `pos` is already the start of `SNR`.

When `pyta == 0` (streamed stub, `200` bytes in `sfx_swap.ast`), the `8`-byte `SNR` header follows immediately and references the paired `*_SNS` entry in `sfx_stream.ast`.

---

## 3. EAAC (`SNR` + `SNS` v0) Payload Format (Big-Endian)

Inside an embedded `rbas` or a streamed `*_SNS` / `*_DAT` bank, EA's **EAAC v0** container is **Big-Endian**:

### `SNR` Stream Header (`8` bytes)
| Offset | Size | Type | Encoding |
| :--- | :---: | :--- | :--- |
| `0x00` | 1 | `u8` | `(version << 4) \| codec` (`version = 0`) |
| `0x01` | 1 | `u8` | `(channels - 1) << 2` (`0x00` = mono, `0x04` = stereo, `0x14` = 6ch) |
| `0x02` | 2 | `u16 BE` | Sample rate in Hz (typically `0xAC44` = `44,100` Hz, or `0x7D00` = `32,000` Hz) |
| `0x04` | 4 | `u32 BE` | `(flags << 24) \| (total_samples & 0x00FFFFFF)` |

### Supported `codec` IDs
| `codec` | Name | Status in NASCAR 09 | Modding Notes |
| :---: | :--- | :--- | :--- |
| `0x01` | `RESERVED` | **Crashes** if used | Never emit. |
| `0x02` | **`PCM16BE`** | Supported natively by RWAudioCore | **Zero-dependency lossless fallback** for short UI SFX / custom clips (no external encoder required). |
| `0x03` | **`XMA2`** | Used by `sfx_ui.ast`, commentary, music | 2,048-byte packets; lifted natively on PC via `rwac_codecs_native.cpp`. |
| `0x04` | `EA XAS v1` | Not observed in retail archives | 4-bit ADPCM (`76` B = `128` samples/ch). |
| `0x05` | **`EALayer3 v1`** | Used by `sfx_swap.ast` engine loops (`R_ACL_LOOP_*`) & supported for custom music/SFX | **Recommended compressed modding target** — standard MP3 frames wrapped in EALayer3 v1 granules! |

### `flags` Byte (`bits 31..24` of `SNR+0x04`)
- `0x00`: Embedded one-shot RAM sound
- `0x20`: **Looping sound** (adds `loop_start_sample` to the `SNS` header; used by `R_ACL_LOOP_*`, `DCL_LOOP_*`)
- `0x40`: Non-looping stream (`*_SNS` music / pit streams)

### `SNS` Block Header (`8` or `12` bytes, Big-Endian)
- **Non-looping (`flags != 0x20`):**
  - `0x00` (`u32 BE`): `block_size` (byte length of this `SNS` block including its header; high bit `0x80000000` marks final block in multi-block streams)
  - `0x04` (`u32 BE`): `block_samples` (PCM samples decoded by this block)
- **Looping (`flags == 0x20`, e.g., `R_ACL_LOOP_004`):**
  - `0x00` (`u32 BE`): `loop_start_sample` (e.g., `0`)
  - `0x04` (`u32 BE`): `block_size` (e.g., `0x050D64 = 331,108` B)
  - `0x08` (`u32 BE`): `block_samples` (e.g., `0x06AD55 = 437,589` samples)

---

## 4. Engine RPM Curve Tables (`sfx_preload.ast`)

Engine sound synthesis blends multiple looping acceleration (`R_ACL_LOOP_*`) and deceleration (`DCL_LOOP_*`) samples in `sfx_swap.ast` using lookup curves in `sfx_preload.ast`:
- Example: **`ENGINE_RESTRICTED_ACCELERATION`** (`336` B):
  - `0x00..0x07`: `rbas` header (`version = 17`, `asset_type = 2`)
  - `0x08`: `u32 LE count = 4`, `1`, `1`
  - `0x14`: `u32[4]` X-axis RPM/load index points (`0, 15, 30, 45`)
  - `0x24`: `u32[4]` Y-axis pitch/volume curve values (`0, 40, 80, 160`)
  - Followed by `cmun = 3`, `mwhg` (`0x1247B0`), and `mwlg` (`0x09EB10`).
- This layout lets a Content Manager **Engine Sound Editor** (modeled after `F1_CE_PS3`'s `engine_editor.cpp`) swap engine loops AND retune RPM crossfade/pitch curves interactively.

---

## 5. Spotter & Broadcast Commentary (`commentary_preload.ast` + `commentary_stream.ast`)

Commentary and spotter audio splits cleanly into three linked layers:
1. **`EVENTS_CSI` (`commentary_preload.ast`):** Big-Endian `"MOIR"` container (`version 0x00030000`, `sub_count = 5`, offset/string table) mapping logical commentary/spotter event names to stream indices.
2. **`EVENTS_EVT` (`commentary_preload.ast`, `12,926` B):** Big-Endian event trigger table (`0x0315B007`, `0x000021A8`, `u16 BE` offset table) pairing runtime game events with `EVENTS_CSI` entries.
3. **Stream Headers & Data (`255` banks):**
   - `XENON_CC_*_HDR` / `XENON_CC_*_STH` (commentary) and `XENON_SP_*_HDR` / `XENON_SP_*_STH` (spotter) in `commentary_preload.ast`: packed `SNR` stream headers (`0x00 0x00 | 0x03 0x04 0xAC 0x44 ...`) and clip offset tables.
   - `XENON_CC_*_DAT` / `XENON_SP_*_DAT` in `commentary_stream.ast` (`47.08 MB`, `align_shift = 16`): raw EAAC audio payloads.

**Modding Uses:** Replacing individual spotter calls ("Car inside!", "Three wide!", "Clear high!"), silencing annoying repeat lines, or importing custom spotter/broadcast packs.

---

## 6. FMV Video Streams (`.vp6` & `.wmv`)

### `.vp6` FMV Streams (`165` files in `qkl_stream.ast`, `2.46 GB`)
NASCAR 09's frontend tutorials, Jeff Gordon intros, badge unlocks, and attract clips use **EA `SCHl` (`GSTR`)** containers carrying **On2 VP6.1** video + interleaved EAAC audio (decoded natively on x86-64 in `src/video/native_vp6_hooks.cpp` — including alpha-channel transparent VP6 overlays):
- `SCHl` (`GSTR` stream header) → `MVhd` (`"vp60"`, Little-Endian width, height, frame-rate, alpha flag) → `SCCl` (`frame_count`) → interleaved `MV0K` (keyframe) / `MV0F` (delta frame) video chunks and `SCDl` audio chunks → `SCEl` (end of stream).
- Must be stored **uncompressed (`flags = 0x10`)** and **`16`-byte aligned (`align_shift = 4`)** in `BGFA 1.05`.

### `.wmv` Video (`2` files in `qkl_misc.ast`)
- `AttractMode.wmv` and `EASbrand.wmv`: Standard Microsoft ASF/WMV (`30 26 B2 75 8E 66 CF 11`), directly swappable with standard WMV files.

---

## 7. `audio_rbas.py` Upgrade Checklist

Current baseline (`E:\Apps\N09 modding stuff\python\tools\audio_rbas.py`) supports reading `rbas` (including `has_xxxx`) and injecting RAM `EALayer3` via `lameenc` + external `ealayer3.exe`. For the Content Manager (`tools/modding/audio_rbas.py`), upgrade to:

- [ ] **Multi-format input:** Accept `.wav`, `.mp3`, `.ogg`, `.flac` (via `soundfile`/`pydub`/`ffmpeg` or pure-Python WAV/MP3) with automatic resampling to `44,100` Hz (or source `trps` rate).
- [ ] **Zero-external-exe `PCM16BE` (`codec = 0x02`) writer:** Always available for instant UI SFX / short spotter clip replacement without requiring `ealayer3.exe`.
- [ ] **Pure-Python `EALayer3 v1` (`codec = 0x05`) granule packer:** Pack `lameenc` MP3 frames directly into EAAC `EALayer3 v1` blocks so no external `ealayer3.exe` binary is needed.
- [ ] **Streamed `SNS` + `200 B` `rbas` stub builder (`pyta = 0`):** Generate matching `sfx_swap.ast` stub + `align_shift = 16` `*_SNS` stream + `music_def.xml` metadata update for 1-click custom EA Trax soundtracks!
- [ ] **Looping `SNS` builder (`flags = 0x20`):** Set exact `loop_start_sample` for seamless `R_ACL_LOOP_*` / `DCL_LOOP_*` engine sounds.
- [ ] **Commentary clip browser & swap/silence tool:** Decode/preview `commentary_preload.ast` + `commentary_stream.ast` clips and inject custom or silent clips cleanly.
- [ ] **`ENGINE_*` RPM curve parser/editor:** JSON round-trip for `sfx_preload.ast` engine tables.
