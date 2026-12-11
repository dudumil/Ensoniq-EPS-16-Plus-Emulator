#include "efe_disk.h"
#include "u8file.h"
#include <cerrno>
#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>

namespace efe {

namespace {
constexpr int BLOCK = 512;
constexpr int DIR_ENTRIES = 39;            // two directory blocks of 26-byte entries
constexpr int FAT_PER_BLOCK = 170;         // 3-byte entries

bool read_file(const std::string &p, std::vector<uint8_t> &d) {
    std::ifstream f(std::filesystem::u8path(p), std::ios::binary);
    if (!f) return false;
    d.assign(std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>());
    return true;
}
bool header_ok(const std::vector<uint8_t> &d) {
    return d.size() > BLOCK && d[0] == 0x0d && d[1] == 0x0a && d[0x31] == 0x1a && d[0x32] != 0;
}
void put16(uint8_t *p, unsigned v) { p[0] = (uint8_t)(v >> 8); p[1] = (uint8_t)v; }
void put32(uint8_t *p, unsigned v) { p[0] = (uint8_t)(v >> 24); p[1] = (uint8_t)(v >> 16); p[2] = (uint8_t)(v >> 8); p[3] = (uint8_t)v; }
// The system blocks of an Ensoniq SCSI hard disk of n blocks (0-4 and the FAT), as FORMAT SCSI
// DRIVE writes them: device ID block, OS block (no OS), empty root directory, FAT.
std::vector<uint8_t> scsi_head(uint32_t n, bool asr, const std::string &label) {
    const uint32_t nfat = (n + FAT_PER_BLOCK - 1) / FAT_PER_BLOCK;
    const uint32_t nsys = 5 + nfat;                      // blocks 0-4 + the FAT
    // the EPS-16 Plus stores the last block number as the size (and leaves that block out),
    // the ASR-10 the number of blocks
    const uint32_t size_field = asr ? n : n - 1;
    const uint32_t free_blocks = size_field - nsys;

    std::vector<uint8_t> head((size_t)nsys * BLOCK, 0);
    uint8_t *d = head.data();
    uint8_t *id = d + BLOCK;                             // block 1: device ID
    id[0x02] = 0x02;
    put32(id + 0x0a, BLOCK);
    put32(id + 0x0e, size_field);
    id[0x1e] = 0xff;
    for (int i = 0; i < 7; i++) id[0x1f + i] = i < (int)label.size() ? (uint8_t)toupper((unsigned char)label[i]) : ' ';
    id[0x26] = 'I'; id[0x27] = 'D';
    uint8_t *os = d + 2 * BLOCK;                         // block 2: OS block, no OS on the disk
    put32(os, free_blocks);
    os[0x1c] = 'O'; os[0x1d] = 'S';
    if (asr) memcpy(id + 0x28, os, 0x28);                // as the ASR-10 writes it
    else { put32(os + 0x1e, size_field); put32(os + 0x22, BLOCK); }
    d[4 * BLOCK + 0x1fe] = 'D'; d[4 * BLOCK + 0x1ff] = 'R';   // empty root directory
    for (uint32_t k = 0; k < nfat; k++) { d[(5 + k) * BLOCK + 0x1fe] = 'F'; d[(5 + k) * BLOCK + 0x1ff] = 'B'; }
    for (uint32_t b = 0; b < nsys; b++) {                // the system blocks are in use
        uint8_t *e = d + (5 + b / FAT_PER_BLOCK) * BLOCK + (b % FAT_PER_BLOCK) * 3;
        e[0] = 0; e[1] = 0; e[2] = 1;
    }
    return head;
}

struct F { std::vector<uint8_t> data; int blocks; std::string name; };
// reads and checks the files; "" or an error
std::string load_files(const std::vector<std::string> &files, std::vector<F> &fs, int &total) {
    total = 0;
    for (auto &p : files) {
        F f;
        if (!read_file(p, f.data)) return "Cannot open " + p;
        if (!header_ok(f.data)) return "Not an Ensoniq file (EFE/EFA): " + std::filesystem::u8path(p).filename().u8string();
        f.blocks = (int)((f.data.size() - BLOCK + BLOCK - 1) / BLOCK);
        f.name.assign((const char *)&f.data[0x12], 12);
        total += f.blocks;
        fs.push_back(std::move(f));
    }
    if (fs.empty()) return "No files";
    if ((int)fs.size() > DIR_ENTRIES) return "Too many files for one disk (39 at most)";
    return "";
}
// writes file i's blocks from `next` on, chains them in the FAT and fills its directory entry;
// fat_set(block, value)
template <class FatSet> void put_file(uint8_t *d, const F &f, size_t i, int next, FatSet fat_set) {
    for (int k = 0; k < f.blocks; k++) {
        size_t src = BLOCK + (size_t)k * BLOCK;
        size_t n = std::min<size_t>(BLOCK, f.data.size() - src);
        memcpy(d + (size_t)(next + k) * BLOCK, &f.data[src], n);
        fat_set(next + k, k + 1 < f.blocks ? (unsigned)(next + k + 1) : 1u);   // chain; 1 = last block
    }
    uint8_t *e = d + 3 * BLOCK + i * 26;   // directory entry (blocks 3-4)
    e[0] = 0; e[1] = f.data[0x32];
    memcpy(e + 2, &f.data[0x12], 12);
    put16(e + 14, (unsigned)std::min(f.blocks, 0xffff)); put16(e + 16, (unsigned)std::min(f.blocks, 0xffff));
    put32(e + 18, next);
}
std::string clean_label(const std::vector<F> &fs) {
    std::string label = fs[0].name;
    while (!label.empty() && label.back() == ' ') label.pop_back();
    return label;
}
std::string write_temp(const std::vector<uint8_t> &img, const std::string &prefix, const std::string &label, std::string &path) {
    std::error_code ec;
    std::filesystem::path dir = std::filesystem::temp_directory_path(ec);
    if (ec) dir = ".";
    std::string base;
    for (char c : label) base += (isalnum((unsigned char)c) || c == '-') ? c : '_';
    if (base.empty()) base = "disk";
    std::filesystem::path p = dir / (prefix + base + ".img");
    std::ofstream o(p, std::ios::binary);
    if (!o) return "Cannot write " + p.u8string();
    o.write((const char *)img.data(), img.size());
    if (!o) return "Cannot write " + p.u8string();
    path = p.u8string();
    return "";
}
}

bool is_single_file(const std::string &path) {
    std::ifstream f(std::filesystem::u8path(path), std::ios::binary);
    if (!f) return false;
    std::vector<uint8_t> h(BLOCK + 1);
    f.read((char *)h.data(), h.size());
    if (f.gcount() < (std::streamsize)h.size()) return false;
    return header_ok(h);
}

std::string make_disk(const std::vector<std::string> &files, bool allow_hd, std::vector<uint8_t> &img, std::string &label) {
    std::vector<F> fs;
    int total = 0;
    std::string err = load_files(files, fs, total);
    if (!err.empty()) return err;

    // 800 KB double density: 1600 blocks, FAT in blocks 5-14; 1.6 MB high density: 3200 blocks, FAT 5-23
    int nblocks = 1600, nfat = 10;
    if (total > nblocks - 15) {
        if (!allow_hd || total > 3200 - 24) return "Too big for a floppy disk (" + std::to_string(total) + " blocks)";
        nblocks = 3200; nfat = 19;
    }
    const int first_data = 5 + nfat;
    img.assign((size_t)nblocks * BLOCK, 0);
    uint8_t *d = img.data();

    for (int i = 0; i < BLOCK; i += 2) { d[i] = 0x6d; d[i + 1] = 0xb6; }      // block 0: format pattern

    label = clean_label(fs);

    uint8_t *id = d + BLOCK;                 // block 1: device ID
    id[0x01] = 0x80; id[0x02] = 0x01;
    put16(id + 0x04, nblocks == 1600 ? 10 : 20);   // sectors per track
    put16(id + 0x06, 2);                            // heads
    put16(id + 0x08, 80);                           // tracks
    put32(id + 0x0a, BLOCK);
    put32(id + 0x0e, nblocks);
    id[0x12] = 0x1e; id[0x13] = 0x02;
    id[0x1e] = 0xff;
    for (int i = 0; i < 7; i++) id[0x1f + i] = i < (int)label.size() ? (uint8_t)label[i] : ' ';
    id[0x26] = 'I'; id[0x27] = 'D';

    uint8_t *os = d + 2 * BLOCK;             // block 2: OS block (no OS on this disk)
    os[0x1c] = 'O'; os[0x1d] = 'S';

    d[4 * BLOCK + 0x1fe] = 'D'; d[4 * BLOCK + 0x1ff] = 'R';
    auto fat_set = [&](int b, unsigned v) {
        uint8_t *p = d + (5 + b / FAT_PER_BLOCK) * BLOCK + (b % FAT_PER_BLOCK) * 3;
        p[0] = (uint8_t)(v >> 16); p[1] = (uint8_t)(v >> 8); p[2] = (uint8_t)v;
    };
    for (int k = 0; k < nfat; k++) { d[(5 + k) * BLOCK + 0x1fe] = 'F'; d[(5 + k) * BLOCK + 0x1ff] = 'B'; }
    for (int b = 0; b < first_data; b++) fat_set(b, 1);     // system blocks

    int next = first_data;
    for (size_t i = 0; i < fs.size(); i++) { put_file(d, fs[i], i, next, fat_set); next += fs[i].blocks; }
    put32(os, nblocks - next);                 // free blocks
    return "";
}

std::string make_disk_file(const std::vector<std::string> &files, bool allow_hd, const std::string &prefix, std::string &path, std::string &label) {
    std::vector<uint8_t> img;
    std::string err = make_disk(files, allow_hd, img, label);
    if (!err.empty()) return err;
    return write_temp(img, prefix, label, path);
}

bool too_big_for_floppy(const std::vector<std::string> &files, bool allow_hd) {
    long long total = 0;
    for (auto &p : files) {
        std::error_code ec;
        auto sz = std::filesystem::file_size(std::filesystem::u8path(p), ec);
        if (ec || sz <= (uintmax_t)BLOCK) continue;
        total += (long long)((sz - BLOCK + BLOCK - 1) / BLOCK);
    }
    return total > (allow_hd ? 3200 - 24 : 1600 - 15);
}

std::string make_scsi_disk_file(const std::vector<std::string> &files, bool asr, const std::string &prefix, std::string &path, std::string &label) {
    std::vector<F> fs;
    int total = 0;
    std::string err = load_files(files, fs, total);
    if (!err.empty()) return err;
    label = clean_label(fs);
    // just big enough, in whole megabytes, 32 MB at least
    const uint32_t mb = std::max<uint32_t>(32, (uint32_t)((total + 2048 - 1) / 2048) + 2);
    const uint32_t n = mb * 2048u;
    std::vector<uint8_t> img = scsi_head(n, asr, label);
    const int first_data = (int)(img.size() / BLOCK);
    img.resize((size_t)n * BLOCK, 0);
    uint8_t *d = img.data();
    auto fat_set = [&](int b, unsigned v) {
        uint8_t *p = d + (5 + b / FAT_PER_BLOCK) * BLOCK + (b % FAT_PER_BLOCK) * 3;
        p[0] = (uint8_t)(v >> 16); p[1] = (uint8_t)(v >> 8); p[2] = (uint8_t)v;
    };
    int next = first_data;
    for (size_t i = 0; i < fs.size(); i++) { put_file(d, fs[i], i, next, fat_set); next += fs[i].blocks; }
    const uint32_t size_field = asr ? n : n - 1;
    uint8_t *os = d + 2 * BLOCK;
    put32(os, size_field - (uint32_t)next);                // free blocks
    if (asr) memcpy(d + BLOCK + 0x28, os, 0x28);
    return write_temp(img, prefix, label, path);
}

std::string make_scsi_image(const std::string &path, unsigned mb, bool asr, const std::string &label,
                            const std::function<bool(double)> &progress) {
    if (mb < 50 || mb > 2048) return "The size must be between 50 MB and 2 GB";
    namespace fs = std::filesystem;
    std::error_code ec;
    fs::path p = fs::u8path(path);
    if (fs::exists(p, ec)) return p.filename().u8string() + " already exists";
    const uint32_t n = mb * 2048u;                       // 512-byte blocks
    std::vector<uint8_t> head = scsi_head(n, asr, label);
    const uint64_t total = (uint64_t)n * BLOCK;
    {   // room for it?
        fs::path dir = p.parent_path().empty() ? fs::current_path(ec) : p.parent_path();
        fs::space_info si = fs::space(dir, ec);
        if (!ec && si.available < total + (1u << 20))
            return "Not enough free space: " + std::to_string(mb) + " MB needed, " +
                   std::to_string((unsigned long long)(si.available >> 20)) + " MB free on that drive";
    }
    errno = 0;
    FILE *f = u8fopen(p.u8string().c_str(), "wb");
    if (!f) {
        int e = errno;
        if (e == EACCES || e == EPERM) return "No permission to write in " + p.parent_path().u8string();
        if (e == EROFS) return "The folder is on a read-only drive";
        if (e == ENOENT) return "The folder " + p.parent_path().u8string() + " does not exist";
        return "Cannot create " + p.u8string() + (e ? std::string(": ") + strerror(e) : "");
    }
    auto fail = [&](const std::string &why) { fclose(f); std::error_code e2; fs::remove(p, e2); return why; };
    auto werr = [&]() -> std::string {
        int e = errno;
        if (e == ENOSPC) return "Not enough free space: the drive filled up while writing";
        if (e == EFBIG) return "The drive's file system cannot hold a file this big";
        if (e == EIO) return "Write error (the drive reported an I/O error)";
        return "Cannot write " + p.u8string() + (e ? std::string(": ") + strerror(e) : "");
    };
    if (fwrite(head.data(), 1, head.size(), f) != head.size()) return fail(werr());
    std::vector<uint8_t> zero(1u << 20, 0);
    uint64_t done = head.size();
    if (progress && !progress((double)done / total)) return fail("Cancelled");
    while (done < total) {
        size_t k = (size_t)std::min<uint64_t>(zero.size(), total - done);
        errno = 0;
        if (fwrite(zero.data(), 1, k, f) != k) return fail(werr());
        done += k;
        if (progress && !progress((double)done / total)) return fail("Cancelled");
    }
    errno = 0;
    if (fflush(f) != 0) return fail(werr());
    if (fclose(f) != 0) { fs::remove(p, ec); return werr(); }
    return "";
}

}
