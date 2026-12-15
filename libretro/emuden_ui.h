// SPDX-FileCopyrightText: Copyright 2026 EmuDEN contributors & FullDex contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// EmuDEN-styled in-game overlays for the FullDex libretro core:
//   - EmuDEN theme palettes matching ui/src/theme.cpp (Dark, Light, Green, Magenta, Amber,
//     High Contrast, High Contrast Dark) + signature #00FFA7 focus selection border.
//   - Rewritten FullDex Nav quick menu (EmuDEN Card & EmuDEN Wheel), smooth CleanFont
//     typography, rounded cards, pill hints, touch & gamepad controls.
//   - Rewritten Companion Panel (Party, Bag, Pokedex, Position/Map, Battle, Guide) for
//     both DS and GBA — renders either as an on-demand 1-screen overlay or as a full
//     interactive bottom-screen panel on 2-screen devices.
//   - EmuDEN-styled Toast pills, Encounter Counter pill, and Compact Party Strip HUD.
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <ctime>
#include <string>
#include <vector>

#include "ui.h"
#include "fulldex_nav.h"

namespace EmuDenUi
{

struct Theme
{
    uint32_t page         = 0xFF07071A;
    uint32_t dialog       = 0xF015152E;
    uint32_t fg           = 0xFFC9CEFF;
    uint32_t fgStrong     = 0xFFF2F4FF;
    uint32_t dim          = 0x9EC9CEFF;
    uint32_t panel        = 0x18C9CEFF;
    uint32_t panelStrong  = 0x30C9CEFF;
    uint32_t border       = 0x2EC9CEFF;
    uint32_t scrim        = 0x88000014;
    uint32_t accent       = 0xFF00FFA7; // EmuDEN signature selection border
    uint32_t hpGreen      = 0xFF2ED47A;
    uint32_t hpYellow     = 0xFFF5B82E;
    uint32_t hpRed        = 0xFFFF5A5F;
    bool light            = false;
};

inline uint32_t WithAlpha(uint32_t rgb, uint8_t a)
{
    return (rgb & 0x00FFFFFFu) | (static_cast<uint32_t>(a) << 24);
}

inline Theme ThemeNamed(const std::string& raw)
{
    std::string k = raw;
    for (char& ch : k)
    {
        if (ch >= 'A' && ch <= 'Z') ch = static_cast<char>(ch - 'A' + 'a');
        else if (ch == ' ' || ch == '-') ch = '_';
    }
    auto make = [](uint32_t page, uint32_t fg, uint32_t dialog, bool light, bool hc = false) {
        Theme t;
        t.page = page;
        t.dialog = WithAlpha(dialog, 0xF2);
        t.fg = fg;
        t.fgStrong = light ? fg : 0xFFF4F6FF;
        t.dim = hc ? fg : WithAlpha(fg, 0x9E);
        t.panel = WithAlpha(fg, hc ? 0x24 : 0x16);
        t.panelStrong = WithAlpha(fg, hc ? 0x48 : 0x2E);
        t.border = WithAlpha(fg, hc ? 0x90 : 0x28);
        t.scrim = light ? 0x64000014 : 0x8C000014;
        t.accent = 0xFF00FFA7;
        t.light = light;
        return t;
    };
    if (k == "light")              return make(0xFFFFFFFF, 0xFF0000FF, 0xFFF3F3FF, true);
    if (k == "green")              return make(0xFFF6FFF8, 0xFF006B3C, 0xFFE6F6EC, true);
    if (k == "magenta")            return make(0xFFFFF7FD, 0xFFB4008F, 0xFFFBE8F6, true);
    if (k == "amber")              return make(0xFF161000, 0xFFFFC24A, 0xFF2A2008, false);
    if (k == "high_contrast")      return make(0xFFFFFFFF, 0xFF000000, 0xFFFFFFFF, true, true);
    if (k == "high_contrast_dark") return make(0xFF000000, 0xFFFFFFFF, 0xFF000000, false, true);
    // Default: EmuDEN Dark
    return make(0xFF07071A, 0xFFC9CEFF, 0xFF15152E, false);
}

// Smooth CleanFont text helpers (with graceful clipping/elision)
inline int Measure(const std::string& text, int px, bool bold = false)
{
    return CleanFont::Width(text, std::max(8, px), bold);
}

inline std::string Elide(const std::string& text, int px, int maxW, bool bold = false)
{
    if (maxW <= 0 || Measure(text, px, bold) <= maxW) return text;
    std::string s = text;
    const std::string dots = "...";
    while (s.size() > 1 && Measure(s + dots, px, bold) > maxW)
    {
        // Trim UTF-8 continuation bytes cleanly
        s.pop_back();
        while (!s.empty() && ((unsigned char)s.back() & 0xC0) == 0x80) s.pop_back();
    }
    return s + dots;
}

inline void DrawText(Canvas& c, int x, int y, const std::string& text, int px, uint32_t argb, bool bold = false)
{
    if (text.empty()) return;
    const int size = std::max(8, px);
    CleanFont::Draw(c, x, y, text, size, argb, bold);
}

// EmuDEN's signature animated #00FFA7 focus selection border
inline void DrawSelectionBorder(Canvas& c, int x, int y, int w, int h, float radius, float thickness,
                                const Theme& t, float timeSec)
{
    const float pulse = 0.85f + 0.15f * std::sin(timeSec * 4.5f);
    const uint8_t a = static_cast<uint8_t>(std::clamp(pulse * 255.0f, 180.0f, 255.0f));
    const uint32_t col = WithAlpha(t.accent, a);
    const int pad = std::max(2, static_cast<int>(std::lround(thickness)));
    Glass::Round(c, x - pad, y - pad, w + pad * 2, h + pad * 2, radius + pad, 0, col, thickness);
}

// Alpha-blends a canvas (overlay) onto an XRGB8888 output frame buffer
inline void CompositeCanvas(uint32_t* dst, int dstW, int dstH, int dstStridePx, const Canvas& src, int offX = 0, int offY = 0)
{
    if (!dst || src.w <= 0 || src.h <= 0 || !src.Dirty()) return;
    const int x0 = std::max(0, src.x0d);
    const int y0 = std::max(0, src.y0d);
    const int x1 = std::min(src.w, src.x1d);
    const int y1 = std::min(src.h, src.y1d);
    for (int y = y0; y < y1; ++y)
    {
        const int dy = y + offY;
        if (dy < 0 || dy >= dstH) continue;
        uint32_t* drow = dst + static_cast<size_t>(dy) * dstStridePx;
        const uint32_t* srow = src.px.data() + static_cast<size_t>(y) * src.w;
        for (int x = x0; x < x1; ++x)
        {
            const int dx = x + offX;
            if (dx < 0 || dx >= dstW) continue;
            const uint32_t sp = srow[x];
            const uint32_t a = sp >> 24;
            if (a == 0) continue;
            if (a == 255)
            {
                drow[dx] = sp | 0xFF000000u;
                continue;
            }
            const uint32_t dp = drow[dx];
            const uint32_t inv = 255 - a;
            const uint32_t r = (((sp >> 16) & 0xFF) * a + ((dp >> 16) & 0xFF) * inv) >> 8;
            const uint32_t g = (((sp >> 8) & 0xFF) * a + ((dp >> 8) & 0xFF) * inv) >> 8;
            const uint32_t b = ((sp & 0xFF) * a + (dp & 0xFF) * inv) >> 8;
            drow[dx] = 0xFF000000u | (r << 16) | (g << 8) | b;
        }
    }
}

// -----------------------------------------------------------------------------
// Toast notifications (matches EmuDEN Stage::DrawToasts pill style)

struct Toast
{
    std::string text;
    int framesLeft = 0;

    void Show(const std::string& msg, int frames = 180)
    {
        text = msg;
        framesLeft = frames;
    }
    void Tick()
    {
        if (framesLeft > 0) --framesLeft;
    }
    void Draw(Canvas& c, const Theme& t) const
    {
        if (framesLeft <= 0 || text.empty() || c.w < 160 || c.h < 120) return;
        const float k = std::clamp(c.h / 720.0f, 0.55f, 1.5f);
        auto K = [&](float v) { return static_cast<int>(std::lround(v * k)); };
        const int fs = std::max(11, K(17));
        const int maxW = c.w - K(64);
        const std::string shown = Elide(text, fs, maxW - K(40), false);
        const int w = std::min(maxW, Measure(shown, fs, false) + K(40));
        const int h = std::max(K(40), fs + K(18));
        const int x = (c.w - w) / 2;
        const int y = K(20);
        Glass::Round(c, x, y, w, h, h * 0.5f, t.dialog, t.panelStrong, std::max(1.2f, 1.5f * k));
        DrawText(c, x + K(20), y + (h + fs * 7 / 10) / 2, shown, fs, t.fgStrong, false);
    }
};

// -----------------------------------------------------------------------------
// Encounter Counter Pill (EmuDEN style)

inline void DrawEncounterPill(Canvas& c, int count, const Theme& t)
{
    if (c.w < 200 || c.h < 120) return;
    const float k = std::clamp(c.h / 720.0f, 0.55f, 1.4f);
    auto K = [&](float v) { return static_cast<int>(std::lround(v * k)); };
    const int fs = std::max(10, K(15));
    const std::string label = std::to_string(std::max(0, count)) + (count == 1 ? " encounter" : " encounters");
    const int w = Measure(label, fs, true) + K(40);
    const int h = std::max(K(32), fs + K(14));
    const int x = c.w - w - K(16);
    const int y = K(16);
    Glass::Round(c, x, y, w, h, h * 0.5f, t.dialog, t.border, std::max(1.0f, 1.5f * k));
    const int dot = std::max(6, K(10));
    Glass::Round(c, x + K(12), y + (h - dot) / 2, dot, dot, dot * 0.5f, t.accent);
    DrawText(c, x + K(28), y + (h + fs * 7 / 10) / 2, label, fs, t.fgStrong, true);
}

// -----------------------------------------------------------------------------
// Compact Party Strip HUD (EmuDEN rounded mini cards)

struct HudMon
{
    std::string name;
    int level = 0;
    int hp = 0, maxHp = 0;
    std::string status;
    bool egg = false;
};

inline uint32_t HpColor(int hp, int maxHp, const Theme& t)
{
    if (maxHp <= 0) return t.dim;
    const float pct = static_cast<float>(hp) / static_cast<float>(maxHp);
    if (pct > 0.5f) return t.hpGreen;
    if (pct > 0.2f) return t.hpYellow;
    return t.hpRed;
}

inline void DrawPartyStrip(Canvas& c, const std::vector<HudMon>& party, const Theme& t)
{
    if (party.empty() || c.w < 260 || c.h < 160) return;
    const float k = std::clamp(c.h / 720.0f, 0.55f, 1.35f);
    auto K = [&](float v) { return static_cast<int>(std::lround(v * k)); };
    const int fs = std::max(9, K(13));
    const int cw = K(142);
    const int ch = K(34);
    const int gap = K(6);
    int x = K(16);
    int y = K(16);
    const int count = std::min<int>(static_cast<int>(party.size()), 6);
    for (int i = 0; i < count; ++i)
    {
        const HudMon& m = party[i];
        Glass::Round(c, x, y, cw, ch, K(9), t.dialog, t.border, std::max(1.0f, 1.2f * k));
        const std::string title = m.egg ? std::string("Egg") : Elide(m.name, fs, cw - K(46), true);
        DrawText(c, x + K(8), y + K(15), title, fs, t.fgStrong, true);
        if (!m.egg)
        {
            const std::string lv = "L" + std::to_string(m.level);
            DrawText(c, x + cw - K(8) - Measure(lv, fs - 1, false), y + K(15), lv, fs - 1, t.dim, false);
            const int bw = cw - K(16);
            const int bh = std::max(3, K(5));
            const int bx = x + K(8), by = y + ch - bh - K(6);
            Glass::Round(c, bx, by, bw, bh, bh * 0.5f, t.panelStrong);
            const int fill = m.maxHp > 0 ? std::clamp(bw * m.hp / m.maxHp, 0, bw) : 0;
            if (fill > 0) Glass::Round(c, bx, by, fill, bh, bh * 0.5f, HpColor(m.hp, m.maxHp, t));
        }
        y += ch + gap;
        if (y + ch > c.h - K(20)) break;
    }
}

// -----------------------------------------------------------------------------
// Rewritten FullDex Nav (EmuDEN Card & EmuDEN Wheel — replaces red watch/neon boxes)

struct NavGeo
{
    int x = 0, y = 0, w = 0, h = 0;
    float k = 1.0f;
    int cx = 0, cy = 0, centerR = 0;
    int tile[FdNav::APPS][4] = {}; // x, y, w, h per app tile
};

inline NavGeo LayoutNav(int outW, int outH, int style)
{
    NavGeo g;
    g.k = std::clamp(std::min(outW / 1280.0f, outH / 720.0f), 0.45f, 1.5f);
    const float k = g.k;
    auto K = [&](float v) { return static_cast<int>(std::lround(v * k)); };
    if (style == 1) // EmuDEN Wheel
    {
        const float R = 190.0f * k;
        const float ts = 68.0f * k;
        g.cx = outW / 2;
        g.cy = outH / 2;
        g.centerR = K(96);
        g.w = g.h = static_cast<int>(std::lround(2 * R + ts + 24 * k));
        g.x = g.cx - g.w / 2;
        g.y = g.cy - g.h / 2;
        for (int i = 0; i < FdNav::APPS; ++i)
        {
            const float a = -1.5707963f + i * 6.2831853f / FdNav::APPS;
            g.tile[i][0] = static_cast<int>(std::lround(g.cx + R * std::cos(a) - ts * 0.5f));
            g.tile[i][1] = static_cast<int>(std::lround(g.cy + R * std::sin(a) - ts * 0.5f));
            g.tile[i][2] = g.tile[i][3] = static_cast<int>(std::lround(ts));
        }
        return g;
    }
    // Style 0: EmuDEN Card (clean rounded surface, bottom-right on wide screens or centered on narrow)
    g.w = K(392);
    g.h = K(432);
    const bool narrow = outW < K(560);
    g.x = narrow ? (outW - g.w) / 2 : outW - g.w - K(36);
    g.y = narrow ? (outH - g.h) / 2 : (outH - g.h) / 2;
    const int padX = K(24);
    const int topY = g.y + K(66);
    const float colW = (g.w - padX * 2) / 3.0f;
    const float rowH = K(102);
    const int ts = K(62);
    for (int i = 0; i < FdNav::APPS; ++i)
    {
        const int col = i % 3, row = i / 3;
        g.tile[i][0] = g.x + padX + static_cast<int>(std::lround(col * colW + (colW - ts) * 0.5f));
        g.tile[i][1] = topY + static_cast<int>(std::lround(row * rowH));
        g.tile[i][2] = ts;
        g.tile[i][3] = ts;
    }
    return g;
}

inline int HitNav(const NavGeo& g, int x, int y)
{
    const int pad = static_cast<int>(std::lround(10 * g.k));
    for (int i = 0; i < FdNav::APPS; ++i)
    {
        const int* t = g.tile[i];
        if (x >= t[0] - pad && x < t[0] + t[2] + pad &&
            y >= t[1] - pad && y < t[1] + t[3] + static_cast<int>(std::lround(26 * g.k)))
            return i;
    }
    return (x >= g.x && x < g.x + g.w && y >= g.y && y < g.y + g.h) ? -2 : -1;
}

inline void DrawNavIcon(Canvas& c, int x, int y, int sz, int appIdx, bool faded, int count, const Theme& t)
{
    const FdNav::App& a = FdNav::Get(appIdx);
    const uint32_t bgTile = faded ? t.panel : a.col;
    const float r = std::max(6.0f, sz * 0.22f);
    Glass::Round(c, x, y, sz, sz, r, bgTile);
    const int px = std::max(1, (sz - std::max(6, sz / 6)) / 16);
    const int ox = x + (sz - px * 16) / 2;
    const int oy = y + (sz - px * 16) / 2;
    auto fade = [&](uint32_t col) -> uint32_t {
        if (!faded) return col;
        return WithAlpha(col, 0x60);
    };
    for (int rr = 0; rr < 16; ++rr)
    {
        for (int qq = 0; qq < 16; ++qq)
        {
            const char ch = a.rows[rr][qq];
            if (ch == '.') continue;
            const uint32_t lite = 0xFF000000u |
                ((((a.col >> 16) & 0xFF) * 45 / 100 + 140) << 16) |
                ((((a.col >> 8) & 0xFF) * 45 / 100 + 140) << 8) |
                ((a.col & 0xFF) * 45 / 100 + 140);
            uint32_t col = ch == 'W' ? 0xFFFFFFFF :
                           ch == 'Y' ? 0xFFFFD640 :
                           ch == 'R' ? 0xFFE23834 :
                           ch == 'K' ? 0xFF1E1E24 :
                           ch == 'G' ? 0xFFB0B0B8 :
                           ch == 'L' ? lite : a.dark;
            c.Fill(ox + qq * px, oy + rr * px, px, px, fade(col));
        }
    }
    if (appIdx == FdNav::COUNT && !faded)
    {
        const int sx = ox + 3 * px, sy = oy + 5 * px, sw = 10 * px, sh = 7 * px;
        c.Fill(sx, sy, sw, sh, 0xFF15152E);
        const std::string num = count > 9999 ? std::string("9999+") : std::to_string(std::max(0, count));
        int fs = std::max(7, static_cast<int>(std::lround(px * 5.8f)));
        while (fs > 7 && Measure(num, fs, true) > sw - px) --fs;
        DrawText(c, sx + (sw - Measure(num, fs, true)) / 2, sy + (sh + fs * 7 / 10) / 2, num, fs, 0xFFFFFFFF, true);
    }
}

inline void DrawNav(Canvas& c, const NavGeo& g, const FdNav::State& s, const bool dim[FdNav::APPS],
                    const std::string label[FdNav::APPS], const std::string& hint, int style,
                    const Theme& t, float timeSec)
{
    const float k = g.k;
    auto K = [&](float v) { return static_cast<int>(std::lround(v * k)); };
    char clockBuf[8] = "--:--";
    const time_t now = std::time(nullptr);
    if (const tm* lt = std::localtime(&now))
        std::snprintf(clockBuf, sizeof(clockBuf), "%02d:%02d", lt->tm_hour, lt->tm_min);

    if (style == 1) // EmuDEN Wheel
    {
        Glass::Round(c, g.cx - g.centerR, g.cy - g.centerR, g.centerR * 2, g.centerR * 2,
                     static_cast<float>(g.centerR), t.dialog, t.border, std::max(1.2f, 2.0f * k));
        for (int i = 0; i < FdNav::APPS; ++i)
        {
            const int* tile = g.tile[i];
            const bool sel = (i == s.sel);
            const int grow = sel ? K(8) : 0;
            const int tx = tile[0] - grow / 2, ty = tile[1] - grow / 2, ts = tile[2] + grow;
            DrawNavIcon(c, tx, ty, ts, i, dim && dim[i], s.count, t);
            if (sel) DrawSelectionBorder(c, tx, ty, ts, ts, std::max(8.0f, ts * 0.22f), std::max(2.0f, 3.0f * k), t, timeSec);
        }
        const int sel = std::clamp(s.sel, 0, FdNav::APPS - 1);
        const std::string name = (label && !label[sel].empty()) ? label[sel] : std::string(FdNav::Get(sel).label);
        const int fs = std::max(11, K(20)), cs = std::max(9, K(13));
        DrawText(c, g.cx - Measure(clockBuf, cs, false) / 2, g.cy - K(18), clockBuf, cs, t.dim, false);
        DrawText(c, g.cx - Measure(name, fs, true) / 2, g.cy + K(12), name, fs, (dim && dim[sel]) ? t.dim : t.fgStrong, true);
    }
    else // EmuDEN Card
    {
        const float radius = std::max(10.0f, 18.0f * k);
        Glass::Round(c, g.x, g.y, g.w, g.h, radius, t.dialog, t.border, std::max(1.2f, 1.8f * k));

        // Header
        const int titleFs = std::max(12, K(19));
        const int clockFs = std::max(10, K(15));
        DrawText(c, g.x + K(24), g.y + K(36), "FullDex Nav", titleFs, t.fgStrong, true);
        DrawText(c, g.x + g.w - K(24) - Measure(clockBuf, clockFs, false), g.y + K(36), clockBuf, clockFs, t.dim, false);
        c.Fill(g.x + K(20), g.y + K(48), g.w - K(40), std::max(1, K(1)), t.border);

        // 3x3 App Grid
        const int ls = std::max(9, K(13));
        for (int i = 0; i < FdNav::APPS; ++i)
        {
            const int* tile = g.tile[i];
            const bool sel = (i == s.sel);
            const bool faded = dim && dim[i];
            if (sel)
            {
                const int px = tile[0] - K(10), py = tile[1] - K(6);
                const int pw = tile[2] + K(20), ph = tile[3] + K(32);
                Glass::Round(c, px, py, pw, ph, std::max(8.0f, 14.0f * k), t.panelStrong);
                DrawSelectionBorder(c, px, py, pw, ph, std::max(8.0f, 14.0f * k), std::max(2.0f, 2.5f * k), t, timeSec);
            }
            DrawNavIcon(c, tile[0], tile[1], tile[2], i, faded, s.count, t);
            const std::string name = (label && !label[i].empty()) ? label[i] : std::string(FdNav::Get(i).label);
            const std::string shown = Elide(name, ls, tile[2] + K(26), sel);
            DrawText(c, tile[0] + (tile[2] - Measure(shown, ls, sel)) / 2,
                     tile[1] + tile[3] + K(18), shown, ls, faded ? t.dim : (sel ? t.fgStrong : t.fg), sel);
        }

        // Bottom hint strip inside card
        if (!hint.empty())
        {
            const int hs = std::max(9, K(13));
            const std::string hShown = Elide(hint, hs, g.w - K(48), false);
            const int hy = g.y + g.h - K(32);
            Glass::Round(c, g.x + K(16), hy, g.w - K(32), K(24), K(8), t.panel);
            DrawText(c, g.x + (g.w - Measure(hShown, hs, false)) / 2, hy + K(17), hShown, hs, t.dim, false);
        }
    }
}

// -----------------------------------------------------------------------------
// Rewritten Companion Panel (Unified EmuDEN Design for BOTH DS and GBA)

struct CompanionItem
{
    std::string title;
    std::string subtitle;
    std::string badge;
    int id = 0;
    int hp = -1, maxHp = -1;
};

struct CompanionData
{
    bool ready = false;
    std::string statusMessage;
    std::string gameTitle;
    std::string placeName;
    int playerX = 0, playerY = 0, repelSteps = 0;
    bool inBattle = false;

    std::vector<CompanionItem> party;
    std::vector<std::vector<std::string>> partyDetails;

    std::vector<std::string> pocketNames;
    std::vector<CompanionItem> bagItems;
    std::vector<std::vector<std::string>> bagDetails; // parallel to bagItems

    int dexSpecies = 1;
    int dexMaxSpecies = 493;
    std::string dexTitle;
    std::string dexStatus; // Caught / Seen / Not seen
    std::string dexTypes;
    std::vector<std::string> dexLines;
    int dexStats[6] = {};

    std::vector<std::string> battleLines;
    std::string battleFoeTitle;
    int battleFoeHp = 0, battleFoeMaxHp = 0;

    struct GuideItem { std::string title, hint, answer; };
    std::vector<GuideItem> guides;

    // Optional region map bitmap (ARGB)
    const uint32_t* mapPixels = nullptr;
    int mapW = 0, mapH = 0;
    bool mapHasMarker = false;
    int mapMarkerX = 0, mapMarkerY = 0;
};

class CompanionView
{
public:
    enum Tab { TAB_PARTY = 0, TAB_BAG = 1, TAB_DEX = 2, TAB_MAP = 3, TAB_BATTLE = 4, TAB_GUIDE = 5, TAB_COUNT = 6 };

    bool open = false;
    int tab = TAB_PARTY;
    int sel = 0;
    int scroll = 0;
    int detailIndex = -1;
    int pocket = -1; // -1 = all
    int dexSpecies = 1;
    int guideIdx = 0;
    bool revealGuide = false;
    bool autoSwitchedBattle = false;
    int tabBeforeBattle = TAB_PARTY;

    // Cached layout metrics for touch hit-testing
    int panelX = 0, panelY = 0, panelW = 0, panelH = 0;
    int tabY = 0, tabH = 0;
    int listY = 0, listH = 0, rowH = 44;
    int footerY = 0, footerH = 38;

    void OpenTab(int t)
    {
        open = true;
        tab = std::clamp(t, 0, TAB_COUNT - 1);
        sel = 0;
        scroll = 0;
        detailIndex = -1;
        revealGuide = false;
    }

    void SyncBattle(bool inBattle)
    {
        if (inBattle && !autoSwitchedBattle)
        {
            tabBeforeBattle = tab;
            tab = TAB_BATTLE;
            detailIndex = -1;
            sel = 0;
            scroll = 0;
            autoSwitchedBattle = true;
        }
        else if (!inBattle && autoSwitchedBattle)
        {
            tab = tabBeforeBattle;
            detailIndex = -1;
            sel = 0;
            scroll = 0;
            autoSwitchedBattle = false;
        }
    }

    void OnPad(bool up, bool down, bool left, bool right, bool lBtn, bool rBtn, bool aBtn, bool bBtn,
               const CompanionData& d)
    {
        if (lBtn) { tab = (tab + TAB_COUNT - 1) % TAB_COUNT; sel = scroll = 0; detailIndex = -1; revealGuide = false; return; }
        if (rBtn) { tab = (tab + 1) % TAB_COUNT; sel = scroll = 0; detailIndex = -1; revealGuide = false; return; }
        if (bBtn)
        {
            if (detailIndex >= 0) { detailIndex = -1; scroll = 0; }
            else open = false;
            return;
        }
        if (tab == TAB_PARTY)
        {
            if (detailIndex < 0)
            {
                const int n = static_cast<int>(d.party.size());
                if (n > 0)
                {
                    if (up) sel = (sel + n - 1) % n;
                    if (down) sel = (sel + 1) % n;
                    if (aBtn) { detailIndex = sel; scroll = 0; }
                }
            }
            else
            {
                if (up && scroll > 0) --scroll;
                if (down) ++scroll;
            }
        }
        else if (tab == TAB_BAG)
        {
            if (detailIndex < 0)
            {
                const int n = static_cast<int>(d.bagItems.size());
                if (left && !d.pocketNames.empty()) { pocket = pocket < 0 ? static_cast<int>(d.pocketNames.size()) - 1 : pocket - 1; sel = scroll = 0; }
                if (right && !d.pocketNames.empty()) { pocket = pocket + 1 >= static_cast<int>(d.pocketNames.size()) ? -1 : pocket + 1; sel = scroll = 0; }
                if (n > 0)
                {
                    if (up) sel = std::max(0, sel - 1);
                    if (down) sel = std::min(n - 1, sel + 1);
                    if (aBtn) { detailIndex = sel; scroll = 0; }
                }
            }
            else
            {
                if (up && scroll > 0) --scroll;
                if (down) ++scroll;
            }
        }
        else if (tab == TAB_DEX)
        {
            const int maxSp = std::max(1, d.dexMaxSpecies);
            if (left) { dexSpecies = dexSpecies > 1 ? dexSpecies - 1 : maxSp; scroll = 0; }
            if (right) { dexSpecies = dexSpecies < maxSp ? dexSpecies + 1 : 1; scroll = 0; }
            if (up && scroll > 0) --scroll;
            if (down) ++scroll;
        }
        else if (tab == TAB_GUIDE)
        {
            const int n = static_cast<int>(d.guides.size());
            if (n > 0)
            {
                if (left) { guideIdx = (guideIdx + n - 1) % n; revealGuide = false; }
                if (right) { guideIdx = (guideIdx + 1) % n; revealGuide = false; }
                if (aBtn) revealGuide = !revealGuide;
            }
        }
        else
        {
            if (up && scroll > 0) --scroll;
            if (down) ++scroll;
        }
    }

    bool OnTouch(int x, int y, const CompanionData& d)
    {
        if (x < panelX || x >= panelX + panelW || y < panelY || y >= panelY + panelH)
            return false;
        // Tab bar hit
        if (y >= tabY && y < tabY + tabH)
        {
            const int tw = std::max(1, (panelW - 32) / TAB_COUNT);
            const int idx = std::clamp((x - (panelX + 16)) / tw, 0, TAB_COUNT - 1);
            tab = idx;
            sel = scroll = 0;
            detailIndex = -1;
            revealGuide = false;
            return true;
        }
        // Footer buttons (Prev / Action / Next)
        if (y >= footerY && y < footerY + footerH)
        {
            const int third = panelW / 3;
            const int relX = x - panelX;
            if (relX < third)
            {
                OnPad(false, false, true, false, false, false, false, false, d);
            }
            else if (relX >= third * 2)
            {
                OnPad(false, false, false, true, false, false, false, false, d);
            }
            else
            {
                if (detailIndex >= 0) { detailIndex = -1; scroll = 0; }
                else if (tab == TAB_GUIDE) revealGuide = !revealGuide;
                else if (scroll > 0) scroll = 0;
            }
            return true;
        }
        // List items hit
        if (y >= listY && y < listY + listH && rowH > 0)
        {
            const int row = scroll + (y - listY) / rowH;
            if (tab == TAB_PARTY && detailIndex < 0 && row >= 0 && row < static_cast<int>(d.party.size()))
            {
                sel = row;
                detailIndex = row;
                scroll = 0;
                return true;
            }
            if (tab == TAB_BAG && detailIndex < 0 && row >= 0 && row < static_cast<int>(d.bagItems.size()))
            {
                sel = row;
                detailIndex = row;
                scroll = 0;
                return true;
            }
        }
        return true;
    }

    // Draws the EmuDEN Companion into `c`. If `fullSurface` is true (2-screen bottom display),
    // fills the entire canvas cleanly; if false (1-screen overlay), draws a floating EmuDEN modal card over a scrim.
    void Draw(Canvas& c, const CompanionData& d, const Theme& t, bool fullSurface, float timeSec)
    {
        if (c.w < 160 || c.h < 120) return;
        const float k = std::clamp(std::min(c.w / 854.0f, c.h / 480.0f), 0.55f, 1.8f);
        auto K = [&](float v) { return static_cast<int>(std::lround(v * k)); };

        if (fullSurface)
        {
            c.Fill(0, 0, c.w, c.h, t.page);
            panelX = 0; panelY = 0; panelW = c.w; panelH = c.h;
        }
        else
        {
            c.Fill(0, 0, c.w, c.h, t.scrim);
            panelW = std::min(c.w - K(48), K(780));
            panelH = std::min(c.h - K(40), K(440));
            panelX = (c.w - panelW) / 2;
            panelY = (c.h - panelH) / 2;
            Glass::Round(c, panelX, panelY, panelW, panelH, std::max(10.0f, 16.0f * k), t.dialog, t.border, std::max(1.2f, 1.8f * k));
        }

        const int pad = K(16);
        const int headerFs = std::max(13, K(19));
        const int subFs = std::max(10, K(13));
        const int bodyFs = std::max(10, K(15));

        // Header bar
        const std::string headerTitle = d.gameTitle.empty() ? std::string("FullDex Companion") : d.gameTitle;
        DrawText(c, panelX + pad, panelY + K(28), Elide(headerTitle, headerFs, panelW - pad * 2 - K(160), true), headerFs, t.fgStrong, true);
        if (!d.placeName.empty())
        {
            const std::string loc = Elide(d.placeName, subFs, K(200), false);
            const int lw = Measure(loc, subFs, false) + K(18);
            const int lh = K(22);
            const int lx = panelX + panelW - pad - lw;
            const int ly = panelY + K(11);
            Glass::Round(c, lx, ly, lw, lh, lh * 0.5f, t.panel);
            DrawText(c, lx + K(9), ly + K(15), loc, subFs, t.dim, false);
        }

        // Tabs bar
        static const char* const kTabs[TAB_COUNT] = { "Party", "Bag", "Pok\xC3\xA9" "dex", "Map", "Battle", "Guide" };
        tabY = panelY + K(42);
        tabH = K(32);
        const int tabAreaW = panelW - pad * 2;
        const int tw = std::max(1, tabAreaW / TAB_COUNT);
        for (int i = 0; i < TAB_COUNT; ++i)
        {
            const int tx = panelX + pad + i * tw;
            const int w = tw - K(4);
            const bool active = (i == tab);
            Glass::Round(c, tx, tabY, w, tabH, K(8), active ? t.panelStrong : t.panel);
            if (active)
            {
                const int barH = std::max(2, K(3));
                Glass::Round(c, tx + K(8), tabY + tabH - barH, w - K(16), barH, barH * 0.5f, t.accent);
            }
            const std::string lbl = Elide(kTabs[i], subFs, w - K(8), active);
            DrawText(c, tx + (w - Measure(lbl, subFs, active)) / 2, tabY + K(21), lbl, subFs,
                     active ? t.fgStrong : t.dim, active);
        }

        // Content area
        listY = tabY + tabH + K(12);
        footerH = K(36);
        footerY = panelY + panelH - footerH - K(8);
        listH = std::max(40, footerY - listY - K(8));
        rowH = K(48);

        auto drawLines = [&](const std::vector<std::string>& lines) {
            const int lh = std::max(16, K(22));
            const int visible = std::max(1, listH / lh);
            const int maxScroll = std::max(0, static_cast<int>(lines.size()) - visible);
            scroll = std::clamp(scroll, 0, maxScroll);
            for (int i = 0; i < visible && scroll + i < static_cast<int>(lines.size()); ++i)
            {
                const std::string line = Elide(lines[scroll + i], bodyFs, panelW - pad * 2 - K(8), i == 0 && scroll == 0);
                DrawText(c, panelX + pad + K(4), listY + i * lh + K(16), line, bodyFs,
                         (i == 0 && scroll == 0) ? t.fgStrong : t.fg, i == 0 && scroll == 0);
            }
        };

        if (!d.ready)
        {
            std::vector<std::string> msg;
            msg.push_back(d.statusMessage.empty() ? "Waiting for live game data..." : d.statusMessage);
            msg.push_back("Start or continue your adventure to populate live Party, Bag, Pok\xC3\xA9" "dex and Battle info.");
            drawLines(msg);
        }
        else if (tab == TAB_PARTY)
        {
            if (detailIndex >= 0 && detailIndex < static_cast<int>(d.partyDetails.size()))
            {
                drawLines(d.partyDetails[detailIndex]);
            }
            else if (d.party.empty())
            {
                drawLines({ "No Pok\xC3\xA9mon in your party yet." });
            }
            else
            {
                const int visible = std::max(1, listH / rowH);
                sel = std::clamp(sel, 0, static_cast<int>(d.party.size()) - 1);
                if (sel < scroll) scroll = sel;
                if (sel >= scroll + visible) scroll = sel - visible + 1;
                for (int i = 0; i < visible && scroll + i < static_cast<int>(d.party.size()); ++i)
                {
                    const int idx = scroll + i;
                    const CompanionItem& item = d.party[idx];
                    const int ry = listY + i * rowH;
                    const int rw = panelW - pad * 2;
                    const int rh = rowH - K(6);
                    const bool active = (idx == sel);
                    Glass::Round(c, panelX + pad, ry, rw, rh, K(10), active ? t.panelStrong : t.panel);
                    if (active) DrawSelectionBorder(c, panelX + pad, ry, rw, rh, K(10), std::max(1.5f, 2.0f * k), t, timeSec);

                    DrawText(c, panelX + pad + K(14), ry + K(19), Elide(item.title, bodyFs, rw / 2, true), bodyFs, t.fgStrong, true);
                    if (!item.subtitle.empty())
                    {
                        const int sw = Measure(item.subtitle, subFs, false);
                        DrawText(c, panelX + pad + rw - K(14) - sw, ry + K(19), item.subtitle, subFs, t.dim, false);
                    }
                    if (item.maxHp > 0)
                    {
                        const int bx = panelX + pad + K(14);
                        const int by = ry + rh - K(11);
                        const int bw = rw - K(28);
                        const int bh = std::max(4, K(6));
                        Glass::Round(c, bx, by, bw, bh, bh * 0.5f, t.panelStrong);
                        const int fill = std::clamp(bw * item.hp / item.maxHp, 0, bw);
                        if (fill > 0) Glass::Round(c, bx, by, fill, bh, bh * 0.5f, HpColor(item.hp, item.maxHp, t));
                    }
                }
            }
        }
        else if (tab == TAB_BAG)
        {
            if (detailIndex >= 0 && detailIndex < static_cast<int>(d.bagDetails.size()))
            {
                drawLines(d.bagDetails[detailIndex]);
            }
            else if (d.bagItems.empty())
            {
                drawLines({ "This pocket is empty." });
            }
            else
            {
                rowH = K(34);
                const int visible = std::max(1, listH / rowH);
                sel = std::clamp(sel, 0, static_cast<int>(d.bagItems.size()) - 1);
                if (sel < scroll) scroll = sel;
                if (sel >= scroll + visible) scroll = sel - visible + 1;
                for (int i = 0; i < visible && scroll + i < static_cast<int>(d.bagItems.size()); ++i)
                {
                    const int idx = scroll + i;
                    const CompanionItem& item = d.bagItems[idx];
                    const int ry = listY + i * rowH;
                    const int rw = panelW - pad * 2;
                    const int rh = rowH - K(4);
                    const bool active = (idx == sel);
                    Glass::Round(c, panelX + pad, ry, rw, rh, K(8), active ? t.panelStrong : t.panel);
                    if (active) DrawSelectionBorder(c, panelX + pad, ry, rw, rh, K(8), std::max(1.5f, 2.0f * k), t, timeSec);
                    DrawText(c, panelX + pad + K(12), ry + K(20), Elide(item.title, bodyFs, rw - K(90), active), bodyFs,
                             active ? t.fgStrong : t.fg, active);
                    if (!item.badge.empty())
                    {
                        const int bw = Measure(item.badge, subFs, true);
                        DrawText(c, panelX + pad + rw - K(12) - bw, ry + K(20), item.badge, subFs, t.dim, true);
                    }
                }
            }
        }
        else if (tab == TAB_DEX)
        {
            std::vector<std::string> out;
            out.push_back(d.dexTitle.empty() ? ("#" + std::to_string(dexSpecies)) : d.dexTitle);
            if (!d.dexStatus.empty() || !d.dexTypes.empty())
                out.push_back(d.dexStatus + (d.dexStatus.empty() || d.dexTypes.empty() ? "" : "  \xC2\xB7  ") + d.dexTypes);
            // Draw base stat bars if populated
            int statSum = 0;
            for (int v : d.dexStats) statSum += v;
            if (statSum > 0)
            {
                char sbuf[128];
                std::snprintf(sbuf, sizeof(sbuf), "Base Stats (%d)  HP %d  Atk %d  Def %d  SpA %d  SpD %d  Spe %d",
                              statSum, d.dexStats[0], d.dexStats[1], d.dexStats[2], d.dexStats[4], d.dexStats[5], d.dexStats[3]);
                out.push_back(sbuf);
            }
            for (const auto& l : d.dexLines) out.push_back(l);
            drawLines(out);
        }
        else if (tab == TAB_MAP)
        {
            std::vector<std::string> info;
            info.push_back(d.placeName.empty() ? "Current Location" : d.placeName);
            char posBuf[96];
            std::snprintf(posBuf, sizeof(posBuf), "Position: X %d, Y %d   \xC2\xB7   Repel steps: %d", d.playerX, d.playerY, d.repelSteps);
            info.push_back(posBuf);
            drawLines(info);
            if (d.mapPixels && d.mapW > 0 && d.mapH > 0)
            {
                const int availH = std::max(40, listH - K(52));
                const int availW = panelW - pad * 2;
                int mh = availH;
                int mw = mh * d.mapW / d.mapH;
                if (mw > availW) { mw = availW; mh = mw * d.mapH / d.mapW; }
                const int mx0 = panelX + (panelW - mw) / 2;
                const int my0 = listY + K(48) + (availH - mh) / 2;
                Glass::Mark(c, mx0, my0, mx0 + mw, my0 + mh);
                for (int y = 0; y < mh; ++y)
                {
                    const int sy = y * d.mapH / mh;
                    for (int x = 0; x < mw; ++x)
                    {
                        const int sx = x * d.mapW / mw;
                        c.px[static_cast<size_t>(my0 + y) * c.w + (mx0 + x)] = d.mapPixels[static_cast<size_t>(sy) * d.mapW + sx] | 0xFF000000u;
                    }
                }
                Glass::Round(c, mx0, my0, mw, mh, 0, 0, t.border, 1.5f);
                if (d.mapHasMarker)
                {
                    const int px = mx0 + d.mapMarkerX * mw / d.mapW;
                    const int py = my0 + d.mapMarkerY * mh / d.mapH;
                    Glass::Round(c, px - K(6), py - K(6), K(12), K(12), K(6), t.page);
                    Glass::Round(c, px - K(4), py - K(4), K(8), K(8), K(4), t.accent);
                }
            }
        }
        else if (tab == TAB_BATTLE)
        {
            if (d.battleLines.empty() && d.battleFoeTitle.empty())
            {
                drawLines({ "Not currently in battle.", "When a battle begins, opponent types and move matchups appear here automatically." });
            }
            else
            {
                std::vector<std::string> out;
                if (!d.battleFoeTitle.empty()) out.push_back(d.battleFoeTitle);
                for (const auto& l : d.battleLines) out.push_back(l);
                drawLines(out);
            }
        }
        else if (tab == TAB_GUIDE)
        {
            if (d.guides.empty())
            {
                drawLines({ "No guide entries available for this game." });
            }
            else
            {
                guideIdx = std::clamp(guideIdx, 0, static_cast<int>(d.guides.size()) - 1);
                const auto& g = d.guides[guideIdx];
                std::vector<std::string> out;
                out.push_back(std::to_string(guideIdx + 1) + "/" + std::to_string(d.guides.size()) + "  \xC2\xB7  " + g.title);
                out.push_back(revealGuide ? g.answer : g.hint);
                if (!revealGuide) out.push_back("Press A or tap Reveal to show full answer.");
                drawLines(out);
            }
        }

        // EmuDEN Footer Hint Bar
        Glass::Round(c, panelX + pad, footerY, panelW - pad * 2, footerH, K(10), t.panel);
        std::string leftLbl = (tab == TAB_BAG && detailIndex < 0) ? "\xE2\x80\xB9 Pocket" : "\xE2\x80\xB9 Prev";
        std::string midLbl = detailIndex >= 0 ? "Back" : (tab == TAB_GUIDE ? (revealGuide ? "Hide Answer" : "Reveal Answer") : (fullSurface ? "L/R Switch Tab" : "B Close"));
        std::string rightLbl = (tab == TAB_BAG && detailIndex < 0) ? "Pocket \xE2\x80\xBA" : "Next \xE2\x80\xBA";
        const int fy = footerY + K(23);
        DrawText(c, panelX + pad + K(14), fy, leftLbl, subFs, t.fg, false);
        DrawText(c, panelX + (panelW - Measure(midLbl, subFs, true)) / 2, fy, midLbl, subFs, t.fgStrong, true);
        DrawText(c, panelX + panelW - pad - K(14) - Measure(rightLbl, subFs, false), fy, rightLbl, subFs, t.fg, false);
    }
};

} // namespace EmuDenUi
