// See scsi_page.h.
#include "scsi_page.h"
#include "hq_scale.h"
#include "scsi_art.h"
#include "u8file.h"
#include "ui_text.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
// pictures: the drives (PNG) and the label scans (PNG or JPEG); a private copy of stb_image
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

static std::string lower(std::string s) { for (auto &c : s) c = (char)tolower((unsigned char)c); return s; }

static bool read_head(const std::string &p, std::vector<uint8_t> &d, size_t n) {
    d.assign(n, 0);
    FILE *f = u8fopen(p.c_str(), "rb");
    if (!f) return false;
    size_t got = fread(d.data(), 1, n, f);
    fclose(f);
    d.resize(got);
    return true;
}

static bool read_all(const std::string &p, std::vector<uint8_t> &d, size_t max = 64u << 20) {
    d.clear();
    FILE *f = u8fopen(p.c_str(), "rb");
    if (!f) return false;
    uint8_t buf[65536]; size_t n;
    while ((n = fread(buf, 1, sizeof buf, f)) > 0 && d.size() < max) d.insert(d.end(), buf, buf + n);
    fclose(f);
    return true;
}

std::string scsi_size_text(uint64_t b) {
    char t[32];
    const double mb = b / 1048576.0;
    if (mb >= 1000) snprintf(t, sizeof t, "%.1f GB", mb / 1024);
    else snprintf(t, sizeof t, "%.0f MB", mb);
    return t;
}

// ------------------------------------------------------------------ reading a drive
static bool drive_ext(const std::string &e) {
    static const char *const X[] = { ".img", ".hda", ".hds", ".hdi", ".hdd", ".iso", ".cdr", ".toast", ".raw", ".dsk", ".ima", ".bin", ".scsi" };
    for (const char *x : X) if (e == x) return true;
    return false;
}

// the removable media known by their size (bytes): kind, name; within 1.5 %
struct KnownMedium { double bytes; ScsiDrive::Kind kind; const char *name; };
static const KnownMedium KNOWN[] = {
    { 100663296.0, ScsiDrive::ZIP100, "ZIP 100" }, { 250640384.0, ScsiDrive::ZIP250, "ZIP 250" },
    { 750000000.0, ScsiDrive::ZIP250, "ZIP 750" },
    { 1070617600.0, ScsiDrive::JAZ, "JAZ 1GB" }, { 2004787200.0, ScsiDrive::JAZ, "JAZ 2GB" },
    { 44040192.0, ScsiDrive::SYQUEST, "SYQUEST 44" }, { 88866816.0, ScsiDrive::SYQUEST, "SYQUEST 88" },
    { 135168000.0, ScsiDrive::SYQUEST, "SYQUEST 135" },
    { 127926272.0, ScsiDrive::MO, "MO 128MB" }, { 228518400.0, ScsiDrive::MO, "MO 230MB" },
    { 533248000.0, ScsiDrive::MO, "MO 540MB" }, { 635600896.0, ScsiDrive::MO, "MO 640MB" },
    { 1281982464.0, ScsiDrive::MO, "MO 1.3GB" },
};

bool scsi_drive_read(const std::string &path, ScsiDrive &d) {
    const fs::path p = fs::u8path(path);
    std::error_code ec;
    const uint64_t size = (uint64_t)fs::file_size(p, ec);
    if (ec || size <= 2 * 1024 * 1024) return false;          // (floppy images are smaller)
    const std::string ext = lower(p.extension().u8string());
    int zid = 0, zbs = 0; ScsiDevice::Type zt = ScsiDevice::HD;
    const bool zulu = scsi_parse_zulu(p.filename().u8string(), zid, zt, zbs);
    if (!zulu && !drive_ext(ext)) return false;
    std::vector<uint8_t> raw;
    if (!scsi_image_head(path, raw, 0x8800)) return false;    // (the user data of a raw CD image)
    d = ScsiDrive();
    d.raw_cd = scsi_raw_cd_offset(path) != 0;
    d.path = path; d.file = p.filename().u8string(); d.bytes = size; d.block_size = zbs;
    // Ensoniq: the device ID block (block 1): "ID" at $26, the drive's name at $1F, the device
    // type at $00 (5 = CD-ROM) and the removable flag (bit 7 of $01)
    d.ensoniq = raw.size() >= 5 * 512 && raw[512 + 0x26] == 'I' && raw[512 + 0x27] == 'D';
    d.iso = raw.size() >= 0x8006 && memcmp(&raw[0x8001], "CD001", 5) == 0;
    bool removable = false, ens_cd = false;
    if (d.ensoniq) {
        // block 0: on a drive the ASR-10 formatted, the drive's maker and model (what it answered to INQUIRY);
        // on an Ensoniq CD-ROM nothing (all zero), whatever its device block says
        bool blank = true;
        for (int i = 0; i < 512; i++) if (raw[i]) { blank = false; break; }
        std::string run;
        for (int i = 0; i <= 512; i++) {
            const char c = i < 512 ? (char)raw[i] : 0;
            if (c >= 32 && c < 127) { if (!(c == ' ' && !run.empty() && run.back() == ' ')) run += c; continue; }
            while (!run.empty() && run.back() == ' ') run.pop_back();
            while (!run.empty() && run[0] == ' ') run.erase(0, 1);
            if (run.size() >= 4 && d.model.size() < 48) d.model += (d.model.empty() ? "" : " ") + run;
            run.clear();
        }
        ens_cd = (raw[512] & 0x1f) == 5 || blank;
        removable = (raw[513] & 0x80) != 0;
        for (int i = 0; i < 7; i++) { char c = (char)raw[512 + 0x1f + i]; d.id += (c >= 32 && c < 127) ? c : ' '; }
        // the root directory: blocks 3 and 4, 39 entries of 26 bytes
        for (int i = 0; i < 39; i++) {
            const uint8_t *e = &raw[3 * 512 + i * 26];
            const int type = e[1];
            if (type == 0 || type == 8) continue;
            std::string n;
            for (int k = 0; k < 12; k++) { char c = (char)e[2 + k]; n += (c >= 32 && c < 127) ? c : ' '; }
            while (!n.empty() && n.back() == ' ') n.pop_back();
            if (n.empty()) continue;
            if (type == 1 || n.find(" OS") != std::string::npos || n.find("O.S") != std::string::npos || n.rfind("OS ", 0) == 0) d.os = true;
            if (type == 2) n += "/";
            d.files.push_back(n);
        }
    } else if (d.iso) {
        for (int i = 0; i < 32; i++) { char c = (char)raw[0x8028 + i]; d.id += (c >= 32 && c < 127) ? c : ' '; }
    }
    while (!d.id.empty() && d.id.back() == ' ') d.id.pop_back();
    while (!d.id.empty() && d.id.front() == ' ') d.id.erase(0, 1);
    // the kind: a removable medium by its size - within 1.5 % when the drive says it is removable
    // (the Ensoniq device block, a ZuluSCSI RE / MO name), to the block otherwise
    const bool rem = removable || (zulu && zt == ScsiDevice::REMOVABLE);
    const bool mo_name = zulu && lower(d.file).rfind("mo", 0) == 0;
    const KnownMedium *known = nullptr;
    for (const KnownMedium &k : KNOWN) {
        const double tol = rem ? k.bytes * 0.015 : 1024.0;
        if (std::fabs(size - k.bytes) <= tol) { known = &k; break; }
    }
    // a CD-ROM: an Ensoniq CD (its device block says so), a PC CD (ISO 9660), a raw CD image (.bin), a ZuluSCSI
    // CD name, or a CD image's extension (.iso, .cdr, .toast): the Ensoniq CD-ROMs were mastered from hard disks
    // and removable disks, so their device block often tells the drive they were made on
    const bool cd_name = zulu ? zt == ScsiDevice::CD : (ext == ".iso" || ext == ".cdr" || ext == ".toast");
    if (known) { d.medium_kind = known->kind; d.medium_name = known->name; }
    if (ens_cd || d.iso || d.raw_cd || cd_name) {
        d.kind = ScsiDrive::CD; d.kind_name = "CD-ROM"; d.type = ScsiDevice::CD;
    } else if (known && !(mo_name && known->kind != ScsiDrive::MO)) {
        d.kind = known->kind; d.kind_name = known->name; d.type = ScsiDevice::REMOVABLE;
    } else if (rem) {
        d.kind = mo_name ? ScsiDrive::MO : size < 160u * 1048576 ? ScsiDrive::SYQUEST : ScsiDrive::MO;
        d.kind_name = mo_name ? "MO DISK" : "REMOVABLE"; d.type = ScsiDevice::REMOVABLE;
    } else {
        d.kind = ScsiDrive::HDD; d.kind_name = "HARD DISK"; d.type = ScsiDevice::HD;
    }
    d.auto_kind = d.kind; d.auto_type = d.type; d.auto_name = d.kind_name;
    return true;
}

void scsi_set_type(ScsiDrive &d, int t) {
    d.chosen = t >= 0 && !(d.raw_cd && t != ScsiDevice::CD);     // (a raw CD image can only be a CD-ROM)
    if (!d.chosen) { d.kind = d.auto_kind; d.type = d.auto_type; d.kind_name = d.auto_name; return; }
    d.type = (ScsiDevice::Type)t;
    if (t == ScsiDevice::CD) { d.kind = ScsiDrive::CD; d.kind_name = "CD-ROM"; }
    else if (t == ScsiDevice::HD) { d.kind = ScsiDrive::HDD; d.kind_name = "HARD DISK"; }
    else if (!d.medium_name.empty()) { d.kind = d.medium_kind; d.kind_name = d.medium_name; }
    else { d.kind = d.bytes < 160u * 1048576 ? ScsiDrive::SYQUEST : ScsiDrive::MO; d.kind_name = "REMOVABLE"; }
}

// ------------------------------------------------------------------ the folder
ScsiPage::~ScsiPage() {
    stop = true;
    if (th.joinable()) th.join();
}

void ScsiPage::set_folder(const std::string &d) { dir = d; rescan(); }

void ScsiPage::rescan() {
    stop = true;
    if (th.joinable()) th.join();
    stop = false;
    busy = true;
    const std::string folder = dir, labels = labels_dir;
    th = std::thread([this, folder, labels]() {
        std::vector<ScsiDrive> found;
        std::error_code ec;
        std::vector<fs::path> files;
        if (!folder.empty())
            for (auto it = fs::recursive_directory_iterator(fs::u8path(folder), fs::directory_options::skip_permission_denied, ec);
                 !ec && it != fs::recursive_directory_iterator(); it.increment(ec)) {
                if (it.depth() > 4) { it.disable_recursion_pending(); continue; }
                if (it->is_regular_file(ec) && it->path().filename().u8string().rfind(".", 0) != 0) files.push_back(it->path());
            }
        std::sort(files.begin(), files.end(), [](const fs::path &a, const fs::path &b) { return lower(a.u8string()) < lower(b.u8string()); });
        for (auto &p : files) {
            if (stop) return;
            ScsiDrive d;
            if (!scsi_drive_read(p.u8string(), d)) continue;
            d.rel = fs::relative(p, fs::u8path(folder), ec).u8string();
            if (ec || d.rel.empty()) d.rel = d.file;
            const fs::path dirp = p.parent_path();
            std::vector<std::string> stems = { p.stem().u8string() };
            if (!d.id.empty()) stems.push_back(d.id);
            std::vector<fs::path> wheres = { dirp, dirp / "labels", fs::u8path(folder) / "labels" };
            if (!labels.empty()) wheres.push_back(fs::u8path(labels));
            for (const fs::path &where : wheres)
                for (auto &s : stems)
                    for (const char *e : { ".png", ".jpg", ".jpeg", ".PNG", ".JPG", ".JPEG" }) {
                        fs::path c = where / fs::u8path(s + e);
                        if (d.scan.empty() && fs::is_regular_file(c, ec)) d.scan = c.u8string();
                    }
            auto t = fs::last_write_time(p, ec);
            d.stamp = ec ? 0 : (long long)t.time_since_epoch().count();
            found.push_back(std::move(d));
        }
        std::lock_guard<std::mutex> g(mx);
        drives.swap(found);
        generation++;
        busy = false;
    });
}

void ScsiPage::release_textures() {
    for (auto &p : pics) if (p.second) SDL_DestroyTexture(p.second);
    pics.clear(); pics_order.clear();
    for (auto &a : art) { if (a) SDL_DestroyTexture(a); a = nullptr; }
    if (gloss) SDL_DestroyTexture(gloss);
    gloss = nullptr;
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

SDL_Texture *ScsiPage::picture(UiText &ui, const ScsiDrive &d) {
    const std::string key = d.path + "|" + std::to_string(d.stamp) + "|" + d.scan + "|" + std::to_string((int)d.kind);
    auto it = pics.find(key);
    if (it != pics.end()) { pics_order.remove(key); pics_order.push_front(key); return it->second; }
    const ScsiArt &A = SCSI_ART[d.kind];
    const int cw = art_w, ch = art_w;
    const double k = (double)cw / SCSI_ART_W;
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
    if (art[d.kind]) SDL_RenderCopy(R, art[d.kind], nullptr, nullptr);
    SDL_SetRenderDrawBlendMode(R, SDL_BLENDMODE_BLEND);
    const float lx = (float)(A.lab[0] * k), ly = (float)(A.lab[1] * k), lw = (float)((A.lab[2] - A.lab[0]) * k), lh = (float)((A.lab[3] - A.lab[1]) * k);
    const bool cd = d.kind == ScsiDrive::CD;
    SDL_Texture *scan = d.scan.empty() ? nullptr : label_scan(d.scan, false);
    if (scan) {                                          // the user's picture of the label (a CD: of its cover): fills it, cropped
        int sw, sh; SDL_QueryTexture(scan, nullptr, nullptr, &sw, &sh);
        // a CD's cover goes in the front of the jewel case, over the disc
        const float rx = cd ? (float)(SCSI_CD_COVER[0] * k) : lx, ry = cd ? (float)(SCSI_CD_COVER[1] * k) : ly;
        const float rw = cd ? (float)((SCSI_CD_COVER[2] - SCSI_CD_COVER[0]) * k) : lw, rh = cd ? (float)((SCSI_CD_COVER[3] - SCSI_CD_COVER[1]) * k) : lh;
        const double sa = (double)sw / sh, la = rw / rh;
        SDL_Rect src{ 0, 0, sw, sh };
        if (sa > la) { src.w = (int)(sh * la); src.x = (sw - src.w) / 2; } else { src.h = (int)(sw / la); src.y = (sh - src.h) / 2; }
        SDL_FRect dst{ rx, ry, rw, rh };
        SDL_RenderCopyF(R, scan, &src, &dst);
        SDL_DestroyTexture(scan);
    } else {
        const bool dark_band = A.band[0] >= 0;
        // the band: the medium and its size
        if (dark_band) {
            const float s_b = (float)(k * 2.3);
            SDL_RenderSetScale(R, s_b, s_b);
            const float bx0 = (float)(A.band[0] * k), bx1 = (float)(A.band[2] * k), by0 = (float)(A.band[1] * k), bh = (float)((A.band[3] - A.band[1]) * k);
            const float pad = (float)(18 * k), ty = (by0 + (bh - ui.line(UiText::BOLD) * s_b) / 2) / s_b;
            // the name at the left, then (if there is room) the size - a Zip, Jaz... has it in its name - and "OS"
            const bool sized = d.kind == ScsiDrive::HDD || d.kind_name == "REMOVABLE" || d.kind_name == "MO DISK";
            const float room = (bx1 - bx0 - 2 * pad) / s_b, gap = 10.0f;
            const float nw = ui.width(UiText::BOLD, d.kind_name, 1.5f);
            ui.draw(UiText::BOLD, ui.fit(UiText::BOLD, d.kind_name, room, 1.5f), (bx0 + pad) / s_b, ty, 0xffffff, 1.5f);
            std::string right;
            for (const std::string &cand : { (sized ? scsi_size_text(d.bytes) + "  " : std::string()) + (d.os ? "OS" : ""),
                                             sized ? scsi_size_text(d.bytes) : std::string(), std::string(d.os ? "OS" : "") }) {
                std::string c = cand;
                while (!c.empty() && c.back() == ' ') c.pop_back();
                if (!c.empty() && nw + gap + ui.width(UiText::BOLD, c, 1.0f) <= room) { right = c; break; }
            }
            if (!right.empty()) ui.draw(UiText::BOLD, right, (bx1 - pad) / s_b, ty, 0xffffff, 1.0f, 2);
        }
        // the ID
        const float s_id = (float)(k * (A.round ? 2.35 : 3.0));   // (a CD's disc is smaller, in its jewel case)
        SDL_RenderSetScale(R, s_id, s_id);
        std::string idt = d.ensoniq ? (d.id.empty() ? std::string("(no ID)") : d.id) : d.iso ? (d.id.empty() ? std::string("PC CD-ROM") : d.id)
                                                                                     : std::string("not Ensoniq");
        const float idw = (float)((A.id[2] - A.id[0]) * k), idh = (float)((A.id[3] - A.id[1]) * k);
        ui.draw(UiText::TITLE, ui.fit(UiText::TITLE, idt, idw / s_id, 1.5f), (float)((A.id[0] + A.id[2]) / 2.0 * k) / s_id,
                ((float)(A.id[1] * k) + (idh - ui.line(UiText::TITLE) * s_id) / 2) / s_id, A.round ? 0x23262c : 0x16181d, 1.5f, 1);
        // the files on the lines (two columns)
        const float s_t = (float)(k * (A.round ? 1.5 : 1.75));
        SDL_RenderSetScale(R, s_t, s_t);
        const float x0 = (float)(A.lx0 * k), x1 = (float)(A.lx1 * k), colw = (x1 - x0) * 0.48f;
        const float dy = (float)(A.ldy * k), th = ui.line(UiText::BODY) * s_t;
        auto on_line = [&](int row) { return ((float)(A.ly0 * k) + row * dy - th * 0.92f) / s_t; };
        const int nl = A.ln, cap = nl * 2;
        const uint32_t ink = A.round ? 0x2a2f38 : 0x1b2a55;
        std::vector<std::string> fl = d.files;
        if (A.round && !d.ensoniq && !d.iso) fl = { scsi_size_text(d.bytes) };
        if (A.round) fl.insert(fl.begin(), "CD-ROM  " + scsi_size_text(d.bytes));   // (no band on a CD)
        if (!d.ensoniq && !d.iso && !A.round) ui.draw(UiText::BODY, "not an Ensoniq drive", (x0 + 2) / s_t, on_line(0), 0x2a3040);
        else if (d.ensoniq && d.files.empty() && !A.round) ui.draw(UiText::BODY, "(empty drive)", (x0 + 2) / s_t, on_line(0), 0x5a6070);
        for (int i = 0; i < (int)fl.size() && i < cap; i++) {
            std::string n = fl[i];
            if (i == cap - 1 && (int)fl.size() > cap) n = "+ " + std::to_string((int)fl.size() - cap + 1) + " more";
            const int col = i / nl, row = i % nl;
            ui.draw(UiText::BODY, ui.fit(UiText::BODY, n, colw / s_t), (x0 + 2 + col * (x1 - x0) * 0.52f) / s_t, on_line(row), ink);
        }
        SDL_RenderSetScale(R, 1, 1);
    }
    if (cd && gloss) SDL_RenderCopy(R, gloss, nullptr, nullptr);   // the jewel case's clear lid
    SDL_SetRenderTarget(R, old);
    SDL_RenderSetScale(R, osx, osy);
    pics[key] = t;
    pics_order.push_front(key);
    while (pics_order.size() > 60) {
        auto e = pics.find(pics_order.back());
        if (e != pics.end()) { if (e->second) SDL_DestroyTexture(e->second); pics.erase(e); }
        pics_order.pop_back();
    }
    return t;
}

SDL_Texture *ScsiPage::label_scan(const std::string &file, bool round) {
    std::vector<uint8_t> data;
    if (!read_all(file, data)) return nullptr;
    int w = 0, h = 0;
    std::vector<uint32_t> px = decode_argb(data.data(), data.size(), w, h);
    if (px.empty()) return nullptr;
    if (round) {
        // a CD: the picture, square-cropped, on the disc only (not on the clear hub nor the hole)
        const int n = std::max(64, art_w);
        const int side = std::min(w, h), ox = (w - side) / 2, oy = (h - side) / 2;
        std::vector<uint32_t> out((size_t)n * n, 0);
        const double c = n / 2.0, r1 = n * 0.4995 * (940.0 / 940.0), r0 = n * (172.0 / 940.0);
        for (int y = 0; y < n; y++)
            for (int x = 0; x < n; x++) {
                const double rr = std::hypot(x + 0.5 - c, y + 0.5 - c);
                const double a = std::clamp(r1 - rr, 0.0, 1.0) * std::clamp(rr - r0, 0.0, 1.0);
                if (a <= 0) continue;
                // (the average of the picture's pixels under this one)
                const int sx0 = ox + x * side / n, sx1 = std::max(sx0 + 1, ox + (x + 1) * side / n);
                const int sy0 = oy + y * side / n, sy1 = std::max(sy0 + 1, oy + (y + 1) * side / n);
                double acc[4] = { 0, 0, 0, 0 }; int cnt = 0;
                for (int yy = sy0; yy < sy1 && yy < h; yy++)
                    for (int xx = sx0; xx < sx1 && xx < w; xx++) {
                        const uint32_t p = px[(size_t)yy * w + xx];
                        const double al = (p >> 24) / 255.0;
                        acc[0] += ((p >> 16) & 255) * al; acc[1] += ((p >> 8) & 255) * al; acc[2] += (p & 255) * al; acc[3] += al; cnt++;
                    }
                if (!cnt || acc[3] <= 0) continue;
                const uint32_t rr8 = (uint32_t)(acc[0] / acc[3]), gg8 = (uint32_t)(acc[1] / acc[3]), bb8 = (uint32_t)(acc[2] / acc[3]);
                out[(size_t)y * n + x] = (rr8 << 16) | (gg8 << 8) | bb8 | ((uint32_t)(255 * (acc[3] / cnt) * a) << 24);
            }
        return make_tex(R, out, n, n, n, n);
    }
    const ScsiArt &A = SCSI_ART[0];
    const int lw = (int)std::lround((A.lab[2] - A.lab[0]) * (double)art_w / SCSI_ART_W);
    const double sc = std::max(1.0, w / (double)std::max(1, lw));
    return make_tex(R, px, w, h, (int)(w / sc), (int)(h / sc));
}

// a drive drawn as a card tilted in 3D: lift 0..1 (hover), tx/ty -1..1 (where the mouse is on it)
void ScsiPage::draw_card(SDL_Texture *t, const SDL_Rect &r, float lift, float tx, float ty) {
    const float cx = r.x + r.w / 2.0f, cy = r.y + r.h / 2.0f;
    const float sc = 1.0f + 0.07f * lift;
    if (!t) return;
    // shadow: the picture itself, black and soft, further away when lifted
    SDL_SetTextureColorMod(t, 0, 0, 0);
    for (int i = 0; i < 4; i++) {
        const float g = (3 + i * 3.0f) * (1 + lift);
        SDL_SetTextureAlphaMod(t, (Uint8)(34 - i * 7));
        SDL_FRect s{ cx - r.w * sc / 2 - g / 2 + 4 + lift * 6, cy - r.h * sc / 2 - g / 2 + 6 + lift * 10, r.w * sc + g, r.h * sc + g };
        SDL_RenderCopyF(R, t, nullptr, &s);
    }
    SDL_SetTextureColorMod(t, 255, 255, 255);
    SDL_SetTextureAlphaMod(t, 255);
    const float ry = tx * 9.0f * lift * 3.14159f / 180, rx = -ty * 9.0f * lift * 3.14159f / 180;
    const float D = r.w * 3.2f;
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

static std::string file_of(const std::string &p) { return p.empty() ? p : fs::u8path(p).filename().u8string(); }

void ScsiPage::draw(SDL_Renderer *Rr, UiText &ui, const SDL_Rect &a, const std::string bus[8], int host_id, uint32_t accent, int mx_, int my_) {
    R = Rr; area = a; host = host_id;
    for (int i = 0; i < 8; i++) bus_now[i] = bus[i];
    const uint32_t INK = 0xe6e7e9, DIM = 0x9a9ca0;
    SDL_SetRenderDrawBlendMode(R, SDL_BLENDMODE_BLEND);
    fillr(R, 0, 0, 4000, 4000, 0x000000, 160);
    fillr(R, a.x - 3, a.y - 3, a.w + 6, a.h + 7, 0x050506);
    for (int i = 0; i < a.h; i += 4) {
        const int t = 0x2b - (0x2b - 0x1b) * i / a.h;
        fillr(R, a.x, a.y + i, a.w, 4, (uint32_t)((t << 16) | ((t + 1) << 8) | (t + 4)));
    }
    fillr(R, a.x, a.y, a.w, 1, 0x4a4c51);
    ui.draw(UiText::TITLE, "SCSI drives", a.x + 28.0f, a.y + 14.0f, accent);
    std::string sub = dir.empty() ? std::string("No folder chosen: choose the folder with your SCSI drive images (hard disks, CD-ROMs, Zip, Jaz, SyQuest, MO)") : dir;
    const int bw = 132, bh = 28, by = a.y + 16;
    const bool modal = choose >= 0;
    btn_close = { a.x + a.w - 28 - bw, by, bw, bh };
    btn_rescan = { btn_close.x - 12 - bw, by, bw, bh };
    btn_folder = { btn_rescan.x - 12 - bw - 30, by, bw + 30, bh };
    auto button = [&](const SDL_Rect &r, const std::string &t, bool on, bool hot = false) {
        const bool hov = on && inside(r, mx_, my_);
        fillr(R, r.x - 1, r.y - 1, r.w + 2, r.h + 3, 0x060607);
        fillr(R, r.x, r.y, r.w, r.h, hot ? (hov ? accent : 0x2f3a3c) : hov ? 0x3a3b40 : on ? 0x2a2b2f : 0x1c1d1f);
        fillr(R, r.x, r.y, r.w, 1, on ? 0x56585d : 0x2c2d30);
        ui.draw(UiText::BODY, ui.fit(UiText::BODY, t, r.w - 8.0f), r.x + r.w / 2.0f, r.y + (r.h - ui.line(UiText::BODY)) / 2.0f,
                on ? (hot && hov ? 0x0a0b0c : INK) : 0x66686c, 0, 1);
    };
    button(btn_folder, "Choose folder...", !modal);
    button(btn_rescan, "Rescan", !modal && !dir.empty() && !busy);
    button(btn_close, "Close", !modal);
    ui.draw(UiText::SMALL, ui.fit(UiText::SMALL, sub, btn_folder.x - a.x - 60.0f), a.x + 30.0f, a.y + 46.0f, DIM);
    fillr(R, a.x + 28, a.y + 64, a.w - 56, 1, accent);

    // the bus: IDs 0-7
    const int sy = a.y + 74, sh = 40, sgap = 8;
    const int sw = (a.w - 56 - 7 * sgap) / 8;
    for (int i = 0; i < 8; i++) {
        SDL_Rect r{ a.x + 28 + i * (sw + sgap), sy, sw, sh };
        slot[i] = r;
        const bool used = !bus[i].empty(), me = i == host_id;
        const bool hov = !modal && used && !me && inside(r, mx_, my_);
        fillr(R, r.x, r.y, r.w, r.h, me ? 0x26282c : hov ? 0x4a2a2a : used ? 0x22303a : 0x1a1b1d);
        fillr(R, r.x, r.y, 3, r.h, me ? 0x5a5c60 : used ? accent : 0x2c2d30);
        ui.draw(UiText::BOLD, "ID " + std::to_string(i), r.x + 10.0f, r.y + 3.0f, me ? DIM : used ? INK : 0x6a6c70);
        std::string what = me ? machine + " (host)" : used ? (hov ? "click: unmount" : file_of(bus[i])) : "empty";
        ui.draw(UiText::SMALL, ui.fit(UiText::SMALL, what, r.w - 14.0f), r.x + 10.0f, r.y + 21.0f, hov ? 0xff9a8a : used ? accent : 0x5a5c60);
    }

    // the drives
    { std::lock_guard<std::mutex> g(mx); if (drawn_generation != generation) { drawn_generation = generation; scroll = scroll_to = 0; choose = -1; } shown = drives; }
    for (ScsiDrive &d : shown) { auto t = types.find(d.path); scsi_set_type(d, t == types.end() ? -1 : t->second); }
    const std::vector<ScsiDrive> &list = shown;
    n_drives = (int)list.size();
    const int gx = a.x + 28, gy = sy + sh + 18, gw = a.w - 56, gh = a.y + a.h - 36 - gy;
    const int card_w = 186, card_h = 186, cap_h = 36;
    const int gap_x = 26, gap_y = 14;
    cols = std::max(1, (gw + gap_x) / (card_w + gap_x));
    rows_visible = std::max(1, (gh + gap_y) / (card_h + cap_h + gap_y));
    const int total_rows = (n_drives + cols - 1) / cols, pitch = card_h + cap_h + gap_y;
    max_scroll = std::max(0.0f, (float)(total_rows * pitch - gap_y - gh) / pitch);
    const int x0 = gx + (gw - (cols * card_w + (cols - 1) * gap_x)) / 2;
    const float ps = hq_pixel_scale(R);
    const int want_w = std::clamp((int)std::lround(card_w * ps * 1.07), 120, SCSI_ART_W);
    if (want_w != art_w || !art[0]) {
        release_textures();
        art_w = want_w;
        for (int i = 0; i < 7; i++) {
            int w = 0, h = 0;
            std::vector<uint32_t> px = decode_argb(SCSI_ART[i].png, SCSI_ART[i].size, w, h);
            if (!px.empty()) art[i] = make_tex(R, px, w, h, art_w, art_w);
        }
        int w = 0, h = 0;
        std::vector<uint32_t> px = decode_argb(SCSI_CD_GLOSS_PNG, sizeof SCSI_CD_GLOSS_PNG, w, h);
        if (!px.empty()) gloss = make_tex(R, px, w, h, art_w, art_w);
    }
    const uint32_t now = SDL_GetTicks();
    const float dt = last_ticks ? std::min(0.1f, (now - last_ticks) / 1000.0f) : 0.0f;
    last_ticks = now;
    if ((int)lift.size() != n_drives) lift.assign(n_drives, 0.0f);
    // the scrolling: glides to where the wheel or the keys sent it, the rows cut at the list's edges
    scroll_to = std::clamp(scroll_to, 0.0f, max_scroll);
    scroll += (scroll_to - scroll) * std::min(1.0f, dt * 10);
    if (std::fabs(scroll_to - scroll) < 0.002f) scroll = scroll_to;
    const int first = (int)scroll, off = (int)std::lround((scroll - first) * pitch);
    clip = { a.x, gy - 12, a.w - 24, a.y + a.h - 34 - (gy - 12) };
    cards.clear();
    hover = -1;
    for (int r = 0; gy + r * pitch - off < clip.y + clip.h && (first + r) * cols < n_drives; r++)
        for (int c = 0; c < cols; c++) {
            const int i = (first + r) * cols + c;
            if (i >= n_drives) break;
            SDL_Rect cr{ x0 + c * (card_w + gap_x), gy + r * pitch - off, card_w, card_h };
            cards.push_back({ cr, i });
            if (!modal && inside(cr, mx_, my_) && inside(clip, mx_, my_)) hover = i;
        }
    auto mounted_on = [&](const std::string &p) { for (int i = 0; i < 8; i++) if (!bus[i].empty() && bus[i] == p) return i; return -1; };
    std::vector<Card> order = cards;
    std::stable_sort(order.begin(), order.end(), [&](const Card &p, const Card &q) { return (p.index == hover) < (q.index == hover); });
    std::vector<SDL_Texture *> pic(order.size());                  // (made before the clipping: they may be drawn in textures)
    for (size_t k = 0; k < order.size(); k++) pic[k] = picture(ui, list[order[k].index]);
    const ClipSave saved(R);
    SDL_RenderSetClipRect(R, &clip);
    for (const Card &cd : order) {
        const ScsiDrive &d = list[cd.index];
        float &l = lift[cd.index];
        l += ((cd.index == hover || cd.index == choose ? 1.0f : 0.0f) - l) * std::min(1.0f, dt * 12);
        const int on = mounted_on(d.path);
        float tx = 0, ty = 0;
        if (cd.index == hover) {
            tx = std::clamp((mx_ - (cd.r.x + cd.r.w / 2.0f)) / (cd.r.w / 2.0f), -1.0f, 1.0f);
            ty = std::clamp((my_ - (cd.r.y + cd.r.h / 2.0f)) / (cd.r.h / 2.0f), -1.0f, 1.0f);
        }
        if (on >= 0) {                                    // mounted: a frame in the accent colour
            for (int g = 0; g < 3; g++) {
                const uint8_t al = (uint8_t)(70 + g * 60);
                const int o = 8 - g;
                fillr(R, cd.r.x - o, cd.r.y - o, cd.r.w + 2 * o, 1, accent, al);
                fillr(R, cd.r.x - o, cd.r.y + cd.r.h + o - 1, cd.r.w + 2 * o, 1, accent, al);
                fillr(R, cd.r.x - o, cd.r.y - o, 1, cd.r.h + 2 * o, accent, al);
                fillr(R, cd.r.x + cd.r.w + o - 1, cd.r.y - o, 1, cd.r.h + 2 * o, accent, al);
            }
        }
        draw_card(pic[&cd - order.data()], cd.r, l, tx, ty);
        ui.draw(UiText::SMALL, ui.fit(UiText::SMALL, d.rel, card_w + gap_x - 6.0f), cd.r.x + card_w / 2.0f, cd.r.y + card_h + 6.0f + l * 6,
                on >= 0 ? accent : (cd.index == hover ? INK : DIM), 0, 1);
        const bool sized = d.kind == ScsiDrive::HDD || d.kind == ScsiDrive::CD || d.kind_name == "REMOVABLE" || d.kind_name == "MO DISK";
        ui.draw(UiText::SMALL, sized ? d.kind_name + "  " + scsi_size_text(d.bytes) : d.kind_name, cd.r.x + card_w / 2.0f, cd.r.y + card_h + 22.0f + l * 6, 0x6e7074, 0, 1);
        if (on >= 0) {
            const int tw = 52, th = 18;
            fillr(R, cd.r.x + cd.r.w - tw + 6, cd.r.y - 8, tw, th, accent);
            ui.draw(UiText::SMALL, "ID " + std::to_string(on), cd.r.x + cd.r.w - tw / 2.0f + 6, cd.r.y - 6.0f, 0x0a0b0c, 0.5f, 1);
        }
    }
    saved.restore();
    std::string foot;
    if (busy) foot = "Reading the folder...";
    else if (dir.empty()) foot = "";
    else if (n_drives == 0) foot = "No drive images in this folder (or its sub-folders): .img .hda .hds .iso .cdr .toast .raw ... bigger than a floppy";
    else {
        char t[200];
        snprintf(t, sizeof t, "%d drive%s.  Click a drive to mount it on a SCSI ID; click an ID above to unmount it.%s", n_drives, n_drives == 1 ? "" : "s",
                 max_scroll > 0 ? "  Mouse wheel / Page Up, Page Down: more" : "");
        foot = t;
    }
    ui.draw(UiText::SMALL, foot, a.x + 30.0f, a.y + a.h - 26.0f, DIM);
    ui.draw(UiText::SMALL, "Real labels and CD covers: <image name>.png / .jpg (or <drive ID>.png) next to the image or in \"labels\"",
            a.x + a.w - 30.0f, a.y + a.h - 26.0f, 0x6a6c70, 0, 2);
    if (max_scroll > 0) {                               // scroll bar
        const int sx = a.x + a.w - 18, sbh = gh;
        fillr(R, sx, gy, 4, sbh, 0x1b1c1e);
        const int th = std::max(20, (int)(sbh * (float)gh / (total_rows * pitch - gap_y)));
        const int ty = gy + (int)std::lround((sbh - th) * scroll / max_scroll);
        fillr(R, sx, ty, 4, th, DIM);
    }

    // the ID chooser
    if (choose >= 0 && choose < n_drives) {
        const ScsiDrive &d = list[choose];
        const int on = mounted_on(d.path);
        const int W = 640, H = 300;
        ch_box = { a.x + (a.w - W) / 2, a.y + (a.h - H) / 2, W, H };
        fillr(R, a.x, a.y, a.w, a.h, 0x000000, 120);
        fillr(R, ch_box.x - 2, ch_box.y - 2, W + 4, H + 5, 0x050506);
        fillr(R, ch_box.x, ch_box.y, W, H, 0x24252a);
        fillr(R, ch_box.x, ch_box.y, W, 3, accent);
        ui.draw(UiText::BOLD, ui.fit(UiText::BOLD, "Mount " + d.file, W - 40.0f), ch_box.x + 20.0f, ch_box.y + 16.0f, INK);
        std::string info = d.kind_name + ", " + scsi_size_text(d.bytes) + (d.ensoniq ? ", Ensoniq drive \"" + d.id + "\"" : d.iso ? ", PC CD-ROM" : ", not an Ensoniq drive") +
                           (d.model.empty() ? std::string() : ", made on " + d.model) +
                           (d.type == ScsiDevice::CD ? " (read-only)" : "");
        ui.draw(UiText::SMALL, ui.fit(UiText::SMALL, info, W - 40.0f), ch_box.x + 20.0f, ch_box.y + 40.0f, DIM);
        // Mount as: what the emulator found it to be, or a kind chosen here (kept for this image)
        ui.draw(UiText::SMALL, "Mount as:", ch_box.x + 20.0f, ch_box.y + 66.0f, DIM);
        {
            static const char *const KN[4] = { "Automatic", "Hard disk", "CD-ROM", "Removable" };
            const int kw = (W - 40 - 3 * 8) / 4;
            for (int i = 0; i < 4; i++) {
                SDL_Rect r{ ch_box.x + 20 + i * (kw + 8), ch_box.y + 84, kw, 30 };
                ch_kind[i] = r;
                const int t = i == 0 ? -1 : i == 1 ? ScsiDevice::HD : i == 2 ? ScsiDevice::CD : ScsiDevice::REMOVABLE;
                const bool sel = ch_type == t, off = d.raw_cd && i != 0 && i != 2, hov = !off && !sel && inside(r, mx_, my_);
                fillr(R, r.x, r.y, r.w, r.h, sel ? 0x2f4048 : hov ? 0x3a3b40 : 0x303136);
                if (sel) fillr(R, r.x, r.y + r.h - 3, r.w, 3, accent);
                std::string lbl = KN[i];
                if (i == 0) { ScsiDrive a = d; scsi_set_type(a, -1); lbl += " (" + a.kind_name + ")"; }
                ui.draw(UiText::SMALL, ui.fit(UiText::SMALL, lbl, r.w - 8.0f), r.x + r.w / 2.0f, r.y + (r.h - ui.line(UiText::SMALL)) / 2.0f,
                        off ? 0x55575b : sel ? INK : 0xc8cacd, 0, 1);
            }
        }
        ui.draw(UiText::SMALL, "on SCSI ID:", ch_box.x + 20.0f, ch_box.y + 124.0f, DIM);
        const int iw = (W - 40 - 7 * 8) / 8;
        for (int i = 0; i < 8; i++) {
            SDL_Rect r{ ch_box.x + 20 + i * (iw + 8), ch_box.y + 144, iw, 64 };
            ch_id[i] = r;
            const bool me = i == host_id, here = i == on;
            const bool again = here && ch_type != (d.chosen ? (int)d.type : -1);   // (mounted again as another kind)
            const bool hov = !me && (!here || again) && inside(r, mx_, my_);
            fillr(R, r.x, r.y, r.w, r.h, me ? 0x1c1d20 : hov ? accent : here ? 0x2f4048 : 0x303136);
            ui.draw(UiText::TITLE, std::to_string(i), r.x + r.w / 2.0f, r.y + 4.0f, me ? 0x55575b : hov ? 0x0a0b0c : INK, 0, 1);
            std::string occ = me ? machine : here ? "(here)" : bus[i].empty() ? "free" : file_of(bus[i]);
            ui.draw(UiText::SMALL, ui.fit(UiText::SMALL, occ, r.w - 6.0f), r.x + r.w / 2.0f, r.y + 42.0f,
                    me ? 0x55575b : hov ? 0x0a0b0c : bus[i].empty() ? 0x7a7c80 : 0xe0b070, 0, 1);
        }
        ui.draw(UiText::SMALL, ui.fit(UiText::SMALL, "A drive already on the chosen ID is unmounted. Reset the " + machine + " (File > Reset) for it to find a new drive.", W - 40.0f),
                ch_box.x + 20.0f, ch_box.y + 218.0f, 0x7a7c80);
        ch_cancel = { ch_box.x + W - 20 - 120, ch_box.y + H - 46, 120, 28 };
        ch_unmount = { ch_cancel.x - 12 - 150, ch_cancel.y, 150, 28 };
        if (on >= 0) button(ch_unmount, "Unmount (ID " + std::to_string(on) + ")", true);
        else ch_unmount = { 0, 0, 0, 0 };
        button(ch_cancel, "Cancel", true);
    }
}

ScsiPage::Action ScsiPage::click(int x, int y, std::string &path, int &id) {
    if (choose >= 0) {
        if (choose >= (int)shown.size()) { choose = -1; return NONE; }
        const std::string p = shown[choose].path;
        int on = -1;
        for (int i = 0; i < 8; i++) if (!bus_now[i].empty() && bus_now[i] == p) on = i;
        if (inside(ch_cancel, x, y) || !inside(ch_box, x, y)) { choose = -1; return NONE; }
        if (on >= 0 && inside(ch_unmount, x, y)) { choose = -1; id = on; return UNMOUNT; }
        for (int i = 0; i < 4; i++)
            if (inside(ch_kind[i], x, y)) {
                const int t = i == 0 ? -1 : i == 1 ? ScsiDevice::HD : i == 2 ? ScsiDevice::CD : ScsiDevice::REMOVABLE;
                if (!(shown[choose].raw_cd && i != 0 && i != 2)) ch_type = t;
                return NONE;
            }
        // (a click on its own ID mounts it again, as the kind now chosen)
        for (int i = 0; i < 8; i++)
            if (i != host && inside(ch_id[i], x, y) && (i != on || ch_type != (shown[choose].chosen ? (int)shown[choose].type : -1))) {
                choose = -1; path = p; id = i; mount_type_ = ch_type; return MOUNT;
            }
        return NONE;
    }
    if (inside(btn_close, x, y)) return CLOSE;
    if (inside(btn_folder, x, y)) return CHOOSE_FOLDER;
    if (inside(btn_rescan, x, y)) { if (!busy && !dir.empty()) rescan(); return RESCAN; }
    for (int i = 0; i < 8; i++)
        if (i != host && !bus_now[i].empty() && inside(slot[i], x, y)) { id = i; return UNMOUNT; }
    for (const Card &c : cards)
        if (inside(c.r, x, y) && inside(clip, x, y) && c.index < (int)shown.size()) {
            choose = c.index;
            ch_type = shown[choose].chosen ? (int)shown[choose].type : -1;
            return NONE;
        }
    return NONE;
}

void ScsiPage::wheel(float dy) { if (choose < 0) scroll_to = std::clamp(scroll_to - dy * 0.5f, 0.0f, max_scroll); }   // (half a row a notch)

void ScsiPage::key(SDL_Keycode k) {
    if (choose >= 0) {
        if (k == SDLK_ESCAPE) choose = -1;
        return;
    }
    if (k == SDLK_PAGEDOWN) scroll_to = std::min(max_scroll, std::floor(scroll_to + 0.01f) + rows_visible);
    else if (k == SDLK_PAGEUP) scroll_to = std::max(0.0f, std::ceil(scroll_to - 0.01f) - rows_visible);
    else if (k == SDLK_DOWN) scroll_to = std::min(max_scroll, scroll_to + 0.5f);
    else if (k == SDLK_UP) scroll_to = std::max(0.0f, scroll_to - 0.5f);
    else if (k == SDLK_HOME) scroll_to = 0;
    else if (k == SDLK_END) scroll_to = max_scroll;
    else if (k == SDLK_F5 && !busy && !dir.empty()) rescan();
}
