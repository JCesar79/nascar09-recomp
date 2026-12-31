---
name: new-hook
description: Standard end-to-end workflow for adding or modifying a recompiled/PPC hook and keeping docs/hook-registry.md and n09_settings.h in sync.
---
# Skill: New or Modified Hook

## Steps
1. **Locate Target:** Identify the appropriate subsystem file under `src/` (e.g., `src/ai/ai_hooks.cpp`, `src/gpu/graphics_hooks.cpp`, `src/input/input_hooks.cpp`, `src/threading/threading_hooks.cpp`, `src/nascar09_hooks.cpp`).
2. **Scoped Read:** Search by symbol or PPC address first; read ONLY the relevant function/block (~80 lines). Never read large files in full.
3. **Conflict Check:** Search `docs/hook-registry.md` by address and function name to verify there are no duplicate or conflicting hooks.
4. **Implement:** Write the minimal, clean hook change following the file's existing conventions.
5. **Settings (Optional):** If the hook introduces a toggle or tunable parameter, add it to `src/n09_settings.h` (and update `src/launcher/launcher_config.*` only if requested).
6. **Document:** Update the corresponding entry in `docs/hook-registry.md`.
7. **Report:** Output a short summary listing:
   - Modified files
   - Hook address / symbol touched
   - Suggested build/test step
