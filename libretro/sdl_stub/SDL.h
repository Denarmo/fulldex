// Minimal SDL2 compatibility shim for fulldex_libretro (zero SDL2 runtime dependency).
#pragma once
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <chrono>

typedef uint8_t  Uint8;
typedef uint16_t Uint16;
typedef uint32_t Uint32;
typedef uint64_t Uint64;
typedef int8_t   Sint8;
typedef int16_t  Sint16;
typedef int32_t  Sint32;
typedef int64_t  Sint64;

struct SDL_Rect
{
    int x = 0, y = 0, w = 0, h = 0;
};

struct SDL_RWops
{
    FILE* fp = nullptr;
};

inline SDL_RWops* SDL_RWFromFile(const char* file, const char* mode)
{
    if (!file || !mode) return nullptr;
    FILE* f = std::fopen(file, mode);
    if (!f) return nullptr;
    auto* rw = new SDL_RWops;
    rw->fp = f;
    return rw;
}

inline Sint64 SDL_RWsize(SDL_RWops* rw)
{
    if (!rw || !rw->fp) return -1;
    const long pos = std::ftell(rw->fp);
    if (std::fseek(rw->fp, 0, SEEK_END) != 0) return -1;
    const long len = std::ftell(rw->fp);
    std::fseek(rw->fp, pos, SEEK_SET);
    return (Sint64)len;
}

inline size_t SDL_RWread(SDL_RWops* rw, void* ptr, size_t size, size_t maxnum)
{
    if (!rw || !rw->fp) return 0;
    return std::fread(ptr, size, maxnum, rw->fp);
}

inline size_t SDL_RWwrite(SDL_RWops* rw, const void* ptr, size_t size, size_t num)
{
    if (!rw || !rw->fp) return 0;
    return std::fwrite(ptr, size, num, rw->fp);
}

inline int SDL_RWclose(SDL_RWops* rw)
{
    if (!rw) return -1;
    int r = rw->fp ? std::fclose(rw->fp) : 0;
    delete rw;
    return r;
}

inline Uint32 SDL_GetTicks()
{
    using namespace std::chrono;
    static const auto t0 = steady_clock::now();
    return (Uint32)duration_cast<milliseconds>(steady_clock::now() - t0).count();
}
