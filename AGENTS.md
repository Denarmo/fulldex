# AGENTS

Pokémon FullDex libretro core for EmuDEN (`Denarmo/fulldex`, branch `emuden`), forked from
`mamesj/fulldex` (GPL-3.0-or-later). Built as a real libretro core (`fulldex_libretro.dll`,
`fulldex_libretro_android.so`, `fulldex_libretro.so`) supporting DS and GBA Pokémon titles with
no BIOS required and zero game code embedded.

- All settings are managed through libretro core options (`RETRO_ENVIRONMENT_SET_CORE_OPTIONS_V2`)
  so EmuDEN's Engine Settings, Game Settings, and Pause > Core Options control everything.
- In-game menus (FullDex Nav, Companion panel, HUD pills) follow EmuDEN's visual design and sync
  automatically with EmuDEN's active theme.
- Automatic 1-screen vs 2-screen display adaptation via `RETRO_ENVIRONMENT_GET_VIDEO_VIEWS_STATUS`,
  `RETRO_ENVIRONMENT_SET_VIDEO_VIEWS`, and `fulldex_host_displays`.
- Build and package locally; never add GitHub Actions workflows.
- Never commit ROMs, BIOS, game code, or saves.
