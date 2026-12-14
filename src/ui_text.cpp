#include "ui_text.h"
#include "ui_font.h"
#include "label_font.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#define STB_TRUETYPE_IMPLEMENTATION
#define STBTT_STATIC
#include "../third_party/stb/stb_truetype.h"
#include <vector>

namespace {
// UTF-8 -> Latin-1 code points (others mapped to something close, or '?')
std::vector<int> decode(const std::string &s) {
    std::vector<int> out;
    for (size_t i = 0; i < s.size(); ) {
        unsigned char c = (unsigned char)s[i];
        int cp, n;
        if (c < 0x80) { cp = c; n = 1; }
        else if ((c & 0xe0) == 0xc0 && i + 1 < s.size()) { cp = ((c & 0x1f) << 6) | (s[i + 1] & 0x3f); n = 2; }
        else if ((c & 0xf0) == 0xe0 && i + 2 < s.size()) { cp = ((c & 0x0f) << 12) | ((s[i + 1] & 0x3f) << 6) | (s[i + 2] & 0x3f); n = 3; }
        else if ((c & 0xf8) == 0xf0 && i + 3 < s.size()) { cp = 0x10000; n = 4; }
        else { cp = c; n = 1; }      // stray Latin-1 byte
        i += n;
        if (cp == 0x2022 || cp == 0x00b7) cp = 0xb7;
        else if (cp == 0x2013 || cp == 0x2014) cp = '-';
        else if (cp == 0x2192) cp = '>';
        else if (cp == 0x2190) cp = '<';
        else if (cp == 0x2026) { out.push_back('.'); out.push_back('.'); cp = '.'; }
        else if (cp == 0x2018 || cp == 0x2019) cp = '\'';
        else if (cp == 0x201c || cp == 0x201d) cp = '"';
        if (cp < 32 || (cp > 126 && cp < 160) || cp > 255) cp = '?';
        out.push_back(cp);
    }
    return out;
}
int index_of(int cp) { return cp < 127 ? cp - 32 : 95 + (cp - 160); }

// The floppy labels' face: Sylfaen (the serif of the Ensoniq sound disk labels) when the computer has it
// (it comes with Windows; it is not part of this program), else the built-in FreeSerif. Looked for in the
// system's font folders and in a "fonts" folder next to the program. Rendered once, like the built-in faces
// (same size, 2x oversampled, 4-bit alpha).
std::string find_sylfaen() {
    namespace fs = std::filesystem;
    std::vector<fs::path> dirs;
#if defined(_WIN32)
    if (const char *w = getenv("WINDIR")) dirs.push_back(fs::u8path(w) / "Fonts");
    if (const char *l = getenv("LOCALAPPDATA")) dirs.push_back(fs::u8path(l) / "Microsoft" / "Windows" / "Fonts");
    dirs.push_back("C:/Windows/Fonts");
#elif defined(__APPLE__)
    dirs = { "/Library/Fonts", "/Library/Fonts/Microsoft", "/System/Library/Fonts/Supplemental", "/System/Library/Fonts" };
    if (const char *h = getenv("HOME")) dirs.push_back(fs::u8path(h) / "Library" / "Fonts");
#else
    dirs = { "/usr/share/fonts", "/usr/local/share/fonts" };
    if (const char *h = getenv("HOME")) { dirs.push_back(fs::u8path(h) / ".fonts"); dirs.push_back(fs::u8path(h) / ".local" / "share" / "fonts"); }
#endif
    if (char *b = SDL_GetBasePath()) { dirs.push_back(fs::u8path(b) / "fonts"); SDL_free(b); }
    std::error_code ec;
    for (const fs::path &d : dirs) {
        if (!fs::is_directory(d, ec)) continue;
        for (fs::recursive_directory_iterator it(d, fs::directory_options::skip_permission_denied, ec), end; it != end; it.increment(ec)) {
            if (ec) break;
            std::string n = it->path().filename().u8string();
            for (char &c : n) c = (char)tolower((unsigned char)c);
            if (n == "sylfaen.ttf") return it->path().u8string();
            if (it.depth() > 3) it.disable_recursion_pending();
        }
    }
    return std::string();
}

const UiFace *sylfaen_face() {
    static bool tried = false;
    static UiFace face{};
    static std::vector<UiGlyph> glyphs;
    static std::vector<uint8_t> alpha;
    if (tried) return glyphs.empty() ? nullptr : &face;
    tried = true;
    const std::string path = find_sylfaen();
    if (path.empty()) return nullptr;
    std::vector<unsigned char> ttf;
    {
        FILE *f = nullptr;
#if defined(_WIN32)
        f = _wfopen(std::filesystem::u8path(path).wstring().c_str(), L"rb");
#else
        f = fopen(path.c_str(), "rb");
#endif
        if (!f) return nullptr;
        unsigned char buf[65536]; size_t n;
        while ((n = fread(buf, 1, sizeof buf, f)) > 0) ttf.insert(ttf.end(), buf, buf + n);
        fclose(f);
    }
    stbtt_fontinfo fi;
    if (ttf.empty() || !stbtt_InitFont(&fi, ttf.data(), stbtt_GetFontOffsetForIndex(ttf.data(), 0))) return nullptr;
    const int size = UI_LABEL.size, px = size * 2;
    const float sc = stbtt_ScaleForMappingEmToPixels(&fi, (float)px);
    int a, d, lg; stbtt_GetFontVMetrics(&fi, &a, &d, &lg);
    const int asc = (int)std::lround(a * sc), desc = (int)std::lround(-d * sc);
    struct G { std::vector<uint8_t> px; int w, h, ox, oy, adv; };
    std::vector<G> gs;
    for (int cp = 32; cp < 256; cp++) {
        if (cp > 126 && cp < 160) continue;
        G g;
        int adv, lsb; stbtt_GetCodepointHMetrics(&fi, cp, &adv, &lsb);
        int x0, y0, x1, y1; stbtt_GetCodepointBitmapBox(&fi, cp, sc, sc, &x0, &y0, &x1, &y1);
        const int w = std::max(x1 - x0, 1), h = std::max(y1 - y0, 1);
        g.w = w + 2; g.h = h + 2; g.ox = x0 - 1; g.oy = asc + y0 - 1; g.adv = (int)std::lround(adv * sc);
        g.px.assign((size_t)g.w * g.h, 0);
        if (x1 > x0 && y1 > y0) stbtt_MakeCodepointBitmap(&fi, g.px.data() + g.w + 1, w, h, g.w, sc, sc, cp);
        gs.push_back(std::move(g));
    }
    // shelf packing into a 512-wide atlas
    const int AW = 512; int x = 0, y = 0, rowh = 0;
    glyphs.resize(gs.size());
    for (size_t i = 0; i < gs.size(); i++) {
        if (x + gs[i].w > AW) { x = 0; y += rowh; rowh = 0; }
        glyphs[i] = UiGlyph{ (uint16_t)x, (uint16_t)y, (uint8_t)gs[i].w, (uint8_t)gs[i].h, (int8_t)gs[i].ox, (int8_t)gs[i].oy, (uint8_t)gs[i].adv };
        x += gs[i].w; rowh = std::max(rowh, gs[i].h);
    }
    const int AH = y + rowh;
    std::vector<uint8_t> atlas((size_t)AW * AH, 0);
    for (size_t i = 0; i < gs.size(); i++)
        for (int r = 0; r < gs[i].h; r++) memcpy(&atlas[(size_t)(glyphs[i].y + r) * AW + glyphs[i].x], &gs[i].px[(size_t)r * gs[i].w], gs[i].w);
    alpha.resize(atlas.size() / 2);
    for (size_t i = 0; i < alpha.size(); i++) alpha[i] = (uint8_t)((atlas[2 * i] >> 4) | (atlas[2 * i + 1] & 0xf0));
    face = UiFace{ size, asc, asc + desc, AW, AH, glyphs.data(), alpha.data() };
    return &face;
}
const float SC = 0.8f;             // size of the small capitals
bool is_lower(int c) { return (c >= 'a' && c <= 'z') || (c >= 0xe0 && c <= 0xfe && c != 0xf7); }
bool is_upper(int c) { return (c >= 'A' && c <= 'Z') || (c >= 0xc0 && c <= 0xde && c != 0xd7); }
// the code points with the scale of each one
struct Ch { int cp; float k; };
std::vector<Ch> shape(const std::string &s, bool caps) {
    std::vector<int> cps = decode(s);
    std::vector<Ch> out; out.reserve(cps.size());
    // paths and file names stay as they are
    // (a backslash, a leading / or ~/, or two slashes with no space between them: a path)
    bool plain = !caps || s.find('\\') != std::string::npos || (!s.empty() && s[0] == '/') || s.rfind("~/", 0) == 0;
    for (size_t k = 0, last = std::string::npos; !plain && k < s.size(); k++) {
        if (s[k] == ' ') last = std::string::npos;
        else if (s[k] == '/') { if (last != std::string::npos) plain = true; last = k; }
    }
    bool start = true, acronym = false;
    for (size_t i = 0; i < cps.size(); i++) {
        const int c = cps[i];
        if (plain) { out.push_back({ c, 1.0f }); continue; }
        bool letter = is_lower(c) || is_upper(c);
        if (letter && start) {         // a short word written in capitals (FX, SCSI, MIDI, VFD) stays in full capitals
            size_t j = i; bool all_up = true;
            while (j < cps.size() && (is_lower(cps[j]) || is_upper(cps[j]))) { if (is_lower(cps[j])) all_up = false; j++; }
            acronym = all_up && j - i >= 2 && j - i <= 4;
        }
        int u = is_lower(c) ? c - 0x20 : c;
        out.push_back({ u, letter && !start && !acronym ? SC : 1.0f });
        start = !(letter || (c >= '0' && c <= '9') || c == '\'' || c == '.');
    }
    return out;
}
}

const UiFace *UiText::face(Face f) {
    static const UiFace *faces[N_FACES] = { &UI_SMALL, &UI_BODY, &UI_BOLD, &UI_TITLE, &UI_LABEL, &UI_LABEL_MONO };
    if (f == LABEL) { static const UiFace *s = sylfaen_face(); if (s) return s; }
    return faces[f];
}

bool UiText::init(SDL_Renderer *r) {
    R = r;
    for (int i = 0; i < N_FACES; i++) {
        const UiFace *fc = face((Face)i);
        std::vector<uint32_t> px((size_t)fc->atlas_w * fc->atlas_h);
        for (size_t k = 0; k < px.size(); k++) {
            uint8_t b = fc->alpha[k / 2];
            uint32_t a = ((k & 1) ? b >> 4 : b & 15) * 17;
            px[k] = (a << 24) | 0xffffff;
        }
        tex[i] = SDL_CreateTexture(R, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STATIC, fc->atlas_w, fc->atlas_h);
        if (!tex[i]) return false;
        SDL_UpdateTexture(tex[i], nullptr, px.data(), fc->atlas_w * 4);
        SDL_SetTextureBlendMode(tex[i], SDL_BLENDMODE_BLEND);
        SDL_SetTextureScaleMode(tex[i], SDL_ScaleModeLinear);
        make_mips(i, px.data());
    }
    return true;
}

// (see ui_text.h: mip)
void UiText::make_mips(int f, const uint32_t *px) {
    const UiFace *fc = face((Face)f);
    const int N = 191, AW = 512;
    for (int L = 0; L < MIPS; L++) {
        const int d = 2 << L;                            // this level's texels: d x d of the atlas
        mip_rect[f][L] = new SDL_Rect[N];
        // pack: each glyph's size at this level, rows of AW with a gap of one texel
        int x = 1, y = 1, rowh = 0;
        for (int i = 0; i < N; i++) {
            const UiGlyph &g = fc->glyphs[i];
            const int w = (g.w + d - 1) / d, h = (g.h + d - 1) / d;
            if (x + w + 1 > AW) { x = 1; y += rowh + 1; rowh = 0; }
            mip_rect[f][L][i] = SDL_Rect{ x, y, w, h };
            x += w + 1; rowh = std::max(rowh, h);
        }
        const int AH = y + rowh + 1;
        std::vector<uint32_t> out((size_t)AW * AH, 0x00ffffff);
        for (int i = 0; i < N; i++) {
            const UiGlyph &g = fc->glyphs[i];
            const SDL_Rect &r = mip_rect[f][L][i];
            for (int yy = 0; yy < r.h; yy++)
                for (int xx = 0; xx < r.w; xx++) {
                    unsigned sum = 0;                    // (the box's mean; outside the glyph = 0)
                    for (int sy = 0; sy < d; sy++)
                        for (int sx = 0; sx < d; sx++) {
                            const int gx = xx * d + sx, gy = yy * d + sy;
                            if (gx < g.w && gy < g.h) sum += px[(size_t)(g.y + gy) * fc->atlas_w + g.x + gx] >> 24;
                        }
                    out[(size_t)(r.y + yy) * AW + r.x + xx] = ((sum / (d * d)) << 24) | 0xffffff;
                }
        }
        mip[f][L] = SDL_CreateTexture(R, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STATIC, AW, AH);
        if (!mip[f][L]) continue;
        SDL_UpdateTexture(mip[f][L], nullptr, out.data(), AW * 4);
        SDL_SetTextureBlendMode(mip[f][L], SDL_BLENDMODE_BLEND);
        SDL_SetTextureScaleMode(mip[f][L], SDL_ScaleModeLinear);
    }
}

UiText::~UiText() {
    for (auto *t : tex) if (t) SDL_DestroyTexture(t);
    for (int f = 0; f < N_FACES; f++)
        for (int L = 0; L < MIPS; L++) { if (mip[f][L]) SDL_DestroyTexture(mip[f][L]); delete[] mip_rect[f][L]; }
}

float UiText::line(Face f) const { return face(f)->line / 2.0f; }
float UiText::ascent(Face f) const { return face(f)->ascent / 2.0f; }
float UiText::em(Face f) const { return (float)face(f)->size; }
float UiText::cap(Face f) const { const UiGlyph &g = face(f)->glyphs['H' - 32]; return (g.h - 2) / 2.0f; }

float UiText::width(Face f, const std::string &s, float spacing) const {
    const UiFace *fc = face(f);
    float w = 0; int n = 0;
    for (const Ch &c : shape(s, caps && f < LABEL)) { w += fc->glyphs[index_of(c.cp)].adv / 2.0f * c.k + spacing; n++; }
    return n ? w - spacing : 0;
}

float UiText::draw(Face f, const std::string &s, float x, float y, uint32_t rgb, float spacing, int align, uint8_t alpha) {
    const UiFace *fc = face(f);
    float w = width(f, s, spacing);
    if (align == 1) x -= w / 2; else if (align == 2) x -= w;
    // the level for this size: the atlas is 2x; at most about 1.4 texels to a pixel
    float sx = 1, sy = 1;
    SDL_RenderGetScale(R, &sx, &sy);
    auto level = [&](float k) {                          // -1 = the atlas itself
        const float t = sx * 0.5f * k;                   // pixels per atlas texel
        int L = -1; float size = 1;
        while (L + 1 < MIPS && mip[f][L + 1] && t * size < 0.7f) { L++; size *= 2; }
        return L;
    };
    SDL_Texture *const all[1 + MIPS] = { tex[f], mip[f][0], mip[f][1], mip[f][2] };
    for (SDL_Texture *t : all)
        if (t) { SDL_SetTextureColorMod(t, rgb >> 16, (rgb >> 8) & 255, rgb & 255); SDL_SetTextureAlphaMod(t, alpha); }
    float cx = x;
    const float base = y + fc->ascent / 2.0f;          // (small capitals sit on the same baseline)
    for (const Ch &c : shape(s, caps && f < LABEL)) {
        const UiGlyph &g = fc->glyphs[index_of(c.cp)];
        if (c.cp != ' ') {
            const int L = level(c.k);
            const int gi = (int)(&g - fc->glyphs);
            if (L < 0) {
                SDL_Rect src{ g.x, g.y, g.w, g.h };
                SDL_FRect dst{ cx + g.ox / 2.0f * c.k, base + (g.oy - fc->ascent) / 2.0f * c.k, g.w / 2.0f * c.k, g.h / 2.0f * c.k };
                SDL_RenderCopyF(R, tex[f], &src, &dst);
            } else {
                const SDL_Rect &src = mip_rect[f][L][gi];
                const float d = (float)(2 << L) / 2.0f * c.k;
                SDL_FRect dst{ cx + g.ox / 2.0f * c.k, base + (g.oy - fc->ascent) / 2.0f * c.k, src.w * d, src.h * d };
                SDL_RenderCopyF(R, mip[f][L], &src, &dst);
            }
        }
        cx += g.adv / 2.0f * c.k + spacing;
    }
    return w;
}

std::string UiText::fit(Face f, const std::string &s, float w, float spacing) const {
    if (width(f, s, spacing) <= w) return s;
    std::string t = s;
    while (!t.empty()) {
        // drop one UTF-8 character
        size_t k = t.size() - 1;
        while (k > 0 && ((unsigned char)t[k] & 0xc0) == 0x80) k--;
        t.erase(k);
        if (width(f, t + "...", spacing) <= w) return t + "...";
    }
    return "...";
}
