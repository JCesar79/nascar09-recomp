# Native Subsystem Lifts

This guide documents the profiling-driven native x86-64 C++ replacements for NASCAR 09's CPU, matrix math, decompression, video decoding, and RWAudioCore audio graph kernels. All hooks respect their live atomic toggles in [`src/n09_settings.h`](../src/n09_settings.h) and fall back cleanly to `__imp__sub_*` when disabled.

---

## 1. Leaf CRT, Memory, String & Math (`src/nascar09_hooks.cpp`)

Toggle: `nascar09.native_crt_math` (default `true`).

Recompiled PowerPC CRT routines execute byte-by-byte or scalar loops with full guest register emulation. Replacing 24 verified leaf functions directly with host C/CRT calls removes substantial overhead across every thread:

### Memory & String (10 hooks)
| Guest Address | Equivalent | Notes |
| :--- | :--- | :--- |
| `sub_828D6AD0` | `memset(dst, val, n)` | Guards zero pointer/length |
| `sub_828D6D30` | `memcpy(dst, src, n)` | Guards zero pointer/length |
| `sub_828D71B8` | `XMemCpy(dst, src, n)` | Guards zero pointer/length |
| `sub_82442D30` | `rw::core::MemCopy(dst, src, n)` | Hot RenderWare copy identified via `.map` profiling |
| `sub_828D79A0` | `memmove(dst, src, n)` | Handles overlapping ranges safely |
| `sub_828D6A90` | `memchr(s, c, n)` | Returns guest VA offset or `0` |
| `sub_828D6B70` | `strncpy(dst, src, n)` | Guards zero pointer/length |
| `sub_828D6938` | `strstr(hay, needle)` | Returns guest VA offset or `0` |
| `sub_828D84D0` | `_stricmp(a, b)` | Case-insensitive compare |
| `sub_828D8A90` | `strchr(s, c)` | Returns guest VA offset or `0` |

### Math (14 hooks)
Every math hook calls `REX_SET_FLUSH_MODE(false)` to preserve IEEE-754 double precision matching the PowerPC scalar CRT:
- Trig & inverse trig: `sub_828D7F98` (`atan2`), `sub_828D80C8` (`sin`), `sub_828D8198` (`cos`), `sub_828D83F8` (`tan`), `sub_828D7DE0` (`asin`), `sub_828D7EA8` (`acos`), `sub_828D7EB0` (`atan`)
- Power / log / remainder: `sub_828D6438` (`pow`), `sub_828D9080` (`log`), `sub_828D9200` (`log10`), `sub_828D8270` (`fmod`)
- Rounding & conversion: `sub_828D6200` (`floor`), `sub_828D61C0` (`ceil`), `sub_828D9650` (`u64 → f64`)

---

## 2. 3×4 Affine Matrix Multiply (`sub_82382108`)

Located in `src/nascar09_hooks.cpp` (toggle: `nascar09.native_crt_math`). Identified as a top `SimulationLoop` CPU hotspot.

- Uses AVX2/FMA byte-swapped 16-byte loads (`_mm_shuffle_epi8` with `bswap = {3,2,1,0,...}`).
- Loads all 4 rows of `A` and `B` into SIMD registers **before** writing `dst`, guaranteeing full guest aliasing safety (`dst == a` or `dst == b`).
- Writes only the first **12 bytes** (columns 0–2) of each row so column 3 (`+12`, `+28`, `+44`, `+60`) remains untouched.
- **Exact guest quirk preserved:** row 2 uses `b[7]` (`B[1][3]`) instead of `b[11]` (`B[2][3]`) for its translation term, matching the original PowerPC instruction sequence identically.
- Includes a portable scalar `std::fma` fallback when compiled without AVX2/FMA.

---

## 3. Decompression: EA RefPack/QFS & zlib (`src/io/`)

Toggle: `nascar09.native_inflate` (default `true`). Files: [`native_inflate.h`](../src/io/native_inflate.h), [`native_inflate.cpp`](../src/io/native_inflate.cpp), [`native_inflate_hooks.cpp`](../src/io/native_inflate_hooks.cpp).

Replaces two separate zlib paths plus EA's RefPack decompressor:

1. **`rw::core::codec::ZlibInflate`** (`sub_8244A058` `Begin`, `sub_8244A120` `End`, `sub_8244A188` `Inflate`):
   - Guest object layout: `+12 u8 init`, `+20 u32 avail_in`, `+24 u32 avail_out`, `+32 u64 total_out`, `+40 u32 next_in`, `+44 u32 next_out`, `+48 u32 z_stream*`.
   - Maps mode `0/1/2` → `kZNoFlush` / `kZSyncFlush` / `kZFinish`.
   - Returns exact guest status code mapping (`0` OK, `1` stream end, `2` error).
   - Also hosts the opt-in EA Apt constant-stream label patcher for *Quit to Desktop* (documented in [graphics-hdr-and-display.md](graphics-hdr-and-display.md)).
2. **libpng zlib 1.1.4** (`sub_828B6760` `inflateInit2_`, `sub_828B6660` `inflateReset`, `sub_828B66D8` `inflateEnd`, `sub_828B68D0` `inflate`):
   - Operates on the 56-byte big-endian `z_stream`: `+0 next_in`, `+4 avail_in`, `+8 total_in`, `+12 next_out`, `+16 avail_out`, `+20 total_out`, `+24 msg`, `+28 state` (`'ZLIB'` sentinel), `+48 adler`.
3. **EA RefPack / QFS one-shot decompressor** (`sub_82449D48`):
   - Calls `nascar09::io::NativeRefpackDecompress(src, dst)` and returns exact decompressed byte count.

Native inflater instances are tracked in mutex-guarded `std::unordered_map` tables keyed by guest stream/object address and erased on `End`.

---

## 4. On2 VP6.1 Video Decoder (`src/video/`)

Toggle: `nascar09.native_vp6` (default `true`). Files: [`native_vp6.h`](../src/video/native_vp6.h), [`native_vp6.cpp`](../src/video/native_vp6.cpp), [`vp6_tables.h`](../src/video/vp6_tables.h), [`native_vp6_hooks.cpp`](../src/video/native_vp6_hooks.cpp).

- **`sub_82605108` (`VP6_StartDecoder`)**: Delegates allocation of `PB_INSTANCE` and padded YUV buffers to the guest, then attaches a native `Vp6Decoder`.
- **`sub_826056E8` (`VP6_StopDecoder`)**: Detaches and frees the native decoder instance before calling the guest destructor.
- **`sub_82605380` (`VP6_DecodeFrameToYUV`)**:
  - Probes frame header; on keyframes whose dimensions differ from `PB_INSTANCE+432/+436`, updates dimensions and invokes guest `sub_82605F68` to reallocate framebuffers.
  - Reads `PB_INSTANCE` layout: `+432 width`, `+436 height`, `+440 y_stride`, `+444 uv_stride`, `+508 u_offset`, `+512 v_offset`, `+544 this_fb`, `+548 gold_fb`, `+552 last_fb`, `+556 post_fb`.
  - Decodes directly into guest memory, updates frame type (`+19338`) and golden-refresh flag (`+908`), rotates framebuffers, and calls `ExtendVp6Borders`. Falls back to the guest decoder on any unsupported bitstream header or error.
- **`sub_82459A10` (`CopyYUVToRenderable`)**: Fast row-by-row `std::memcpy` from padded YUV (`y_src_stride = w + 96`) to destination renderable when `rend+48 == 0`, supporting both packed (`rend+56 == 1`) and planar layouts.

---

## 5. RWAudioCore DSP & Codec Kernels (`src/audio/rwac_codecs_native.cpp`)

Toggle: `nascar09.native_rwac_dsp` (default `true`).

EA's RenderWare Audio Core (RWAC) graph previously consumed ~41.9% of one CPU core during 43-car races due to emulated VMX128/scalar-double mixing, `dcbzl` clears, and `fcfid` stack spills. All **20** hooks are leaf x86-64 AVX2/FMA kernels reading big-endian guest buffers directly:

| Category | Hooks | Purpose |
| :--- | :--- | :--- |
| **Mixer / Gain / Pan / SubMix** (5) | `sub_82610570` (20 callers), `sub_82610770` (16 callers), `sub_826138F0` (5 callers), `sub_82613A60` (5 callers), `sub_82614648` (11 callers) | `ScaleBuf`, `RampScaleBuf` (64-sample ramp + tail), `MacBuf`, `RampMacBuf`, `ScaleInplace`; eliminates `dcbzl` memset overhead |
| **Resampling & Filters** (3) | `sub_82620588`, `sub_82613298` (7 callers), `sub_826225B0` (6 callers) | Q16.16 linear resampler (43 car engines), Direct-Form-I 256-sample Biquad IIR, Float32 FIR dot product (eliminates `lvlx`/`lvrx`) |
| **Master DAC Output** (2) | `sub_8260DEE0`, `sub_826144D0` | In-place `[min, max]` float32 clamp and 6/4/2/1-channel planar-to-interleaved raw `u32` pack |
| **EXm0 XMA2 Output** (1) | `sub_8264F098` | Mono & stereo `s16be` ring-buffer → planar `f32be` (`1/32768`) conversion |
| **EALayer3 / MP3 Polyphase Synthesis** (3) | `sub_8264E308`, `sub_82646528`, `sub_82633ED8` | 32-band polyphase synthesis bank instances |
| **EALayer3 / MP3 Lee DCT32** (3) | `sub_8264D710`, `sub_82645930`, `sub_826332E0` | Fast 32-point Lee DCT instances |
| **Convolution Reverb** (1) | `sub_82611838` | `ReverbIR1` partitioned convolution (`s16be` IR × complex `f32be` FFT MAC) |
| **IMDCT Overlap-Add** (1) | `sub_8264D278` | AVX2 72-float IMDCT overlap-add kernel |
| **Scalar IIR Filter** (1) | `sub_8260DF98` | Native scalar IIR filter lifted after post-60 FPS profiling |
