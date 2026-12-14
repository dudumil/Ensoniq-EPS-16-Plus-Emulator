// See floppy_page.h.
#include "floppy_page.h"
#include "ede_image.h"
#include "floppy_art.h"
#include "label_art.h"
#include "hfe_image.h"
#include "hq_scale.h"
#include "u8file.h"
#include "ui_text.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
// pictures: the floppies (PNG) and the label scans (PNG or JPEG); a private copy of stb_image
#define STB_IMAGE_STATIC
#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_PNG
#define STBI_ONLY_JPEG
#define STBI_NO_STDIO
#if defined(__clang__)
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wunused-function"
#elif defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#endif
#include "../third_party/stb/stb_image.h"
#if defined(__clang__)
#pragma clang diagnostic pop
#elif defined(__GNUC__)
#pragma GCC diagnostic pop
#endif

namespace fs = std::filesystem;

static bool read_file(const std::string &p, std::vector<uint8_t> &d, size_t max = 64u << 20) {
    d.clear();
    FILE *f = u8fopen(p.c_str(), "rb");
    if (!f) return false;
    uint8_t buf[65536]; size_t n;
    while ((n = fread(buf, 1, sizeof buf, f)) > 0 && d.size() < max) d.insert(d.end(), buf, buf + n);
    fclose(f);
    return true;
}

static std::string lower(std::string s) { for (auto &c : s) c = (char)tolower((unsigned char)c); return s; }

// ------------------------------------------------------------------ reading a disk
bool floppy_read(const std::string &path, FloppyDisk &d) {
    std::vector<uint8_t> file, raw;
    if (!read_file(path, file, 4u << 20)) return false;
    if (ede::looks_like(file)) { std::vector<uint8_t> hdr; if (!ede::decode(file, raw, hdr)) return false; }
    else if (hfe::looks_like(file)) { hfe::Image img; std::string err; if (!hfe::decode(file, raw, img, err)) return false; }
    else if (file.size() == 819200 || file.size() == 1638400 || file.size() == 1474560 || file.size() == 737280) raw.swap(file);
    else return false;
    d.path = path;
    d.file = fs::u8path(path).filename().u8string();
    d.format = raw.size() >= 1474560 ? "HD" : "DD";
    d.files.clear(); d.blocks.clear(); d.id.clear(); d.os = false;
    d.ensoniq = raw.size() >= 5 * 512 && raw[512 + 0x26] == 'I' && raw[512 + 0x27] == 'D';
    if (!d.ensoniq) return true;
    for (int i = 0; i < 7; i++) {
        char c = (char)raw[512 + 0x1f + i];
        d.id += (c >= 32 && c < 127) ? c : ' ';
    }
    while (!d.id.empty() && d.id.back() == ' ') d.id.pop_back();
    while (!d.id.empty() && d.id.front() == ' ') d.id.erase(0, 1);
    // the root directory: blocks 3 and 4, 39 entries of 26 bytes
    for (int i = 0; i < 39; i++) {
        const uint8_t *e = &raw[3 * 512 + i * 26];
        const int type = e[1];
        if (type == 0 || type == 8) continue;             // (empty, parent directory)
        std::string n;
        for (int k = 0; k < 12; k++) { char c = (char)e[2 + k]; n += (c >= 32 && c < 127) ? c : ' '; }
        while (!n.empty() && n.back() == ' ') n.pop_back();
        if (n.empty()) continue;
        if (type == 1 || n.find(" OS") != std::string::npos || n.find("O.S") != std::string::npos || n.rfind("OS ", 0) == 0) d.os = true;   // (the ASR-10 OS file's type is not 1)
        if (type == 2) n += "/";
        d.files.push_back(n);
        d.blocks.push_back(e[14] << 8 | e[15]);
    }
    return true;
}

// ------------------------------------------------------------------ the folder
FloppyPage::~FloppyPage() {
    stop = true;
    if (th.joinable()) th.join();
}

void FloppyPage::set_folder(const std::string &d) {
    dir = d;
    rescan();
}

void FloppyPage::rescan() {
    stop = true;
    if (th.joinable()) th.join();
    stop = false;
    busy = true;
    const std::string folder = dir, labels = labels_dir;
    th = std::thread([this, folder, labels]() {
        std::vector<FloppyDisk> found;
        std::error_code ec;
        std::vector<fs::path> files;
        if (!folder.empty())
            for (auto it = fs::recursive_directory_iterator(fs::u8path(folder), fs::directory_options::skip_permission_denied, ec);
                 !ec && it != fs::recursive_directory_iterator(); it.increment(ec)) {
                if (it.depth() > 3) { it.disable_recursion_pending(); continue; }
                if (!it->is_regular_file(ec)) continue;
                if (it->path().filename().u8string().rfind(".", 0) == 0) continue;   // (macOS "._" metadata files)
                if (hfe::is_floppy_image_ext(it->path().extension().u8string())) files.push_back(it->path());
            }
        std::sort(files.begin(), files.end(), [](const fs::path &a, const fs::path &b) {      // by file name, then folder
            const std::string fa = lower(a.filename().u8string()), fb = lower(b.filename().u8string());
            return fa != fb ? fa < fb : lower(a.u8string()) < lower(b.u8string());
        });
        for (auto &p : files) {
            if (stop) return;
            FloppyDisk d;
            if (!floppy_read(p.u8string(), d)) continue;
            // a picture of the label: <image name>.png/.jpg or <ID>.png/.jpg, next to it or in "labels"
            const fs::path dirp = p.parent_path();
            std::vector<std::string> stems = { p.stem().u8string() };
            if (!d.id.empty()) stems.push_back(d.id);
            std::vector<fs::path> wheres = { dirp, dirp / "labels", fs::u8path(folder) / "labels" };
            if (!labels.empty()) wheres.push_back(fs::u8path(labels));
            for (const fs::path &where : wheres)
                for (auto &s : stems)
                    for (const char *ext : { ".png", ".jpg", ".jpeg", ".PNG", ".JPG", ".JPEG" }) {
                        fs::path c = where / fs::u8path(s + ext);
                        if (d.scan.empty() && fs::is_regular_file(c, ec)) d.scan = c.u8string();
                    }
            auto t = fs::last_write_time(p, ec);
            d.stamp = ec ? 0 : (long long)t.time_since_epoch().count();
            found.push_back(std::move(d));
        }
        std::lock_guard<std::mutex> g(mx);
        disks.swap(found);
        generation++;
        busy = false;
    });
}

void FloppyPage::release_textures() {
    for (auto &p : pics) if (p.second) SDL_DestroyTexture(p.second);
    pics.clear(); pics_order.clear();
    for (auto &a : art) { if (a) SDL_DestroyTexture(a); a = nullptr; }
    art_w = 0;
}

// ------------------------------------------------------------------ pictures
static std::vector<uint32_t> decode_argb(const unsigned char *data, size_t n, int &w, int &h) {
    int comp = 0;
    unsigned char *px = stbi_load_from_memory(data, (int)n, &w, &h, &comp, 4);
    std::vector<uint32_t> out;
    if (!px) return out;
    out.resize((size_t)w * h);
    for (size_t i = 0; i < out.size(); i++) {
        const unsigned char *q = px + i * 4;
        out[i] = ((uint32_t)q[3] << 24) | ((uint32_t)q[0] << 16) | ((uint32_t)q[1] << 8) | q[2];
    }
    stbi_image_free(px);
    return out;
}

static SDL_Texture *make_tex(SDL_Renderer *R, const std::vector<uint32_t> &px, int w, int h, int dw, int dh) {
    SDL_Texture *t = hq_texture(R, px.data(), w, h, dw, dh);
    if (t) return t;
    t = SDL_CreateTexture(R, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STATIC, w, h);
    if (!t) return nullptr;
    SDL_UpdateTexture(t, nullptr, px.data(), w * 4);
    SDL_SetTextureBlendMode(t, SDL_BLENDMODE_BLEND);
    SDL_SetTextureScaleMode(t, SDL_ScaleModeLinear);
    return t;
}

static void rect(SDL_Renderer *R, float x, float y, float w, float h, uint32_t c, uint8_t a = 255) {
    SDL_SetRenderDrawColor(R, c >> 16, (c >> 8) & 255, c & 255, a);
    SDL_FRect r{ x, y, w, h };
    SDL_RenderFillRectF(R, &r);
}

SDL_Texture *FloppyPage::picture(UiText &ui, const FloppyDisk &d) {
    const std::string key = d.path + "|" + std::to_string(d.stamp) + "|" + d.scan;
    auto it = pics.find(key);
    if (it != pics.end()) {
        pics_order.remove(key); pics_order.push_front(key);
        return it->second;
    }
    const int cw = art_w, ch = (int)std::lround(art_w * (double)FLOPPY_H / FLOPPY_W);
    const double k = (double)cw / FLOPPY_W;              // picture pixels per art pixel
    SDL_Texture *t = SDL_CreateTexture(R, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_TARGET, cw, ch);
    if (!t) return nullptr;
    SDL_SetTextureBlendMode(t, SDL_BLENDMODE_BLEND);
    SDL_SetTextureScaleMode(t, SDL_ScaleModeLinear);
    SDL_Texture *old = SDL_GetRenderTarget(R);
    float osx, osy; SDL_RenderGetScale(R, &osx, &osy);
    SDL_SetRenderTarget(R, t);
    SDL_SetRenderDrawBlendMode(R, SDL_BLENDMODE_NONE);
    SDL_SetRenderDrawColor(R, 0, 0, 0, 0);
    SDL_RenderClear(R);
    SDL_Texture *base = art[d.format == "HD" ? 1 : 0];
    if (base) SDL_RenderCopy(R, base, nullptr, nullptr);
    SDL_SetRenderDrawBlendMode(R, SDL_BLENDMODE_BLEND);
    // the label, in the recess
    const float lx = (float)(FLOPPY_LABEL_X0 * k), ly = (float)(FLOPPY_LABEL_Y0 * k);
    const float lw = (float)((FLOPPY_LABEL_X1 - FLOPPY_LABEL_X0) * k), lh = (float)((FLOPPY_LABEL_Y1 - FLOPPY_LABEL_Y0) * k);
    SDL_Texture *scan = d.scan.empty() ? nullptr : label_scan(d.scan);
    if (scan) {                                          // the user's picture of the label: fills it, cropped
        int sw, sh; SDL_QueryTexture(scan, nullptr, nullptr, &sw, &sh);
        const double sa = (double)sw / sh, la = lw / lh;
        SDL_Rect src{ 0, 0, sw, sh };
        if (sa > la) { src.w = (int)(sh * la); src.x = (sw - src.w) / 2; } else { src.h = (int)(sw / la); src.y = (sh - src.h) / 2; }
        SDL_FRect dst{ lx, ly, lw, lh };
        SDL_RenderCopyF(R, scan, &src, &dst);
        SDL_DestroyTexture(scan);
    } else {
        // the drawn label, as the Ensoniq sound disk labels (without their logos): the paper with the yellow
        // corner, the disk ID and the kind of disk centred on the right, the files below in two columns, each
        // with its size in blocks. The places are those of the original labels (measured on an 825 x 638 scan).
        if (art[2]) { SDL_FRect dst{ lx, ly, lw, lh }; SDL_RenderCopyF(R, art[2], nullptr, &dst); }
        const float fx = lw / 825.0f, fy = lh / 638.0f;
        const UiText::Face face = label_style ? UiText::LABEL_MONO : UiText::LABEL;   // (the EPS labels: condensed Courier)
        const float cap1 = ui.cap(face);                    // the capitals' height, in the face's units
        const uint32_t ink = label_style == 2 ? 0x2a1610 : label_style == 1 ? 0x2b2b2e : 0x1a1a1c;
        // text with its capitals `cap` reference pixels high, on the baseline `base`; align 0 left, 1 centre, 2 right
        auto text = [&](const std::string &t, float x, float base, float cap, int align, float maxw) {
            const float sc = cap * fy / cap1;
            SDL_RenderSetScale(R, sc, sc);
            const std::string ft = maxw > 0 ? ui.fit(face, t, maxw * fx / sc) : t;
            ui.draw(face, ft, (lx + x * fx) / sc, (ly + base * fy) / sc - ui.ascent(face), ink, 0, align);
            SDL_RenderSetScale(R, 1, 1);
        };
        auto measure = [&](const std::string &t, float cap) {     // width in reference pixels
            const float sc = cap * fy / cap1;
            return ui.width(face, t) * sc / fx;
        };
        const std::string idt = d.ensoniq ? (d.id.empty() ? std::string("(NO ID)") : d.id) : std::string("PC DISK");
        const std::string dens = d.format == "HD" ? "HIGH DENSITY" : "DOUBLE DENSITY";
        const int n = (int)d.files.size();
        // a column of files with their sizes right-aligned; the last line says how many more there are
        auto column = [&](float xn, float xs, float base0, float step, int rows, float cap) {
            if (!d.ensoniq) { text("NOT AN ENSONIQ DISK", xn, base0, cap, 0, xs - xn); return; }
            if (d.files.empty()) { text("(EMPTY DISK)", xn, base0, cap, 0, xs - xn); return; }
            for (int i = 0; i < n && i < rows; i++) {
                const float base = base0 + i * step;
                const std::string &nm = d.files[i];
                if (i == rows - 1 && n > rows) { text("+ " + std::to_string(n - rows + 1) + " MORE", xn, base, cap, 0, xs - xn); continue; }
                const bool sz = i < (int)d.blocks.size() && nm.back() != '/';
                const std::string bl = sz ? std::to_string(d.blocks[i]) : std::string();
                text(nm, xn, base, cap, 0, xs - xn - (sz ? measure(bl, cap) + 14 : 0));
                if (sz) text(bl, xs, base, cap, 2, 0);
            }
        };
        int total = 0;
        for (int i = 0; i < (int)d.blocks.size() && i < n; i++) if (d.files[i].back() != '/') total += d.blocks[i];
        const std::string count = std::to_string(n) + (n == 1 ? " FILE" : " FILES") + (total ? "  " + std::to_string(total) + " BLOCKS" : std::string());
        // (all larger than on the paper labels, which are read at arm's length: the cards are small)
        if (label_style == 1) {
            // EPS-16 Plus sound library (ED-0xx): two centred lines, one column of files, the count bottom right
            text(d.os ? "OPERATING SYSTEM" : d.ensoniq ? "ENSONIQ SOUND DISK" : dens, 418, 150, 34, 1, 560);
            text(idt, 418, 206, 40, 1, 600);
            column(92, 712, 292, 50, 6, 30);
            text(dens, 790, d.ensoniq && n ? 568 : 604, 22, 2, 470);
            if (d.ensoniq && n) text(count, 790, 604, 22, 2, 470);
        } else if (label_style == 2) {
            // EPS Essential Sound Disk: the title and the series centred, then INSTRUMENT ... BLOCKS and the list
            text(idt, 412, 148, 42, 1, 640);
            text(d.os ? "OPERATING SYSTEM" : dens, 412, 196, 26, 1, 600);
            text("INSTRUMENT", 58, 258, 24, 0, 0);
            text("BLOCKS", 770, 258, 24, 2, 0);
            column(58, 770, 310, 46, 6, 28);
            if (d.ensoniq && n) text(count, 412, 600, 22, 1, 700);
        } else {
            // ASR-10: the disk ID and the kind of disk centred on the right of the yellow corner, two columns
            text(idt, 480, 168, 56, 1, 600);
            text(d.os ? "OPERATING SYSTEM" : dens, 480, 240, 34, 1, 600);
            if (n <= 5) column(36, 800, 352, 56, 5, 30);
            else {                                                // two columns of up to 5 lines
                for (int i = 0; i < n && i < 10; i++) {
                    const int col = i / 5, row = i % 5;
                    const float base = 352 + row * 56.0f, xn = col ? 428.0f : 36.0f, xs = col ? 800.0f : 400.0f;
                    const std::string &nm = d.files[i];
                    if (i == 9 && n > 10) { text("+ " + std::to_string(n - 9) + " MORE", xn, base, 30, 0, xs - xn); continue; }
                    const bool sz = i < (int)d.blocks.size() && nm.back() != '/';
                    const std::string bl = sz ? std::to_string(d.blocks[i]) : std::string();
                    text(nm, xn, base, 30, 0, xs - xn - (sz ? measure(bl, 30) + 14 : 0));
                    if (sz) text(bl, xs, base, 30, 2, 0);
                }
            }
        }
        SDL_RenderSetScale(R, 1, 1);
    }
    SDL_SetRenderTarget(R, old);
    SDL_RenderSetScale(R, osx, osy);
    pics[key] = t;
    pics_order.push_front(key);
    while (pics_order.size() > 60) {                     // the most recent ones are kept
        auto e = pics.find(pics_order.back());
        if (e != pics.end()) { if (e->second) SDL_DestroyTexture(e->second); pics.erase(e); }
        pics_order.pop_back();
    }
    return t;
}

SDL_Texture *FloppyPage::label_scan(const std::string &file) {
    std::vector<uint8_t> data;
    if (!read_file(file, data)) return nullptr;
    int w = 0, h = 0;
    std::vector<uint32_t> px = decode_argb(data.data(), data.size(), w, h);
    if (px.empty()) return nullptr;
    const int lw = (int)std::lround((FLOPPY_LABEL_X1 - FLOPPY_LABEL_X0) * (double)art_w / FLOPPY_W);
    const double sc = std::max(1.0, w / (double)std::max(1, lw));
    return make_tex(R, px, w, h, (int)(w / sc), (int)(h / sc));
}

// a disk drawn as a card tilted in 3D: lift 0..1 (hover), tx/ty -1..1 (where the mouse is on it)
void FloppyPage::draw_disk(SDL_Texture *t, const SDL_Rect &r, float lift, float tx, float ty) {
    const float cx = r.x + r.w / 2.0f, cy = r.y + r.h / 2.0f;
    const float sc = 1.0f + 0.07f * lift;
    // shadow: soft, further away when lifted
    SDL_SetRenderDrawBlendMode(R, SDL_BLENDMODE_BLEND);
    for (int i = 0; i < 6; i++) {
        const float g = (2 + i * 2.2f) * (1 + lift * 1.2f);
        SDL_SetRenderDrawColor(R, 0, 0, 0, (Uint8)(22 - i * 3));
        SDL_FRect s{ cx - r.w * sc / 2 - g * 0.5f + 3 + lift * 6, cy - r.h * sc / 2 - g * 0.3f + 5 + lift * 10, r.w * sc + g, r.h * sc + g };
        SDL_RenderFillRectF(R, &s);
    }
    if (!t) return;
    const float ry = tx * 9.0f * lift * 3.14159f / 180, rx = -ty * 9.0f * lift * 3.14159f / 180;
    const float D = r.w * 3.2f;                          // camera distance
    const int N = 8;
    SDL_Vertex v[(N + 1) * (N + 1)];
    int idx[N * N * 6], ni = 0;
    for (int j = 0; j <= N; j++)
        for (int i = 0; i <= N; i++) {
            float u = (float)i / N, w = (float)j / N;
            float X = (u - 0.5f) * r.w * sc, Y = (w - 0.5f) * r.h * sc, Z = 0;
            float X1 = X * std::cos(ry) + Z * std::sin(ry), Z1 = -X * std::sin(ry) + Z * std::cos(ry);
            float Y2 = Y * std::cos(rx) - Z1 * std::sin(rx), Z2 = Y * std::sin(rx) + Z1 * std::cos(rx);
            float p = D / (D + Z2);
            SDL_Vertex &q = v[j * (N + 1) + i];
            q.position = { cx + X1 * p, cy + Y2 * p };
            // a little light: the side turned towards the top left is brighter
            int lum = (int)std::clamp(245 + (-(X1 - X) * 0.25f - (Y2 - Y) * 0.25f + lift * 10), 200.0f, 255.0f);
            q.color = { (Uint8)lum, (Uint8)lum, (Uint8)lum, 255 };
            q.tex_coord = { u, w };
        }
    for (int j = 0; j < N; j++)
        for (int i = 0; i < N; i++) {
            int a = j * (N + 1) + i, b = a + 1, c = a + N + 1, d = c + 1;
            idx[ni++] = a; idx[ni++] = b; idx[ni++] = c; idx[ni++] = b; idx[ni++] = d; idx[ni++] = c;
        }
    SDL_RenderGeometry(R, t, v, (N + 1) * (N + 1), idx, ni);
}

// ------------------------------------------------------------------ the page
static void fillr(SDL_Renderer *R, int x, int y, int w, int h, uint32_t c, uint8_t a = 255) {
    SDL_SetRenderDrawBlendMode(R, a == 255 ? SDL_BLENDMODE_NONE : SDL_BLENDMODE_BLEND);
    SDL_SetRenderDrawColor(R, c >> 16, (c >> 8) & 255, c & 255, a);
    SDL_Rect r{ x, y, w, h };
    SDL_RenderFillRect(R, &r);
}

static bool inside(const SDL_Rect &r, int x, int y) { return x >= r.x && x < r.x + r.w && y >= r.y && y < r.y + r.h; }

namespace {
// the renderer's clipping, to put back as it was
struct ClipSave {
    SDL_Renderer *R; bool on; SDL_Rect r{};
    explicit ClipSave(SDL_Renderer *R) : R(R), on(SDL_RenderIsClipEnabled(R) == SDL_TRUE) { if (on) SDL_RenderGetClipRect(R, &r); }
    void restore() const { SDL_RenderSetClipRect(R, on ? &r : nullptr); }
};
}

void FloppyPage::draw(SDL_Renderer *Rr, UiText &ui, const SDL_Rect &a, const std::string &in_drive, uint32_t accent, int mx_, int my_) {
    R = Rr; area = a;
    const uint32_t INK = 0xe6e7e9, DIM = 0x9a9ca0;
    // background: dims the panel, then the page
    SDL_SetRenderDrawBlendMode(R, SDL_BLENDMODE_BLEND);
    fillr(R, 0, 0, 4000, 4000, 0x000000, 160);
    fillr(R, a.x - 3, a.y - 3, a.w + 6, a.h + 7, 0x050506);
    for (int i = 0; i < a.h; i += 4) {
        const int t = 0x2b - (0x2b - 0x1b) * i / a.h;
        fillr(R, a.x, a.y + i, a.w, 4, (uint32_t)((t << 16) | ((t + 1) << 8) | (t + 4)));
    }
    fillr(R, a.x, a.y, a.w, 1, 0x4a4c51);
    ui.draw(UiText::TITLE, "Floppy disks", a.x + 28.0f, a.y + 14.0f, accent);
    std::string sub = dir.empty() ? std::string("No folder chosen: choose the folder with your floppy disk images (.img, .ede, .eda, .hfe)")
                                  : dir;
    // buttons
    const int bw = 132, bh = 28, by = a.y + 16;
    btn_close = { a.x + a.w - 28 - bw, by, bw, bh };
    btn_eject = { btn_close.x - 12 - bw, by, bw, bh };
    btn_rescan = { btn_eject.x - 12 - bw, by, bw, bh };
    btn_folder = { btn_rescan.x - 12 - bw - 30, by, bw + 30, bh };
    auto button = [&](const SDL_Rect &r, const char *t, bool on) {
        const bool hov = on && inside(r, mx_, my_);
        fillr(R, r.x - 1, r.y - 1, r.w + 2, r.h + 3, 0x060607);
        fillr(R, r.x, r.y, r.w, r.h, hov ? 0x3a3b40 : on ? 0x2a2b2f : 0x1c1d1f);
        fillr(R, r.x, r.y, r.w, 1, on ? 0x56585d : 0x2c2d30);
        ui.draw(UiText::BODY, t, r.x + r.w / 2.0f, r.y + (r.h - ui.line(UiText::BODY)) / 2.0f, on ? INK : 0x66686c, 0, 1);
    };
    button(btn_folder, "Choose folder...", true);
    button(btn_rescan, "Rescan", !dir.empty() && !busy);
    button(btn_eject, "Eject", !in_drive.empty());
    button(btn_close, "Close", true);
    ui.draw(UiText::SMALL, ui.fit(UiText::SMALL, sub, btn_folder.x - a.x - 60.0f), a.x + 30.0f, a.y + 46.0f, DIM);
    fillr(R, a.x + 28, a.y + 64, a.w - 56, 1, accent);

    // the disks
    std::vector<FloppyDisk> list;
    { std::lock_guard<std::mutex> g(mx); if (drawn_generation != generation) { drawn_generation = generation; scroll = scroll_to = 0; } list = disks; }
    n_disks = (int)list.size();
    const int gx = a.x + 28, gy = a.y + 78, gw = a.w - 56, gh = a.h - 78 - 36;
    const int card_w = 180, card_h = (int)std::lround(card_w * (double)FLOPPY_H / FLOPPY_W), cap_h = 22;
    const int gap_x = 26, gap_y = 18;
    cols = std::max(1, (gw + gap_x) / (card_w + gap_x));
    rows_visible = std::max(1, (gh + gap_y) / (card_h + cap_h + gap_y));
    const int total_rows = (n_disks + cols - 1) / cols, pitch = card_h + cap_h + gap_y;
    max_scroll = std::max(0.0f, (float)(total_rows * pitch - gap_y - gh) / pitch);
    const int x0 = gx + (gw - (cols * card_w + (cols - 1) * gap_x)) / 2;
    // pictures at the window's pixel size (made again if it changes)
    const float ps = hq_pixel_scale(R);
    const int want_w = std::clamp((int)std::lround(card_w * ps * 1.07), 120, FLOPPY_W);
    if (want_w != art_w || !art[0]) {
        release_textures();
        art_w = want_w;
        const int ah = (int)std::lround(art_w * (double)FLOPPY_H / FLOPPY_W);
        int w = 0, h = 0;
        std::vector<uint32_t> dd = decode_argb(FLOPPY_DD_PNG, sizeof FLOPPY_DD_PNG, w, h);
        if (!dd.empty()) art[0] = make_tex(R, dd, w, h, art_w, ah);
        std::vector<uint32_t> hd = decode_argb(FLOPPY_HD_PNG, sizeof FLOPPY_HD_PNG, w, h);
        if (!hd.empty()) art[1] = make_tex(R, hd, w, h, art_w, ah);
        std::vector<uint32_t> lb = label_style == 1 ? decode_argb(LABEL_EPS16_PNG, sizeof LABEL_EPS16_PNG, w, h)
                                     : label_style == 2 ? decode_argb(LABEL_EPS_PNG, sizeof LABEL_EPS_PNG, w, h)
                                     : decode_argb(LABEL_PNG, sizeof LABEL_PNG, w, h);   // (at the label's size in the pictures)
        const double k = (double)art_w / FLOPPY_W;
        if (!lb.empty()) art[2] = make_tex(R, lb, w, h, (int)std::lround((FLOPPY_LABEL_X1 - FLOPPY_LABEL_X0) * k), (int)std::lround((FLOPPY_LABEL_Y1 - FLOPPY_LABEL_Y0) * k));
    }
    const uint32_t now = SDL_GetTicks();
    const float dt = last_ticks ? std::min(0.1f, (now - last_ticks) / 1000.0f) : 0.0f;
    last_ticks = now;
    if ((int)lift.size() != n_disks) lift.assign(n_disks, 0.0f);
    // the scrolling: glides to where the wheel or the keys sent it, the rows cut at the list's edges
    scroll_to = std::clamp(scroll_to, 0.0f, max_scroll);
    scroll += (scroll_to - scroll) * std::min(1.0f, dt * 10);
    if (std::fabs(scroll_to - scroll) < 0.002f) scroll = scroll_to;
    const int first = (int)scroll, off = (int)std::lround((scroll - first) * pitch);
    clip = { a.x, gy - 12, a.w - 24, a.y + a.h - 34 - (gy - 12) };
    cards.clear();
    hover = -1;
    for (int r = 0; gy + r * pitch - off < clip.y + clip.h && (first + r) * cols < n_disks; r++)
        for (int c = 0; c < cols; c++) {
            const int i = (first + r) * cols + c;
            if (i >= n_disks) break;
            SDL_Rect cr{ x0 + c * (card_w + gap_x), gy + r * pitch - off, card_w, card_h };
            cards.push_back({ cr, i });
            if (inside(cr, mx_, my_) && inside(clip, mx_, my_)) hover = i;
        }
    // the hovered disk is drawn last (over its neighbours)
    std::vector<Card> order = cards;
    std::stable_sort(order.begin(), order.end(), [&](const Card &p, const Card &q) { return (p.index == hover) < (q.index == hover); });
    std::vector<SDL_Texture *> pic(order.size());                  // (made before the clipping: they may be drawn in textures)
    for (size_t k = 0; k < order.size(); k++) pic[k] = picture(ui, list[order[k].index]);
    const ClipSave saved(R);
    SDL_RenderSetClipRect(R, &clip);
    for (const Card &cd : order) {
        const FloppyDisk &d = list[cd.index];
        float &l = lift[cd.index];
        l += ((cd.index == hover ? 1.0f : 0.0f) - l) * std::min(1.0f, dt * 12);
        const bool in = !in_drive.empty() && d.path == in_drive;
        float tx = 0, ty = 0;
        if (cd.index == hover) {
            tx = std::clamp((mx_ - (cd.r.x + cd.r.w / 2.0f)) / (cd.r.w / 2.0f), -1.0f, 1.0f);
            ty = std::clamp((my_ - (cd.r.y + cd.r.h / 2.0f)) / (cd.r.h / 2.0f), -1.0f, 1.0f);
        }
        if (in) {                                         // the disk in the drive: a glow around it
            for (int g = 0; g < 4; g++) fillr(R, cd.r.x - 6 + g, cd.r.y - 6 + g, cd.r.w + 12 - 2 * g, cd.r.h + 12 - 2 * g, accent, (uint8_t)(30 + g * 20));
        }
        draw_disk(pic[&cd - order.data()], cd.r, l, tx, ty);
        std::string cap = d.file;
        ui.draw(UiText::SMALL, ui.fit(UiText::SMALL, cap, card_w + gap_x - 6.0f), cd.r.x + card_w / 2.0f, cd.r.y + card_h + 7.0f + l * 6,
                in ? accent : (cd.index == hover ? INK : DIM), 0, 1);
        if (in) {
            const int tw = 74, th = 18;
            fillr(R, cd.r.x + cd.r.w - tw + 6, cd.r.y - 8, tw, th, accent);
            ui.draw(UiText::SMALL, "IN DRIVE", cd.r.x + cd.r.w - tw / 2.0f + 6, cd.r.y - 6.0f, 0x0a0b0c, 0.5f, 1);
        }
    }
    saved.restore();
    // footer
    std::string foot;
    if (busy) foot = "Reading the folder...";
    else if (dir.empty()) foot = "";
    else if (n_disks == 0) foot = "No floppy disk images in this folder (or its sub-folders)";
    else {
        char t[160];
        snprintf(t, sizeof t, "%d disk%s.  Click a disk to put it in the drive.%s", n_disks, n_disks == 1 ? "" : "s",
                 max_scroll > 0 ? "  Mouse wheel / Page Up, Page Down: more" : "");
        foot = t;
    }
    ui.draw(UiText::SMALL, foot, a.x + 30.0f, a.y + a.h - 26.0f, DIM);
    ui.draw(UiText::SMALL, "Pictures of real labels: <image name>.png / .jpg (or <disk ID>.png) next to the image or in a \"labels\" folder",
            a.x + a.w - 30.0f, a.y + a.h - 26.0f, 0x6a6c70, 0, 2);
    if (max_scroll > 0) {                               // scroll bar
        const int sx = a.x + a.w - 18, sh = gh;
        fillr(R, sx, gy, 4, sh, 0x1b1c1e);
        const int th = std::max(20, (int)(sh * (float)gh / (total_rows * pitch - gap_y)));
        const int ty = gy + (int)std::lround((sh - th) * scroll / max_scroll);
        fillr(R, sx, ty, 4, th, DIM);
    }
}

FloppyPage::Action FloppyPage::click(int x, int y, std::string &path) {
    if (inside(btn_close, x, y)) return CLOSE;
    if (inside(btn_folder, x, y)) return CHOOSE_FOLDER;
    if (inside(btn_eject, x, y)) return EJECT;
    if (inside(btn_rescan, x, y)) { if (!busy && !dir.empty()) rescan(); return RESCAN; }
    for (const Card &c : cards)
        if (inside(c.r, x, y) && inside(clip, x, y)) {
            std::lock_guard<std::mutex> g(mx);
            if (c.index < (int)disks.size()) { path = disks[c.index].path; return INSERT; }
        }
    return NONE;
}

void FloppyPage::wheel(float dy) { scroll_to = std::clamp(scroll_to - dy * 0.5f, 0.0f, max_scroll); }   // (half a row a notch)

void FloppyPage::key(SDL_Keycode k) {
    if (k == SDLK_PAGEDOWN) scroll_to = std::min(max_scroll, std::floor(scroll_to + 0.01f) + rows_visible);
    else if (k == SDLK_PAGEUP) scroll_to = std::max(0.0f, std::ceil(scroll_to - 0.01f) - rows_visible);
    else if (k == SDLK_DOWN) scroll_to = std::min(max_scroll, scroll_to + 0.5f);
    else if (k == SDLK_UP) scroll_to = std::max(0.0f, scroll_to - 0.5f);
    else if (k == SDLK_HOME) scroll_to = 0;
    else if (k == SDLK_END) scroll_to = max_scroll;
    else if (k == SDLK_F5 && !busy && !dir.empty()) rescan();
}
