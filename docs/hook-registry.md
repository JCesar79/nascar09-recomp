# Hook Registry & Guest Address Reference

Mechanically verified inventory of all **126 hooks** (`120 REX_HOOK_RAW` + `6 REX_MIDASM_AT`) registered across `src/`.

---

## Summary Counts

| Source File | `REX_HOOK_RAW` | `REX_MIDASM_AT` | Total |
| :--- | :---: | :---: | :---: |
| `src/nascar09_hooks.cpp` | 42 | 0 | **42** |
| `src/threading/threading_hooks.cpp` | 18 | 6 | **24** |
| `src/audio/rwac_codecs_native.cpp` | 20 | 0 | **20** |
| `src/ai/ai_hooks.cpp` | 9 | 0 | **9** |
| `src/io/native_inflate_hooks.cpp` | 8 | 0 | **8** |
| `src/input/input_hooks.cpp` | 8 | 0 | **8** |
| `src/gpu/graphics_hooks.cpp` | 8 | 0 | **8** |
| `src/video/native_vp6_hooks.cpp` | 4 | 0 | **4** |
| `src/profile/profile_hooks.cpp` | 3 | 0 | **3** |
| **Total** | **120** | **6** | **126** |

---

## `src/nascar09_hooks.cpp` (42)

| Guest Address | Type | Symbol / Role | Toggle |
| :--- | :--- | :--- | :--- |
| `sub_828D6AD0` | `REX_HOOK_RAW` | `memset` | `native_crt_math` |
| `sub_828D6D30` | `REX_HOOK_RAW` | `memcpy` | `native_crt_math` |
| `sub_828D71B8` | `REX_HOOK_RAW` | `XMemCpy` | `native_crt_math` |
| `sub_82442D30` | `REX_HOOK_RAW` | `rw::core::MemCopy` | `native_crt_math` |
| `sub_828D79A0` | `REX_HOOK_RAW` | `memmove` | `native_crt_math` |
| `sub_828D6A90` | `REX_HOOK_RAW` | `memchr` | `native_crt_math` |
| `sub_828D6B70` | `REX_HOOK_RAW` | `strncpy` | `native_crt_math` |
| `sub_828D6938` | `REX_HOOK_RAW` | `strstr` | `native_crt_math` |
| `sub_828D84D0` | `REX_HOOK_RAW` | `_stricmp` | `native_crt_math` |
| `sub_828D8A90` | `REX_HOOK_RAW` | `strchr` | `native_crt_math` |
| `sub_828D7F98` | `REX_HOOK_RAW` | `atan2` | `native_crt_math` |
| `sub_828D80C8` | `REX_HOOK_RAW` | `sin` | `native_crt_math` |
| `sub_828D6438` | `REX_HOOK_RAW` | `pow` | `native_crt_math` |
| `sub_828D8198` | `REX_HOOK_RAW` | `cos` | `native_crt_math` |
| `sub_828D6200` | `REX_HOOK_RAW` | `floor` | `native_crt_math` |
| `sub_828D9080` | `REX_HOOK_RAW` | `log` | `native_crt_math` |
| `sub_828D61C0` | `REX_HOOK_RAW` | `ceil` | `native_crt_math` |
| `sub_828D9650` | `REX_HOOK_RAW` | `u64 → f64` conversion | `native_crt_math` |
| `sub_828D8270` | `REX_HOOK_RAW` | `fmod` | `native_crt_math` |
| `sub_828D7DE0` | `REX_HOOK_RAW` | `asin` | `native_crt_math` |
| `sub_828D7EA8` | `REX_HOOK_RAW` | `acos` | `native_crt_math` |
| `sub_828D83F8` | `REX_HOOK_RAW` | `tan` | `native_crt_math` |
| `sub_828D7EB0` | `REX_HOOK_RAW` | `atan` | `native_crt_math` |
| `sub_828D9200` | `REX_HOOK_RAW` | `log10` | `native_crt_math` |
| `sub_82568FA8` | `REX_HOOK_RAW` | `ResourceTable` mutation + `OnLoad` priority demotion | always on (mutex); `native_threading` (demotion) |
| `sub_82564D78` | `REX_HOOK_RAW` | `ResourceTable` safe lookup | always on |
| `sub_8256B0B8` | `REX_HOOK_RAW` | `ResourceTable` destructor lock | always on |
| `sub_82560C08` | `REX_HOOK_RAW` | RNA virtual `AddRef` (atomic BE) | always on |
| `sub_82560C18` | `REX_HOOK_RAW` | RNA virtual `Release` (`vtable[+16]`, atomic BE) | always on |
| `sub_821E69E8` | `REX_HOOK_RAW` | RNA non-virtual `Release` (atomic BE) | always on |
| `sub_821ED2D8` | `REX_HOOK_RAW` | `ShaderFactory::Unload` scope guard | always on |
| `sub_8259FFE0` | `REX_HOOK_RAW` | RNA Shader scalar deleting dtor (pinned guard) | always on |
| `sub_821E75A8` | `REX_HOOK_RAW` | `GameRenderAsset::SyncResolveRnaShader` (`errorMissing` fallback) | always on |
| `sub_825ECD48` | `REX_HOOK_RAW` | Time-of-Day cache lock wrapper | always on |
| `sub_825ED4D0` | `REX_HOOK_RAW` | Time-of-Day cache reset + clear | always on |
| `sub_825ED140` | `REX_HOOK_RAW` | Time-of-Day cache lookup null guard | always on |
| `sub_825ED720` | `REX_HOOK_RAW` | Time-of-Day cache entry bounds/sentinel guard | always on |
| `sub_825F8690` | `REX_HOOK_RAW` | `pmodel_error.txt` delete no-op | always on |
| `sub_828D8E78` | `REX_HOOK_RAW` | `pmodel_error.txt` open short-circuit (`-1`) | always on |
| `sub_822DA588` | `REX_HOOK_RAW` | Main Menu `LaunchStore` Apt callback → clean quit | `apt_quit_menu` |
| `sub_82215118` | `REX_HOOK_RAW` | `ShowMarketplaceUI` wrapper → clean quit | `apt_quit_menu` |
| `sub_82382108` | `REX_HOOK_RAW` | AVX2/FMA 3×4 affine matrix multiply | `native_crt_math` |

---

## `src/threading/threading_hooks.cpp` (24)

| Guest Address | Type | Symbol / Role | Toggle |
| :--- | :--- | :--- | :--- |
| `0x82749F6C` | `REX_MIDASM_AT` | `N09SpinPause_82749F6C` (`_mm_pause`) | `spin_pauses` |
| `0x8274C7F8` | `REX_MIDASM_AT` | `N09SpinPause_8274C7F8` (`_mm_pause`) | `spin_pauses` |
| `0x827D88CC` | `REX_MIDASM_AT` | `N09SpinPause_827D88CC` (`_mm_pause`) | `spin_pauses` |
| `0x827D8B20` | `REX_MIDASM_AT` | `N09SpinPause_827D8B20` (`_mm_pause`) | `spin_pauses` |
| `0x82659B98` | `REX_MIDASM_AT` | `N09SpinPause_82659B98` (`_mm_pause`) | `spin_pauses` |
| `0x827C5D48` | `REX_MIDASM_AT` | `N09SpinPause_827C5D48` (`_mm_pause`) | `spin_pauses` |
| `sub_823C3ED8` | `REX_HOOK_RAW` | Monotonic QPC clock (ns) | `native_threading` |
| `sub_827C7D18` | `REX_HOOK_RAW` | `D3DDevice::SetPresentationInterval` override | `render_fps` |
| `sub_822518C8` | `REX_HOOK_RAW` | `RenderLoop` ctor registration | `render_fps` |
| `sub_82252DD8` | `REX_HOOK_RAW` | `SimulationLoop` ctor registration (30 Hz) | always on |
| `sub_82252F78` | `REX_HOOK_RAW` | `UIDelayLoop` ctor registration | always on |
| `sub_823C3F50` | `REX_HOOK_RAW` | `FixedTimestepThread::SetTargetFPS` override | `render_fps` |
| `sub_822EE788` | `REX_HOOK_RAW` | EA Apt UI advance (960 Apt ms/s) | `ui_60fps` |
| `sub_821F71C8` | `REX_HOOK_RAW` | UI/HUD timer advance (1000 ms/s) | `ui_60fps` |
| `sub_825ECE00` | `REX_HOOK_RAW` | `SnapshotManager::BeginRenderSnapshot` telemetry | always on |
| `sub_823C4200` | `REX_HOOK_RAW` | `FixedTimestepThread::IsReadyToStep` (waitable timer + UI mid-tick) | `smart_frame_wait`, `ui_60fps`, `render_fps` |
| `sub_8254B2B8` | `REX_HOOK_RAW` | Adaptive zero-delay yield / short high-res sleep | `native_threading` |
| `sub_8254B3F8` | `REX_HOOK_RAW` | `EA::Thread::Mutex::Lock` (infinite fast path) | `native_threading` |
| `sub_8254B480` | `REX_HOOK_RAW` | `EA::Thread::Mutex::Unlock` | `native_threading` |
| `sub_82659D50` | `REX_HOOK_RAW` | Job Manager `WakeWorkers` (`WakeByAddressAll`) | `native_job_sync` |
| `sub_8265A350` | `REX_HOOK_RAW` | Job Manager `PushJob` + wake | `native_job_sync` |
| `sub_82659E48` | `REX_HOOK_RAW` | Job Manager `StopWorker` + wake | `native_job_sync` |
| `sub_82659E98` | `REX_HOOK_RAW` | `JobWorker::Run` (`WaitOnAddress`) | `native_job_sync` |
| `sub_827C5D30` | `REX_HOOK_RAW` | Adaptive D3D GPU-fence wait (5000 ms hang check preserved) | `spin_pauses` |

---

## `src/audio/rwac_codecs_native.cpp` (20)

All gated by `nascar09.native_rwac_dsp`.

| Guest Address | Role |
| :--- | :--- |
| `sub_82610570` | `ScaleBuf` (`dst[i] = src[i] * gain`) |
| `sub_82610770` | `RampScaleBuf` (64-sample linear ramp + tail) |
| `sub_826138F0` | `MacBuf` (`dst[i] += src[i] * gain`) |
| `sub_82613A60` | `RampMacBuf` (64-sample ramp MAC + tail) |
| `sub_82614648` | `ScaleInplace` (`buf[i] *= gain`) |
| `sub_82620588` | Q16.16 linear pitch resampler |
| `sub_82613298` | Direct-Form-I 256-sample Biquad IIR |
| `sub_826225B0` | Float32 FIR dot product |
| `sub_8260DEE0` | Master DAC in-place `[min, max]` clamp |
| `sub_826144D0` | Master DAC 6/4/2/1-ch planar-to-interleaved pack |
| `sub_8264F098` | EXm0 XMA2 `s16be → f32be` ring converter |
| `sub_8264E308` | EALayer3/MP3 32-band polyphase synthesis (instance 1) |
| `sub_82646528` | EALayer3/MP3 32-band polyphase synthesis (instance 2) |
| `sub_82633ED8` | EALayer3/MP3 32-band polyphase synthesis (instance 3) |
| `sub_8264D710` | EALayer3/MP3 Lee DCT32 (instance 1) |
| `sub_82645930` | EALayer3/MP3 Lee DCT32 (instance 2) |
| `sub_826332E0` | EALayer3/MP3 Lee DCT32 (instance 3) |
| `sub_82611838` | `ReverbIR1` partitioned convolution MAC |
| `sub_8264D278` | AVX2 72-float IMDCT overlap-add |
| `sub_8260DF98` | Scalar IIR filter |

---

## `src/io/native_inflate_hooks.cpp` (8)

| Guest Address | Role | Toggle |
| :--- | :--- | :--- |
| `sub_8244A058` | `rw::core::codec::ZlibInflate::Begin` | `native_inflate` |
| `sub_8244A120` | `rw::core::codec::ZlibInflate::End` | `native_inflate` |
| `sub_8244A188` | `rw::core::codec::ZlibInflate::Inflate` (+ Apt quit label patch) | `native_inflate`, `apt_quit_menu` |
| `sub_828B6760` | libpng zlib `inflateInit2_` | `native_inflate` |
| `sub_828B6660` | libpng zlib `inflateReset` | `native_inflate` |
| `sub_828B66D8` | libpng zlib `inflateEnd` | `native_inflate` |
| `sub_828B68D0` | libpng zlib `inflate` | `native_inflate` |
| `sub_82449D48` | EA RefPack / QFS decompressor | `native_inflate` |

---

## `src/input/input_hooks.cpp` (8)

| Guest Address | Role | Toggle |
| :--- | :--- | :--- |
| `sub_828C5E18` | `XamInputGetCapabilities` (wheel subtype `0x02`) | `input_preset`, `force_wheel_mode` |
| `sub_8224D0F8` | `IsWheel(user)` live override | `input_preset`, `force_wheel_mode` |
| `sub_828C5E20` | `XamInputGetState` (passive `sThumbLX` capture) | always on |
| `sub_828C5E30` | `XInputSetState` (non-destructive vibration scaling) | `vibration_scale` |
| `sub_8224EED8` | `HandleDrivingAction` (`0`=throttle, `1`=brake, `10`=steer) | `input_preset`, per-axis settings |
| `sub_8224A598` | `SetThrottle` (analog damper blend) | `input_preset`, `throttle_damping` |
| `sub_8224A5F0` | `SetBrake` (analog damper blend) | `input_preset`, `brake_damping` |
| `sub_8224A648` | `SetSteering` (gamepad damper blend) | `input_preset`, `steering_damping` |

---

## `src/gpu/graphics_hooks.cpp` (8)

| Guest Address | Role | Toggle |
| :--- | :--- | :--- |
| `sub_825BDD50` | AVX2 `FastLogx8` HDR luminance reduction + targeted address bind + bake grace restore | `hdr_lum_stabilize`, `targeted_hdr_readback` |
| `sub_825663E8` | `tzcnt` dirty-state bitmask flush (bits `1..42`) | `native_crt_math` |
| `sub_8259C9B0` | Universal 3D camera Hor+ projection scaling | `aspect_ratio` |
| `sub_823FEB48` | EA Apt UI `SetAspectRatio(float)` | `aspect_ratio` |
| `sub_82667220` | VP6 pixel-aspect setup | `aspect_ratio` |
| `sub_825CD948` | `CustomCarBakeObj::OnRenderEvent` (15-pass SCRAPE bake FSM; suspends targeted HDR readback filter while active) | always on (`targeted_hdr_readback` restore) |
| `sub_825BD440` | `CustomCarBakeObj::StartDxtEncode` (`BakedTexture` untile + async `DxtEncoder` launch + RGB sample telemetry) | always on |
| `sub_825BD5D0` | `CustomCarBakeObj::FinishDxtEncode` (unlock textures + DXT1 sample telemetry) | always on |

---

## `src/video/native_vp6_hooks.cpp` (4)

| Guest Address | Role | Toggle |
| :--- | :--- | :--- |
| `sub_82605108` | `VP6_StartDecoder` | always on (attaches native decoder) |
| `sub_826056E8` | `VP6_StopDecoder` | always on (detaches native decoder) |
| `sub_82605380` | `VP6_DecodeFrameToYUV` | `native_vp6` |
| `sub_82459A10` | `CopyYUVToRenderable` | `native_vp6` |

---

## `src/profile/profile_hooks.cpp` (3)

| Guest Address | Role | Toggle |
| :--- | :--- | :--- |
| `sub_828C55D0` | `XamUserGetName` (post-call override for `user_index == 0`) | `profile_name` (non-empty) |
| `sub_828C8120` | `XamUserGetSigninInfo` (`X_USER_SIGNIN_INFO::name[16]` at `+24`) | `profile_name` (non-empty) |
| `sub_828C5678` | `XUserReadGamerPictureByKey` / `XamReadTileToTexture` wrapper (WIC `D3DFMT_LIN_A8R8G8B8`) | `profile_avatar` (non-empty) |

---

## AI Overhaul — Phase 1 (`src/ai/ai_hooks.cpp`) (9)

All gated by `ai_preset != "stock"` and `ai_bugfixes = true`.

| Guest Address | Type | Role |
| :--- | :--- | :--- |
| `sub_821D5378` | `REX_HOOK_RAW` | Outside/inside pass lane selection fix (`FASTEST_LINE` bug; preserves live `f1`) |
| `sub_821DD420` | `REX_HOOK_RAW` | Outside-pass `fabs(rel_x) <= -1.9f` sign bug fix, `COL_DRAFT` `FASTEST_LINE` support, `COL=8/9` blind merge guard |
| `sub_821CFDF0` | `REX_HOOK_RAW` | Full 43-car 2D nearest-threat scanner + `IN_PITSTALL`/`RETIRED`/ID bounds filter |
| `sub_821D5798` | `REX_HOOK_RAW` | Extend lookahead waypoint ring past `wp[7]` (`wp[8..10]`) after base fill |
| `sub_821DC940` | `REX_HOOK_RAW` | Extend lookahead waypoint ring past `wp[7]` (`wp[8..10]`) + wrap-around passed/expired hazard clearing |
| `sub_821D18F8` | `REX_HOOK_RAW` | Fix `TrackType == 3` `[+1.0, -1.0]` hazard width collapse + `0.85s` minimum TTL |
| `sub_821D41A0` | `REX_HOOK_RAW` | Read-only-safe post-hook promoting `(-3.10 m, +3.10 m)` quarter-panel overlaps into `SIDE_L/R` |
| `sub_821DA550` | `REX_HOOK_RAW` | Safe merge guard stripping blind `force=1` in green-flag on-track racing |
| `sub_821DF6D0` | `REX_HOOK_RAW` | Safe rollback guard for blind direct `line_id` courtesy/block writes |

---

## Verified Guest Global Addresses

| Address | Meaning |
| :--- | :--- |
| `0x820062EC` | String `"errorMissing"` (fallback shader name in `SyncResolveRnaShader`) |
| `0x82089964` | String `"pmodel_error.txt"` |
| `0x82AD3ED0` | Gamepad steering exponent scale (`f32`) |
| `0x82AD3ED4` | Wheel steering exponent scale (`f32`) |
| `0x82AD3ED8` | Throttle exponent (`f32`) |
| `0x82AD3EDC` | Brake exponent (`f32`) |
| `0x82C2C090` | Player input array base (stride `80` bytes; `+56` config ptr; `+16` throttle analog, `+40` brake analog) |
| `0x82C2C8CC` | Settings manager pointer (`*(*0x82C2C8CC + 56) + 4160` = in-game Linearity `f32`) |
| `0x82DEAE8C` | HDR average luminance output global (`f32`) |
