// Pictures made smaller with an area (box) filter, for the textures the window draws much smaller
// than their source (the panel legends, the faceplate, the logos): the GPU's linear filter only
// reads 4 texels per pixel, so a picture drawn at a third of its size loses pixels and its thin
// strokes break up. These copies are made at the window's real pixel size (and again when it
// changes) and drawn about 1:1.
#pragma once
#include <SDL.h>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

// ARGB8888 (straight alpha) sw x sh -> dw x dh, averaged over the area each output pixel covers
// (premultiplied while averaging). Meant for dw <= sw and dh <= sh.
inline std::vector<uint32_t> hq_shrink(const uint32_t *src, int sw, int sh, int dw, int dh) {
    // per output column / row: the source span [a, b)
    auto spans = [](int s, int d, std::vector<int> &i0, std::vector<std::vector<float>> &wt) {
        const double k = (double)s / d;
        i0.resize(d); wt.resize(d);
        for (int o = 0; o < d; o++) {
            double a = o * k, b = (o + 1) * k;
            int ia = (int)std::floor(a), ib = std::min(s, (int)std::ceil(b));
            i0[o] = ia; wt[o].clear();
            for (int i = ia; i < ib; i++) wt[o].push_back((float)((std::min(b, i + 1.0) - std::max(a, (double)i)) / k));
        }
    };
    std::vector<int> x0, y0; std::vector<std::vector<float>> xw, yw;
    spans(sw, dw, x0, xw); spans(sh, dh, y0, yw);
    // horizontal pass into premultiplied floats
    std::vector<float> tmp((size_t)dw * sh * 4);
    for (int y = 0; y < sh; y++) {
        const uint32_t *row = src + (size_t)y * sw;
        float *t = &tmp[(size_t)y * dw * 4];
        for (int o = 0; o < dw; o++) {
            float a = 0, r = 0, g = 0, b = 0;
            for (size_t k = 0; k < xw[o].size(); k++) {
                uint32_t p = row[x0[o] + (int)k];
                float w = xw[o][k], al = (p >> 24) * w;
                a += al; r += ((p >> 16) & 255) * al; g += ((p >> 8) & 255) * al; b += (p & 255) * al;
            }
            t[o * 4] = a; t[o * 4 + 1] = r; t[o * 4 + 2] = g; t[o * 4 + 3] = b;
        }
    }
    std::vector<uint32_t> out((size_t)dw * dh);
    for (int o = 0; o < dh; o++) {
        for (int x = 0; x < dw; x++) {
            float a = 0, r = 0, g = 0, b = 0;
            for (size_t k = 0; k < yw[o].size(); k++) {
                const float *t = &tmp[((size_t)(y0[o] + (int)k) * dw + x) * 4];
                float w = yw[o][k];
                a += t[0] * w; r += t[1] * w; g += t[2] * w; b += t[3] * w;
            }
            uint32_t A = (uint32_t)std::clamp((int)(a + 0.5f), 0, 255), R = 0, G = 0, B = 0;
            if (a > 0) {
                R = (uint32_t)std::clamp((int)(r / a + 0.5f), 0, 255);
                G = (uint32_t)std::clamp((int)(g / a + 0.5f), 0, 255);
                B = (uint32_t)std::clamp((int)(b / a + 0.5f), 0, 255);
            }
            out[(size_t)o * dw + x] = (A << 24) | (R << 16) | (G << 8) | B;
        }
    }
    return out;
}

// a texture of src drawn at dw x dh window pixels: shrunk with hq_shrink when that is smaller
// than the source, nullptr otherwise (draw the source texture: the linear filter is good enough
// for enlarging)
inline SDL_Texture *hq_texture(SDL_Renderer *R, const uint32_t *src, int sw, int sh, int dw, int dh) {
    if (dw <= 0 || dh <= 0 || (dw >= sw && dh >= sh)) return nullptr;
    dw = std::min(dw, sw); dh = std::min(dh, sh);
    std::vector<uint32_t> px = hq_shrink(src, sw, sh, dw, dh);
    SDL_Texture *t = SDL_CreateTexture(R, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STATIC, dw, dh);
    if (!t) return nullptr;
    SDL_UpdateTexture(t, nullptr, px.data(), dw * 4);
    SDL_SetTextureBlendMode(t, SDL_BLENDMODE_BLEND);
    SDL_SetTextureScaleMode(t, SDL_ScaleModeLinear);
    return t;
}

// window pixels per logical unit (the renderer's logical-size scale)
inline float hq_pixel_scale(SDL_Renderer *R) {
    float sx = 1, sy = 1;
    SDL_RenderGetScale(R, &sx, &sy);
    return std::min(sx, sy);
}
