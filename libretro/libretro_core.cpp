// SPDX-FileCopyrightText: Copyright 2026 EmuDEN contributors & FullDex contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Unified FullDex Libretro Core (Nintendo DS + Game Boy Advance)
//   - library_name = "Pokemon FullDex" (matches emuden-plugins options_name so EmuDEN's
//     Engine Settings, Game Settings and in-game Pause > Options share one namespace)
//   - Exposes all FullDex settings via RETRO_ENVIRONMENT_SET_CORE_OPTIONS_V2
//   - Live 1-screen <-> 2-screen display adaptation via RETRO_ENVIRONMENT_GET_VIDEO_VIEWS_STATUS
//     and RETRO_ENVIRONMENT_SET_VIDEO_VIEWS + RETRO_ENVIRONMENT_SET_GEOMETRY
//   - Zero SDL2 / Qt / standalone launcher / updater dependencies
#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <memory>
#include <string>
#include <vector>

#include "libretro.h"
#include "fulldex_options.h"
#include "runner.h"
#include "ds_runner.h"
#include "gba_runner.h"
#include "host.h"

// Required symbols referenced by frontend/platform.cpp
namespace Host
{
bool StopRequested = false;
int LogLevel = 3;

void SaveDirty(const uint8_t* data, uint32_t len)
{
    FullDexCore::NotifyDsSaveDirty(data, len);
}
} // namespace Host

namespace
{

retro_environment_t g_env = nullptr;
retro_video_refresh_t g_video = nullptr;
retro_audio_sample_t g_audio = nullptr;
retro_audio_sample_batch_t g_audioBatch = nullptr;
retro_input_poll_t g_inputPoll = nullptr;
retro_input_state_t g_inputState = nullptr;

FullDexCore::Config g_cfg;
std::unique_ptr<FullDexCore::IRunner> g_runner;

unsigned g_lastW = 0;
unsigned g_lastH = 0;
float g_lastAspect = 0.0f;
unsigned g_lastNumViews = 0xFFFFFFFFu;
retro_video_view g_lastViews[2] = {};

enum class ContentKind { Unknown, Nds, Gba };

ContentKind DetectContentKind(const uint8_t* data, size_t size, const char* path)
{
    // 1. Inspect path extension first
    if (path && *path)
    {
        std::string p(path);
        const size_t dot = p.rfind('.');
        if (dot != std::string::npos)
        {
            std::string ext = p.substr(dot + 1);
            for (char& ch : ext) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
            if (ext == "nds" || ext == "ids" || ext == "dsi") return ContentKind::Nds;
            if (ext == "gba") return ContentKind::Gba;
        }
    }
    // 2. Fallback to binary header inspection
    if (data && size >= 0xC0 && data[0xB2] == 0x96)
        return ContentKind::Gba;
    if (data && size >= 0x200)
        return ContentKind::Nds;
    return ContentKind::Unknown;
}

bool LoadFileBytes(const char* path, std::vector<uint8_t>& out)
{
    if (!path || !*path) return false;
    std::ifstream f(path, std::ios::binary | std::ios::ate);
    if (!f) return false;
    const std::streamoff sz = f.tellg();
    if (sz <= 0 || sz > 1024LL * 1024 * 1024) return false;
    out.resize(static_cast<size_t>(sz));
    f.seekg(0, std::ios::beg);
    return static_cast<bool>(f.read(reinterpret_cast<char*>(out.data()), sz));
}

void PublishVideoViews(const FullDexCore::OutputFrame& frame)
{
    if (!g_env) return;
    bool changed = (frame.numViews != g_lastNumViews);
    if (!changed && frame.numViews > 0)
    {
        for (unsigned i = 0; i < frame.numViews && i < 2; ++i)
        {
            if (frame.views[i].x != g_lastViews[i].x ||
                frame.views[i].y != g_lastViews[i].y ||
                frame.views[i].width != g_lastViews[i].width ||
                frame.views[i].height != g_lastViews[i].height)
            {
                changed = true;
                break;
            }
        }
    }
    if (!changed) return;

    retro_video_views vv {};
    vv.views = frame.numViews > 0 ? frame.views : nullptr;
    vv.num_views = frame.numViews;
    g_env(RETRO_ENVIRONMENT_SET_VIDEO_VIEWS, &vv);

    g_lastNumViews = frame.numViews;
    for (unsigned i = 0; i < 2; ++i)
        g_lastViews[i] = frame.views[i];
}

void UpdateGeometryIfChanged(const FullDexCore::OutputFrame& frame)
{
    if (!g_env || frame.width == 0 || frame.height == 0) return;
    if (frame.width == g_lastW && frame.height == g_lastH &&
        std::abs(frame.aspectRatio - g_lastAspect) < 0.005f)
        return;

    retro_game_geometry geom {};
    geom.base_width = frame.width;
    geom.base_height = frame.height;
    geom.max_width = 2560;
    geom.max_height = 2160;
    geom.aspect_ratio = frame.aspectRatio;
    g_env(RETRO_ENVIRONMENT_SET_GEOMETRY, &geom);

    g_lastW = frame.width;
    g_lastH = frame.height;
    g_lastAspect = frame.aspectRatio;
}

FullDexCore::InputSnapshot PollInputs()
{
    FullDexCore::InputSnapshot snap;
    if (!g_inputState) return snap;

    for (unsigned btn = 0; btn < 16; ++btn)
    {
        if (g_inputState(0, RETRO_DEVICE_JOYPAD, 0, btn))
            snap.joypadMask |= (1u << btn);
    }

    auto axis = [&](unsigned index, unsigned id) -> float {
        const int16_t raw = g_inputState(0, RETRO_DEVICE_ANALOG, index, id);
        return std::clamp(static_cast<float>(raw) / 32767.0f, -1.0f, 1.0f);
    };
    snap.leftStickX = axis(RETRO_DEVICE_INDEX_ANALOG_LEFT, RETRO_DEVICE_ID_ANALOG_X);
    snap.leftStickY = axis(RETRO_DEVICE_INDEX_ANALOG_LEFT, RETRO_DEVICE_ID_ANALOG_Y);
    snap.rightStickX = axis(RETRO_DEVICE_INDEX_ANALOG_RIGHT, RETRO_DEVICE_ID_ANALOG_X);
    snap.rightStickY = axis(RETRO_DEVICE_INDEX_ANALOG_RIGHT, RETRO_DEVICE_ID_ANALOG_Y);

    snap.pointerPressed = g_inputState(0, RETRO_DEVICE_POINTER, 0, RETRO_DEVICE_ID_POINTER_PRESSED) != 0;
    snap.pointerX = g_inputState(0, RETRO_DEVICE_POINTER, 0, RETRO_DEVICE_ID_POINTER_X);
    snap.pointerY = g_inputState(0, RETRO_DEVICE_POINTER, 0, RETRO_DEVICE_ID_POINTER_Y);
    return snap;
}

} // namespace

extern "C"
{

RETRO_API unsigned retro_api_version(void)
{
    return RETRO_API_VERSION;
}

RETRO_API void retro_set_environment(retro_environment_t cb)
{
    g_env = cb;
    if (!g_env) return;

    bool noGame = false;
    g_env(RETRO_ENVIRONMENT_SET_SUPPORT_NO_GAME, &noGame);

    FullDexCore::RegisterOptions(g_env);
    FullDexCore::RefreshConfig(g_env, g_cfg);

    static const retro_controller_description kControllers[] = {
        { "Standard Controller", RETRO_DEVICE_JOYPAD },
        { nullptr, 0 },
    };
    static const retro_controller_info kPorts[] = {
        { kControllers, 1 },
        { nullptr, 0 },
    };
    g_env(RETRO_ENVIRONMENT_SET_CONTROLLER_INFO, const_cast<retro_controller_info*>(kPorts));
}

RETRO_API void retro_set_video_refresh(retro_video_refresh_t cb) { g_video = cb; }
RETRO_API void retro_set_audio_sample(retro_audio_sample_t cb) { g_audio = cb; }
RETRO_API void retro_set_audio_sample_batch(retro_audio_sample_batch_t cb) { g_audioBatch = cb; }
RETRO_API void retro_set_input_poll(retro_input_poll_t cb) { g_inputPoll = cb; }
RETRO_API void retro_set_input_state(retro_input_state_t cb) { g_inputState = cb; }

RETRO_API void retro_init(void)
{
    g_lastW = g_lastH = 0;
    g_lastAspect = 0.0f;
    g_lastNumViews = 0xFFFFFFFFu;
    if (g_env) FullDexCore::RefreshConfig(g_env, g_cfg);
}

RETRO_API void retro_deinit(void)
{
    g_runner.reset();
    g_lastNumViews = 0xFFFFFFFFu;
}

RETRO_API void retro_get_system_info(struct retro_system_info* info)
{
    if (!info) return;
    std::memset(info, 0, sizeof(*info));
    info->library_name = "Pokemon FullDex";
    info->library_version = "1.9.2";
    info->valid_extensions = "nds|gba";
    info->need_fullpath = false;
    info->block_extract = false;
}

RETRO_API void retro_get_system_av_info(struct retro_system_av_info* info)
{
    if (!info) return;
    std::memset(info, 0, sizeof(*info));
    if (g_env) FullDexCore::RefreshConfig(g_env, g_cfg);
    if (g_runner)
    {
        g_runner->GetAvInfo(*info, g_cfg);
    }
    else
    {
        info->geometry.base_width = 1280;
        info->geometry.base_height = 720;
        info->geometry.max_width = 2560;
        info->geometry.max_height = 2160;
        info->geometry.aspect_ratio = 16.0f / 9.0f;
        info->timing.fps = 59.8261;
        info->timing.sample_rate = 32823.6328125;
    }
}

RETRO_API void retro_set_controller_port_device(unsigned, unsigned) {}

RETRO_API void retro_reset(void)
{
    if (g_runner) g_runner->Reset();
}

RETRO_API bool retro_load_game(const struct retro_game_info* info)
{
    if (!info) return false;

    if (g_env)
    {
        enum retro_pixel_format fmt = RETRO_PIXEL_FORMAT_XRGB8888;
        if (!g_env(RETRO_ENVIRONMENT_SET_PIXEL_FORMAT, &fmt))
            return false;
        FullDexCore::RefreshConfig(g_env, g_cfg);
    }

    std::vector<uint8_t> loadedBytes;
    const uint8_t* romPtr = static_cast<const uint8_t*>(info->data);
    size_t romSize = info->size;
    if ((!romPtr || romSize == 0) && info->path)
    {
        if (!LoadFileBytes(info->path, loadedBytes))
            return false;
        romPtr = loadedBytes.data();
        romSize = loadedBytes.size();
    }
    if (!romPtr || romSize == 0)
        return false;

    const ContentKind kind = DetectContentKind(romPtr, romSize, info->path);
    g_runner.reset();
    if (kind == ContentKind::Gba)
        g_runner = FullDexCore::CreateGbaRunner();
    else if (kind == ContentKind::Nds)
        g_runner = FullDexCore::CreateDsRunner();
    else
        return false;

    if (!g_runner->Load(romPtr, romSize, info->path, g_cfg, g_env))
    {
        g_runner.reset();
        return false;
    }

    g_lastW = g_lastH = 0;
    g_lastAspect = 0.0f;
    g_lastNumViews = 0xFFFFFFFFu;
    return true;
}

RETRO_API bool retro_load_game_special(unsigned, const struct retro_game_info*, size_t)
{
    return false;
}

RETRO_API void retro_unload_game(void)
{
    if (g_runner)
    {
        g_runner->Unload();
        g_runner.reset();
    }
    if (g_env && g_lastNumViews != 0 && g_lastNumViews != 0xFFFFFFFFu)
    {
        retro_video_views empty {};
        g_env(RETRO_ENVIRONMENT_SET_VIDEO_VIEWS, &empty);
    }
    g_lastNumViews = 0xFFFFFFFFu;
}

RETRO_API void retro_run(void)
{
    if (!g_runner) return;

    if (g_inputPoll) g_inputPoll();

    // Check core option updates + live 1-screen <-> 2-screen display status every frame
    if (g_env)
    {
        bool updated = false;
        g_env(RETRO_ENVIRONMENT_GET_VARIABLE_UPDATE, &updated);

        const bool prevDual = g_cfg.EffectiveDualScreen();
        const std::string prevTheme = g_cfg.EffectiveTheme();

        if (updated)
        {
            FullDexCore::RefreshConfig(g_env, g_cfg);
            g_runner->ApplyConfig(g_cfg);
        }
        else
        {
            // Lightweight live check of host dual-display availability & host theme
            unsigned status = 0;
            bool dualNow = false;
            if (g_env(RETRO_ENVIRONMENT_GET_VIDEO_VIEWS_STATUS, &status))
                dualNow = (status & RETRO_VIDEO_VIEWS_STATUS_PRESENTS) != 0;
            retro_variable dv { "fulldex_host_displays", nullptr };
            if (g_env(RETRO_ENVIRONMENT_GET_VARIABLE, &dv) && dv.value)
            {
                if (std::strcmp(dv.value, "2") == 0) dualNow = true;
                else if (std::strcmp(dv.value, "1") == 0 && !status) dualNow = false;
            }
            g_cfg.hostDualDisplay = dualNow;

            retro_variable tv { "fulldex_host_theme", nullptr };
            if (g_env(RETRO_ENVIRONMENT_GET_VARIABLE, &tv) && tv.value && *tv.value)
                g_cfg.hostTheme = tv.value;

            if (g_cfg.EffectiveDualScreen() != prevDual || g_cfg.EffectiveTheme() != prevTheme)
                g_runner->ApplyConfig(g_cfg);
        }
    }

    bool fastForwarding = false;
    if (g_env)
        g_env(RETRO_ENVIRONMENT_GET_FASTFORWARDING, &fastForwarding);

    const FullDexCore::InputSnapshot input = PollInputs();
    FullDexCore::OutputFrame frame;
    g_runner->RunFrame(input, g_cfg, frame, g_audioBatch, fastForwarding);

    UpdateGeometryIfChanged(frame);
    PublishVideoViews(frame);

    if (g_video && frame.pixels && frame.width > 0 && frame.height > 0)
        g_video(frame.pixels, frame.width, frame.height, frame.pitchBytes);
}

RETRO_API size_t retro_serialize_size(void)
{
    return g_runner ? g_runner->SerializeSize() : 0;
}

RETRO_API bool retro_serialize(void* data, size_t size)
{
    return g_runner ? g_runner->Serialize(data, size) : false;
}

RETRO_API bool retro_unserialize(const void* data, size_t size)
{
    return g_runner ? g_runner->Unserialize(data, size) : false;
}

RETRO_API void retro_cheat_reset(void)
{
    if (g_runner) g_runner->CheatReset();
}

RETRO_API void retro_cheat_set(unsigned index, bool enabled, const char* code)
{
    if (g_runner) g_runner->CheatSet(index, enabled, code);
}

RETRO_API unsigned retro_get_region(void)
{
    return RETRO_REGION_NTSC;
}

RETRO_API void* retro_get_memory_data(unsigned id)
{
    return g_runner ? g_runner->GetMemoryData(id) : nullptr;
}

RETRO_API size_t retro_get_memory_size(unsigned id)
{
    return g_runner ? g_runner->GetMemorySize(id) : 0;
}

} // extern "C"
