// SPDX-FileCopyrightText: Copyright 2026 EmuDEN contributors & FullDex contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <string>

#include "libretro.h"

namespace FullDexCore
{

enum class DisplayMode
{
    Auto,
    SingleWide,
    DualStacked,
    SideBySide,
    Hybrid,
    TopOnly,
};

struct Config
{
    // Display & Screens
    DisplayMode displayMode = DisplayMode::Auto;
    std::string aspect = "16:9";          // 16:9, 16:10, 21:9, 3:2, 4:3
    int targetHeight = 720;               // 480, 720, 1080, 192 (native)
    bool battleWide = true;
    int battleButtons = 1;                // 0 corner, 1 strip, 2 panel, 3 classic, 4 sunmoon
    int gbaHdFilter = 0;                  // 0 off, 2 xbrz 2x, 3 xbrz 3x
    int screenFilter = 0;                 // 0 none, 1 lcd, 2 crt
    bool colourCorrection = false;
    bool dayNight = false;
    std::string menuTheme = "auto";       // auto, dark, light, green, magenta, amber, high_contrast, high_contrast_dark

    // Performance & 3D
    bool fps60 = true;
    bool jit = true;
    bool wide3d = true;
    bool bw2WideMap = true;
    bool zoom = true;
    bool zoomText = true;

    // Gameplay Enhancements
    bool instantText = false;
    bool reusableTms = false;
    bool hmAnywhere = false;
    bool runIndoors = false;
    int expShare = 0;                     // 0 off, 1 split, 2 full
    bool levelCap = false;
    int wildEncounters = 100;             // 100, 75, 50, 25, 0
    int shinyOdds = 8192;                 // 8192, 4096, 1024, 512, 128
    bool bothVersions = false;
    bool tradeEvos = false;
    bool freeFlight = true;
    bool flightClouds = true;
    int battleSpeed = 1;                  // 1..4
    int textSpeed = 1;                    // 1..4
    int bikeSpeed = 1;                    // 1..4
    int surfSpeed = 1;                    // 1..4
    bool cgearSkip = true;

    // FullDex Nav & Companion
    int navStyle = 0;                     // 0 card, 1 wheel, 2 off
    int companionMode = 0;                // 0 auto (2nd screen on dual / overlay on 1-screen), 1 overlay, 2 off
    bool partyHud = false;
    bool repelPrompt = true;
    bool moveAdvice = true;
    bool shinyAlert = true;
    bool itemPopups = true;
    bool encountersHud = false;

    // Audio
    bool ffMute = false;
    int musicVol = 100;
    int sfxVol = 100;

    // Live host hints (set automatically by EmuDEN)
    bool hostDualDisplay = false;
    std::string hostTheme = "dark";

    bool EffectiveDualScreen() const
    {
        if (displayMode == DisplayMode::DualStacked) return true;
        if (displayMode == DisplayMode::Auto) return hostDualDisplay;
        return false;
    }

    std::string EffectiveTheme() const
    {
        return menuTheme == "auto" ? hostTheme : menuTheme;
    }

    float EffectiveAspect() const
    {
        if (aspect == "16:10") return 16.0f / 10.0f;
        if (aspect == "21:9")  return 21.0f / 9.0f;
        if (aspect == "3:2")   return 3.0f / 2.0f;
        if (aspect == "4:3")   return 4.0f / 3.0f;
        return 16.0f / 9.0f;
    }
};

inline const retro_core_option_v2_category kCategories[] = {
    { "display",     "Display & Screens",      "Automatic 1-screen/2-screen layout, resolution, aspect ratio and filters." },
    { "performance", "Performance & 3D",       "60 FPS motion, widescreen 3D, JIT compilation and camera zoom." },
    { "gameplay",    "Gameplay Enhancements",  "Optional Pokemon quality-of-life tweaks and speed multipliers." },
    { "hud",         "FullDex Nav & Companion","EmuDEN-styled quick menu, Companion panel and HUD overlays." },
    { "audio",       "Audio",                  "Music, sound effects and fast-forward audio behaviour." },
    { nullptr, nullptr, nullptr },
};

inline const retro_core_option_v2_definition kOptions[] = {
    // --- Display & Screens ---
    {
        "fulldex_display_mode",
        "Display Layout",
        "Display Layout",
        "Auto picks 16:9 widescreen merged on 1-screen devices and stacked top+bottom views on 2-screen devices.",
        nullptr,
        "display",
        {
            { "auto",         "Automatic (1-Screen Wide / 2-Screen Dual)" },
            { "single_wide",  "Single Screen (Widescreen Merged)" },
            { "dual_stacked", "Dual Screen (Stacked Top & Bottom)" },
            { "side_by_side", "Side by Side" },
            { "hybrid",       "Hybrid (Large + Inset)" },
            { "top_only",     "Top Screen Only" },
            { nullptr, nullptr },
        },
        "auto",
    },
    {
        "fulldex_aspect",
        "Aspect Ratio",
        "Aspect Ratio",
        "Widescreen aspect ratio used for merged DS and wide GBA gameplay.",
        nullptr,
        "display",
        {
            { "16:9",  "16:9 (Widescreen)" },
            { "16:10", "16:10" },
            { "21:9",  "21:9 (Ultrawide)" },
            { "3:2",   "3:2 (GBA Native)" },
            { "4:3",   "4:3 (DS Native)" },
            { nullptr, nullptr },
        },
        "16:9",
    },
    {
        "fulldex_resolution",
        "Internal Resolution",
        "Internal Resolution",
        "Render height for widescreen 3D DS scenes and composed overlays.",
        nullptr,
        "display",
        {
            { "720p",   "720p (Recommended)" },
            { "480p",   "480p (Fast)" },
            { "1080p",  "1080p (HD)" },
            { "native", "Native (Classic)" },
            { nullptr, nullptr },
        },
        "720p",
    },
    {
        "fulldex_battle_wide",
        "Widescreen Battles (DS)",
        "Widescreen Battles",
        "Extends DS battle arenas cleanly to the edges of the widescreen frame.",
        nullptr,
        "display",
        {
            { "enabled",  "On" },
            { "disabled", "Off" },
            { nullptr, nullptr },
        },
        "enabled",
    },
    {
        "fulldex_battle_buttons",
        "DS Battle Buttons (1-Screen)",
        "DS Battle Buttons",
        "How Gen 5 touch battle buttons are placed in single-screen merged mode.",
        nullptr,
        "display",
        {
            { "strip",   "Strip (Bottom Bar)" },
            { "sunmoon", "Sun & Moon Style" },
            { "corner",  "Corner Panel" },
            { "panel",   "Tall Panel" },
            { "classic", "Classic" },
            { nullptr, nullptr },
        },
        "strip",
    },
    {
        "fulldex_gba_hd_filter",
        "GBA HD Filter (xBRZ)",
        "GBA HD Filter",
        "Smooth pixel-art upscaling for GBA games using xBRZ.",
        nullptr,
        "display",
        {
            { "off",     "Off (Sharp Pixels)" },
            { "xbrz_2x", "xBRZ 2x" },
            { "xbrz_3x", "xBRZ 3x" },
            { nullptr, nullptr },
        },
        "off",
    },
    {
        "fulldex_screen_filter",
        "Screen Effect",
        "Screen Effect",
        "Subtle handheld LCD pixel grid or CRT scanline overlay.",
        nullptr,
        "display",
        {
            { "none", "None" },
            { "lcd",  "LCD Grid" },
            { "crt",  "CRT Scanlines" },
            { nullptr, nullptr },
        },
        "none",
    },
    {
        "fulldex_colour_correction",
        "GBA Colour Correction",
        "GBA Colour Correction",
        "Adjusts over-bright GBA colours to match original handheld hardware.",
        nullptr,
        "display",
        {
            { "disabled", "Off" },
            { "enabled",  "On" },
            { nullptr, nullptr },
        },
        "disabled",
    },
    {
        "fulldex_day_night",
        "Day & Night Cycle (GBA)",
        "Day & Night Cycle",
        "Subtle real-clock outdoor lighting tint (dawn, day, dusk, night) for GBA games.",
        nullptr,
        "display",
        {
            { "disabled", "Off" },
            { "enabled",  "On" },
            { nullptr, nullptr },
        },
        "disabled",
    },
    {
        "fulldex_menu_theme",
        "In-Game Menu Theme",
        "Menu Theme",
        "Visual theme for FullDex Nav and Companion overlays. Auto matches EmuDEN's active theme.",
        nullptr,
        "display",
        {
            { "auto",               "Match EmuDEN Theme" },
            { "dark",               "EmuDEN Dark" },
            { "light",              "EmuDEN Light" },
            { "green",              "EmuDEN Green" },
            { "magenta",            "EmuDEN Magenta" },
            { "amber",              "EmuDEN Amber" },
            { "high_contrast",      "High Contrast" },
            { "high_contrast_dark", "High Contrast Dark" },
            { nullptr, nullptr },
        },
        "auto",
    },

    // --- Performance & 3D ---
    {
        "fulldex_fps60",
        "60 FPS 3D Motion (DS)",
        "60 FPS 3D Motion",
        "Smooths 30 FPS DS overworld and 3D motion to 60 FPS.",
        nullptr,
        "performance",
        {
            { "enabled",  "On" },
            { "disabled", "Off" },
            { nullptr, nullptr },
        },
        "enabled",
    },
    {
        "fulldex_jit",
        "DS JIT Recompiler",
        "DS JIT",
        "Uses melonDS ARM JIT for full-speed DS emulation (applies on restart).",
        nullptr,
        "performance",
        {
            { "enabled",  "On" },
            { "disabled", "Off (Interpreter)" },
            { nullptr, nullptr },
        },
        "enabled",
    },
    {
        "fulldex_wide_3d",
        "Widescreen 3D Overworld (DS)",
        "Widescreen 3D",
        "Renders the DS 3D world natively across the full widescreen field of view.",
        nullptr,
        "performance",
        {
            { "enabled",  "On" },
            { "disabled", "Off" },
            { nullptr, nullptr },
        },
        "enabled",
    },
    {
        "fulldex_bw2_wide_map",
        "Extended Gen 5 Map Loading",
        "Extended Gen 5 Map",
        "Loads extra map chunks around the player in Black/White/B2/W2 so widescreen edges stay populated (applies on restart).",
        nullptr,
        "performance",
        {
            { "enabled",  "On" },
            { "disabled", "Off" },
            { nullptr, nullptr },
        },
        "enabled",
    },
    {
        "fulldex_zoom",
        "Zoom & Look Around",
        "Zoom & Look Around",
        "Press R3 to zoom out on the overworld and use the right stick to pan the camera.",
        nullptr,
        "performance",
        {
            { "enabled",  "On" },
            { "disabled", "Off" },
            { nullptr, nullptr },
        },
        "enabled",
    },
    {
        "fulldex_zoom_text",
        "Auto Zoom In for Text",
        "Auto Zoom In",
        "Smoothly zooms back in whenever a dialogue box opens.",
        nullptr,
        "performance",
        {
            { "enabled",  "On" },
            { "disabled", "Off" },
            { nullptr, nullptr },
        },
        "enabled",
    },

    // --- Gameplay Enhancements ---
    {
        "fulldex_instant_text",
        "Instant Text",
        "Instant Text",
        "Displays dialogue text immediately without waiting for character scroll.",
        nullptr,
        "gameplay",
        {
            { "disabled", "Off" },
            { "enabled",  "On" },
            { nullptr, nullptr },
        },
        "disabled",
    },
    {
        "fulldex_reusable_tms",
        "Reusable TMs (GBA)",
        "Reusable TMs",
        "Keeps TMs in your bag after teaching a move, like HMs.",
        nullptr,
        "gameplay",
        {
            { "disabled", "Off" },
            { "enabled",  "On" },
            { nullptr, nullptr },
        },
        "disabled",
    },
    {
        "fulldex_hm_anywhere",
        "HMs Without Teaching",
        "No HMs Needed",
        "Lets you use field HM moves once you hold the required badge without teaching them.",
        nullptr,
        "gameplay",
        {
            { "disabled", "Off" },
            { "enabled",  "On" },
            { nullptr, nullptr },
        },
        "disabled",
    },
    {
        "fulldex_run_indoors",
        "Run Indoors (GBA)",
        "Run Indoors",
        "Allows Running Shoes to work inside buildings.",
        nullptr,
        "gameplay",
        {
            { "disabled", "Off" },
            { "enabled",  "On" },
            { nullptr, nullptr },
        },
        "disabled",
    },
    {
        "fulldex_exp_share",
        "Party EXP Share (GBA)",
        "EXP Share",
        "Shares battle experience across your entire party.",
        nullptr,
        "gameplay",
        {
            { "off",   "Off (Original)" },
            { "split", "Split Across Party" },
            { "full",  "Full EXP to Everyone" },
            { nullptr, nullptr },
        },
        "off",
    },
    {
        "fulldex_level_cap",
        "Gym Level Cap (GBA)",
        "Level Cap",
        "Prevents party Pokemon from exceeding the next Gym Leader's or Champion's ace level.",
        nullptr,
        "gameplay",
        {
            { "off", "Off" },
            { "gym", "Next Gym / Champion" },
            { nullptr, nullptr },
        },
        "off",
    },
    {
        "fulldex_wild_encounters",
        "Wild Encounter Rate (GBA)",
        "Wild Encounters",
        "Adjusts how frequently wild Pokemon appear in tall grass, caves and water.",
        nullptr,
        "gameplay",
        {
            { "100", "Normal (100%)" },
            { "75",  "75%" },
            { "50",  "50%" },
            { "25",  "25%" },
            { "0",   "Off (0%)" },
            { nullptr, nullptr },
        },
        "100",
    },
    {
        "fulldex_shiny_odds",
        "Wild Shiny Odds (GBA)",
        "Shiny Odds",
        "Changes the probability of encountering a shiny wild Pokemon.",
        nullptr,
        "gameplay",
        {
            { "8192", "Normal (1 in 8192)" },
            { "4096", "1 in 4096" },
            { "1024", "1 in 1024" },
            { "512",  "1 in 512" },
            { "128",  "1 in 128" },
            { nullptr, nullptr },
        },
        "8192",
    },
    {
        "fulldex_both_versions",
        "Other Version Exclusives (HG/SS)",
        "Version Exclusives",
        "Adds HeartGold and SoulSilver version-exclusive wild Pokemon to both games.",
        nullptr,
        "gameplay",
        {
            { "disabled", "Off" },
            { "enabled",  "On" },
            { nullptr, nullptr },
        },
        "disabled",
    },
    {
        "fulldex_trade_evos",
        "No-Trade Evolutions (DS)",
        "Trade Evolutions",
        "Allows trade-only evolutions to evolve via level-up / held item without trading.",
        nullptr,
        "gameplay",
        {
            { "disabled", "Off" },
            { "enabled",  "On" },
            { nullptr, nullptr },
        },
        "disabled",
    },
    {
        "fulldex_free_flight",
        "Free Flight",
        "Free Flight",
        "Fly freely across the overworld map and land anywhere (via FullDex Nav > Fly).",
        nullptr,
        "gameplay",
        {
            { "enabled",  "On" },
            { "disabled", "Off" },
            { nullptr, nullptr },
        },
        "enabled",
    },
    {
        "fulldex_flight_clouds",
        "Clouds Over Unexplored Areas",
        "Flight Clouds",
        "Covers unvisited areas with clouds while using Free Flight.",
        nullptr,
        "gameplay",
        {
            { "enabled",  "On" },
            { "disabled", "Off" },
            { nullptr, nullptr },
        },
        "enabled",
    },
    {
        "fulldex_battle_speed",
        "Battle Speed (GBA)",
        "Battle Speed",
        "Speeds up battles automatically without holding fast forward.",
        nullptr,
        "gameplay",
        {
            { "1", "Normal (1x)" },
            { "2", "2x" },
            { "3", "3x" },
            { "4", "4x" },
            { nullptr, nullptr },
        },
        "1",
    },
    {
        "fulldex_text_speed",
        "Dialogue Speed (GBA)",
        "Dialogue Speed",
        "Speeds up the game while reading overworld text boxes.",
        nullptr,
        "gameplay",
        {
            { "1", "Normal (1x)" },
            { "2", "2x" },
            { "3", "3x" },
            { "4", "4x" },
            { nullptr, nullptr },
        },
        "1",
    },
    {
        "fulldex_bike_speed",
        "Bike Speed (GBA)",
        "Bike Speed",
        "Speeds up gameplay while riding the bicycle.",
        nullptr,
        "gameplay",
        {
            { "1", "Normal (1x)" },
            { "2", "2x" },
            { "3", "3x" },
            { "4", "4x" },
            { nullptr, nullptr },
        },
        "1",
    },
    {
        "fulldex_surf_speed",
        "Surf Speed (GBA)",
        "Surf Speed",
        "Speeds up gameplay while surfing or diving.",
        nullptr,
        "gameplay",
        {
            { "1", "Normal (1x)" },
            { "2", "2x" },
            { "3", "3x" },
            { "4", "4x" },
            { nullptr, nullptr },
        },
        "1",
    },
    {
        "fulldex_cgear_skip",
        "Skip C-Gear Prompt (Gen 5)",
        "Skip C-Gear Prompt",
        "Automatically declines the wireless C-Gear prompt on Gen 5 startup.",
        nullptr,
        "gameplay",
        {
            { "enabled",  "On" },
            { "disabled", "Off (Ask)" },
            { nullptr, nullptr },
        },
        "enabled",
    },

    // --- FullDex Nav & Companion ---
    {
        "fulldex_nav_style",
        "FullDex Nav Quick Menu (L3)",
        "FullDex Nav",
        "EmuDEN-styled quick menu opened with L3 for Fly, Party, Open PC, Repel, Map, Pokedex and Bag.",
        nullptr,
        "hud",
        {
            { "card",  "EmuDEN Card" },
            { "wheel", "EmuDEN Wheel" },
            { "off",   "Off" },
            { nullptr, nullptr },
        },
        "card",
    },
    {
        "fulldex_companion_mode",
        "Companion Panel",
        "Companion Panel",
        "Party, Bag, Pokedex, Map, Battle matchups and Guide. Auto shows it on the bottom screen on 2-screen devices and as an overlay on 1-screen devices.",
        nullptr,
        "hud",
        {
            { "auto",    "Automatic (2nd Screen / Overlay)" },
            { "overlay", "On-Demand Overlay Only" },
            { "off",     "Off" },
            { nullptr, nullptr },
        },
        "auto",
    },
    {
        "fulldex_party_hud",
        "Compact Party Strip",
        "Party Strip HUD",
        "Shows a clean EmuDEN party HP bar strip in the top-left corner while playing.",
        nullptr,
        "hud",
        {
            { "off",     "Off" },
            { "compact", "Compact Strip" },
            { nullptr, nullptr },
        },
        "off",
    },
    {
        "fulldex_repel_prompt",
        "Repel Re-use Prompt",
        "Repel Prompt",
        "Opens FullDex Nav on Repel automatically when a Repel wears off.",
        nullptr,
        "hud",
        {
            { "enabled",  "On" },
            { "disabled", "Off" },
            { nullptr, nullptr },
        },
        "enabled",
    },
    {
        "fulldex_move_advice",
        "Move Advice",
        "Move Advice",
        "Shows recommended level-up moves and bag TMs on a Pokemon's Companion detail page.",
        nullptr,
        "hud",
        {
            { "enabled",  "On" },
            { "disabled", "Off" },
            { nullptr, nullptr },
        },
        "enabled",
    },
    {
        "fulldex_shiny_alert",
        "Shiny Encounter Alert",
        "Shiny Alert",
        "Displays an EmuDEN toast banner whenever a shiny Pokemon appears in battle.",
        nullptr,
        "hud",
        {
            { "enabled",  "On" },
            { "disabled", "Off" },
            { nullptr, nullptr },
        },
        "enabled",
    },
    {
        "fulldex_item_popups",
        "Item Pickup Popups",
        "Item Popups",
        "Displays an EmuDEN toast pill when an item is added to your bag.",
        nullptr,
        "hud",
        {
            { "enabled",  "On" },
            { "disabled", "Off" },
            { nullptr, nullptr },
        },
        "enabled",
    },
    {
        "fulldex_encounters_hud",
        "Encounter Counter Pill",
        "Encounter Counter",
        "Shows the wild encounter counter badge in the top-right corner.",
        nullptr,
        "hud",
        {
            { "off", "Off" },
            { "on",  "On" },
            { nullptr, nullptr },
        },
        "off",
    },

    // --- Audio ---
    {
        "fulldex_ff_mute",
        "Mute During Fast Forward",
        "Mute Fast Forward",
        "Silences audio while fast-forwarding.",
        nullptr,
        "audio",
        {
            { "disabled", "Off" },
            { "enabled",  "On" },
            { nullptr, nullptr },
        },
        "disabled",
    },
    {
        "fulldex_music_vol",
        "Game Music Volume (DS)",
        "Music Volume",
        "Adjusts background music independently of sound effects on supported DS games.",
        nullptr,
        "audio",
        {
            { "100", "100%" },
            { "80",  "80%" },
            { "60",  "60%" },
            { "40",  "40%" },
            { "20",  "20%" },
            { "0",   "Muted" },
            { nullptr, nullptr },
        },
        "100",
    },
    {
        "fulldex_sfx_vol",
        "Sound Effects Volume (DS)",
        "SFX Volume",
        "Adjusts sound effects independently of background music on supported DS games.",
        nullptr,
        "audio",
        {
            { "100", "100%" },
            { "80",  "80%" },
            { "60",  "60%" },
            { "40",  "40%" },
            { "20",  "20%" },
            { "0",   "Muted" },
            { nullptr, nullptr },
        },
        "100",
    },

    { nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, { { nullptr, nullptr } }, nullptr },
};

inline const retro_core_options_v2 kOptionsV2 = {
    const_cast<retro_core_option_v2_category*>(kCategories),
    const_cast<retro_core_option_v2_definition*>(kOptions),
};

inline void RegisterOptions(retro_environment_t env)
{
    if (!env) return;
    unsigned version = 0;
    if (env(RETRO_ENVIRONMENT_GET_CORE_OPTIONS_VERSION, &version) && version >= 2)
    {
        env(RETRO_ENVIRONMENT_SET_CORE_OPTIONS_V2, const_cast<retro_core_options_v2*>(&kOptionsV2));
        return;
    }
    // Fallback for frontends without V2 support
    static retro_core_option_definition v1[64];
    unsigned n = 0;
    for (; kOptions[n].key && n < 63; ++n)
    {
        v1[n].key = kOptions[n].key;
        v1[n].desc = kOptions[n].desc;
        v1[n].info = kOptions[n].info;
        std::memcpy(v1[n].values, kOptions[n].values, sizeof(v1[n].values));
        v1[n].default_value = kOptions[n].default_value;
    }
    v1[n] = {};
    env(RETRO_ENVIRONMENT_SET_CORE_OPTIONS, v1);
}

inline std::string ReadVar(retro_environment_t env, const char* key, const char* fallback = "")
{
    if (!env || !key) return fallback;
    retro_variable var{ key, nullptr };
    if (env(RETRO_ENVIRONMENT_GET_VARIABLE, &var) && var.value && var.value[0])
        return std::string(var.value);
    return std::string(fallback);
}

inline void RefreshConfig(retro_environment_t env, Config& c)
{
    if (!env) return;

    const std::string dm = ReadVar(env, "fulldex_display_mode", "auto");
    if (dm == "single_wide")       c.displayMode = DisplayMode::SingleWide;
    else if (dm == "dual_stacked") c.displayMode = DisplayMode::DualStacked;
    else if (dm == "side_by_side") c.displayMode = DisplayMode::SideBySide;
    else if (dm == "hybrid")       c.displayMode = DisplayMode::Hybrid;
    else if (dm == "top_only")     c.displayMode = DisplayMode::TopOnly;
    else                           c.displayMode = DisplayMode::Auto;

    c.aspect = ReadVar(env, "fulldex_aspect", "16:9");
    const std::string res = ReadVar(env, "fulldex_resolution", "720p");
    c.targetHeight = res == "480p" ? 480 : res == "1080p" ? 1080 : res == "native" ? 192 : 720;

    c.battleWide = ReadVar(env, "fulldex_battle_wide", "enabled") == "enabled";
    const std::string bb = ReadVar(env, "fulldex_battle_buttons", "strip");
    c.battleButtons = bb == "corner" ? 0 : bb == "panel" ? 2 : bb == "classic" ? 3 : bb == "sunmoon" ? 4 : 1;

    const std::string hd = ReadVar(env, "fulldex_gba_hd_filter", "off");
    c.gbaHdFilter = hd == "xbrz_2x" ? 2 : hd == "xbrz_3x" ? 3 : 0;

    const std::string sf = ReadVar(env, "fulldex_screen_filter", "none");
    c.screenFilter = sf == "lcd" ? 1 : sf == "crt" ? 2 : 0;

    c.colourCorrection = ReadVar(env, "fulldex_colour_correction", "disabled") == "enabled";
    c.dayNight = ReadVar(env, "fulldex_day_night", "disabled") == "enabled";
    c.menuTheme = ReadVar(env, "fulldex_menu_theme", "auto");

    c.fps60 = ReadVar(env, "fulldex_fps60", "enabled") == "enabled";
    c.jit = ReadVar(env, "fulldex_jit", "enabled") == "enabled";
    c.wide3d = ReadVar(env, "fulldex_wide_3d", "enabled") == "enabled";
    c.bw2WideMap = ReadVar(env, "fulldex_bw2_wide_map", "enabled") == "enabled";
    c.zoom = ReadVar(env, "fulldex_zoom", "enabled") == "enabled";
    c.zoomText = ReadVar(env, "fulldex_zoom_text", "enabled") == "enabled";

    c.instantText = ReadVar(env, "fulldex_instant_text", "disabled") == "enabled";
    c.reusableTms = ReadVar(env, "fulldex_reusable_tms", "disabled") == "enabled";
    c.hmAnywhere = ReadVar(env, "fulldex_hm_anywhere", "disabled") == "enabled";
    c.runIndoors = ReadVar(env, "fulldex_run_indoors", "disabled") == "enabled";
    const std::string exp = ReadVar(env, "fulldex_exp_share", "off");
    c.expShare = exp == "split" ? 1 : exp == "full" ? 2 : 0;
    c.levelCap = ReadVar(env, "fulldex_level_cap", "off") == "gym";
    c.wildEncounters = std::clamp(std::atoi(ReadVar(env, "fulldex_wild_encounters", "100").c_str()), 0, 100);
    c.shinyOdds = std::max(1, std::atoi(ReadVar(env, "fulldex_shiny_odds", "8192").c_str()));
    c.bothVersions = ReadVar(env, "fulldex_both_versions", "disabled") == "enabled";
    c.tradeEvos = ReadVar(env, "fulldex_trade_evos", "disabled") == "enabled";
    c.freeFlight = ReadVar(env, "fulldex_free_flight", "enabled") == "enabled";
    c.flightClouds = ReadVar(env, "fulldex_flight_clouds", "enabled") == "enabled";
    c.battleSpeed = std::clamp(std::atoi(ReadVar(env, "fulldex_battle_speed", "1").c_str()), 1, 4);
    c.textSpeed = std::clamp(std::atoi(ReadVar(env, "fulldex_text_speed", "1").c_str()), 1, 4);
    c.bikeSpeed = std::clamp(std::atoi(ReadVar(env, "fulldex_bike_speed", "1").c_str()), 1, 4);
    c.surfSpeed = std::clamp(std::atoi(ReadVar(env, "fulldex_surf_speed", "1").c_str()), 1, 4);
    c.cgearSkip = ReadVar(env, "fulldex_cgear_skip", "enabled") == "enabled";

    const std::string ns = ReadVar(env, "fulldex_nav_style", "card");
    c.navStyle = ns == "wheel" ? 1 : ns == "off" ? 2 : 0;
    const std::string cm = ReadVar(env, "fulldex_companion_mode", "auto");
    c.companionMode = cm == "overlay" ? 1 : cm == "off" ? 2 : 0;
    c.partyHud = ReadVar(env, "fulldex_party_hud", "off") == "compact";
    c.repelPrompt = ReadVar(env, "fulldex_repel_prompt", "enabled") == "enabled";
    c.moveAdvice = ReadVar(env, "fulldex_move_advice", "enabled") == "enabled";
    c.shinyAlert = ReadVar(env, "fulldex_shiny_alert", "enabled") == "enabled";
    c.itemPopups = ReadVar(env, "fulldex_item_popups", "enabled") == "enabled";
    c.encountersHud = ReadVar(env, "fulldex_encounters_hud", "off") == "on";

    c.ffMute = ReadVar(env, "fulldex_ff_mute", "disabled") == "enabled";
    c.musicVol = std::clamp(std::atoi(ReadVar(env, "fulldex_music_vol", "100").c_str()), 0, 100);
    c.sfxVol = std::clamp(std::atoi(ReadVar(env, "fulldex_sfx_vol", "100").c_str()), 0, 100);

    // Live host hints (theme + dual screen)
    const std::string ht = ReadVar(env, "fulldex_host_theme", "dark");
    if (!ht.empty()) c.hostTheme = ht;

    bool dual = false;
    unsigned viewsStatus = 0;
    if (env(RETRO_ENVIRONMENT_GET_VIDEO_VIEWS_STATUS, &viewsStatus))
        dual = (viewsStatus & RETRO_VIDEO_VIEWS_STATUS_PRESENTS) != 0;
    const std::string hdsp = ReadVar(env, "fulldex_host_displays", "");
    if (hdsp == "2") dual = true;
    else if (hdsp == "1") dual = false;
    c.hostDualDisplay = dual;
}

} // namespace FullDexCore
