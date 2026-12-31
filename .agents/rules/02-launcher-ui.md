---
trigger: glob
description: "Launcher UI, theme, and config sync guidelines."
globs: "src/launcher/**, src/resources/**"
---
# Launcher UI & Config Guidelines

- **Theme & Widgets:** Follow existing styling tokens and layout patterns in `src/launcher/launcher_theme.h` and `src/launcher/launcher_widgets.h`.
- **Large File Guard:** `src/launcher/launcher_main.cpp` and `src/launcher/launcher_widgets.cpp` are large files. Search for the specific tab, panel, or widget identifier first and read only that section.
- **Config Sync:** Any new UI toggle/slider must map cleanly to `src/launcher/launcher_config.h` / `launcher_config.cpp` and `src/n09_settings.h` without breaking backwards compatibility for existing user config files.
- **Resources:** Do not modify `src/resources/nascar09.rc` or `src/resources/nascar09_launcher.rc` unless version metadata or icon assets are explicitly part of the task.
