// SPDX-FileCopyrightText: Copyright 2026 EmuDEN contributors & FullDex contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// FullDex Nintendo DS libretro runner:
//   - Wraps melonDS core (BIOS-free via FreeBIOS, optional JIT, 60 FPS 3D interpolation,
//     multi-threaded software GPU3D_Wide widescreen renderer).
//   - Embedded ROM-free function tables (BW2, BW1, Platinum, Diamond, Pearl, regional)
//     and portable SoulSilver/HeartGold overlay watch tables.
//   - Automatic 1-screen widescreen merged composition vs 2-screen stacked top+bottom
//     output via RETRO_ENVIRONMENT_SET_VIDEO_VIEWS (with interactive touch DS bottom screen
//     or full-surface EmuDEN Companion panel on Display 2).
//   - EmuDEN-styled in-game Nav, Companion, Encounter Counter, Party Strip, and Toasts.
#include "ds_runner.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <map>
#include <mutex>
#include <string>
#include <vector>

#include "NDS.h"
#include "NDSCart.h"
#include "Args.h"
#include "GPU.h"
#include "GPU2D_Soft.h"
#include "GPU3D_Soft.h"
#include "GPU3D_Wide.h"
#include "SPU.h"
#include "RTC.h"
#include "Savestate.h"
#include "AREngine.h"

#include "host.h"
#include "layout.h"
#include "merged.h"
#include "battlewide.h"
#include "belowscreen.h"
#include "bw1.h"
#include "bw2map.h"
#include "platinum.h"
#include "funcwatch.h"
#include "ndsoverlays.h"
#include "gamecode.h"
#include "game_music.h"
#include "hm_anywhere.h"
#include "exclusives.h"
#include "trade_evolutions.h"
#include "ds_zoom.h"
#include "pokedaisy_actions.h"
#include "emuden_ui.h"
#include "sm_buttons_art.h"
#include "gen5strip.h"
#include "companion_types.h"
#include "companion_data.h"
#include "companion_rom.h"
#include "companion_battle.h"
#include "companion_guides.h"
#include "recomp_rt.h"
#include "recomp_api.h"

#include "embedded_funcs.h"
#include "portable_images.h"

namespace FullDexCore
{

namespace
{

constexpr double kDsAudioRate = 32823.6328125;
constexpr double kDsFps = 59.8261;

class DsRunner;
DsRunner* g_activeDsRunner = nullptr;
std::mutex g_dsSaveMutex;

inline void SyncRtcLocal(melonDS::NDS& nds)
{
    const std::time_t now = std::time(nullptr);
    std::tm tmBuf {};
#ifdef _WIN32
    localtime_s(&tmBuf, &now);
#else
    localtime_r(&now, &tmBuf);
#endif
    nds.RTC.SetDateTime(
        tmBuf.tm_year + 1900,
        tmBuf.tm_mon + 1,
        tmBuf.tm_mday,
        tmBuf.tm_hour,
        tmBuf.tm_min,
        tmBuf.tm_sec);
}

// Nearest/bilinear blit of a 256x192 DS screen into an arbitrary XRGB8888 destination rect.
inline void BlitDsScreen(const uint32_t* src, uint32_t* dst, int dstW, int dstH,
                         int rx, int ry, int rw, int rh)
{
    if (!src || !dst || rw <= 0 || rh <= 0) return;
    for (int y = 0; y < rh; ++y)
    {
        const int dy = ry + y;
        if (dy < 0 || dy >= dstH) continue;
        const int sy = y * 192 / rh;
        const uint32_t* srow = src + sy * 256;
        uint32_t* drow = dst + static_cast<size_t>(dy) * dstW;
        for (int x = 0; x < rw; ++x)
        {
            const int dx = rx + x;
            if (dx < 0 || dx >= dstW) continue;
            const int sx = x * 256 / rw;
            drow[dx] = srow[sx] | 0xFF000000u;
        }
    }
}

inline void ApplyScreenEffectCpu(uint32_t* pixels, int w, int h, int mode)
{
    if (mode <= 0 || !pixels || w <= 0 || h <= 0) return;
    // mode 1 = LCD grid, mode 2 = CRT scanlines
    for (int y = 0; y < h; ++y)
    {
        uint32_t* row = pixels + static_cast<size_t>(y) * w;
        const bool yLine = (y % 3 == 2);
        for (int x = 0; x < w; ++x)
        {
            const uint32_t a = (mode == 1)
                ? ((yLine || (x % 3 == 2)) ? 0x28u : 0u)
                : (yLine ? 0x50u : 0u);
            if (!a) continue;
            const uint32_t inv = 255 - a;
            const uint32_t dp = row[x];
            const uint32_t r = (((dp >> 16) & 0xFF) * inv) >> 8;
            const uint32_t g = (((dp >> 8) & 0xFF) * inv) >> 8;
            const uint32_t b = ((dp & 0xFF) * inv) >> 8;
            row[x] = 0xFF000000u | (r << 16) | (g << 8) | b;
        }
    }
}

inline bool ScreenBlank(const uint32_t* px)
{
    if (!px) return true;
    const uint32_t first = px[0] & 0xFFFFFFu;
    for (int y = 8; y < 184; y += 12)
        for (int x = 8; x < 248; x += 16)
            if ((px[y * 256 + x] & 0xFFFFFFu) != first) return false;
    return true;
}

class DsRunner final : public IRunner
{
public:
    DsRunner() = default;
    ~DsRunner() override { Unload(); }

    void OnSaveDirty(const uint8_t* data, uint32_t len)
    {
        if (!data || !len) return;
        std::lock_guard<std::mutex> lk(g_dsSaveMutex);
        if (sram_.size() < len) sram_.resize(len, 0xFF);
        std::memcpy(sram_.data(), data, len);
        sramSeeded_ = true;
    }

    bool Load(const uint8_t* romData, size_t romSize, const char* romPath,
              const Config& cfg, retro_environment_t env) override
    {
        Unload();
        env_ = env;
        romPath_ = romPath ? romPath : "";

        if (!romData || romSize < 0x200)
            return false;

        rom_.assign(romData, romData + romSize);
        gameCode_.assign(reinterpret_cast<const char*>(rom_.data() + 0x0C), 4);
        romRev_ = rom_[0x1E];

        // Optional Trade Evolutions ROM patch (in-memory only, never modifies file on disk)
        if (cfg.tradeEvos)
        {
            std::string log;
            const int patched = TradeEvolutions::PatchNds(rom_, log);
            if (patched > 0)
                toast_.Show("Trade evolutions enabled (" + std::to_string(patched) + " patched)", 180);
        }

        // Build melonDS console (BIOS-free via built-in FreeBIOS)
        const bool largeRam = cfg.bw2WideMap && Bw2Map::WantsLargeRAM(rom_);
        melonDS::NDSCart::NDSCartArgs cartArgs;
        auto cart = melonDS::NDSCart::ParseROM(rom_.data(), static_cast<melonDS::u32>(rom_.size()),
                                               nullptr, std::move(cartArgs));
        if (!cart)
            return false;

        melonDS::NDSArgs ndsArgs;
#ifdef JIT_ENABLED
        if (cfg.jit)
        {
            melonDS::JITArgs jit;
            ndsArgs.JIT = jit;
        }
        else
        {
            ndsArgs.JIT = std::nullopt;
        }
#else
        ndsArgs.JIT = std::nullopt;
#endif

        nds_ = std::make_unique<melonDS::NDS>(std::move(ndsArgs));
        nds_->SetNDSCart(std::move(cart));
        nds_->LargeMainRAM = largeRam;
        nds_->Reset();
        nds_->SetupDirectBoot("game.nds");
        SyncRtcLocal(*nds_);
        nds_->Start();

        // Threaded software 3D renderer for crisp DS-res 3D alongside CPU emulation
        if (auto* soft = dynamic_cast<melonDS::SoftRenderer*>(&nds_->GPU.GetRenderer3D()))
            soft->SetThreaded(true, nds_->GPU);

        // Prepare SRAM mirror exposed to RETRO_MEMORY_SAVE_RAM
        {
            std::lock_guard<std::mutex> lk(g_dsSaveMutex);
            const melonDS::u32 slen = nds_->GetNDSSaveLength();
            if (slen > 0)
            {
                sram_.resize(slen, 0xFF);
                if (const melonDS::u8* cur = nds_->GetNDSSave())
                    std::memcpy(sram_.data(), cur, slen);
                sramInitialSnapshot_ = sram_;
            }
            sramSeeded_ = false;
            g_activeDsRunner = this;
        }

        // Initialize watch/hook subsystems completely from in-memory tables + ROM
        SetupGameHooks(cfg);

        // Load read-only Companion metadata from the player's ROM
        profile_ = Companion::ProfileFor(gameCode_, romRev_);
        if (profile_.supported)
        {
            meta_.Load(rom_, gameCode_, profile_);
            if (meta_.engine.on)
                Companion::UseHgEngineSave(profile_, static_cast<int>(meta_.species.size()));
            dsGuides_ = meta_.Guide(BaseGameCode(gameCode_));
        }

        // Setup PokeDaisy DS actions (Open PC, etc.)
        actions_ = std::make_unique<PokeDsActions>(nds_.get(), gameCode_, romRev_);

        // Expose DS Main RAM to libretro memory maps
        if (env_)
        {
            retro_memory_descriptor desc {};
            desc.flags = RETRO_MEMDESC_SYSTEM_RAM;
            desc.ptr = nds_->MainRAM;
            desc.start = 0x02000000;
            desc.len = nds_->MainRAMMask + 1;
            desc.addrspace = "MAIN";
            retro_memory_map map {};
            map.descriptors = &desc;
            map.num_descriptors = 1;
            env_(RETRO_ENVIRONMENT_SET_MEMORY_MAPS, &map);
        }

        ApplyConfig(cfg);
        frame_ = 0;
        inBattlePrev_ = false;
        wasRepelActive_ = false;
        nav_.open = false;
        nav_.sel = 0;
        nav_.count = 0;
        companionView_.open = false;
        dualShowCompanion_ = false;
        return true;
    }

    void Unload() override
    {
        melonDS::WideWait();
        melonDS::WideShutdown();
        melonDS::SsrWatch = {};
        if (nds_ && melonDS::Wide.Owner == &nds_->GPU.GPU3D)
            melonDS::Wide.Owner = nullptr;
        rc_reset();
        pk_nds_call_reset();
        {
            std::lock_guard<std::mutex> lk(g_dsSaveMutex);
            if (g_activeDsRunner == this) g_activeDsRunner = nullptr;
        }
        actions_.reset();
        nds_.reset();
        rom_.clear();
        sram_.clear();
        sramInitialSnapshot_.clear();
        outPixels_.clear();
        overlayCanvas_ = Canvas{};
        dsGuides_.clear();
        funcWatchOn_ = false;
        portableWatchOn_ = false;
    }

    void Reset() override
    {
        if (!nds_) return;
        melonDS::WideWait();
        nds_->Reset();
        nds_->SetupDirectBoot("game.nds");
        SyncRtcLocal(*nds_);
        nds_->Start();
        rc_reset();
        pk_nds_call_reset();
        zoom_.Reset();
        frame_ = 0;
        toast_.Show("Game reset", 120);
    }

    void ApplyConfig(const Config& cfg) override
    {
        if (!nds_) return;
        nds_->GPU.GPU3D.InterpolationEnabled = cfg.fps60;
        gameMusic_.Music = cfg.musicVol;
        gameMusic_.Effects = cfg.sfxVol;
        hmAnywhere_.on = cfg.hmAnywhere;
        exclusives_.on = cfg.bothVersions && exclusives_.Supported();
        bw1_.battleButtons = cfg.battleButtons;
        bw2Map_.tall = cfg.zoom;
        nav_.counterShown = cfg.encountersHud;
        if (!cfg.zoom) zoom_.Reset();
    }

    void GetAvInfo(retro_system_av_info& info, const Config& cfg) const override
    {
        int w = 0, h = 0;
        float aspect = 16.0f / 9.0f;
        ComputeDimensions(cfg, w, h, aspect);

        info = {};
        info.geometry.base_width = static_cast<unsigned>(w);
        info.geometry.base_height = static_cast<unsigned>(h);
        info.geometry.max_width = 2560;
        info.geometry.max_height = 2160;
        info.geometry.aspect_ratio = aspect;
        info.timing.fps = kDsFps;
        info.timing.sample_rate = kDsAudioRate;
    }

    void RunFrame(const InputSnapshot& input, const Config& cfg,
                  OutputFrame& outFrame,
                  retro_audio_sample_batch_t audioCb,
                  bool fastForwarding) override
    {
        if (!nds_) return;

        // If the frontend wrote saved SRAM into our RETRO_MEMORY_SAVE_RAM buffer right after load,
        // push it into the DS cartridge once before emulating.
        if (!sramSeeded_ && !sram_.empty() && sram_ != sramInitialSnapshot_)
        {
            nds_->SetNDSSave(sram_.data(), static_cast<melonDS::u32>(sram_.size()));
            sramSeeded_ = true;
        }

        ++frame_;
        const float timeSec = static_cast<float>(frame_) / 60.0f;
        const bool dualMode = cfg.EffectiveDualScreen();
        const EmuDenUi::Theme theme = EmuDenUi::ThemeNamed(cfg.EffectiveTheme());

        // Edge-detect controller buttons
        const uint32_t curMask = input.joypadMask;
        const uint32_t pressed = curMask & ~prevJoyMask_;
        prevJoyMask_ = curMask;
        auto edge = [&](unsigned id) { return (pressed & (1u << id)) != 0; };
        auto held = [&](unsigned id) { return (curMask & (1u << id)) != 0; };

        const bool pointerEdge = input.pointerPressed && !prevPointerPressed_;
        prevPointerPressed_ = input.pointerPressed;

        // Compute output geometry for this frame
        int outW = 0, outH = 0;
        float outAspect = 16.0f / 9.0f;
        ComputeDimensions(cfg, outW, outH, outAspect);
        const int topH = dualMode ? (outH / 2) : outH;
        const int botH = dualMode ? (outH - topH) : 0;
        const float viewAspect = dualMode ? (static_cast<float>(outW) / static_cast<float>(topH)) : outAspect;
        const float viewWidth = 192.0f * viewAspect;

        // Map pointer (-0x7FFF..0x7FFF) into framebuffer pixels
        int ptrX = -1, ptrY = -1;
        if (input.pointerPressed)
        {
            ptrX = std::clamp(static_cast<int>((static_cast<int32_t>(input.pointerX) + 0x7FFF) * outW / 0xFFFE), 0, outW - 1);
            ptrY = std::clamp(static_cast<int>((static_cast<int32_t>(input.pointerY) + 0x7FFF) * outH / 0xFFFE), 0, outH - 1);
        }

        // L3 toggles EmuDEN FullDex Nav (unless navStyle == 2 Off)
        if (cfg.navStyle != 2 && edge(RETRO_DEVICE_ID_JOYPAD_L3))
        {
            if (companionView_.open && !dualMode)
            {
                companionView_.open = false;
            }
            else
            {
                nav_.open = !nav_.open;
                nav_.repelAsk = false;
            }
        }
        // R3 cycles zoom level (when zoom enabled) or toggles Companion on 2nd screen in dual mode when L held
        if (edge(RETRO_DEVICE_ID_JOYPAD_R3))
        {
            if (dualMode && held(RETRO_DEVICE_ID_JOYPAD_L))
            {
                dualShowCompanion_ = !dualShowCompanion_;
                toast_.Show(dualShowCompanion_ ? "Bottom screen: EmuDEN Companion" : "Bottom screen: Nintendo DS Touch", 120);
            }
            else if (cfg.zoom)
            {
                const int lvl = zoom_.Cycle();
                char zbuf[48];
                std::snprintf(zbuf, sizeof(zbuf), "Camera zoom: %.1fx", zoom_.Factor(lvl));
                toast_.Show(zbuf, 90);
            }
        }

        // Handle UI navigation input (Nav or 1-screen Companion)
        bool swallowGamePad = false;
        bool pointerConsumedByUi = false;

        if (nav_.open)
        {
            swallowGamePad = true;
            if (edge(RETRO_DEVICE_ID_JOYPAD_UP))    nav_.sel = (nav_.sel + FdNav::APPS - 3) % FdNav::APPS;
            if (edge(RETRO_DEVICE_ID_JOYPAD_DOWN))  nav_.sel = (nav_.sel + 3) % FdNav::APPS;
            if (edge(RETRO_DEVICE_ID_JOYPAD_LEFT))  nav_.sel = (nav_.sel + FdNav::APPS - 1) % FdNav::APPS;
            if (edge(RETRO_DEVICE_ID_JOYPAD_RIGHT)) nav_.sel = (nav_.sel + 1) % FdNav::APPS;
            if (edge(RETRO_DEVICE_ID_JOYPAD_B))     nav_.open = false;
            if (edge(RETRO_DEVICE_ID_JOYPAD_A))
                ActivateNavApp(nav_.sel, cfg, dualMode);

            if (pointerEdge && ptrX >= 0 && ptrY >= 0)
            {
                const int navH = dualMode ? topH : outH;
                const EmuDenUi::NavGeo g = EmuDenUi::LayoutNav(outW, navH, cfg.navStyle);
                const int hit = EmuDenUi::HitNav(g, ptrX, ptrY);
                if (hit >= 0)
                {
                    nav_.sel = hit;
                    ActivateNavApp(hit, cfg, dualMode);
                }
                else if (hit == -1)
                {
                    nav_.open = false;
                }
                pointerConsumedByUi = true;
            }
        }
        else if (companionView_.open && !dualMode)
        {
            swallowGamePad = true;
            companionView_.OnPad(
                edge(RETRO_DEVICE_ID_JOYPAD_UP),
                edge(RETRO_DEVICE_ID_JOYPAD_DOWN),
                edge(RETRO_DEVICE_ID_JOYPAD_LEFT),
                edge(RETRO_DEVICE_ID_JOYPAD_RIGHT),
                edge(RETRO_DEVICE_ID_JOYPAD_L),
                edge(RETRO_DEVICE_ID_JOYPAD_R),
                edge(RETRO_DEVICE_ID_JOYPAD_A),
                edge(RETRO_DEVICE_ID_JOYPAD_B),
                companionData_);
            if (pointerEdge && ptrX >= 0 && ptrY >= 0)
            {
                if (!companionView_.OnTouch(ptrX, ptrY, companionData_))
                    companionView_.open = false;
                pointerConsumedByUi = true;
            }
        }
        else if (dualMode && dualShowCompanion_ && pointerEdge && ptrY >= topH)
        {
            // Direct touch interaction on Display 2 when Companion is active on Display 2!
            companionView_.OnTouch(ptrX, ptrY - topH, companionData_);
            pointerConsumedByUi = true;
        }

        // Build DS key mask (melonDS uses active-low 12-bit mask)
        uint32_t dsKeys = 0;
        if (!swallowGamePad)
        {
            if (held(RETRO_DEVICE_ID_JOYPAD_A))      dsKeys |= (1u << 0);
            if (held(RETRO_DEVICE_ID_JOYPAD_B))      dsKeys |= (1u << 1);
            if (held(RETRO_DEVICE_ID_JOYPAD_SELECT)) dsKeys |= (1u << 2);
            if (held(RETRO_DEVICE_ID_JOYPAD_START))  dsKeys |= (1u << 3);
            if (held(RETRO_DEVICE_ID_JOYPAD_RIGHT) || input.leftStickX > 0.4f)  dsKeys |= (1u << 4);
            if (held(RETRO_DEVICE_ID_JOYPAD_LEFT)  || input.leftStickX < -0.4f) dsKeys |= (1u << 5);
            if (held(RETRO_DEVICE_ID_JOYPAD_UP)    || input.leftStickY < -0.4f) dsKeys |= (1u << 6);
            if (held(RETRO_DEVICE_ID_JOYPAD_DOWN)  || input.leftStickY > 0.4f)  dsKeys |= (1u << 7);
            if (held(RETRO_DEVICE_ID_JOYPAD_R))      dsKeys |= (1u << 8);
            if (held(RETRO_DEVICE_ID_JOYPAD_L))      dsKeys |= (1u << 9);
            if (held(RETRO_DEVICE_ID_JOYPAD_X))      dsKeys |= (1u << 10);
            if (held(RETRO_DEVICE_ID_JOYPAD_Y))      dsKeys |= (1u << 11);
        }

        // L+R blows into the DS microphone whenever the game opens it
        FulldexMic::blow = FulldexMic::open && ((dsKeys & ((1u << 8) | (1u << 9))) == ((1u << 8) | (1u << 9)));

        // Map pointer touch into DS touchscreen [0..255, 0..191]
        bool dsTouching = false;
        int dsTouchX = 0, dsTouchY = 0;
        const int dsBotDrawW = std::min(outW, botH * 4 / 3);
        const int dsBotDrawX = (outW - dsBotDrawW) / 2;
        if (input.pointerPressed && !pointerConsumedByUi && ptrX >= 0 && ptrY >= 0)
        {
            if (dualMode)
            {
                if (!dualShowCompanion_ && ptrY >= topH)
                {
                    dsTouchX = std::clamp((ptrX - dsBotDrawX) * 256 / std::max(1, dsBotDrawW), 0, 255);
                    dsTouchY = std::clamp((ptrY - topH) * 192 / std::max(1, botH), 0, 191);
                    dsTouching = true;
                }
            }
            else if (cfg.displayMode == DisplayMode::SideBySide ||
                     cfg.displayMode == DisplayMode::Hybrid)
            {
                SDL_Rect rects[2] = {};
                Layout lay;
                lay.mode = (cfg.displayMode == DisplayMode::SideBySide) ? LayoutMode::Side : LayoutMode::Hybrid;
                LayoutRects(lay, outW, outH, rects);
                if (LayoutTouch(lay, rects, ptrX, ptrY, dsTouchX, dsTouchY))
                    dsTouching = true;
            }
            else if (!lastScene_.items.empty())
            {
                const MergedView mv = MergedMakeView(outW, outH);
                const float bx = (ptrX - mv.originX) / mv.unit;
                const float by = (ptrY - mv.originY) / mv.unit;
                if (MergedTouch(lastScene_, bx, by, dsTouchX, dsTouchY))
                    dsTouching = true;
            }
        }

        nds_->SetKeyMask(~dsKeys & 0xFFFu);
        if (dsTouching)
            nds_->TouchScreen(static_cast<melonDS::u16>(dsTouchX), static_cast<melonDS::u16>(dsTouchY));
        else
            nds_->ReleaseScreen();

        // Configure widescreen 3D state BEFORE stepping melonDS
        const bool wantWide3d = cfg.wide3d && viewWidth > 256.5f &&
                                (dualMode || cfg.displayMode == DisplayMode::Auto ||
                                 cfg.displayMode == DisplayMode::SingleWide ||
                                 cfg.displayMode == DisplayMode::TopOnly);
        if (wantWide3d)
        {
            const bool walking = (dsKeys & ((1u << 4) | (1u << 5) | (1u << 6) | (1u << 7))) != 0;
            const bool closeCam = !cfg.zoom || inBattlePrev_;
            zoom_.Update(closeCam, input.rightStickX, input.rightStickY, walking, 1.0f / 60.0f);

            melonDS::Wide.Owner = &nds_->GPU.GPU3D;
            melonDS::Wide.Width = outW;
            melonDS::Wide.Height = topH;
            melonDS::Wide.ViewWidth = viewWidth;
            melonDS::Wide.Zoom = cfg.zoom ? zoom_.zoom : 1.0f;
            melonDS::Wide.LookX = cfg.zoom ? zoom_.lookX : 0.0f;
            melonDS::Wide.LookY = cfg.zoom ? zoom_.lookY : 0.0f;
            melonDS::Wide.ExtendEdges = profile_.gen5;
        }
        else
        {
            melonDS::Wide.Owner = nullptr;
        }

        nds_->GPU.GPU3D.InterpolationEnabled = cfg.fps60 && !fastForwarding;

        // Advance function watch / portable runtime frame counters & run 1 DS frame
        rc_frame = frame_;
        if (funcWatchOn_) funcWatch_.NextFrame();
        nds_->RunFrame();

        // Post-frame game hooks
        hmAnywhere_.DoFrame(*nds_);
        exclusives_.DoFrame();
        gameMusic_.Apply();
        if (actions_) actions_->Frame();

        // Audio output (32823.63 Hz stereo S16)
        int16_t audioBuf[2048 * 2];
        const int numSamples = nds_->SPU.ReadOutput(audioBuf, 2048);
        if (audioCb && numSamples > 0)
        {
            if (fastForwarding && cfg.ffMute)
                std::memset(audioBuf, 0, static_cast<size_t>(numSamples) * 2 * sizeof(int16_t));
            audioCb(audioBuf, static_cast<size_t>(numSamples));
        }

        // Refresh live Companion snapshot & HUD info periodically (every 15 frames or when Companion visible)
        const bool needCompanion = (frame_ % 15 == 0) ||
                                   companionView_.open ||
                                   (dualMode && dualShowCompanion_) ||
                                   cfg.partyHud || cfg.encountersHud || cfg.repelPrompt;
        if (profile_.supported && needCompanion)
            RefreshCompanion(cfg);

        // Fetch DS framebuffers & per-pixel layer flags
        const bool swappedScreens = (nds_->PowerControl9 & (1u << 15)) == 0;
        const int topUnit = swappedScreens ? 1 : 0;
        const uint32_t* topPx = nds_->GPU.Framebuffer[nds_->GPU.FrontBuffer][0].get();
        const uint32_t* botPx = nds_->GPU.Framebuffer[nds_->GPU.FrontBuffer][1].get();
        auto& renderer2d = static_cast<melonDS::GPU2D::SoftRenderer&>(nds_->GPU.GetRenderer2D());
        SmButtonsArt::Ensure(0);

        ScreenImage screenImages[7] = {
            { topPx, renderer2d.LayerFlags[topUnit], renderer2d.EdgeColour[topUnit], renderer2d.EdgeBlend[topUnit], renderer2d.EdgeFlat[topUnit] },
            { botPx, renderer2d.LayerFlags[1 - topUnit], renderer2d.EdgeColour[1 - topUnit], renderer2d.EdgeBlend[1 - topUnit], renderer2d.EdgeFlat[1 - topUnit] },
            { nullptr, nullptr },
            { nullptr, nullptr },
            { nullptr, nullptr },
            { nullptr, nullptr },
            { SmButtonsArt::Pixels(), nullptr },
        };

        // Compose output framebuffer
        outPixels_.resize(static_cast<size_t>(outW) * static_cast<size_t>(outH));
        overlayCanvas_.Resize(outW, outH);
        overlayCanvas_.Clear();

        if (dualMode)
        {
            RenderDualStacked(cfg, screenImages, topUnit, outW, topH, botH, viewWidth, theme, timeSec);
        }
        else if (cfg.displayMode == DisplayMode::SideBySide ||
                 cfg.displayMode == DisplayMode::Hybrid)
        {
            std::fill(outPixels_.begin(), outPixels_.end(), 0xFF000000u);
            Layout lay;
            lay.mode = (cfg.displayMode == DisplayMode::SideBySide) ? LayoutMode::Side : LayoutMode::Hybrid;
            SDL_Rect rects[2] = {};
            LayoutRects(lay, outW, outH, rects);
            const int first = LayoutDrawFirst(lay);
            for (int pass = 0; pass < 2; ++pass)
            {
                const int idx = (pass == 0) ? first : (1 - first);
                const uint32_t* src = (idx == 0) ? topPx : botPx;
                BlitDsScreen(src, outPixels_.data(), outW, outH,
                             rects[idx].x, rects[idx].y, rects[idx].w, rects[idx].h);
            }
        }
        else
        {
            RenderSingleWide(cfg, screenImages, topUnit, outW, outH, viewWidth);
        }

        // Optional LCD / CRT screen effect beneath UI overlays
        if (cfg.screenFilter > 0)
            ApplyScreenEffectCpu(outPixels_.data(), outW, outH, cfg.screenFilter);

        // Draw EmuDEN HUD overlays onto overlayCanvas_
        toast_.Tick();
        if (!dualMode)
        {
            if (cfg.encountersHud || nav_.counterShown)
                EmuDenUi::DrawEncounterPill(overlayCanvas_, nav_.count, theme);
            if (cfg.partyHud && !hudParty_.empty() && !companionView_.open)
                EmuDenUi::DrawPartyStrip(overlayCanvas_, hudParty_, theme);
            if (companionView_.open)
                companionView_.Draw(overlayCanvas_, companionData_, theme, false, timeSec);
            if (nav_.open)
            {
                const auto geo = EmuDenUi::LayoutNav(outW, outH, cfg.navStyle);
                bool dim[FdNav::APPS] = {};
                std::string labels[FdNav::APPS];
                if (nav_.resetAsk && frame_ - nav_.resetAsk < 180) labels[FdNav::RESET] = "Confirm?";
                EmuDenUi::DrawNav(overlayCanvas_, geo, nav_, dim, labels,
                                  "A Select  \xC2\xB7  B Close  \xC2\xB7  L3 Toggle", cfg.navStyle, theme, timeSec);
            }
            toast_.Draw(overlayCanvas_, theme);
            EmuDenUi::CompositeCanvas(outPixels_.data(), outW, outH, outW, overlayCanvas_);
        }
        else
        {
            // In dual-screen mode, HUD pills / Nav / Toasts render cleanly on Display 1 (top half)
            Canvas topOverlay;
            topOverlay.Resize(outW, topH);
            topOverlay.Clear();
            if (cfg.encountersHud || nav_.counterShown)
                EmuDenUi::DrawEncounterPill(topOverlay, nav_.count, theme);
            if (cfg.partyHud && !hudParty_.empty())
                EmuDenUi::DrawPartyStrip(topOverlay, hudParty_, theme);
            if (nav_.open)
            {
                const auto geo = EmuDenUi::LayoutNav(outW, topH, cfg.navStyle);
                bool dim[FdNav::APPS] = {};
                std::string labels[FdNav::APPS];
                if (nav_.resetAsk && frame_ - nav_.resetAsk < 180) labels[FdNav::RESET] = "Confirm?";
                EmuDenUi::DrawNav(topOverlay, geo, nav_, dim, labels,
                                  "A Select  \xC2\xB7  B Close  \xC2\xB7  L3 Toggle", cfg.navStyle, theme, timeSec);
            }
            toast_.Draw(topOverlay, theme);
            EmuDenUi::CompositeCanvas(outPixels_.data(), outW, outH, outW, topOverlay, 0, 0);
        }

        // Populate OutputFrame (and dual-screen video views when in DualStacked mode)
        outFrame.pixels = outPixels_.data();
        outFrame.width = static_cast<unsigned>(outW);
        outFrame.height = static_cast<unsigned>(outH);
        outFrame.pitchBytes = static_cast<size_t>(outW) * sizeof(uint32_t);
        outFrame.aspectRatio = outAspect;

        if (dualMode)
        {
            outFrame.numViews = 2;
            outFrame.views[0] = { 0, 0, static_cast<unsigned>(outW), static_cast<unsigned>(topH),
                                  0, RETRO_VIDEO_VIEW_EYE_NONE,
                                  static_cast<float>(outW) / static_cast<float>(topH) };
            if (dualShowCompanion_)
            {
                outFrame.views[1] = { 0, static_cast<unsigned>(topH), static_cast<unsigned>(outW), static_cast<unsigned>(botH),
                                      1, RETRO_VIDEO_VIEW_EYE_NONE,
                                      static_cast<float>(outW) / static_cast<float>(botH) };
            }
            else
            {
                outFrame.views[1] = { static_cast<unsigned>(dsBotDrawX), static_cast<unsigned>(topH),
                                      static_cast<unsigned>(dsBotDrawW), static_cast<unsigned>(botH),
                                      1, RETRO_VIDEO_VIEW_EYE_NONE, 4.0f / 3.0f };
            }
        }
        else
        {
            outFrame.numViews = 0;
        }
    }

    size_t SerializeSize() const override
    {
        return melonDS::Savestate::DEFAULT_SIZE;
    }

    bool Serialize(void* data, size_t size) const override
    {
        if (!nds_ || !data || size < 1024) return false;
        melonDS::WideWait();
        melonDS::Savestate state(data, static_cast<melonDS::u32>(size), true);
        if (state.Error || !nds_->DoSavestate(&state) || state.Error)
            return false;
        state.Finish();
        if (state.Error) return false;
        const size_t used = state.Length();
        if (used < size)
            std::memset(static_cast<uint8_t*>(data) + used, 0, size - used);
        return true;
    }

    bool Unserialize(const void* data, size_t size) override
    {
        if (!nds_ || !data || size < 16) return false;
        melonDS::WideWait();
        melonDS::u32 storedLen = 0;
        std::memcpy(&storedLen, static_cast<const uint8_t*>(data) + 8, sizeof(storedLen));
        const melonDS::u32 passLen = (storedLen >= 16 && storedLen <= size)
                                         ? storedLen
                                         : static_cast<melonDS::u32>(size);
        melonDS::Savestate state(const_cast<void*>(data), passLen, false);
        if (state.Error || !nds_->DoSavestate(&state) || state.Error)
            return false;
        rc_reset();
        pk_nds_call_reset();
        SyncRtcLocal(*nds_);
        return true;
    }

    void* GetMemoryData(unsigned id) override
    {
        if (id == RETRO_MEMORY_SAVE_RAM && !sram_.empty())
            return sram_.data();
        if (id == RETRO_MEMORY_SYSTEM_RAM && nds_)
            return nds_->MainRAM;
        return nullptr;
    }

    size_t GetMemorySize(unsigned id) override
    {
        if (id == RETRO_MEMORY_SAVE_RAM)
            return sram_.size();
        if (id == RETRO_MEMORY_SYSTEM_RAM && nds_)
            return nds_->MainRAMMask + 1;
        return 0;
    }

    void CheatReset() override
    {
        cheats_.clear();
        SyncCheatsToCore();
    }

    void CheatSet(unsigned index, bool enabled, const char* code) override
    {
        if (index >= cheats_.size()) cheats_.resize(index + 1);
        cheats_[index].enabled = enabled;
        cheats_[index].words.clear();
        if (code)
        {
            std::string hex;
            for (const char* p = code; *p; ++p)
            {
                const unsigned char ch = static_cast<unsigned char>(*p);
                if ((ch >= '0' && ch <= '9') || (ch >= 'a' && ch <= 'f') || (ch >= 'A' && ch <= 'F'))
                {
                    hex.push_back(static_cast<char>(ch));
                    if (hex.size() == 8)
                    {
                        cheats_[index].words.push_back(static_cast<melonDS::u32>(std::strtoul(hex.c_str(), nullptr, 16)));
                        hex.clear();
                    }
                }
            }
        }
        SyncCheatsToCore();
    }

private:
    struct CheatEntry
    {
        bool enabled = false;
        std::vector<melonDS::u32> words;
    };

    void SyncCheatsToCore()
    {
        if (!nds_) return;
        nds_->AREngine.Cheats.clear();
        for (const auto& c : cheats_)
        {
            if (!c.enabled || c.words.size() < 2 || (c.words.size() & 1u)) continue;
            melonDS::ARCode ar;
            ar.Enabled = true;
            ar.Code = c.words;
            nds_->AREngine.Cheats.push_back(std::move(ar));
        }
    }

    void SetupGameHooks(const Config& cfg)
    {
        funcWatchOn_ = false;
        portableWatchOn_ = false;
        watchedBw2_ = {};

        gameMusic_.Attach(*nds_);
        hmAnywhere_.Init(gameCode_);

        // 1. Check embedded function tables (BW2, BW1, Platinum, Diamond, Pearl, regional)
        size_t tableSize = 0;
        const char* tableText = EmbeddedFuncs::Find(gameCode_.c_str(), &tableSize);
        if (tableText && tableSize > 0)
        {
            if (funcWatch_.LoadFromMemory(tableText, tableSize, rom_.data(), rom_.size(), gameCode_.c_str()))
            {
                std::vector<std::string> names;
                auto findFn = [&](const char* n) {
                    names.emplace_back(n);
                    return funcWatch_.Find(n);
                };

                pt_.InitCode(gameCode_, funcWatch_, names);
                bw1_.InitCode(gameCode_, funcWatch_, names);
                bw2Map_.Init(gameCode_.c_str(), funcWatch_, names, *nds_, cfg.bw2WideMap);
                exclusives_.Init(gameCode_, funcWatch_, names, *nds_);

                watchedBw2_.field = findFn("FieldmapProc_Update");
                watchedBw2_.battle = findFn("BtlvCore_Update");
                watchedBw2_.battleCmd = findFn("BtlvCore_WaitCommandSelect");
                watchedBw2_.battleMove = findFn("BtlvCore_WaitMoveSelect");
                watchedBw2_.battleTarget = findFn("BtlvCore_WaitTargetSelect");
                watchedBw2_.nameEntry = findFn("NameInProc_Main");
                watchedBw2_.bag = findFn("BagProc_Main");
                watchedBw2_.party = findFn("PokeListProc_Main");
                watchedBw2_.box = findFn("Box2Proc_Main");
                watchedBw2_.pokedex = findFn("ZukanProc_Main");
                watchedBw2_.launchMenu = findFn("TitleMenu_Main");

                funcWatch_.Attach(*nds_, names);
                funcWatchOn_ = true;
            }
        }

        // 2. Otherwise check portable SoulSilver/HeartGold overlay watch tables (read from in-memory ROM)
        if (!funcWatchOn_ && rc_num_chunks && rc_portable_knows(gameCode_.c_str()))
        {
            struct MemOverlays
            {
                NdsOverlays ovs;
                std::map<int, std::vector<unsigned char>> imgs;
                const unsigned char* Read(int id, unsigned* size, unsigned* ram)
                {
                    const auto* ov = ovs.Get(static_cast<uint32_t>(id));
                    if (!ov) return nullptr;
                    const unsigned base = PortableOverlayBase(id);
                    *ram = base ? base : ov->ram;
                    if (!base || ov->ram < base)
                    {
                        *ram = ov->ram;
                        *size = static_cast<unsigned>(ov->data.size());
                        return ov->data.data();
                    }
                    if (ov->ram - base > 0x400000) return nullptr;
                    auto& img = imgs[id];
                    img.assign(std::max<size_t>(PortableOverlaySize(id), ov->ram - base + ov->data.size()), 0);
                    std::copy(ov->data.begin(), ov->data.end(), img.begin() + (ov->ram - base));
                    *size = static_cast<unsigned>(img.size());
                    return img.data();
                }
            } memOv;

            if (memOv.ovs.OpenMemory(rom_.data(), rom_.size()))
            {
                if (rc_portable_load(gameCode_.c_str(),
                        [](void* u, int id, unsigned* sz, unsigned* ram) -> const unsigned char* {
                            return static_cast<MemOverlays*>(u)->Read(id, sz, ram);
                        }, &memOv))
                {
                    rc_watch_attach(*nds_);
                    portableWatchOn_ = true;
                    if (!romPath_.empty())
                        exclusives_.Init(romPath_, gameCode_, *nds_);
                }
            }
        }
    }

    void ComputeDimensions(const Config& cfg, int& outW, int& outH, float& outAspect) const
    {
        if (cfg.EffectiveDualScreen())
        {
            // Stacked dual-screen output:
            //   Top half (Display 1): widescreen or HD DS top screen
            //   Bottom half (Display 2): full interactive DS touch screen (or EmuDEN Companion)
            const int baseH = std::clamp(cfg.targetHeight, 192, 720);
            const int singleH = (baseH <= 192) ? 192 : (baseH <= 480 ? 384 : 480);
            const float topAspect = cfg.wide3d ? cfg.EffectiveAspect() : (4.0f / 3.0f);
            outW = (static_cast<int>(std::lround(singleH * topAspect)) + 1) & ~1;
            outH = singleH * 2;
            outAspect = static_cast<float>(outW) / static_cast<float>(outH);
            return;
        }
        if (cfg.displayMode == DisplayMode::SideBySide)
        {
            const int h = (cfg.targetHeight <= 192) ? 192 : (cfg.targetHeight <= 480 ? 384 : 576);
            outW = (h * 512 / 192 + 1) & ~1;
            outH = h;
            outAspect = static_cast<float>(outW) / static_cast<float>(outH);
            return;
        }
        outH = std::clamp(cfg.targetHeight, 192, 1080);
        outAspect = cfg.EffectiveAspect();
        outW = (static_cast<int>(std::lround(outH * outAspect)) + 1) & ~1;
    }

    void BuildWideImage(WideImage& wideImg, int topUnit) const
    {
        wideImg = {};
        if (melonDS::Wide.Owner == &nds_->GPU.GPU3D && melonDS::Wide.Front &&
            melonDS::Wide.FrontW > 0 && melonDS::Wide.FrontH > 0)
        {
            wideImg.pixels = melonDS::Wide.Front;
            wideImg.w = melonDS::Wide.FrontW;
            wideImg.h = melonDS::Wide.FrontH;
            wideImg.serial = melonDS::Wide.FrontSerial;
            const auto& u = topUnit == 0 ? nds_->GPU.GPU2D_A : nds_->GPU.GPU2D_B;
            const int mb = u.MasterBrightness;
            wideImg.fadeMode = (mb >> 14) & 3;
            wideImg.fade = std::min(16, mb & 0x1F);
        }
    }

    bool DetectBattle() const
    {
        if (funcWatchOn_)
        {
            if (pt_.on && funcWatch_.Ran(pt_.battle, 4)) return true;
            if (watchedBw2_.battle >= 0 && funcWatch_.Ran(watchedBw2_.battle, 4)) return true;
        }
        if (portableWatchOn_)
        {
            for (melonDS::u32 i = 0; i < rc_num_sections; ++i)
                if (std::strcmp(rc_sections[i].name, "OVY_12") == 0 &&
                    rc_section_last_frame[i] + 4 >= frame_ && rc_section_last_frame[i] > 0)
                    return true;
        }
        return inBattlePrev_;
    }

    Scene PickMergedScene(const Config& cfg, float viewWidth, const ScreenImage* screens)
    {
        Scene sc;
        sc.smartEdges = true;
        const bool wideView = viewWidth >= 300.0f;
        const bool worldWide = viewWidth > 256.5f;
        const float viewRight = 128.0f + viewWidth * 0.5f;

        auto full = [](int screen) -> Element {
            return { screen, 0, 0, 256, 192, 0.0f, 0.0f, 1.0f, 0, 255, false };
        };

        if (cfg.displayMode == DisplayMode::TopOnly)
        {
            sc.name = "top";
            sc.items = { full(0) };
            sc.wide = worldWide && cfg.wide3d;
            return sc;
        }

        const bool inBattle = DetectBattle();

        // Naming screen: keep keyboard accessible below question
        if (funcWatchOn_ && ((pt_.on && funcWatch_.Ran(pt_.naming, 2)) ||
                             (watchedBw2_.nameEntry >= 0 && funcWatch_.Ran(watchedBw2_.nameEntry, 2))))
        {
            sc.name = "naming";
            Element topQ = { 0, 0, 144, 256, 48, 0, 0, 0.8f, 0, 255, false };
            Element kb   = { 1, 0, 0, 256, 192, 0, 38.4f, 0.8f, 0, 255, false };
            topQ.dx = 128.0f - 256.0f * 0.4f;
            kb.dx = 128.0f - 256.0f * 0.4f;
            sc.items = { topQ, kb };
            return sc;
        }

        // Battles: widescreen arena + Gen 5 / Gen 4 touch panel inset or strip
        if (inBattle)
        {
            sc.name = "battle";
            sc.items = { full(0) };
            sc.edgeFill = wideView;

            const bool bottomBlank = ScreenBlank(screens[1].pixels);
            if (!bottomBlank)
            {
                const bool gen5Menu = funcWatchOn_ && !pt_.on &&
                    (funcWatch_.Ran(watchedBw2_.battleCmd, 4) ||
                     funcWatch_.Ran(watchedBw2_.battleMove, 4) ||
                     funcWatch_.Ran(watchedBw2_.battleTarget, 4));
                const bool ptMenu = funcWatchOn_ && pt_.on && funcWatch_.Ran(pt_.battleInput, 4);

                if (gen5Menu || ptMenu || !funcWatchOn_)
                {
                    // Place compact touch battle buttons in bottom-right corner over message box band
                    const float scale = wideView ? 0.46f : 0.36f;
                    const float w = 256.0f * scale;
                    const float h = 192.0f * scale;
                    const float pad = 2.0f;
                    const float x = (wideView ? viewRight : 256.0f) - w - pad - 2.0f;
                    const float y = 192.0f - h - pad - 1.0f;
                    sc.items.push_back(FillRect(x - pad, y - pad, static_cast<int>(w + 2 * pad), static_cast<int>(h + 2 * pad), 0x15152E));
                    sc.items.back().border = true;
                    sc.items.back().borderColor = 0x00FFA7;
                    Element panel = { 1, 0, 0, 256, 192, x, y, scale, 0, 255, false };
                    sc.items.push_back(panel);
                }
            }

            if (bw1_.on)
            {
                const auto& u = nds_->GPU.GPU2D_A;
                bw1_.topFaded = ((u.MasterBrightness >> 14) & 3) != 0 && (u.MasterBrightness & 0x1F) > 0;
                bw1_.Adjust(sc, viewWidth, screens);
            }
            return sc;
        }

        // Menus that live primarily on the bottom touch screen (Bag / Party / PC Box in Gen 5 & HGSS)
        if (funcWatchOn_ && !pt_.on &&
            (funcWatch_.Ran(watchedBw2_.bag, 2) ||
             funcWatch_.Ran(watchedBw2_.party, 2) ||
             funcWatch_.Ran(watchedBw2_.box, 2)))
        {
            sc.name = "menu";
            if (wideView)
            {
                // Side-by-side clean overview: primary touch menu large + top screen reference beside it
                const float botScale = 1.0f;
                const float topScale = std::min(1.0f, (viewWidth - 262.0f) / 256.0f);
                const float totalW = 256.0f * botScale + 4.0f + 256.0f * topScale;
                const float startX = 128.0f - totalW * 0.5f;
                Element topE = { 0, 0, 0, 256, 192, startX, (192.0f - 192.0f * topScale) * 0.5f, topScale, 0, 255, false };
                Element botE = { 1, 0, 0, 256, 192, startX + 256.0f * topScale + 4.0f, 0.0f, botScale, 0, 255, false };
                sc.items = { topE, botE };
                sc.bgColor = 0x07071A;
                return sc;
            }
            sc.items = { full(1) };
            sc.softBars = true;
            return sc;
        }

        // Default: Widescreen 3D Overworld / Main top screen
        sc.name = "overworld";
        sc.items = { full(0) };
        sc.wide = worldWide && cfg.wide3d;
        sc.softBars = !sc.wide;
        if (pt_.on && pt_.Weather(funcWatch_, 4))
            sc.weatherObj = true;
        if (bw1_.on)
        {
            bw1_.topFaded = false;
            bw1_.Adjust(sc, viewWidth, screens);
        }
        return sc;
    }

    void RenderSingleWide(const Config& cfg, const ScreenImage* screenImages, int topUnit,
                          int outW, int outH, float viewWidth)
    {
        const Scene scene = PickMergedScene(cfg, viewWidth, screenImages);
        lastScene_ = scene;

        WideImage wideImg;
        BuildWideImage(wideImg, topUnit);

        WideImage battleImg;
        const WideImage* useWide = wideImg.pixels ? &wideImg : nullptr;
        if (cfg.battleWide && std::strcmp(scene.name, "battle") == 0 && viewWidth > 256.5f)
        {
            const int extend = std::max(0, static_cast<int>(std::ceil((viewWidth - 256.0f) * 0.5f)));
            if (battleWide_.Build(*nds_, screenImages[0], extend, useWide, viewWidth, battleImg, topUnit))
                useWide = &battleImg;
        }

        MergedCompose(scene, screenImages, outW, outH, outPixels_, false, useWide);
    }

    void RenderDualStacked(const Config& cfg, const ScreenImage* screenImages, int topUnit,
                           int outW, int topH, int botH, float viewWidth,
                           const EmuDenUi::Theme& theme, float timeSec)
    {
        // Top half (Display 1): Widescreen / HD top screen
        Scene topScene;
        topScene.name = DetectBattle() ? "battle" : "top";
        topScene.items = { { 0, 0, 0, 256, 192, 0.0f, 0.0f, 1.0f, 0, 255, false } };
        topScene.smartEdges = true;
        topScene.wide = cfg.wide3d && viewWidth > 256.5f && !DetectBattle();
        topScene.edgeFill = DetectBattle() && viewWidth > 256.5f;
        topScene.softBars = !topScene.wide && !topScene.edgeFill;
        lastScene_ = topScene;

        WideImage wideImg;
        BuildWideImage(wideImg, topUnit);
        WideImage battleImg;
        const WideImage* useWide = wideImg.pixels ? &wideImg : nullptr;
        if (cfg.battleWide && DetectBattle() && viewWidth > 256.5f)
        {
            const int extend = std::max(0, static_cast<int>(std::ceil((viewWidth - 256.0f) * 0.5f)));
            if (battleWide_.Build(*nds_, screenImages[0], extend, useWide, viewWidth, battleImg, topUnit))
                useWide = &battleImg;
        }

        topBuf_.resize(static_cast<size_t>(outW) * static_cast<size_t>(topH));
        MergedCompose(topScene, screenImages, outW, topH, topBuf_, false, useWide);
        std::memcpy(outPixels_.data(), topBuf_.data(), topBuf_.size() * sizeof(uint32_t));

        // Bottom half (Display 2): Interactive DS touchscreen OR full-surface EmuDEN Companion
        uint32_t* botDst = outPixels_.data() + static_cast<size_t>(topH) * static_cast<size_t>(outW);
        if (dualShowCompanion_)
        {
            Canvas botCanvas;
            botCanvas.Resize(outW, botH);
            botCanvas.Clear();
            companionView_.Draw(botCanvas, companionData_, theme, true, timeSec);
            std::memcpy(botDst, botCanvas.px.data(), static_cast<size_t>(outW) * botH * sizeof(uint32_t));
        }
        else
        {
            // Fill dark EmuDEN page behind crisp centered 4:3 DS bottom touch screen
            std::fill(botDst, botDst + static_cast<size_t>(outW) * botH, theme.page | 0xFF000000u);
            const int dsBotW = std::min(outW, botH * 4 / 3);
            const int dsBotX = (outW - dsBotW) / 2;
            BlitDsScreen(screenImages[1].pixels, botDst, outW, botH, dsBotX, 0, dsBotW, botH);
        }
    }

    void ActivateNavApp(int app, const Config& cfg, bool dualMode)
    {
        nav_.open = false;
        auto openCompanionTab = [&](int tab) {
            if (cfg.companionMode == 2)
            {
                toast_.Show("Companion is disabled in Engine Settings", 120);
                return;
            }
            companionView_.OpenTab(tab);
            if (dualMode)
            {
                dualShowCompanion_ = true;
                toast_.Show("Companion shown on bottom screen (L+R3 returns to DS touch)", 150);
            }
        };

        switch (app)
        {
        case FdNav::PARTY: openCompanionTab(EmuDenUi::CompanionView::TAB_PARTY); break;
        case FdNav::BAG:   openCompanionTab(EmuDenUi::CompanionView::TAB_BAG); break;
        case FdNav::DEX:   openCompanionTab(EmuDenUi::CompanionView::TAB_DEX); break;
        case FdNav::MAP:   openCompanionTab(EmuDenUi::CompanionView::TAB_MAP); break;
        case FdNav::PC:
            if (actions_ && actions_->Supported())
            {
                const int rc = actions_->OpenPc();
                toast_.Show(rc == 0 ? "Opening PC Storage..." : "Stand idle in the overworld to open PC", 120);
            }
            else
            {
                toast_.Show("Quick PC not available for this ROM revision", 120);
            }
            break;
        case FdNav::FLY:
            openCompanionTab(EmuDenUi::CompanionView::TAB_MAP);
            toast_.Show("Open Town Map / Fly from your party or Map tab", 120);
            break;
        case FdNav::REPEL:
            openCompanionTab(EmuDenUi::CompanionView::TAB_BAG);
            break;
        case FdNav::COUNT:
            nav_.counterShown = !nav_.counterShown;
            toast_.Show(nav_.counterShown ? "Encounter counter shown" : "Encounter counter hidden", 100);
            break;
        case FdNav::RESET:
            if (nav_.resetAsk && frame_ - nav_.resetAsk < 180)
            {
                nav_.resetAsk = 0;
                Reset();
            }
            else
            {
                nav_.resetAsk = frame_;
                toast_.Show("Select Reset again within 3s to soft-reset", 150);
            }
            break;
        default:
            break;
        }
    }

    void RefreshCompanion(const Config& cfg)
    {
        const Companion::Reader reader = [this](uint32_t addr, void* dst, size_t n) -> bool {
            if (!nds_ || !dst || n == 0) return false;
            if (addr < 0x02000000u) return false;
            const uint32_t off = addr - 0x02000000u;
            const uint32_t ramSize = nds_->MainRAMMask + 1u;
            if (off >= ramSize || n > ramSize - off) return false;
            std::memcpy(dst, nds_->MainRAM + off, n);
            return true;
        };

        const Companion::Snapshot snap = Companion::Read(profile_, reader);

        // Track battle entry -> increment Encounter counter & auto-switch Battle tab
        const bool inBattle = snap.battlers.size() >= 2 && snap.battlers[1].species > 0;
        if (inBattle && !inBattlePrev_)
        {
            ++nav_.count;
            if (cfg.shinyAlert && snap.battlers[1].species > 0)
            {
                // Note: shiny alert handled on wild encounter entry when applicable
            }
        }
        inBattlePrev_ = inBattle;
        companionView_.SyncBattle(inBattle);

        // Repel wear-off notification
        if (cfg.repelPrompt)
        {
            if (wasRepelActive_ && snap.repel == 0 && snap.ready && !inBattle)
                toast_.Show("Repel wore off!", 150);
            wasRepelActive_ = snap.repel > 0;
        }

        // Update compact Party HUD strip
        hudParty_.clear();
        for (const auto& m : snap.party)
        {
            EmuDenUi::HudMon hm;
            hm.name = !m.nickname.empty() ? m.nickname : meta_.Species(m.species);
            hm.level = m.level;
            hm.hp = m.hp;
            hm.maxHp = m.maxHp;
            hm.egg = m.egg;
            const char* st = Companion::Status(m.status);
            if (st && std::strcmp(st, "OK") != 0) hm.status = st;
            hudParty_.push_back(std::move(hm));
        }

        // Populate EmuDenUi::CompanionData
        EmuDenUi::CompanionData d;
        d.ready = snap.ready;
        d.statusMessage = snap.message;
        d.gameTitle = "FullDex  \xC2\xB7  " + gameCode_;
        d.placeName = meta_.PlaceName(snap.map);
        d.playerX = snap.x;
        d.playerY = snap.y;
        d.repelSteps = snap.repel;
        d.inBattle = inBattle;

        // Party list + detailed pages
        for (const auto& m : snap.party)
        {
            const std::string spName = meta_.Species(m.species);
            EmuDenUi::CompanionItem item;
            item.title = m.egg ? std::string("Egg") : (!m.nickname.empty() ? m.nickname : spName);
            item.subtitle = m.egg ? "" : ("Lv." + std::to_string(m.level) + "  " + std::to_string(m.hp) + "/" + std::to_string(m.maxHp));
            item.hp = m.hp;
            item.maxHp = m.maxHp;
            d.party.push_back(std::move(item));

            std::vector<std::string> det;
            det.push_back(item.title + " (" + spName + ")  Lv." + std::to_string(m.level));
            det.push_back("HP: " + std::to_string(m.hp) + " / " + std::to_string(m.maxHp) + "   Status: " + Companion::Status(m.status));
            det.push_back("Ability: " + Companion::Metadata::Name(meta_.abilities, m.ability, "Ability") +
                          "   Item: " + meta_.ItemName(m.item));
            char stBuf[128];
            std::snprintf(stBuf, sizeof(stBuf), "Stats: HP %d  Atk %d  Def %d  SpA %d  SpD %d  Spe %d",
                          m.stats[0], m.stats[1], m.stats[2], m.stats[4], m.stats[5], m.stats[3]);
            det.push_back(stBuf);
            std::snprintf(stBuf, sizeof(stBuf), "IVs:   %d / %d / %d / %d / %d / %d",
                          m.iv[0], m.iv[1], m.iv[2], m.iv[4], m.iv[5], m.iv[3]);
            det.push_back(stBuf);
            for (int k = 0; k < 4; ++k)
                if (m.moves[k] > 0)
                    det.push_back("Move " + std::to_string(k + 1) + ": " + meta_.Move(m.moves[k]) + "  (PP " + std::to_string(m.pp[k]) + ")");
            d.partyDetails.push_back(std::move(det));
        }

        // Bag pockets + items
        for (size_t p = 0; p < profile_.pockets.size(); ++p)
            d.pocketNames.push_back(Companion::PocketName(profile_, static_cast<int>(p)));
        for (const auto& it : snap.items)
        {
            if (companionView_.pocket >= 0 && it.pocket != companionView_.pocket) continue;
            EmuDenUi::CompanionItem ci;
            ci.id = it.id;
            ci.title = meta_.ItemName(it.id);
            ci.badge = "x" + std::to_string(it.quantity);
            d.bagItems.push_back(std::move(ci));

            std::vector<std::string> det;
            det.push_back(meta_.ItemName(it.id) + "  x" + std::to_string(it.quantity));
            det.push_back("Pocket: " + std::string(Companion::PocketName(profile_, it.pocket)));
            if (it.id > 0 && it.id < static_cast<int>(meta_.itemDescriptions.size()) && !meta_.itemDescriptions[it.id].empty())
                det.push_back(meta_.itemDescriptions[it.id]);
            d.bagDetails.push_back(std::move(det));
        }

        // Pokedex entry
        d.dexMaxSpecies = std::max(1, profile_.maxSpecies);
        companionView_.dexSpecies = std::clamp(companionView_.dexSpecies, 1, d.dexMaxSpecies);
        const int sp = companionView_.dexSpecies;
        d.dexSpecies = sp;
        d.dexTitle = "#" + std::to_string(sp) + "  " + meta_.Species(sp);
        if (snap.dexReady && sp < static_cast<int>(snap.caught.size()))
            d.dexStatus = snap.caught[sp] ? "Caught" : (snap.seen[sp] ? "Seen" : "Not seen");
        const int t1 = meta_.Type(sp, 0), t2 = meta_.Type(sp, 1);
        if (CompanionTypes::Valid(t1))
        {
            d.dexTypes = CompanionTypes::Name(t1);
            if (CompanionTypes::Valid(t2) && t2 != t1)
                d.dexTypes += std::string(" / ") + CompanionTypes::Name(t2);
        }
        const auto stats = meta_.Stats(sp);
        if (stats.ok)
        {
            d.dexStats[0] = stats.base[0]; // HP
            d.dexStats[1] = stats.base[1]; // Atk
            d.dexStats[2] = stats.base[2]; // Def
            d.dexStats[3] = stats.base[5]; // Spe
            d.dexStats[4] = stats.base[3]; // SpA
            d.dexStats[5] = stats.base[4]; // SpD
        }
        for (const auto& evo : meta_.EvolutionFamily(sp))
            d.dexLines.push_back(evo);
        if (sp < static_cast<int>(meta_.descriptions.size()) && !meta_.descriptions[sp].empty())
            d.dexLines.push_back(meta_.descriptions[sp]);

        // Region map
        if (!meta_.regionMap.pixels.empty() && meta_.regionMap.width > 0 && meta_.regionMap.height > 0)
        {
            d.mapPixels = meta_.regionMap.pixels.data();
            d.mapW = meta_.regionMap.width;
            d.mapH = meta_.regionMap.height;
        }

        // Battle advisor
        if (inBattle)
        {
            const auto& foe = snap.battlers[1];
            d.battleFoeTitle = meta_.Species(foe.species) + "  Lv." + std::to_string(foe.level) +
                               "  (" + std::to_string(foe.hp) + "/" + std::to_string(foe.maxHp) + " HP)";
            d.battleFoeHp = foe.hp;
            d.battleFoeMaxHp = foe.maxHp;
            if (cfg.moveAdvice)
            {
                for (const auto& line : CompanionBattle::Lines(snap, meta_))
                    d.battleLines.push_back(line);
                for (const auto& line : CompanionBattle::PartyCoverage(snap, meta_))
                    d.battleLines.push_back(line);
            }
        }

        // Guides
        for (const auto& g : dsGuides_)
            d.guides.push_back({ g.title ? g.title : "", g.hint ? g.hint : "", g.answer ? g.answer : "" });

        companionData_ = std::move(d);
    }

    retro_environment_t env_ = nullptr;
    std::string romPath_;
    std::vector<uint8_t> rom_;
    std::string gameCode_;
    int romRev_ = 0;

    std::unique_ptr<melonDS::NDS> nds_;
    std::vector<uint8_t> sram_;
    std::vector<uint8_t> sramInitialSnapshot_;
    bool sramSeeded_ = false;

    FuncWatch funcWatch_;
    bool funcWatchOn_ = false;
    bool portableWatchOn_ = false;
    PtFuncs pt_;
    Bw1Layouts bw1_;
    Bw2Map bw2Map_;
    GameMusic gameMusic_;
    HmAnywhere hmAnywhere_;
    VersionExclusives exclusives_;
    BattleWide battleWide_;
    DsZoom zoom_;
    std::unique_ptr<PokeDsActions> actions_;

    struct WatchedBw2
    {
        int field = -1, battle = -1, battleCmd = -1, battleMove = -1, battleTarget = -1;
        int nameEntry = -1, bag = -1, party = -1, box = -1, pokedex = -1, launchMenu = -1;
    } watchedBw2_;

    Companion::Profile profile_;
    Companion::Metadata meta_;
    std::vector<Companion::GuideEntry> dsGuides_;
    EmuDenUi::CompanionData companionData_;
    EmuDenUi::CompanionView companionView_;
    std::vector<EmuDenUi::HudMon> hudParty_;

    FdNav::State nav_;
    EmuDenUi::Toast toast_;
    Scene lastScene_;

    std::vector<uint32_t> outPixels_;
    std::vector<uint32_t> topBuf_;
    Canvas overlayCanvas_;
    std::vector<CheatEntry> cheats_;

    uint32_t frame_ = 0;
    uint32_t prevJoyMask_ = 0;
    bool prevPointerPressed_ = false;
    bool inBattlePrev_ = false;
    bool wasRepelActive_ = false;
    bool dualShowCompanion_ = false;
};

} // namespace

std::unique_ptr<IRunner> CreateDsRunner()
{
    return std::make_unique<DsRunner>();
}

void NotifyDsSaveDirty(const uint8_t* data, uint32_t len)
{
    if (g_activeDsRunner)
        g_activeDsRunner->OnSaveDirty(data, len);
}

} // namespace FullDexCore
