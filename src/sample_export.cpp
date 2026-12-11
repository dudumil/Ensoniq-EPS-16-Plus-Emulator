// See sample_export.h.
#include "sample_export.h"
#include "u8file.h"
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <filesystem>

namespace fs = std::filesystem;

namespace sample_export {
namespace {

struct Ram {
    const std::vector<uint8_t> &b;
    bool in(uint64_t a, uint64_t len) const { return a + len <= b.size(); }
    unsigned w(uint64_t a, int k) const {                 // word k of the block at a
        uint64_t p = a + 2 * (uint64_t)k;
        return p + 1 < b.size() ? (unsigned)(b[p] << 8 | b[p + 1]) : 0;
    }
    unsigned hi(uint64_t a, int k) const { return w(a, k) >> 8; }
    // a 32 bit value spread over the high bytes of 4 words (sample / loop offsets)
    uint32_t hi32(uint64_t a, int k) const { return hi(a, k) << 24 | hi(a, k + 1) << 16 | hi(a, k + 2) << 8 | hi(a, k + 3); }
    // the offset of a layer / WaveSample block from its instrument block (two words' high bytes, in 16 bytes)
    uint32_t off(uint64_t a, int k) const { return (hi(a, k) << 8 | hi(a, k + 1)) << 4; }
    std::string name(uint64_t a) const {
        std::string s;
        for (int k = 0; k < 12; k++) { char c = (char)hi(a, k); s += c >= 32 && c < 127 ? c : ' '; }
        while (!s.empty() && s.back() == ' ') s.pop_back();
        return s;
    }
};

// instrument parameter block (spec 7.1), as the OS keeps it in RAM
const int I_SIZE = 15, I_ID = 25, I_LAYERS = 45, I_WS = 61;
// layer block (7.2)
const int L_VEL_LO = 15, L_VEL_HI = 16, L_MAP = 19;           // map: a WaveSample number per key, A0 (21) to C8 (108)
// WaveSample block (7.3)
const int W_COPY = 12, W_ROOT = 80, W_FINE = 86, W_LOOPMODE = 114, W_START = 115, W_END = 119, W_LSTART = 123,
          W_LEND = 127, W_RATE = 131, W_KEYLO = 132, W_KEYHI = 133, W_DATA = 139;   // the sample data follows the block

struct Inst { uint64_t a; int slot; uint64_t size; };

// The memory manager puts a header of 5 words in front of each instrument; its 3rd and 4th words
// tell the instrument's slot and the kind of block:
//   ASR-10:        ID $FFFE, header word 2 = $1C0 + $40 * slot, word 3 = $0010
//   EPS-16 PLUS:   ID $FFFF, header word 2 = $C900 + $40 * slot, word 3 = $FFD0
// The size: ASR-10 instrument word 15 (in 512-byte blocks), EPS-16 PLUS header word 1 (in 256 bytes).
struct Kind { unsigned id, slot0, tag; };
const Kind KINDS[2] = { { 0xFFFE, 0x1c0, 0x0010 }, { 0xFFFF, 0xc900, 0xffd0 } };

// Instruments that were deleted stay in memory until something else is loaded over them. The OS
// knows the ones in use from its table of 8 pointers, one per instrument slot (ASR-10 OS 3.53: at
// $101C, the address of each instrument's memory header, 0 for an empty slot). The table is looked
// for rather than taken from a fixed address: the place where the found instruments' pointers sit,
// one after the other by slot, with nothing but 0 or those pointers in its 8 entries.
std::vector<Inst> keep_live(const std::vector<Inst> &found, const Live &live) {
    if (!live.os || live.os->size() < 32 || found.empty()) return found;
    const std::vector<uint8_t> &os = *live.os;
    auto be32 = [&](size_t p) { return (uint32_t)os[p] << 24 | (uint32_t)os[p + 1] << 16 | (uint32_t)os[p + 2] << 8 | os[p + 3]; };
    for (int at = 0; at < 2; at++) {                    // the pointer: to the header, or to the instrument block
        auto ptr = [&](const Inst &in) { return live.base + (uint32_t)(at == 0 ? in.a - 10 : in.a); };
        size_t best = SIZE_MAX; int best_score = 0;
        for (const Inst &in : found) {
            const uint32_t p = ptr(in);
            for (size_t q = 0; q + 4 <= os.size(); q += 2) {
                if (be32(q) != p || q < 4u * (size_t)in.slot) continue;
                const size_t t = q - 4u * (size_t)in.slot;
                if (t + 32 > os.size()) continue;
                int score = 0; bool ok = true;
                for (int sl = 0; sl < 8 && ok; sl++) {
                    const uint32_t e = be32(t + 4u * sl);
                    if (!e) continue;
                    bool match = false;
                    for (const Inst &f : found) if (f.slot == sl && ptr(f) == e) match = true;
                    ok = match; score += match;
                }
                if (ok && score > best_score) { best_score = score; best = t; }
            }
        }
        if (best == SIZE_MAX) continue;
        std::vector<Inst> out;
        for (const Inst &in : found) if (be32(best + 4u * (size_t)in.slot) == ptr(in)) out.push_back(in);
        return out;
    }
    return found;                                       // (no table found: every instrument found)
}

std::vector<Inst> find_instruments(const Ram &r, const Live &live) {
    std::vector<Inst> out;
    for (uint64_t a = 10; r.in(a, 640); a += 2) {
        const unsigned id = r.w(a, I_ID);
        if (id != 0xFFFE && id != 0xFFFF) continue;
        // (an EPS instrument loaded into an ASR-10 may keep its own ID: the header decides)
        const unsigned pre_size = r.w(a - 10, 1), pre_slot = r.w(a - 10, 2), pre_tag = r.w(a - 10, 3);
        const Kind *kp = nullptr;
        for (const Kind &k : KINDS)
            if (pre_tag == k.tag && pre_slot >= k.slot0 && (pre_slot - k.slot0) % 0x40 == 0 && (pre_slot - k.slot0) / 0x40 <= 7) kp = &k;
        if (!kp) continue;
        const Kind &kd = *kp;
        bool ok = true;
        for (int k = 0; k < 12 && ok; k++) { unsigned c = r.hi(a, k); ok = c >= 32 && c < 127 && (r.w(a, k) & 0xff) == 0; }
        if (!ok) continue;
        uint64_t size = std::max<uint64_t>((uint64_t)r.w(a, I_SIZE) * 512, (uint64_t)pre_size * 256);
        if (size < 1024) continue;
        if (!r.in(a, size)) size = r.b.size() - a;
        out.push_back({ a, (int)((pre_slot - kd.slot0) / 0x40), size });
        a += size - 2;                         // (nothing else inside it: its layers and WaveSamples are part of it)
    }
    out = keep_live(out, live);
    // one instrument per slot (a stale copy of a block left in free memory is not a second instrument)
    std::stable_sort(out.begin(), out.end(), [](const Inst &x, const Inst &y) { return x.slot < y.slot; });
    std::vector<Inst> one;
    for (const Inst &in : out) {
        if (!one.empty() && one.back().slot == in.slot) { if (in.size > one.back().size) one.back() = in; continue; }
        one.push_back(in);
    }
    return one;
}

std::string clean(std::string s) {             // for a file name
    for (char &c : s) if (strchr("\\/:*?\"<>|", c) || (unsigned char)c < 32) c = '_';
    while (!s.empty() && (s.back() == ' ' || s.back() == '.')) s.pop_back();
    return s.empty() ? std::string("UNNAMED") : s;
}

std::string key_name(int k) {
    static const char *n[12] = { "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B" };
    return std::string(n[k % 12]) + std::to_string(k / 12 - 1);
}

void put16(std::vector<uint8_t> &v, unsigned x) { v.push_back((uint8_t)x); v.push_back((uint8_t)(x >> 8)); }
void put32(std::vector<uint8_t> &v, uint32_t x) { put16(v, x & 0xffff); put16(v, x >> 16); }
void chunk(std::vector<uint8_t> &v, const char *id, const std::vector<uint8_t> &body) {
    v.insert(v.end(), id, id + 4); put32(v, (uint32_t)body.size());
    v.insert(v.end(), body.begin(), body.end());
    if (body.size() & 1) v.push_back(0);
}

struct Wav {
    std::vector<int16_t> pcm;
    uint32_t rate = 31250;
    int root = 60, fine_cents = 0;               // fine tune: -50..+50 cents
    int key_lo = 0, key_hi = 127, vel_lo = 1, vel_hi = 127;
    int loop_type = -1;                          // -1 none, 0 forward, 1 alternating
    uint32_t loop_start = 0, loop_end = 0;       // in samples, the end included
    std::string name;
};

bool write_wav(const std::string &path, const Wav &w) {
    std::vector<uint8_t> fmt, data, smpl, inst, info, out;
    put16(fmt, 1); put16(fmt, 1); put32(fmt, w.rate); put32(fmt, w.rate * 2); put16(fmt, 2); put16(fmt, 16);
    data.reserve(w.pcm.size() * 2);
    for (int16_t s : w.pcm) put16(data, (uint16_t)s);
    // smpl: the root key and the fine tune as unity note + fraction of a semitone upwards
    int unity = w.root; double frac = w.fine_cents / 100.0;
    if (frac < 0) { unity -= 1; frac += 1.0; }
    put32(smpl, 0); put32(smpl, 0);                                  // manufacturer, product
    put32(smpl, (uint32_t)(1e9 / w.rate + 0.5));                     // sample period (ns)
    put32(smpl, (uint32_t)std::clamp(unity, 0, 127));
    put32(smpl, (uint32_t)(frac * 4294967296.0 > 4294967295.0 ? 4294967295.0 : frac * 4294967296.0));
    put32(smpl, 0); put32(smpl, 0);                                  // SMPTE
    put32(smpl, w.loop_type >= 0 ? 1 : 0); put32(smpl, 0);
    if (w.loop_type >= 0) { put32(smpl, 0); put32(smpl, (uint32_t)w.loop_type); put32(smpl, w.loop_start); put32(smpl, w.loop_end); put32(smpl, 0); put32(smpl, 0); }
    // inst: key and velocity range
    inst = { (uint8_t)std::clamp(w.root, 0, 127), (uint8_t)(int8_t)std::clamp(w.fine_cents, -50, 50), 0,
             (uint8_t)w.key_lo, (uint8_t)w.key_hi, (uint8_t)w.vel_lo, (uint8_t)w.vel_hi };
    // LIST INFO: the name
    std::vector<uint8_t> nm(w.name.begin(), w.name.end()); nm.push_back(0);
    info = { 'I', 'N', 'F', 'O' }; chunk(info, "INAM", nm);
    std::vector<uint8_t> body = { 'W', 'A', 'V', 'E' };
    chunk(body, "fmt ", fmt); chunk(body, "data", data); chunk(body, "smpl", smpl); chunk(body, "inst", inst); chunk(body, "LIST", info);
    out = { 'R', 'I', 'F', 'F' }; put32(out, (uint32_t)body.size()); out.insert(out.end(), body.begin(), body.end());
    FILE *f = u8fopen(path.c_str(), "wb");
    if (!f) return false;
    bool ok = fwrite(out.data(), 1, out.size(), f) == out.size();
    return fclose(f) == 0 && ok;
}

}   // namespace

Result export_wavs(const std::vector<uint8_t> &ram, const std::string &dir, const Live &live) {
    Result res;
    Ram r{ ram };
    const auto insts = find_instruments(r, live);
    if (insts.empty()) { res.error = "There are no instruments in memory"; return res; }
    std::vector<std::string> used;
    for (const Inst &in : insts) {
        const uint64_t a = in.a, end = a + in.size;
        const std::string iname = r.name(a);
        // the folder: the instrument's name (with a number when two instruments have the same name)
        std::string fname = clean(iname);
        for (int k = 2; std::count(used.begin(), used.end(), fname); k++) fname = clean(iname) + " " + std::to_string(k);
        used.push_back(fname);
        const fs::path folder = fs::u8path(dir) / fs::u8path(fname);
        std::error_code ec;
        fs::create_directories(folder, ec);
        if (ec) { res.error = "Cannot create the folder " + folder.u8string(); return res; }
        // layers: which one plays each WaveSample, its velocity range and its name
        int ws_layer[128] = {};
        unsigned lay_vel[9][2] = {};
        std::string lay_name[9];
        for (int l = 0; l < 8; l++) {
            const uint32_t o = r.off(a, I_LAYERS + 2 * l);
            if (!o || a + o >= end) continue;
            const uint64_t la = a + o;
            lay_vel[l + 1][0] = r.hi(la, L_VEL_LO); lay_vel[l + 1][1] = r.hi(la, L_VEL_HI);
            lay_name[l + 1] = r.name(la);
            for (int k = 0; k < 88; k++) { unsigned ws = r.hi(la, L_MAP + k); if (ws > 0 && ws < 128 && !ws_layer[ws]) ws_layer[ws] = l + 1; }
        }
        // A WaveSample no key plays (hidden under another one, or left over from editing) is in the layer of
        // the WaveSamples numbered around it (a layer's WaveSamples are numbered one after the other)
        {
            int guess[128] = {};
            for (int j = 1; j < 128; j++) {
                if (ws_layer[j] || !r.off(a, I_WS + 2 * j)) continue;
                int lo = 0, hi = 0;
                for (int k = j - 1; k > 0 && !lo; k--) lo = ws_layer[k];
                for (int k = j + 1; k < 128 && !hi; k++) hi = ws_layer[k];
                guess[j] = lo && hi ? (lo == hi ? lo : 0) : (lo ? lo : hi);
            }
            for (int j = 1; j < 128; j++) if (guess[j]) ws_layer[j] = guess[j];
        }
        auto layer_folder = [&](int lay) -> fs::path {      // INSTRUMENT / Layer n (name)
            if (!lay) return folder / "Not in a layer";
            std::string n = "Layer " + std::to_string(lay);
            std::string ln = lay_name[lay], squeezed;
            for (char c : ln) if (c != ' ') squeezed += c;
            if (!ln.empty() && squeezed != "UNNAMEDLAYER") n += " (" + clean(ln) + ")";
            return folder / fs::u8path(n);
        };
        bool any = false;
        for (int j = 1; j < 128; j++) {
            const uint32_t o = r.off(a, I_WS + 2 * j);
            if (!o || a + o + 2 * W_DATA >= end) continue;
            const uint64_t wa = a + o;
            // the sample data: its own, or that of the WaveSample it is a copy of
            unsigned src = r.hi(wa, W_COPY);
            uint64_t da = wa + 2 * W_DATA;
            if (src > 0 && src < 128 && r.off(a, I_WS + 2 * src)) da = a + r.off(a, I_WS + 2 * src) + 2 * W_DATA;
            const uint32_t s0 = r.hi32(wa, W_START) >> 9, s1 = r.hi32(wa, W_END) >> 9;
            if (s1 < s0 || !r.in(da + 2ull * s0, 2ull * (s1 - s0 + 1)) || da + 2ull * (s1 + 1) > end) continue;
            Wav w;
            w.pcm.resize(s1 - s0 + 1);
            for (uint32_t i = s0; i <= s1; i++) w.pcm[i - s0] = (int16_t)(ram[da + 2 * i] << 8 | ram[da + 2 * i + 1]);
            const unsigned rate = r.w(wa, W_RATE);                 // sample period = rate/256 * 1.6 us
            w.rate = rate ? (uint32_t)(160000000.0 / rate + 0.5) : 31250;
            w.root = (int)r.hi(wa, W_ROOT);
            w.fine_cents = (int)((int8_t)r.hi(wa, W_FINE)) * 100 / 128;   // (a signed fraction of a semitone)
            w.key_lo = (int)std::min(127u, r.hi(wa, W_KEYLO)); w.key_hi = (int)std::min(127u, r.hi(wa, W_KEYHI));
            const int lay = ws_layer[j];
            if (lay) { w.vel_lo = (int)std::clamp(lay_vel[lay][0], 1u, 127u); w.vel_hi = (int)std::clamp(lay_vel[lay][1], 1u, 127u); }
            const unsigned mode = r.hi(wa, W_LOOPMODE);           // forward, backward (no loop), loop forward, bidirectional, loop and release
            // the loop end is where the loop jumps back (with a fraction in 16ths): the last sample
            // played is the one before it
            const uint32_t l0 = r.hi32(wa, W_LSTART) >> 9, lend = r.hi32(wa, W_LEND), l1 = (lend >> 9) - 1 + ((lend >> 5 & 15) >= 8 ? 1 : 0);
            if (mode >= 2 && l0 >= s0 && l1 > l0 && l1 <= s1) {
                w.loop_type = mode == 3 ? 1 : 0;
                w.loop_start = l0 - s0; w.loop_end = l1 - s0;
            }
            w.name = r.name(wa);
            char fn[64];
            snprintf(fn, sizeof fn, "WS%03d ", j);
            std::string file = fn + clean(w.name) + " (" + key_name(w.key_lo) + "-" + key_name(w.key_hi) +
                               (mode == 1 ? ", backward" : "") + ").wav";
            for (char &c : file) if (c == '#') c = 's';          // (C#3 -> Cs3: some tools dislike '#')
            const fs::path lf = layer_folder(lay);
            fs::create_directories(lf, ec);
            if (ec) { res.error = "Cannot create the folder " + lf.u8string(); return res; }
            if (!write_wav((lf / fs::u8path(file)).u8string(), w)) { res.error = "Cannot write " + file; return res; }
            res.samples++; any = true;
        }
        if (any) res.instruments++;
    }
    return res;
}

}
