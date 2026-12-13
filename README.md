# Notification Tweaks

SKSE plugin for Skyrim SE/AE that replaces the small HUD notifications in the
top left corner. They show up at once instead of one after another, can be
placed and styled freely, and stay readable on a history page. Drawn through
[SKSE Menu Framework](https://www.nexusmods.com/skyrimspecialedition/mods/120352).

**Download, features, FAQ and changelog:
[Nexus Mods](https://www.nexusmods.com/skyrimspecialedition/mods/197173)**.
This repository holds the source only.

## Requirements

- Skyrim SE/AE (tested on 1.5.97, 1.6.1170 and 1.7.104; no VR)
- SKSE64 and Address Library for SKSE Plugins
- SKSE Menu Framework 3

## Build

Needs Visual Studio with the C++ workload, CMake, Ninja and vcpkg
(`VCPKG_ROOT`).

```powershell
git submodule update --init --recursive
.\tools\build.ps1
```

This builds `build\release\NotificationTweaks.dll` and runs the unit tests.
`tools\package.ps1` then packs the release zip into `dist\`.

## Good to know

- [`docs/design-notes.md`](docs/design-notes.md) explains how the plugin works
  and why.
- UI strings live in `tools/strings.py`. After a change, run
  `python -I tools/strings.py` to regenerate the source and translation files.
- Other languages go into
  `Interface/Translations/NotificationTweaks_<LANGUAGE>.txt`.

## License

GPL-3.0, see [`LICENSE`](LICENSE). The SKSE Menu Framework header has its own
[license](external/skse-menu-framework/LICENSE).
