---
name: pr-and-release
description: Prepares token-efficient GitHub Pull Requests via the GitHub plugin and validates the nascar09-recomp release checklist.
---
# Skill: PR and Release (GitHub Plugin)

## Context Economy Rules for GitHub
- NEVER fetch full commit histories, all open issues, or unrelated PRs.
- Fetch specific Issues/PRs by exact ID only when requested.

## Steps
1. **Inspect Scope:** Run `git status -s` and `git diff --stat` first. Read full diffs ONLY for files modified in the current task.
2. **Check Side Effects:**
   - If hooks changed -> verify `docs/hook-registry.md` is updated.
   - If shaders changed -> verify whether `scripts/update_shader_manifests.py` needs to run.
   - If packaging/release is requested -> consult `docs/release-packaging.md` and `scripts/package_release.ps1` (do NOT execute without confirmation).
3. **Open Draft PR:** Use the connected GitHub plugin to create a **Draft PR** targeting the main branch with:
   - **Title:** Conventional Commits format (`feat(ai): ...`, `fix(gpu): ...`, `refactor(launcher): ...`).
   - **Body (3 short sections):**
     - `## Summary` (2-4 bullet points)
     - `## Affected Subsystems` (list of folders/files)
     - `## How to Test` (exact build/runtime verification steps)
4. **Post-Action Reminder:** Remind the user to run `/compact` if continuing work in the same chat session.
