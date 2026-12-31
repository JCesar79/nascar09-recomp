---
trigger: glob
description: "PowerShell and Python automation script rules."
globs: "scripts/**"
---
# Automation Scripts Guidelines (PowerShell & Python)

- **Environment:** Respect `scripts/env.ps1` conventions for tool paths and environment variables.
- **Destructive / Heavy Scripts:** NEVER execute `scripts/package_release.ps1` or `scripts/build_patched_sdk.ps1` without explicit user confirmation.
- **Shader Manifests:** Only invoke `scripts/update_shader_manifests.py` when shader files under `data/shaders/` or shader precompile logic in `src/gpu/shader_precompile.cpp` have changed.
- **Profiling (`scripts/profile_live.py`):** Always summarize metrics (avg, p95, p99, spikes) instead of printing raw frame logs to stdout.
