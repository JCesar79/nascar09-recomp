# Runtime Stability Fixes

This log records the root causes and exact fixes for hangs, thread-safety races, and shutdown/transition crashes encountered while bringing **NASCAR 09** up on multi-core x86-64 hosts.

---

## 1. Track-Entry Hang — Missing Writable `cache:` Partition

- **Symptom:** The game loaded into menus normally but hung indefinitely when attempting to enter a track (or write replay/cache data).
- **Root Cause:** Xbox 360 retail titles expect a writable `cache:` device mapped to `\Device\Cache`. Without it, cache partition initialization stalls.
- **Fix ([`src/main.cpp`](../src/main.cpp), `OnTitleLaunch`):** Creates `<user_root>/cache_partition`, mounts it as `ProviderType::kHostDirectory` with `MountFlags::kWritable` at `\Device\Cache`, and links `cache: → \Device\Cache`.

---

## 2. `OnLoad` `ResourceTable` Race Crash

- **Symptom:** Intermittent crash while streaming track assets on the `OnLoad` thread.
- **Root Cause:** Concurrent `ResourceTable` insertion, lookup, and destruction without mutual exclusion; lookups could also inspect entries mid-teardown (`refcount <= 0` or null vtable/pointer at `+0`).
- **Fix ([`src/nascar09_hooks.cpp`](../src/nascar09_hooks.cpp)):**
  - Serializes `sub_82568FA8` (also demoting `OnLoad` threads to `THREAD_PRIORITY_BELOW_NORMAL`), `sub_82564D78` (lookup), and `sub_8256B0B8` (teardown) under a shared `std::recursive_mutex g_res_table_mutex`.
  - Replaces `sub_82564D78` with a bounds/null-safe lookup skipping entries where `entry+0 == 0`, `entry+8 <= 0`, or `entry+4 == 0`.

---

## 3. `OnLoad` Time-of-Day / Lighting Cache Race Crash

- **Symptom:** Random crash during track load inside the Time-of-Day / lighting lookup cache.
- **Root Cause:** Unsynchronized concurrent reset and lookup, plus out-of-range table indices or `0xFFFFFFFF` sentinel offsets dereferenced as valid addresses.
- **Fix ([`src/nascar09_hooks.cpp`](../src/nascar09_hooks.cpp)):**
  - Serializes all four cache entry points under `std::recursive_mutex g_tod_mutex` (strictly nested inside `sub_825ECF30`'s guest mutex):
    - `sub_825ECD48`: locked passthrough.
    - `sub_825ED4D0`: locked reset; clears `obj+64/68` to `0xFFFFFFFF` and `obj+92/104` to `0`.
    - `sub_825ED140`: returns zeroed out-params (`r5/r6/r7`) if `obj == 0` or `obj+104 == 0`.
    - `sub_825ED720`: validates `slot`, `table = slot+8`, `idx < slot+24`, and `off != 0xFFFFFFFF` before returning `table + off`.

---

## 4. Main-Menu Return Crash — Pinned Shader Premature Destruction (`PIT_CREW_TOOLS`)

- **Symptom:** Deterministic crash when returning from a race to the main menu.
- **Root Cause:**
  - RNA reference counts at `obj+4` were updated non-atomically across threads, allowing races to prematurely drop counts to zero.
  - Specifically, shader `PIT_CREW_TOOLS` was destroyed outside `ShaderFactory::Unload` while still pinned by `AssetManager` (`handle.pin > 0`, `handle.obj == shader`).
- **Fix ([`src/nascar09_hooks.cpp`](../src/nascar09_hooks.cpp)):**
  - **Atomic big-endian CAS refcounting:** `sub_82560C08` (virtual `AddRef`), `sub_82560C18` (virtual `Release`, `vtable[+16]`), and `sub_821E69E8` (non-virtual `Release`) perform `std::atomic<u32>` CAS loops with `std::byteswap`, invoking `vtbl[+0](obj, 1)` only on the exact `1 → 0` transition.
  - **Unload scope tracking (`sub_821ED2D8`):** Marks `thread_local bool t_in_shader_factory_unload = true` during `ShaderFactory::Unload` via RAII.
  - **Pinned-shader destructor guard (`sub_8259FFE0`):** Outside `ShaderFactory::Unload`, inspects `meta = *(u32*)(sh+12)`, `h_ptr = *(u32*)(meta+16)`, `h_obj = *(u32*)(h_ptr+12)`, and `h_pin = *(u16*)(h_ptr+30)`. If `h_obj == sh && h_pin > 0`, restores `sh+4` to big-endian `1`, logs a warning, and skips destruction.
  - **`SyncResolveRnaShader` safety net (`sub_821E75A8`):** If shader resolution returns a non-null object whose vtable pointer (`obj+0`) is null, retries with `"errorMissing"` (`0x820062EC`).

---

## 5. Finite-Timeout `EA::Thread::Mutex` Tick-Base Mismatch

- **Symptom:** Unexpected lock-timeout behavior when mixing native host `GetTickCount()` with guest mutex deadlines.
- **Root Cause:** Guest finite-timeout waits compare against Xbox/guest tick counter `sub_828C5C28`, not host `GetTickCount()`.
- **Fix ([`src/threading/threading_hooks.cpp`](../src/threading/threading_hooks.cpp), `sub_8254B3F8`):** Routes only infinite-timeout (`0xFFFFFFFF`) locks through native `__imp__RtlEnterCriticalSection`, delegating finite timeouts to `__imp__sub_8254B3F8` so deadline math stays on one clock domain.

---

## 6. `pmodel_error.txt` Open/Delete Storm Suppression

- **Symptom:** Repeated filesystem open/delete warnings for `pmodel_error.txt` on read-only game directories.
- **Fix ([`src/nascar09_hooks.cpp`](../src/nascar09_hooks.cpp)):** Turns `sub_825F8690` into a no-op and makes `sub_828D8E78` return `-1` immediately when the path matches `0x82089964` or `"pmodel_error.txt"`.
