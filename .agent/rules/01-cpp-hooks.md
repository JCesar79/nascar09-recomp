---
trigger: glob
description: "C++ and PPC hook guidelines for nascar09-recomp."
globs: "src/**/*.cpp, src/**/*.h"
---
# C++ & Recompiled Hook Guidelines

- **Settings:** Centralize all new user-facing options in `src/n09_settings.h`. Sync with `src/launcher/launcher_config.cpp` and `src/launcher/launcher_config.h` only when explicitly requested.
- **Hook Registry:** Whenever a hook address, signature, or behavior is added, removed, or changed, flag whether `docs/hook-registry.md` needs to be updated.
- **Build Integrity:** Preserve compatibility with `CMakeLists.txt` and `CMakePresets.json`. Do not add external dependencies or modify SDK patches (`patches/`) without explicit confirmation.
- **Targeted Inspection:** Before editing any `.cpp` file over 500 lines, locate the exact target function via search and read only the surrounding block.
- **Safety:** Do not alter unrelated hooks, memory offsets, or PPC register conventions outside the requested fix.
