// See raw_disk.h.
#include "raw_disk.h"
#include <cstring>
#include <cstdio>
#include <algorithm>
#include <chrono>
#include <thread>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <winioctl.h>
#ifndef IOCTL_CDROM_BASE
#define IOCTL_CDROM_BASE FILE_DEVICE_CD_ROM
#endif
#ifndef IOCTL_CDROM_GET_DRIVE_GEOMETRY_EX
#define IOCTL_CDROM_GET_DRIVE_GEOMETRY_EX CTL_CODE(IOCTL_CDROM_BASE, 0x0014, METHOD_BUFFERED, FILE_READ_ACCESS)
#endif
#else
#include <fcntl.h>
#include <unistd.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <dirent.h>
#include <cerrno>
#if defined(__APPLE__)
#include <sys/disk.h>
#else
#include <linux/fs.h>
#endif
#endif

bool RawDisk::is_device_path(const std::string &p) {
#if defined(_WIN32)
    return p.rfind("\\\\.\\", 0) == 0;
#else
    return p.rfind("/dev/", 0) == 0;
#endif
}

#if defined(_WIN32)
static std::wstring widen(const std::string &s) {
    int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, nullptr, 0);
    std::wstring w(n > 0 ? n - 1 : 0, L'\0');
    if (n > 1) MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, &w[0], n);
    return w;
}
static std::string win_error(DWORD e) {
    if (e == ERROR_ACCESS_DENIED) return "needs the emulator run as administrator";
    if (e == ERROR_NOT_READY) return "no disc / not ready";
    if (e == ERROR_FILE_NOT_FOUND || e == ERROR_PATH_NOT_FOUND) return "not found";
    char b[64]; snprintf(b, sizeof b, "error %lu", (unsigned long)e); return b;
}
#endif

#if !defined(_WIN32)
static bool no_medium(int e) {
#ifdef ENOMEDIUM
    if (e == ENOMEDIUM) return true;
#endif
    return e == ENXIO;
}
#endif

std::unique_ptr<RawDisk> RawDisk::open(const std::string &path, std::string &err) {
    std::unique_ptr<RawDisk> d(new RawDisk);
    d->path = path;
#if defined(_WIN32)
    HANDLE h = CreateFileW(widen(path).c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) { err = win_error(GetLastError()); return nullptr; }
    d->h = h;
    DWORD got = 0;
    DeviceIoControl(h, FSCTL_ALLOW_EXTENDED_DASD_IO, nullptr, 0, nullptr, 0, &got, nullptr);   // (volumes: the whole disc)
    DISK_GEOMETRY_EX g{};
    if (DeviceIoControl(h, IOCTL_DISK_GET_DRIVE_GEOMETRY_EX, nullptr, 0, &g, sizeof g, &got, nullptr)) {
        d->sector = g.Geometry.BytesPerSector; d->bytes = (uint64_t)g.DiskSize.QuadPart;
        d->cd = g.Geometry.MediaType == RemovableMedia && d->sector == 2048;
    } else if (DeviceIoControl(h, IOCTL_CDROM_GET_DRIVE_GEOMETRY_EX, nullptr, 0, &g, sizeof g, &got, nullptr)) {
        d->sector = g.Geometry.BytesPerSector ? g.Geometry.BytesPerSector : 2048; d->bytes = (uint64_t)g.DiskSize.QuadPart; d->cd = true;
    }
    GET_LENGTH_INFORMATION li{};
    if (DeviceIoControl(h, IOCTL_DISK_GET_LENGTH_INFO, nullptr, 0, &li, sizeof li, &got, nullptr) && li.Length.QuadPart > 0)
        d->bytes = (uint64_t)li.Length.QuadPart;
    if (d->sector == 2048) d->cd = true;
#else
    int fd = ::open(path.c_str(), O_RDONLY);
    if (fd < 0) {
        err = errno == EACCES || errno == EPERM ? "no permission to read it (needs administrator rights)"
            : no_medium(errno) ? "no disc / not ready" : strerror(errno);
        return nullptr;
    }
    d->fd = fd;
#if defined(__APPLE__)
    uint32_t bs = 0; uint64_t cnt = 0;
    if (ioctl(fd, DKIOCGETBLOCKSIZE, &bs) == 0 && bs) d->sector = bs;
    if (ioctl(fd, DKIOCGETBLOCKCOUNT, &cnt) == 0) d->bytes = cnt * d->sector;
#else
    int ss = 0; uint64_t sz = 0;
    if (ioctl(fd, BLKSSZGET, &ss) == 0 && ss > 0) d->sector = (uint32_t)ss;
    if (ioctl(fd, BLKGETSIZE64, &sz) == 0) d->bytes = sz;
#endif
    if (d->bytes == 0) { struct stat st; if (fstat(fd, &st) == 0 && S_ISREG(st.st_mode)) d->bytes = (uint64_t)st.st_size; }
    d->cd = d->sector == 2048;
#endif
    if (d->sector < 512 || (d->sector & (d->sector - 1))) d->sector = 512;
    if (d->bytes == 0) { err = "no disc / empty drive"; return nullptr; }
    return d;
}

RawDisk::~RawDisk() {
#if defined(_WIN32)
    if (h) CloseHandle((HANDLE)h);
#else
    if (fd >= 0) ::close(fd);
#endif
}

// asks the drive to get ready (spins a sleeping disc up); harmless when it already is.
// false when the drive says there is no disc in it (no use waiting then)
bool RawDisk::wake() {
#if defined(_WIN32)
    DWORD got = 0;
    if (h && !DeviceIoControl((HANDLE)h, IOCTL_STORAGE_CHECK_VERIFY, nullptr, 0, nullptr, 0, &got, nullptr))
        return GetLastError() != ERROR_NO_MEDIA_IN_DRIVE;
#endif
    return true;
}

// the handle again (after a sleep some systems give an error on the old one)
bool RawDisk::reopen() {
#if defined(_WIN32)
    HANDLE n = CreateFileW(widen(path).c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
    if (n == INVALID_HANDLE_VALUE) return false;
    DWORD got = 0;
    DeviceIoControl(n, FSCTL_ALLOW_EXTENDED_DASD_IO, nullptr, 0, nullptr, 0, &got, nullptr);
    if (h) CloseHandle((HANDLE)h);
    h = n;
#else
    int n = ::open(path.c_str(), O_RDONLY);
    if (n < 0) return false;
    if (fd >= 0) ::close(fd);
    fd = n;
#endif
    return true;
}

bool RawDisk::read(uint64_t off, size_t len, uint8_t *out) {
    if (off + len > bytes) return false;
    if (read_once(off, len, out)) return true;
    // the drive may be asleep: it takes a few seconds to spin up again
    const auto t0 = std::chrono::steady_clock::now();
    for (int tries = 1; std::chrono::steady_clock::now() - t0 < std::chrono::seconds(15); tries++) {
        if (!wake() && tries > 3) return false;               // (the disc was taken out)
        std::this_thread::sleep_for(std::chrono::milliseconds(tries < 4 ? 150 : 400));
        if (tries % 4 == 0 && !reopen() && tries > 8) return false;   // (the drive is gone)
        if (read_once(off, len, out)) return true;
#if !defined(_WIN32)
        if (no_medium(errno) && tries > 3) return false;
#endif
    }
    return false;
}

bool RawDisk::read_once(uint64_t off, size_t len, uint8_t *out) {
    const uint64_t a0 = off / sector * sector, a1 = (off + len + sector - 1) / sector * sector;
    const size_t n = (size_t)(a1 - a0);
    if (bounce.size() < n + 4096) bounce.resize(n + 4096);
    uint8_t *b = bounce.data() + ((4096 - ((uintptr_t)bounce.data() & 4095)) & 4095);   // (aligned for raw devices)
#if defined(_WIN32)
    LARGE_INTEGER li; li.QuadPart = (LONGLONG)a0;
    if (!SetFilePointerEx((HANDLE)h, li, nullptr, FILE_BEGIN)) return false;
    size_t done = 0;
    while (done < n) {
        DWORD want = (DWORD)std::min<size_t>(n - done, 1u << 20), got = 0;
        if (!ReadFile((HANDLE)h, b + done, want, &got, nullptr) || got == 0) return false;
        done += got;
    }
#else
    size_t done = 0;
    while (done < n) {
        ssize_t r = pread(fd, b + done, n - done, (off_t)(a0 + done));
        if (r <= 0) return false;
        done += (size_t)r;
    }
#endif
    memcpy(out, b + (off - a0), len);
    return true;
}

bool RawDisk::ensoniq_label(RawDisk &d, std::string &label) {
    uint8_t blk[3 * 512];
    if (d.size() < sizeof blk || !d.read(0, sizeof blk, blk)) return false;
    const uint8_t *id = blk + 512, *os = blk + 1024;
    if (id[0x26] != 'I' || id[0x27] != 'D' || os[0x1c] != 'O' || os[0x1d] != 'S') return false;
    label.clear();
    for (int i = 0; i < 7; i++) { char c = (char)id[0x1f + i]; if (c >= 32 && c < 127) label += c; }
    while (!label.empty() && label.back() == ' ') label.pop_back();
    return true;
}

std::vector<RawDisk::Info> RawDisk::scan() {
    std::vector<Info> out;
    auto probe = [&](const std::string &path, const std::string &name, bool cd_hint) {
        Info in; in.path = path; in.name = name; in.cd = cd_hint;
        std::string err;
        auto d = open(path, err);
        if (!d) { in.problem = err; out.push_back(in); return; }
        in.bytes = d->size(); in.cd = cd_hint || d->is_cd();
        if (!ensoniq_label(*d, in.label)) { in.ensoniq = false; }
        else in.ensoniq = true;
        out.push_back(in);
    };
#if defined(_WIN32)
    DWORD mask = GetLogicalDrives();
    for (int i = 0; i < 26; i++) if (mask & (1u << i)) {
        wchar_t root[4] = { (wchar_t)(L'A' + i), L':', L'\\', 0 };
        if (GetDriveTypeW(root) != DRIVE_CDROM) continue;
        char p[8] = "\\\\.\\X:"; p[4] = (char)('A' + i);
        probe(p, std::string("CD/DVD drive ") + (char)('A' + i) + ":", true);
    }
    for (int n = 0; n < 16; n++) {
        char p[32]; snprintf(p, sizeof p, "\\\\.\\PhysicalDrive%d", n);
        HANDLE h = CreateFileW(widen(p).c_str(), 0, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
        if (h == INVALID_HANDLE_VALUE) continue;          // (opening with no access tells whether it exists)
        std::string name = "Physical disk " + std::to_string(n);
        STORAGE_PROPERTY_QUERY q{}; q.PropertyId = StorageDeviceProperty; q.QueryType = PropertyStandardQuery;
        alignas(8) char buf[1024] = {}; DWORD got = 0;
        if (DeviceIoControl(h, IOCTL_STORAGE_QUERY_PROPERTY, &q, sizeof q, buf, sizeof buf, &got, nullptr)) {
            auto *dd = (STORAGE_DEVICE_DESCRIPTOR *)buf;
            std::string vp;
            auto add = [&](DWORD o) { if (o && o < got) { std::string s(buf + o); while (!s.empty() && s.back() == ' ') s.pop_back(); size_t a = s.find_first_not_of(' '); if (a != std::string::npos) { if (!vp.empty()) vp += ' '; vp += s.substr(a); } } };
            add(dd->VendorIdOffset); add(dd->ProductIdOffset);
            if (!vp.empty()) name += " - " + vp;
        }
        CloseHandle(h);
        probe(p, name, false);
    }
#elif defined(__APPLE__)
    std::vector<int> nums;
    if (DIR *dir = opendir("/dev")) {
        while (dirent *e = readdir(dir)) {
            const char *n = e->d_name;
            if (strncmp(n, "disk", 4) || !n[4]) continue;
            bool digits = true; for (const char *c = n + 4; *c; c++) if (*c < '0' || *c > '9') digits = false;
            if (digits) nums.push_back(atoi(n + 4));
        }
        closedir(dir);
    }
    std::sort(nums.begin(), nums.end());
    for (int n : nums) probe("/dev/rdisk" + std::to_string(n), "/dev/disk" + std::to_string(n), false);
#else
    std::vector<std::string> names;
    if (DIR *dir = opendir("/sys/block")) {
        while (dirent *e = readdir(dir)) {
            std::string n = e->d_name;
            if (n.rfind("sr", 0) == 0 || n.rfind("sd", 0) == 0 || n.rfind("mmcblk", 0) == 0 || n.rfind("nvme", 0) == 0 || n.rfind("vd", 0) == 0)
                names.push_back(n);
        }
        closedir(dir);
    }
    std::sort(names.begin(), names.end());
    for (auto &n : names) {
        std::string model;
        if (FILE *f = fopen(("/sys/block/" + n + "/device/model").c_str(), "r")) {
            char b[128] = {}; if (fgets(b, sizeof b, f)) model = b; fclose(f);
            while (!model.empty() && (model.back() == '\n' || model.back() == ' ')) model.pop_back();
        }
        probe("/dev/" + n, "/dev/" + n + (model.empty() ? "" : " - " + model), n.rfind("sr", 0) == 0);
    }
#endif
    return out;
}
