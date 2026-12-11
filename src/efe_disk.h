// Ensoniq single files (Giebler .EFE/.EFA/... : a 512-byte header followed by the file's blocks)
// put on a freshly formatted Ensoniq floppy image, so that a dropped instrument can be loaded
// from the disk drive like on the real machine.
#pragma once
#include <cstdint>
#include <string>
#include <functional>
#include <vector>

namespace efe {

// true if the file starts with a Giebler header ("\r\nEps File: ... \x1a")
bool is_single_file(const std::string &path);

// Builds an Ensoniq disk image (800 KB, or 1.6 MB when allow_hd and the files need it) holding
// the given files. Returns "" on success, else an error message for the user.
// `label` receives a short name for the disk (the first file's name).
std::string make_disk(const std::vector<std::string> &files, bool allow_hd,
                      std::vector<uint8_t> &image, std::string &label);

// make_disk + write the image to a temporary file; returns "" and its path, or an error
std::string make_disk_file(const std::vector<std::string> &files, bool allow_hd,
                           const std::string &prefix, std::string &path, std::string &label);

// true if the files need more room than a floppy disk gives (1.6 MB, or 800 KB without allow_hd)
bool too_big_for_floppy(const std::vector<std::string> &files, bool allow_hd);

// Files too big for a floppy: a SCSI hard disk image just big enough for them (at least 32 MB),
// formatted like make_scsi_image and holding them in its root directory, written to a temporary
// file. asr = the ASR-10 layout, otherwise the EPS-16 Plus one. Returns "" and its path, or an error.
std::string make_scsi_disk_file(const std::vector<std::string> &files, bool asr,
                                const std::string &prefix, std::string &path, std::string &label);


// Creates a blank SCSI hard disk image of `mb` megabytes, formatted the way FORMAT SCSI DRIVE does
// it (device ID block, empty root directory, FAT), so it can be used without formatting.
// asr = the ASR-10 layout, otherwise the EPS-16 Plus one (they record the capacity differently).
// Refuses to overwrite an existing file. Returns "" on success, else an error message.
// progress (optional): called with 0..1 while the image is written (every whole image is written,
// so that a full disk is found out now, not when the ASR-10 writes to it); returning false stops
// and removes the file ("Cancelled")
std::string make_scsi_image(const std::string &path, unsigned mb, bool asr, const std::string &label,
                            const std::function<bool(double)> &progress = nullptr);

}
