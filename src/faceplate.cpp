// See faceplate.h.
#include "faceplate.h"
#include "u8file.h"
#include "hq_scale.h"
#include <filesystem>
#include <cstdio>
#include <cstdlib>
#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_PNG
#define STBI_NO_STDIO
#if defined(__clang__)
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wunused-function"
#elif defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#pragma GCC diagnostic ignored "-Wmisleading-indentation"
#endif
#include "../third_party/stb/stb_image.h"
#if defined(__clang__)
#pragma clang diagnostic pop
#elif defined(__GNUC__)
#pragma GCC diagnostic pop
#endif

namespace fs = std::filesystem;

Faceplate::~Faceplate() { if (tex) SDL_DestroyTexture(tex); if (fit) SDL_DestroyTexture(fit); }

static bool mtime(const std::string &p, long long &t) {
    std::error_code ec;
    if (!fs::is_regular_file(fs::u8path(p), ec)) return false;
    auto w = fs::last_write_time(fs::u8path(p), ec);
    if (ec) return false;
    t = (long long)w.time_since_epoch().count();
    return true;
}

void Faceplate::reload(SDL_Renderer *R) {
    std::string found; long long st = 0;
    for (auto &p : paths) if (mtime(p, st)) { found = p; break; }
    if (found == loaded && st == stamp) return;
    if (tex) { SDL_DestroyTexture(tex); tex = nullptr; }
    if (fit) { SDL_DestroyTexture(fit); fit = nullptr; }
    fit_w = fit_h = 0; argb.clear();
    loaded = found; stamp = st;
    if (found.empty()) return;
    std::vector<unsigned char> data;
    if (FILE *f = u8fopen(found.c_str(), "rb")) {
        unsigned char buf[65536]; size_t n;
        while ((n = fread(buf, 1, sizeof buf, f)) > 0) data.insert(data.end(), buf, buf + n);
        fclose(f);
    }
    int w = 0, h = 0, comp = 0;
    unsigned char *px = data.empty() ? nullptr : stbi_load_from_memory(data.data(), (int)data.size(), &w, &h, &comp, 4);
    if (!px) { fprintf(stderr, "faceplate: cannot read %s\n", found.c_str()); return; }
    SDL_SetHint(SDL_HINT_RENDER_SCALE_QUALITY, "1");
    tex = SDL_CreateTexture(R, SDL_PIXELFORMAT_RGBA32, SDL_TEXTUREACCESS_STATIC, w, h);
    if (tex) {
        SDL_UpdateTexture(tex, nullptr, px, w * 4);
        SDL_SetTextureBlendMode(tex, SDL_BLENDMODE_BLEND);
    }
    argb.resize((size_t)w * h); pw = w; ph = h;
    for (size_t i = 0; i < argb.size(); i++) {
        const unsigned char *q = px + i * 4;
        argb[i] = ((uint32_t)q[3] << 24) | ((uint32_t)q[0] << 16) | ((uint32_t)q[1] << 8) | q[2];
    }
    stbi_image_free(px);
}

void Faceplate::draw(SDL_Renderer *R, const SDL_Rect &dst) {
    const uint32_t t = SDL_GetTicks();
    if (checked == 0 || t - checked >= 1000) { checked = t ? t : 1; reload(R); }
    if (!tex) return;
    const float ps = hq_pixel_scale(R);
    const int w = (int)std::lround(dst.w * ps), h = (int)std::lround(dst.h * ps);
    if (w != fit_w || h != fit_h) {
        if (fit) SDL_DestroyTexture(fit);
        fit = argb.empty() ? nullptr : hq_texture(R, argb.data(), pw, ph, w, h);
        fit_w = w; fit_h = h;
    }
    SDL_RenderCopy(R, fit ? fit : tex, nullptr, &dst);
}
