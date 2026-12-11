// Physical drives (a CD-ROM in the computer's drive, a hard disk, an SD card in a reader...) read
// directly, for the SCSI bus: listing them, telling which ones hold an Ensoniq disk, and reading
// them. Always read-only: nothing is ever written to a physical drive.
//   Windows: \\.\PhysicalDriveN (hard disks, USB/SD; needs the program run as administrator) and
//            \\.\X: for CD/DVD drives
//   macOS:   /dev/rdiskN (needs administrator rights for most drives)
//   Linux:   /dev/sr*, /dev/sd*, /dev/mmcblk*, /dev/nvme*n* (needs read access, e.g. the cdrom/disk groups)
#pragma once
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

class RawDisk {
public:
    static bool is_device_path(const std::string &path);
    // nullptr on failure, with the reason in err
    static std::unique_ptr<RawDisk> open(const std::string &path, std::string &err);
    ~RawDisk();
    uint64_t size() const { return bytes; }
    uint32_t sector_size() const { return sector; }
    bool is_cd() const { return cd; }
    // any offset and length (read through whole sectors). A drive that has gone to sleep (a CD
    // drive that stopped its disc, a disk that spun down) is woken: the read is tried again, the
    // drive asked to get ready and opened again, for up to ~15 s, before it counts as an error
    bool read(uint64_t off, size_t len, uint8_t *out);

    struct Info {
        std::string path;          // what open() takes
        std::string name;          // for the list: "CD/DVD drive E:", "Physical disk 2 - SanDisk ..."
        uint64_t bytes = 0;
        bool cd = false;
        bool ensoniq = false;      // an Ensoniq disk (ID and OS blocks found)
        std::string label;         // the disk's name, when it is an Ensoniq disk
        std::string problem;       // why it cannot be read ("needs administrator", "no disc"...), "" if readable
    };
    // every drive found (slow: CD drives spin up). Not the ones that cannot exist.
    static std::vector<Info> scan();
    // checks the first blocks of an open drive
    static bool ensoniq_label(RawDisk &d, std::string &label);

private:
    RawDisk() = default;
    bool read_once(uint64_t off, size_t len, uint8_t *out);
    bool reopen();
    bool wake();
    std::string path;
#if defined(_WIN32)
    void *h = nullptr;
#else
    int fd = -1;
#endif
    uint64_t bytes = 0;
    uint32_t sector = 512;
    bool cd = false;
    std::vector<uint8_t> bounce;
};
