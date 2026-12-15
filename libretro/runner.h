// SPDX-FileCopyrightText: Copyright 2026 EmuDEN contributors & FullDex contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

#include "libretro.h"
#include "fulldex_options.h"

namespace FullDexCore
{

struct InputSnapshot
{
    uint32_t joypadMask = 0; // bits 0..15 matching RETRO_DEVICE_ID_JOYPAD_*
    float rightStickX = 0.0f;
    float rightStickY = 0.0f;
    float leftStickX = 0.0f;
    float leftStickY = 0.0f;
    bool pointerPressed = false;
    int16_t pointerX = 0; // -0x7FFF..0x7FFF
    int16_t pointerY = 0;
};

struct OutputFrame
{
    const uint32_t* pixels = nullptr; // XRGB8888
    unsigned width = 0;
    unsigned height = 0;
    size_t pitchBytes = 0;
    float aspectRatio = 16.0f / 9.0f;
    // Dual-screen views (when numViews == 2, top & bottom screen rects inside pixels)
    unsigned numViews = 0;
    retro_video_view views[2] = {};
};

class IRunner
{
public:
    virtual ~IRunner() = default;

    virtual bool Load(const uint8_t* romData, size_t romSize, const char* romPath,
                      const Config& cfg, retro_environment_t env) = 0;
    virtual void Unload() = 0;
    virtual void Reset() = 0;
    virtual void ApplyConfig(const Config& cfg) = 0;

    virtual void RunFrame(const InputSnapshot& input, const Config& cfg,
                          OutputFrame& outFrame,
                          retro_audio_sample_batch_t audioCb,
                          bool fastForwarding) = 0;

    virtual void GetAvInfo(retro_system_av_info& info, const Config& cfg) const = 0;
    virtual size_t SerializeSize() const = 0;
    virtual bool Serialize(void* data, size_t size) const = 0;
    virtual bool Unserialize(const void* data, size_t size) = 0;

    virtual void* GetMemoryData(unsigned id) = 0;
    virtual size_t GetMemorySize(unsigned id) = 0;

    virtual void CheatReset() {}
    virtual void CheatSet(unsigned, bool, const char*) {}
};

} // namespace FullDexCore
