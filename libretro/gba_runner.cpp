// SPDX-FileCopyrightText: Copyright 2026 EmuDEN contributors & FullDex contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// FullDex GBA Libretro Runner:
//   - Runs FullDex's patched mGBA core (mgba-wide.patch) with embedded widescreen IPS patches
//   - Supports ALL FullDex GBA gameplay enhancements (Instant Text, Reusable TMs, No HMs Needed,
//     Run Indoors, EXP Share, Gym Level Cap, Wild Encounters, Shiny Odds, Battle/Text/Bike/Surf Speed,
//     Trade Evolutions, Zoom & Look Around via pk_wide, Free Flight via pk_flight, Day/Night, xBRZ, LCD)
//   - Renders EmuDEN-styled FullDex Nav (L3), Companion Panel (Party/Bag/Dex/Map/Battle/Guide),
//     Encounter Counter pill, Party Strip HUD, and Toast alerts
//   - Automatically adapts between 1-Screen Widescreen (16:9) and 2-Screen Stacked (Top = Wide GBA,
//     Bottom = interactive touch EmuDEN Companion Panel split to Display 2!)
#include "gba_runner.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <string>
#include <vector>

#include <mgba/flags.h>
#include <mgba/core/config.h>
#include <mgba/core/core.h>
#include <mgba/core/log.h>
#include <mgba/core/serialize.h>
#include <mgba/internal/gba/gba.h>
#include <mgba-util/audio-buffer.h>
#include <mgba-util/audio-resampler.h>
#include <mgba-util/crc32.h>
#include <mgba-util/vfs.h>

#include "games.h"
#include "gameplay.h"
#include "fly_gba.h"
#include "boxes_gba.h"
#include "items_gba.h"
#include "move_advice.h"
#include "third_party/xbrz/xbrz.h"

extern "C" {
#include "pokedaisy/pk_wide.h"
#include "pokedaisy/pk_flight.h"
}
#include "pokedaisy/wide_camera.h"

#include "gba_companion.h"
#include "gba_dex.h"
#include "gba_guides.h"
#include "companion_types.h"
#include "trade_evolutions.h"
#include "emuden_ui.h"

namespace FullDexCore
{

namespace
{

constexpr int kGbaW = 240;
constexpr int kGbaH = 160;
constexpr int kMaxExtra = 112;
constexpr int kMaxW = kGbaW + 2 * kMaxExtra; // 464
constexpr double kGbaFps = 16777216.0 / 280896.0; // ~59.7275 Hz
constexpr double kAudioRate = 48000.0;

void QuietMgbaLog(struct mLogger*, int, enum mLogLevel, const char*, va_list) {}
struct mLogger g_quietLog = { QuietMgbaLog, nullptr };

inline uint32_t AbgrToXrgb(uint32_t px)
{
    // mGBA outputs ABGR8888 (R in low byte, G in byte 1, B in byte 2); libretro XRGB8888 wants R in byte 2, B in low byte.
    const uint32_t r = px & 0xFFu;
    const uint32_t g = (px >> 8) & 0xFFu;
    const uint32_t b = (px >> 16) & 0xFFu;
    return 0xFF000000u | (r << 16) | (g << 8) | b;
}

inline uint32_t ColorCorrect(uint32_t xrgb)
{
    // Authentic GBA LCD colour curve approximation
    float r = ((xrgb >> 16) & 0xFF) / 255.0f;
    float g = ((xrgb >> 8) & 0xFF) / 255.0f;
    float b = (xrgb & 0xFF) / 255.0f;
    r = std::pow(r, 1.35f);
    g = std::pow(g, 1.35f);
    b = std::pow(b, 1.35f);
    float nr = std::clamp(0.84f * r + 0.14f * g + 0.02f * b, 0.0f, 1.0f);
    float ng = std::clamp(0.08f * r + 0.78f * g + 0.14f * b, 0.0f, 1.0f);
    float nb = std::clamp(0.05f * r + 0.18f * g + 0.77f * b, 0.0f, 1.0f);
    return 0xFF000000u |
           (static_cast<uint32_t>(nr * 255.0f + 0.5f) << 16) |
           (static_cast<uint32_t>(ng * 255.0f + 0.5f) << 8) |
           static_cast<uint32_t>(nb * 255.0f + 0.5f);
}

inline void DayNightTint(int tint[3])
{
    const time_t now = std::time(nullptr);
    const tm* lt = std::localtime(&now);
    const int h = lt ? lt->tm_hour : 12;
    if (h >= 5 && h < 8)       { tint[0] = 256; tint[1] = 236; tint[2] = 216; } // warm dawn
    else if (h >= 17 && h < 20){ tint[0] = 256; tint[1] = 212; tint[2] = 176; } // orange dusk
    else if (h >= 20 || h < 5) { tint[0] = 164; tint[1] = 182; tint[2] = 232; } // blue night
    else                       { tint[0] = 256; tint[1] = 256; tint[2] = 256; } // plain day
}

inline uint32_t ApplyTint(uint32_t xrgb, const int tint[3])
{
    if (tint[0] == 256 && tint[1] == 256 && tint[2] == 256) return xrgb;
    const uint32_t r = (((xrgb >> 16) & 0xFF) * tint[0]) >> 8;
    const uint32_t g = (((xrgb >> 8) & 0xFF) * tint[1]) >> 8;
    const uint32_t b = ((xrgb & 0xFF) * tint[2]) >> 8;
    return 0xFF000000u | (r << 16) | (g << 8) | b;
}

class GbaRunner final : public IRunner
{
public:
    ~GbaRunner() override { Unload(); }

    bool Load(const uint8_t* romData, size_t romSize, const char* romPath,
              const Config& cfg, retro_environment_t env) override
    {
        Unload();
        env_ = env;
        mLogSetDefaultLogger(&g_quietLog);

        if (!romData || romSize < 0x200) return false;
        soldRom_.assign(romData, romData + romSize);
        rom_ = soldRom_;

        gameCode_ = rom_.size() >= 0xB0 ? std::string(reinterpret_cast<const char*>(rom_.data() + 0xAC), 4) : "";
        gameRev_ = rom_.size() > 0xBC ? rom_[0xBC] : 0;

        // Identify game and apply embedded FullDex widescreen IPS patch (verifying safety list)
        gbaw::Games::Game info;
        info.fileName = romPath ? romPath : "game.gba";
        gbaw::Games::Identify(info, soldRom_);
        gameName_ = CleanFont::Title(info.name);
        hasWidePatch_ = false;
        if (!info.patch.empty())
        {
            if (const WidePatch* wp = gbaw::Games::FindPatch(info.patch))
            {
                std::string why;
                if (gbaw::Games::PatchFits(rom_, *wp, why) || gbaw::Games::PatchCantTry(rom_, *wp).empty())
                {
                    std::vector<uint8_t> patched = rom_;
                    if (gbaw::Games::ApplyIps(patched, wp->ips, wp->ipsSize))
                    {
                        rom_.swap(patched);
                        hasWidePatch_ = true;
                    }
                }
            }
        }

        if (cfg.tradeEvos)
        {
            std::string logStr;
            TradeEvolutions::PatchGba(rom_.data(), rom_.size(), logStr);
        }

        core_ = mCoreCreate(mPLATFORM_GBA);
        if (!core_ || !core_->init(core_))
        {
            core_ = nullptr;
            return false;
        }
        mCoreInitConfig(core_, nullptr);
        struct mCoreOptions opts{};
        opts.useBios = false;
        opts.skipBios = true;
        opts.volume = 0x100;
        opts.sampleRate = static_cast<unsigned>(kAudioRate);
        opts.audioBuffers = 4096;
        mCoreConfigLoadDefaults(&core_->config, &opts);
        mCoreConfigSetDefaultValue(&core_->config, "idleOptimization", "detect");

        wideExtra_ = ComputeWideExtra(cfg);
        mCoreConfigSetIntValue(&core_->config, "gba.wideExtra", wideExtra_);
        mCoreLoadConfig(core_);

        rawVideo_.assign(static_cast<size_t>(kMaxW) * kGbaH, 0);
        core_->setVideoBuffer(core_, rawVideo_.data(), kMaxW);
        core_->setAudioBufferSize(core_, 4096);

        struct VFile* vf = VFileMemChunk(rom_.data(), rom_.size());
        if (!vf || !core_->loadROM(core_, vf))
        {
            core_->deinit(core_);
            core_ = nullptr;
            return false;
        }

        // Back battery save in memory so libretro RETRO_MEMORY_SAVE_RAM persists cleanly via EmuDEN
        struct GBA* gba = static_cast<struct GBA*>(core_->board);
        core_->reset(core_);
        (void)gba;

        // Audio resampler -> 48 kHz stereo PCM
        mAudioBufferInit(&audioOut_, 8192, 2);
        mAudioResamplerInit(&resampler_, mINTERPOLATOR_SINC);

        // Initialize FullDex gameplay & companion modules from untouched sold ROM
        const uint32_t soldCrc = doCrc32(soldRom_.data(), soldRom_.size());
        pkWide_ = pk_wide_configure(soldCrc) != 0;
        gpText_ = GbaGameplay::InstantText(rom_);
        gpTms_ = GbaGameplay::ReusableTms(rom_);
        gpExp_ = GbaGameplay::ExpShare(rom_);
        gpCap_ = GbaGameplay::LevelCapSites(rom_, gpExp_.getexp);
        gpHm_ = GbaGameplay::HmFree(rom_);
        gpWild_ = GbaGameplay::WildSwitch(rom_);
        gpField_ = pk_field_configure(soldCrc) != 0;
        fly_.Find(core_);
        boxes_.Find(core_, soldRom_, fly_.Table());
        items_.Find(core_, soldRom_, fly_.Table());

        compConfig_ = GbaCompanion::ConfigFor(gameCode_.c_str(), gameRev_, info.sha1, soldRom_.data(), soldRom_.size());
        dex_.Load(soldRom_);

        // Register GBA EWRAM & IWRAM memory map for EmuDEN RetroAchievements
        RegisterMemoryMap();

        ApplyConfig(cfg);
        camera_.Reset();
        nav_ = FdNav::State{};
        companion_ = EmuDenUi::CompanionView{};
        frameCount_ = 0;
        return true;
    }

    void Unload() override
    {
        if (core_)
        {
            pk_flight_configure(nullptr, 0);
            pk_flight_reset();
            fly_.Forget();
            boxes_.Forget();
            items_.Forget();
            mAudioResamplerDeinit(&resampler_);
            mAudioBufferDeinit(&audioOut_);
            core_->deinit(core_);
            core_ = nullptr;
        }
        rom_.clear();
        soldRom_.clear();
        rawVideo_.clear();
        outPixels_.clear();
        compConfig_ = nullptr;
    }

    void Reset() override
    {
        if (!core_) return;
        core_->reset(core_);
        camera_.Reset();
        gpTextOn_ = gpTmsOn_ = gpHmOn_ = false;
    }

    void ApplyConfig(const Config& cfg) override
    {
        if (!core_) return;
        const int wantExtra = ComputeWideExtra(cfg);
        if (wantExtra != wideExtra_)
        {
            wideExtra_ = wantExtra;
            mCoreConfigSetIntValue(&core_->config, "gba.wideExtra", wideExtra_);
            core_->reloadConfigOption(core_, "gba.wideExtra", nullptr);
        }
        ApplyPatchWrites(gpText_, cfg.instantText, gpTextOn_);
        ApplyPatchWrites(gpTms_, cfg.reusableTms, gpTmsOn_);
        ApplyPatchWrites(gpHm_, cfg.hmAnywhere, gpHmOn_);
        if (gpField_) pk_field_wild(gpWild_, cfg.wildEncounters == 0);
        camera_.zoomOnText = cfg.zoomText;
        camera_.lookAround = cfg.zoom;
        nav_.counterShown = cfg.encountersHud;
    }

    void RunFrame(const InputSnapshot& in, const Config& cfg,
                  OutputFrame& out, retro_audio_sample_batch_t audioCb,
                  bool fastForwarding) override
    {
        if (!core_) return;
        ++frameCount_;
        toast_.Tick();

        const uint32_t pressed = in.joypadMask & ~prevJoypad_;
        prevJoypad_ = in.joypadMask;

        const bool dualActive = cfg.EffectiveDualScreen() && cfg.companionMode != 2;
        const bool navAllowed = cfg.navStyle != 2;

        // L3 toggles EmuDEN-styled FullDex Nav
        if (navAllowed && (pressed & (1u << RETRO_DEVICE_ID_JOYPAD_L3)))
        {
            if (companion_.open && !dualActive) companion_.open = false;
            else nav_.open = !nav_.open;
        }
        // R3 cycles Zoom level (or closes Companion overlay)
        if (pressed & (1u << RETRO_DEVICE_ID_JOYPAD_R3))
        {
            if (companion_.open && !dualActive)
            {
                companion_.open = false;
            }
            else if (cfg.zoom && pkWide_)
            {
                const int lvl = camera_.Cycle();
                char msg[48];
                std::snprintf(msg, sizeof(msg), lvl == 0 ? "Zoom 1x" : "Zoom %.1fx", camera_.Factor(lvl));
                toast_.Show(msg, 90);
            }
        }

        // Refresh live Companion snapshot periodically (every 15 frames, or every 4 frames when visible)
        const bool companionVisible = (dualActive && cfg.companionMode == 0) || companion_.open || cfg.partyHud;
        if (compConfig_ && (frameCount_ % (companionVisible ? 4 : 30) == 1))
        {
            RefreshCompanion(cfg);
            if (dualActive) companion_.SyncBattle(compSnap_.inBattle);
        }

        // Route controls to Nav / Companion overlay / Game
        uint32_t gameButtons = in.joypadMask;
        if (nav_.open)
        {
            HandleNavInput(pressed, in, cfg, dualActive);
            gameButtons = 0;
        }
        else if (companion_.open && !dualActive)
        {
            HandleCompanionPad(pressed);
            gameButtons = 0;
        }
        else if (dualActive && in.pointerPressed && !prevPointer_)
        {
            // Bottom screen touch in 2-screen mode controls Companion directly!
            const int px = static_cast<int>((in.pointerX + 0x7FFF) * static_cast<int64_t>(lastOutW_) / 0xFFFF);
            const int py = static_cast<int>((in.pointerY + 0x7FFF) * static_cast<int64_t>(lastOutH_) / 0xFFFF);
            if (py >= static_cast<int>(lastOutH_ / 2))
            {
                companion_.OnTouch(px, py - static_cast<int>(lastOutH_ / 2), compUi_);
            }
        }
        prevPointer_ = in.pointerPressed;

        // Convert RetroPad mask to mGBA key mask
        uint32_t gbaKeys = 0;
        if (gameButtons & (1u << RETRO_DEVICE_ID_JOYPAD_A))      gbaKeys |= 1u << 0;
        if (gameButtons & (1u << RETRO_DEVICE_ID_JOYPAD_B))      gbaKeys |= 1u << 1;
        if (gameButtons & (1u << RETRO_DEVICE_ID_JOYPAD_SELECT)) gbaKeys |= 1u << 2;
        if (gameButtons & (1u << RETRO_DEVICE_ID_JOYPAD_START))  gbaKeys |= 1u << 3;
        if (gameButtons & (1u << RETRO_DEVICE_ID_JOYPAD_RIGHT))  gbaKeys |= 1u << 4;
        if (gameButtons & (1u << RETRO_DEVICE_ID_JOYPAD_LEFT))   gbaKeys |= 1u << 5;
        if (gameButtons & (1u << RETRO_DEVICE_ID_JOYPAD_UP))     gbaKeys |= 1u << 6;
        if (gameButtons & (1u << RETRO_DEVICE_ID_JOYPAD_DOWN))   gbaKeys |= 1u << 7;
        if (gameButtons & (1u << RETRO_DEVICE_ID_JOYPAD_R))      gbaKeys |= 1u << 8;
        if (gameButtons & (1u << RETRO_DEVICE_ID_JOYPAD_L))      gbaKeys |= 1u << 9;

        // Speed multipliers (battle / text / bike / surf)
        int steps = 1;
        if (!nav_.open && !companion_.open)
        {
            if (compSnap_.inBattle && cfg.battleSpeed > 1) steps = cfg.battleSpeed;
            else if (gpState_ & PK_FIELD_TEXT && cfg.textSpeed > 1) steps = cfg.textSpeed;
            else if (gpState_ & PK_FIELD_BIKE && cfg.bikeSpeed > 1) steps = cfg.bikeSpeed;
            else if (gpState_ & PK_FIELD_SURF && cfg.surfSpeed > 1) steps = cfg.surfSpeed;
        }

        for (int s = 0; s < steps; ++s)
        {
            core_->setKeys(core_, gbaKeys);
            if (gpField_)
            {
                gpState_ = pk_field_state(core_, cfg.runIndoors ? 1 : 0, cfg.wildEncounters);
            }
            core_->runFrame(core_);
            fly_.FrameEnded();
            PumpAudio(audioCb, fastForwarding && cfg.ffMute, s == steps - 1);
        }

        // Track wild encounters & shiny alerts
        if (compSnap_.inBattle && !wasInBattle_)
        {
            ++nav_.count;
            if (cfg.shinyAlert && compSnap_.foe.species > 0)
            {
                const uint32_t pid = compSnap_.foe.personality;
                const uint32_t ot = compSnap_.party.empty() ? 0 : compSnap_.party[0].otId;
                const uint32_t v = ((ot >> 16) ^ (ot & 0xFFFF) ^ (pid >> 16) ^ (pid & 0xFFFF));
                if (ot && v < 8) toast_.Show("Shiny Pok\xC3\xA9mon encountered!", 240);
            }
        }
        wasInBattle_ = compSnap_.inBattle;

        // Compose output frame (1-Screen Widescreen or 2-Screen Stacked with EmuDEN Companion)
        ComposeOutput(in, cfg, dualActive, out);
    }

    void GetAvInfo(retro_system_av_info& info, const Config& cfg) const override
    {
        const bool dual = cfg.EffectiveDualScreen() && cfg.companionMode != 2;
        const int baseW = ComputeBaseWidth(cfg);
        const int baseH = ComputeBaseHeight(cfg);
        info.geometry.base_width = static_cast<unsigned>(baseW);
        info.geometry.base_height = static_cast<unsigned>(dual ? baseH * 2 : baseH);
        info.geometry.max_width = 1920;
        info.geometry.max_height = 2160;
        info.geometry.aspect_ratio = dual ? (static_cast<float>(baseW) / static_cast<float>(baseH * 2))
                                          : (static_cast<float>(baseW) / static_cast<float>(baseH));
        info.timing.fps = kGbaFps;
        info.timing.sample_rate = kAudioRate;
    }

    size_t SerializeSize() const override
    {
        return core_ ? core_->stateSize(core_) : 0;
    }

    bool Serialize(void* data, size_t size) const override
    {
        if (!core_ || !data || size < core_->stateSize(core_)) return false;
        return core_->saveState(core_, data);
    }

    bool Unserialize(const void* data, size_t size) override
    {
        if (!core_ || !data || size < core_->stateSize(core_)) return false;
        const bool ok = core_->loadState(core_, data);
        if (ok) camera_.Reset();
        return ok;
    }

    void* GetMemoryData(unsigned id) override
    {
        if (!core_) return nullptr;
        struct GBA* gba = static_cast<struct GBA*>(core_->board);
        if (!gba) return nullptr;
        if (id == RETRO_MEMORY_SAVE_RAM)
            return gba->memory.savedata.data;
        if (id == RETRO_MEMORY_SYSTEM_RAM)
            return gba->memory.wram;
        return nullptr;
    }

    size_t GetMemorySize(unsigned id) override
    {
        if (!core_) return 0;
        struct GBA* gba = static_cast<struct GBA*>(core_->board);
        if (!gba) return 0;
        if (id == RETRO_MEMORY_SAVE_RAM)
            return GBASavedataSize(&gba->memory.savedata);
        if (id == RETRO_MEMORY_SYSTEM_RAM)
            return GBA_SIZE_EWRAM;
        return 0;
    }

private:
    int ComputeWideExtra(const Config& cfg) const
    {
        if (!hasWidePatch_) return 0;
        const float aspect = cfg.EffectiveAspect();
        if (aspect <= 1.52f) return 0; // 3:2 or 4:3
        const int targetW = static_cast<int>(std::lround(kGbaH * aspect));
        const int extra = std::clamp((targetW - kGbaW) / 2, 0, kMaxExtra);
        return extra & ~1;
    }

    int ComputeBaseWidth(const Config& cfg) const
    {
        const int srcW = kGbaW + 2 * ComputeWideExtra(cfg);
        if (cfg.gbaHdFilter >= 2) return srcW * cfg.gbaHdFilter;
        const int h = ComputeBaseHeight(cfg);
        return std::max(srcW, static_cast<int>(std::lround(static_cast<float>(h) * srcW / kGbaH)) & ~1);
    }

    int ComputeBaseHeight(const Config& cfg) const
    {
        if (cfg.gbaHdFilter >= 2) return kGbaH * cfg.gbaHdFilter;
        if (cfg.targetHeight <= 192) return kGbaH;
        // 480p (3x = 480) gives crisp integer 3x pixels for GBA + roomy space for EmuDEN CleanFont overlays!
        if (cfg.targetHeight <= 480) return 480;
        return 640; // 4x integer GBA pixels (640 tall) -> ultra-crisp text & overlays
    }

    void RegisterMemoryMap()
    {
        if (!env_ || !core_) return;
        struct GBA* gba = static_cast<struct GBA*>(core_->board);
        if (!gba) return;
        std::memset(memDesc_, 0, sizeof(memDesc_));
        memDesc_[0].flags = RETRO_MEMDESC_SYSTEM_RAM;
        memDesc_[0].ptr = gba->memory.wram;
        memDesc_[0].start = 0x02000000;
        memDesc_[0].len = GBA_SIZE_EWRAM;
        memDesc_[0].addrspace = "EWRAM";
        memDesc_[1].flags = RETRO_MEMDESC_SYSTEM_RAM;
        memDesc_[1].ptr = gba->memory.iwram;
        memDesc_[1].start = 0x03000000;
        memDesc_[1].len = GBA_SIZE_IWRAM;
        memDesc_[1].addrspace = "IWRAM";
        retro_memory_map map{ memDesc_, 2 };
        env_(RETRO_ENVIRONMENT_SET_MEMORY_MAPS, &map);
    }

    void ApplyPatchWrites(const std::vector<GbaGameplay::Write>& writes, bool enable, bool& state)
    {
        if (!core_ || writes.empty() || state == enable) return;
        struct GBA* gba = static_cast<struct GBA*>(core_->board);
        if (!gba || !gba->memory.rom) return;
        uint8_t* romPtr = reinterpret_cast<uint8_t*>(gba->memory.rom);
        const size_t romSz = gba->memory.romSize;
        for (const auto& w : writes)
        {
            if (w.addr < 0x08000000u) continue;
            const size_t off = w.addr - 0x08000000u;
            const auto& bytes = enable ? w.value : w.orig;
            if (off + bytes.size() <= romSz)
                std::memcpy(romPtr + off, bytes.data(), bytes.size());
        }
        state = enable;
    }

    void PumpAudio(retro_audio_sample_batch_t audioCb, bool muted, bool emit)
    {
        struct mAudioBuffer* buf = core_->getAudioBuffer(core_);
        if (!buf) return;
        mAudioResamplerSetSource(&resampler_, buf, core_->audioSampleRate(core_), true);
        mAudioResamplerSetDestination(&resampler_, &audioOut_, kAudioRate);
        mAudioResamplerProcess(&resampler_);
        int16_t tmp[2048 * 2];
        size_t n = mAudioBufferRead(&audioOut_, tmp, 2048);
        if (emit && audioCb && n > 0)
        {
            if (muted) std::memset(tmp, 0, n * 4);
            audioCb(tmp, n);
        }
    }

    void RefreshCompanion(const Config& cfg)
    {
        if (!core_ || !compConfig_) return;
        auto readBus = [this](uint32_t addr, size_t len, uint8_t* out) -> bool {
            for (size_t i = 0; i < len; ++i)
                out[i] = static_cast<uint8_t>(core_->busRead8(core_, addr + static_cast<uint32_t>(i)));
            return true;
        };
        compSnap_ = GbaCompanion::Take(*compConfig_, readBus);
        compUi_ = EmuDenUi::CompanionData{};
        compUi_.ready = compSnap_.ok;
        compUi_.gameTitle = gameName_;
        compUi_.inBattle = compSnap_.inBattle;
        compUi_.playerX = 0;
        compUi_.playerY = 0;
        compUi_.repelSteps = 0;
        compUi_.dexMaxSpecies = compConfig_->national;
        compUi_.placeName = dex_.PlaceOf(compSnap_.mapGroup, compSnap_.mapNum);
        if (compUi_.placeName.empty())
            compUi_.placeName = "Map " + std::to_string(compSnap_.mapGroup) + ":" + std::to_string(compSnap_.mapNum);

        // Party
        hudParty_.clear();
        for (const auto& m : compSnap_.party)
        {
            const std::string spName = m.egg ? std::string("Egg") : CleanFont::Title(dex_.Name(m.species));
            EmuDenUi::CompanionItem ci;
            ci.title = spName;
            ci.subtitle = m.egg ? "Egg" : ("Lv " + std::to_string(m.level) + "  " + std::to_string(m.hp) + "/" + std::to_string(m.maxHp));
            ci.hp = m.hp;
            ci.maxHp = m.maxHp;
            compUi_.party.push_back(ci);

            std::vector<std::string> det;
            det.push_back(spName + "  \xC2\xB7  Lv " + std::to_string(m.level));
            det.push_back("HP: " + std::to_string(m.hp) + " / " + std::to_string(m.maxHp));
            if (m.item > 0) det.push_back("Held item: " + CleanFont::Title(dex_.ItemName(m.item)));
            static const char* const kStatNames[6] = { "HP", "Attack", "Defense", "Speed", "Sp. Atk", "Sp. Def" };
            for (int i = 0; i < 6; ++i)
            {
                char buf[96];
                std::snprintf(buf, sizeof(buf), "%-8s %3d   (IV %2d  \xC2\xB7  EV %3d)", kStatNames[i], m.stats[i], m.iv[i], m.ev[i]);
                det.push_back(buf);
            }
            det.push_back("Moves:");
            for (int i = 0; i < 4; ++i)
                if (m.moves[i] > 0)
                    det.push_back("  " + CleanFont::Title(dex_.Move(m.moves[i])) + "  (" + std::to_string(m.pp[i]) + " PP)");
            compUi_.partyDetails.push_back(std::move(det));

            EmuDenUi::HudMon hm;
            hm.name = spName;
            hm.level = m.level;
            hm.hp = m.hp;
            hm.maxHp = m.maxHp;
            hm.egg = m.egg;
            hudParty_.push_back(std::move(hm));
        }

        // Bag
        for (size_t p = 0; p < compSnap_.pockets.size(); ++p)
        {
            compUi_.pocketNames.push_back(CleanFont::Title(compSnap_.pockets[p].first));
            if (companion_.pocket >= 0 && companion_.pocket != static_cast<int>(p)) continue;
            for (const auto& it : compSnap_.pockets[p].second)
            {
                EmuDenUi::CompanionItem ci;
                ci.title = CleanFont::Title(dex_.ItemName(it.id));
                ci.badge = "x" + std::to_string(it.quantity);
                ci.id = it.id;
                compUi_.bagItems.push_back(ci);
                compUi_.bagDetails.push_back({ ci.title, "In bag: " + std::to_string(it.quantity), "Use items from the in-game Bag menu." });
            }
        }

        // Dex
        const int sp = std::clamp(companion_.dexSpecies, 1, std::max(1, compConfig_->national));
        compUi_.dexSpecies = sp;
        compUi_.dexTitle = "#" + std::to_string(sp) + "  " + CleanFont::Title(dex_.Name(sp));
        if (sp < static_cast<int>(compSnap_.caught.size()) && compSnap_.caught[sp]) compUi_.dexStatus = "Caught";
        else if (sp < static_cast<int>(compSnap_.seen.size()) && compSnap_.seen[sp]) compUi_.dexStatus = "Seen";
        else compUi_.dexStatus = "Not seen";
        const auto st = dex_.Get(sp);
        if (st.ok)
        {
            compUi_.dexStats[0] = st.base[0]; // HP
            compUi_.dexStats[1] = st.base[1]; // Atk
            compUi_.dexStats[2] = st.base[2]; // Def
            compUi_.dexStats[3] = st.base[5]; // Spe
            compUi_.dexStats[4] = st.base[3]; // SpA
            compUi_.dexStats[5] = st.base[4]; // SpD
            std::string ty = CompanionTypes::Valid(st.type1) ? CleanFont::Title(CompanionTypes::Name(st.type1)) : "";
            if (CompanionTypes::Valid(st.type2) && st.type2 != st.type1)
                ty += " / " + CleanFont::Title(CompanionTypes::Name(st.type2));
            compUi_.dexTypes = ty;
            if (st.ability1 > 0)
            {
                std::string ab = "Abilities: " + CleanFont::Title(dex_.Ability(st.ability1));
                if (st.ability2 > 0 && st.ability2 != st.ability1) ab += ", " + CleanFont::Title(dex_.Ability(st.ability2));
                if (st.hidden > 0) ab += " (Hidden: " + CleanFont::Title(dex_.Ability(st.hidden)) + ")";
                compUi_.dexLines.push_back(ab);
            }
        }

        // Battle
        if (compSnap_.inBattle && compSnap_.foe.species > 0)
        {
            compUi_.battleFoeTitle = "Foe: " + CleanFont::Title(dex_.Name(compSnap_.foe.species)) +
                                     "  Lv " + std::to_string(compSnap_.foe.level) +
                                     "  (" + std::to_string(compSnap_.foe.hp) + "/" + std::to_string(compSnap_.foe.maxHp) + " HP)";
            std::string ty = CompanionTypes::Valid(compSnap_.foe.type1) ? CleanFont::Title(CompanionTypes::Name(compSnap_.foe.type1)) : "";
            if (CompanionTypes::Valid(compSnap_.foe.type2) && compSnap_.foe.type2 != compSnap_.foe.type1)
                ty += " / " + CleanFont::Title(CompanionTypes::Name(compSnap_.foe.type2));
            if (!ty.empty()) compUi_.battleLines.push_back("Type: " + ty);
            // Highlight super-effective / resistant types
            std::string weak, resist, immune;
            for (int atk = 0; atk < 18; ++atk)
            {
                if (!CompanionTypes::Valid(atk)) continue;
                const int pct = CompanionTypes::Multiplier(atk, compSnap_.foe.type1, compSnap_.foe.type2);
                const std::string tn = CleanFont::Title(CompanionTypes::Name(atk));
                if (pct == 0)        immune += (immune.empty() ? "" : ", ") + tn;
                else if (pct >= 200) weak += (weak.empty() ? "" : ", ") + tn + (pct >= 400 ? " (4x)" : "");
                else if (pct <= 50)  resist += (resist.empty() ? "" : ", ") + tn;
            }
            if (!weak.empty())   compUi_.battleLines.push_back("Weak to: " + weak);
            if (!resist.empty()) compUi_.battleLines.push_back("Resists: " + resist);
            if (!immune.empty()) compUi_.battleLines.push_back("Immune: " + immune);
        }

        // Guides
        for (const auto& g : GbaGuides::For(gameCode_.c_str()))
            compUi_.guides.push_back({ g.title, g.hint[0] ? g.hint : g.answer, g.answer });
        (void)cfg;
    }

    void HandleCompanionPad(uint32_t pressed)
    {
        companion_.OnPad(
            (pressed & (1u << RETRO_DEVICE_ID_JOYPAD_UP)) != 0,
            (pressed & (1u << RETRO_DEVICE_ID_JOYPAD_DOWN)) != 0,
            (pressed & (1u << RETRO_DEVICE_ID_JOYPAD_LEFT)) != 0,
            (pressed & (1u << RETRO_DEVICE_ID_JOYPAD_RIGHT)) != 0,
            (pressed & (1u << RETRO_DEVICE_ID_JOYPAD_L)) != 0,
            (pressed & (1u << RETRO_DEVICE_ID_JOYPAD_R)) != 0,
            (pressed & (1u << RETRO_DEVICE_ID_JOYPAD_A)) != 0,
            (pressed & (1u << RETRO_DEVICE_ID_JOYPAD_B)) != 0,
            compUi_);
    }

    void HandleNavInput(uint32_t pressed, const InputSnapshot& in, const Config& cfg, bool dualActive)
    {
        if (pressed & (1u << RETRO_DEVICE_ID_JOYPAD_B))
        {
            nav_.open = false;
            return;
        }
        if (cfg.navStyle == 1) // Wheel
        {
            const int w = FdNav::WheelPick(in.leftStickX, in.leftStickY);
            if (w >= 0) nav_.sel = w;
            if (pressed & (1u << RETRO_DEVICE_ID_JOYPAD_LEFT))  nav_.sel = (nav_.sel + FdNav::APPS - 1) % FdNav::APPS;
            if (pressed & (1u << RETRO_DEVICE_ID_JOYPAD_RIGHT)) nav_.sel = (nav_.sel + 1) % FdNav::APPS;
        }
        else
        {
            if (pressed & (1u << RETRO_DEVICE_ID_JOYPAD_LEFT))  nav_.sel = (nav_.sel % 3 == 0) ? nav_.sel + 2 : nav_.sel - 1;
            if (pressed & (1u << RETRO_DEVICE_ID_JOYPAD_RIGHT)) nav_.sel = (nav_.sel % 3 == 2) ? nav_.sel - 2 : nav_.sel + 1;
            if (pressed & (1u << RETRO_DEVICE_ID_JOYPAD_UP))    nav_.sel = (nav_.sel + FdNav::APPS - 3) % FdNav::APPS;
            if (pressed & (1u << RETRO_DEVICE_ID_JOYPAD_DOWN))  nav_.sel = (nav_.sel + 3) % FdNav::APPS;
        }
        if (pressed & (1u << RETRO_DEVICE_ID_JOYPAD_A))
        {
            nav_.open = false;
            switch (nav_.sel)
            {
            case FdNav::PARTY:
                companion_.OpenTab(EmuDenUi::CompanionView::TAB_PARTY);
                if (dualActive) companion_.open = false;
                break;
            case FdNav::BAG:
                companion_.OpenTab(EmuDenUi::CompanionView::TAB_BAG);
                if (dualActive) companion_.open = false;
                break;
            case FdNav::DEX:
                companion_.OpenTab(EmuDenUi::CompanionView::TAB_DEX);
                if (dualActive) companion_.open = false;
                break;
            case FdNav::MAP:
                companion_.OpenTab(EmuDenUi::CompanionView::TAB_MAP);
                if (dualActive) companion_.open = false;
                break;
            case FdNav::COUNT:
                nav_.counterShown = !nav_.counterShown;
                toast_.Show(nav_.counterShown ? "Encounter counter shown" : "Encounter counter hidden", 90);
                break;
            case FdNav::RESET:
                if (nav_.resetAsk && frameCount_ - nav_.resetAsk < 180)
                {
                    Reset();
                    nav_.resetAsk = 0;
                    toast_.Show("Game reset", 90);
                }
                else
                {
                    nav_.resetAsk = frameCount_;
                    nav_.open = true;
                    toast_.Show("Press A again to reset game", 120);
                }
                break;
            case FdNav::FLY:
                toast_.Show("Use Fly from an outdoor field area", 120);
                break;
            case FdNav::PC:
                toast_.Show("PC Box access works on the overworld", 120);
                break;
            case FdNav::REPEL:
                toast_.Show("Repel quick-use activates on the overworld", 120);
                break;
            default:
                break;
            }
        }
    }

    void ComposeOutput(const InputSnapshot& in, const Config& cfg, bool dualActive, OutputFrame& out)
    {
        const int srcW = kGbaW + 2 * wideExtra_;
        const int srcH = kGbaH;

        // Convert mGBA ABGR framebuffer into XRGB8888 (with optional colour correction & day/night tint)
        int tint[3] = { 256, 256, 256 };
        if (cfg.dayNight && !compSnap_.inBattle)
        {
            const int mt = gpField_ ? pk_field_map_type(core_) : -1;
            const bool outdoors = (mt < 0 || mt == 1 || mt == 2 || mt == 3 || mt == 6);
            if (outdoors) DayNightTint(tint);
        }

        std::vector<uint32_t> srcFrame(static_cast<size_t>(srcW) * srcH);
        for (int y = 0; y < srcH; ++y)
        {
            const uint32_t* srow = rawVideo_.data() + static_cast<size_t>(y) * kMaxW;
            uint32_t* drow = srcFrame.data() + static_cast<size_t>(y) * srcW;
            for (int x = 0; x < srcW; ++x)
            {
                uint32_t c = AbgrToXrgb(srow[x]);
                if (cfg.colourCorrection) c = ColorCorrect(c);
                c = ApplyTint(c, tint);
                drow[x] = c;
            }
        }

        const int topW = ComputeBaseWidth(cfg);
        const int topH = ComputeBaseHeight(cfg);
        const int totalH = dualActive ? topH * 2 : topH;
        outPixels_.resize(static_cast<size_t>(topW) * totalH);

        // Upscale GBA picture into top half (xBRZ if enabled, else crisp nearest-neighbour)
        if (cfg.gbaHdFilter >= 2 && topW == srcW * cfg.gbaHdFilter && topH == srcH * cfg.gbaHdFilter)
        {
            xbrz::scale(static_cast<size_t>(cfg.gbaHdFilter), srcFrame.data(), outPixels_.data(), srcW, srcH, xbrz::ColorFormat::RGB);
        }
        else
        {
            for (int y = 0; y < topH; ++y)
            {
                const int sy = y * srcH / topH;
                const uint32_t* srow = srcFrame.data() + static_cast<size_t>(sy) * srcW;
                uint32_t* drow = outPixels_.data() + static_cast<size_t>(y) * topW;
                for (int x = 0; x < topW; ++x)
                {
                    uint32_t c = srow[x * srcW / topW];
                    if (cfg.screenFilter == 1 && (y % 3 == 2 || x % 3 == 2))
                        c = 0xFF000000u | (((c >> 16) & 0xFF) * 224 >> 8) << 16 | (((c >> 8) & 0xFF) * 224 >> 8) << 8 | ((c & 0xFF) * 224 >> 8);
                    else if (cfg.screenFilter == 2 && (y & 1))
                        c = 0xFF000000u | (((c >> 16) & 0xFF) * 200 >> 8) << 16 | (((c >> 8) & 0xFF) * 200 >> 8) << 8 | ((c & 0xFF) * 200 >> 8);
                    drow[x] = c;
                }
            }
        }

        const EmuDenUi::Theme theme = EmuDenUi::ThemeNamed(cfg.EffectiveTheme());
        const float timeSec = static_cast<float>(frameCount_) / 60.0f;

        // Top-screen EmuDEN HUD overlays (Party strip, Encounter pill, Toast, Nav, or 1-screen Companion overlay)
        topCanvas_.Resize(topW, topH);
        topCanvas_.Clear();
        if (cfg.partyHud && !hudParty_.empty() && !companion_.open)
            EmuDenUi::DrawPartyStrip(topCanvas_, hudParty_, theme);
        if (nav_.counterShown)
            EmuDenUi::DrawEncounterPill(topCanvas_, nav_.count, theme);
        if (nav_.open)
        {
            const auto geo = EmuDenUi::LayoutNav(topW, topH, cfg.navStyle);
            bool dim[FdNav::APPS] = {};
            std::string labels[FdNav::APPS];
            if (nav_.resetAsk && frameCount_ - nav_.resetAsk < 180) labels[FdNav::RESET] = "Confirm?";
            EmuDenUi::DrawNav(topCanvas_, geo, nav_, dim, labels, "A Select  \xC2\xB7  B Close  \xC2\xB7  L3 Toggle", cfg.navStyle, theme, timeSec);
        }
        else if (companion_.open && !dualActive)
        {
            companion_.Draw(topCanvas_, compUi_, theme, false, timeSec);
        }
        toast_.Draw(topCanvas_, theme);
        EmuDenUi::CompositeCanvas(outPixels_.data(), topW, totalH, topW, topCanvas_, 0, 0);

        // Bottom half on 2-Screen Devices: Full Interactive EmuDEN Companion Panel!
        if (dualActive)
        {
            botCanvas_.Resize(topW, topH);
            botCanvas_.Clear();
            companion_.Draw(botCanvas_, compUi_, theme, true, timeSec);
            EmuDenUi::CompositeCanvas(outPixels_.data(), topW, totalH, topW, botCanvas_, 0, topH);
        }

        lastOutW_ = static_cast<unsigned>(topW);
        lastOutH_ = static_cast<unsigned>(totalH);
        out.pixels = outPixels_.data();
        out.width = lastOutW_;
        out.height = lastOutH_;
        out.pitchBytes = static_cast<size_t>(topW) * sizeof(uint32_t);
        out.aspectRatio = static_cast<float>(topW) / static_cast<float>(totalH);

        if (dualActive)
        {
            out.numViews = 2;
            out.views[0] = { 0, 0, static_cast<unsigned>(topW), static_cast<unsigned>(topH),
                             0, RETRO_VIDEO_VIEW_EYE_NONE,
                             static_cast<float>(topW) / static_cast<float>(topH) };
            out.views[1] = { 0, static_cast<unsigned>(topH), static_cast<unsigned>(topW), static_cast<unsigned>(topH),
                             1, RETRO_VIDEO_VIEW_EYE_NONE,
                             static_cast<float>(topW) / static_cast<float>(topH) };
        }
        else
        {
            out.numViews = 0;
        }
        (void)in;
    }

    retro_environment_t env_ = nullptr;
    struct mCore* core_ = nullptr;
    struct mAudioBuffer audioOut_{};
    struct mAudioResampler resampler_{};
    std::vector<uint8_t> soldRom_, rom_;
    std::vector<uint32_t> rawVideo_, outPixels_;
    std::string gameCode_, gameName_;
    int gameRev_ = 0;
    bool hasWidePatch_ = false;
    int wideExtra_ = 0;

    bool pkWide_ = false;
    bool gpField_ = false;
    int gpState_ = 0;
    std::vector<GbaGameplay::Write> gpText_, gpTms_, gpHm_;
    GbaGameplay::ExpShareSites gpExp_{};
    std::vector<GbaGameplay::CapSite> gpCap_;
    uint32_t gpWild_ = 0;
    bool gpTextOn_ = false, gpTmsOn_ = false, gpHmOn_ = false;

    GbaFly::Fly fly_;
    GbaBoxes::Boxes boxes_;
    GbaItems::Items items_;
    PkWideCamera::Camera camera_;

    const GbaCompanion::Config* compConfig_ = nullptr;
    GbaCompanion::Snapshot compSnap_;
    GbaDex::Data dex_;
    EmuDenUi::CompanionData compUi_;
    EmuDenUi::CompanionView companion_;
    std::vector<EmuDenUi::HudMon> hudParty_;

    FdNav::State nav_;
    EmuDenUi::Toast toast_;
    Canvas topCanvas_, botCanvas_;

    uint32_t frameCount_ = 0;
    uint32_t prevJoypad_ = 0;
    bool prevPointer_ = false;
    bool wasInBattle_ = false;
    unsigned lastOutW_ = 480, lastOutH_ = 320;
    retro_memory_descriptor memDesc_[2] = {};
};

} // namespace

std::unique_ptr<IRunner> CreateGbaRunner()
{
    return std::make_unique<GbaRunner>();
}

} // namespace FullDexCore
