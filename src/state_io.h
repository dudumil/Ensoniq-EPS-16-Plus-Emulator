// Save states: the whole machine (CPU, memory, chips, panel) as one block of bytes, for the save
// slots of the app and for the VST3's project state. Each part has a snap(StateIO &) function that
// lists its fields once; the same function writes them (saving) or reads them back (loading).
//
//   s(a, b, c);        trivially copyable fields (numbers, arrays, plain structs)
//   s(vector / deque / string)   with their length
//   s.part(obj);       an object with its own snap(StateIO &)
//   s.tag("DUAR");     a marker: a wrong or damaged block is noticed instead of read as garbage
//
// A length is never larger than what is left of the block: a damaged one is refused, not allocated.
//
// The block is packed (runs of equal bytes, mostly the empty parts of the sample memory) and starts
// with a header: "ENSQSTAT", the format version, the machine's name.
#pragma once
#include <cstdint>
#include <cstring>
#include <deque>
#include <string>
#include <type_traits>
#include <vector>

struct StateIO {
    bool saving = true;
    bool ok = true;
    std::vector<uint8_t> out;                 // saving
    const uint8_t *p = nullptr, *e = nullptr; // loading

    void bytes(void *d, size_t n) {
        if (saving) { const uint8_t *b = (const uint8_t *)d; out.insert(out.end(), b, b + n); return; }
        if (!ok || (size_t)(e - p) < n) { ok = false; return; }
        memcpy(d, p, n); p += n;
    }
    template <class T> void one(T &v) {
        if constexpr (std::is_trivially_copyable_v<T>) bytes(&v, sizeof v);
        else v.snap(*this);
    }
    template <class T> void one(std::vector<T> &v) {
        uint64_t n = v.size(); bytes(&n, sizeof n);
        if (!saving) { if (!ok || n > (uint64_t)(e - p) / (std::is_trivially_copyable_v<T> ? sizeof(T) : 1)) { ok = false; return; } v.resize((size_t)n); }
        if constexpr (std::is_trivially_copyable_v<T>) { if (n) bytes(v.data(), (size_t)n * sizeof(T)); }
        else for (auto &x : v) one(x);
    }
    template <class T> void one(std::deque<T> &v) {
        uint64_t n = v.size(); bytes(&n, sizeof n);
        if (!saving) { if (!ok || n > (uint64_t)(e - p)) { ok = false; return; } v.assign((size_t)n, T()); }
        for (auto &x : v) one(x);
    }
    void one(std::string &v) {
        uint64_t n = v.size(); bytes(&n, sizeof n);
        if (!saving) { if (!ok || n > (1u << 20)) { ok = false; return; } v.assign((size_t)n, '\0'); }
        if (n) bytes(&v[0], (size_t)n);
    }
    template <class... A> StateIO &operator()(A &...a) { (one(a), ...); return *this; }
    template <class T> void part(T &obj) { obj.snap(*this); }
    void tag(const char *t) {
        char b[4]; memcpy(b, t, 4);
        if (saving) { bytes(b, 4); return; }
        char r[4] = {}; bytes(r, 4);
        if (memcmp(r, b, 4) != 0) ok = false;
    }

    // ---- the packed block with its header
    static constexpr uint32_t VERSION = 1;
    // packs `raw`: [n][n literal bytes] or [0x80|n][byte] (a run of n+3 equal bytes), n < 128; long
    // runs repeat the run code
    static std::vector<uint8_t> pack(const std::vector<uint8_t> &raw, const std::string &machine) {
        std::vector<uint8_t> o;
        const char magic[8] = { 'E', 'N', 'S', 'Q', 'S', 'T', 'A', 'T' };
        o.insert(o.end(), magic, magic + 8);
        auto u32 = [&](uint32_t v) { for (int i = 0; i < 4; i++) o.push_back((uint8_t)(v >> (8 * i))); };
        u32(VERSION); u32((uint32_t)machine.size()); o.insert(o.end(), machine.begin(), machine.end());
        uint64_t n = raw.size(); for (int i = 0; i < 8; i++) o.push_back((uint8_t)(n >> (8 * i)));
        size_t i = 0, lit = 0;
        auto flush = [&](size_t end) {
            while (lit < end) { size_t k = std::min<size_t>(end - lit, 127); o.push_back((uint8_t)k); o.insert(o.end(), raw.begin() + lit, raw.begin() + lit + k); lit += k; }
        };
        while (i < raw.size()) {
            size_t j = i; while (j < raw.size() && raw[j] == raw[i] && j - i < 130) j++;
            if (j - i >= 3) { flush(i); o.push_back((uint8_t)(0x80 | (j - i - 3))); o.push_back(raw[i]); i = j; lit = i; }
            else i = j;
        }
        flush(raw.size());
        return o;
    }
    // unpacks; false if it is not a state of this machine and format
    static bool unpack(const std::vector<uint8_t> &in, const std::string &machine, std::vector<uint8_t> &raw) {
        if (in.size() < 24 || memcmp(in.data(), "ENSQSTAT", 8) != 0) return false;
        size_t q = 8;
        auto u32 = [&]() { uint32_t v = 0; for (int i = 0; i < 4; i++) v |= (uint32_t)in[q++] << (8 * i); return v; };
        if (u32() != VERSION) return false;
        uint32_t ml = u32();
        if (q + ml + 8 > in.size() || std::string((const char *)&in[q], ml) != machine) return false;
        q += ml;
        uint64_t n = 0; for (int i = 0; i < 8; i++) n |= (uint64_t)in[q++] << (8 * i);
        if (n > ((uint64_t)1 << 32)) return false;
        raw.clear(); raw.reserve((size_t)n);
        while (q < in.size()) {
            uint8_t c = in[q++];
            if (c & 0x80) { if (q >= in.size()) return false; raw.insert(raw.end(), (size_t)(c & 0x7f) + 3, in[q++]); }
            else { if (q + c > in.size()) return false; raw.insert(raw.end(), in.begin() + q, in.begin() + q + c); q += c; }
        }
        return raw.size() == n;
    }
};
