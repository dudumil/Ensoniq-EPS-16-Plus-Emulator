// SCSI page (menu SCSI > Drive Library): the drive images of a folder (and its sub-folders)
// drawn as what they are - a 3.5" hard disk, a CD-ROM, a Zip 100 / 250, a Jaz, a SyQuest or a
// magneto-optical disk - each with a label carrying the drive's ID (the 7-character name the
// ASR-10 gives a disk) and the files at its top level. The kind is found from the image: the
// Ensoniq device block (device type, removable flag), an ISO 9660 header, the ZuluSCSI name
// (HD / CD / RE / MO) and the size of the known removable media. A picture of the real label
// (PNG or JPEG) named after the image or the drive ID, next to it or in a "labels" folder, is
// shown instead of the drawn one. A click asks for the SCSI ID to mount it on; the bus (IDs 0-7,
// 3 is the ASR-10 itself) is shown at the top, a click on a slot unmounts that drive.
#pragma once
#include <SDL.h>
#include <atomic>
#include <cstdint>
#include <list>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <vector>
#include "scsi.h"

class UiText;

struct ScsiDrive {
    enum Kind { HDD, CD, ZIP100, ZIP250, JAZ, SYQUEST, MO };   // (the pictures, in SCSI_ART order)
    std::string path, file, rel;       // full path, file name, path relative to the library folder
    Kind kind = HDD;
    std::string kind_name;             // "HARD DISK", "CD-ROM", "ZIP 100", "JAZ 1GB", "MO 230MB"...
    ScsiDevice::Type type = ScsiDevice::HD;   // what it is mounted as
    int block_size = 0;                // from a ZuluSCSI name (HD2_1024.img), 0 = the default
    uint64_t bytes = 0;
    std::string id;                    // the drive ID (Ensoniq) or the volume name (ISO 9660); "" if none
    bool ensoniq = false, iso = false, os = false;
    std::vector<std::string> files;    // the top-level directory (sub-directories end in "/")
    std::string scan;                  // a picture of the real label, or ""
    long long stamp = 0;
    bool raw_cd = false;               // a raw CD image (.bin, 2352-byte sectors)
    std::string model;                 // the drive's name written in block 0 (an Ensoniq hard disk), or ""
    // what it was found to be (before a choice in "Mount as"), and the removable medium its size matches
    Kind auto_kind = HDD; ScsiDevice::Type auto_type = ScsiDevice::HD; std::string auto_name, medium_name;
    Kind medium_kind = HDD;
    bool chosen = false;               // its kind was chosen by the user
};

// reads one drive image; false if it is not one (too small, not a disk image extension)
bool scsi_drive_read(const std::string &path, ScsiDrive &d);
std::string scsi_size_text(uint64_t bytes);   // "96 MB", "1.0 GB"
// the kind the user chose for a drive (-1 = automatic, else a ScsiDevice::Type)
void scsi_set_type(ScsiDrive &d, int type);

class ScsiPage {
public:
    enum Action { NONE, MOUNT, UNMOUNT, CHOOSE_FOLDER, CLOSE, RESCAN };
    ~ScsiPage();
    void set_folder(const std::string &dir);
    // another folder with pictures of the labels (and CD covers), besides the images' own "labels" folders
    void set_labels_folder(const std::string &d) { if (d != labels_dir) { labels_dir = d; if (!dir.empty()) rescan(); } }
    const std::string &folder() const { return dir; }
    void rescan();
    // bus[i]: the image on SCSI ID i ("" = none); `host_id` is the ASR-10's own ID
    void draw(SDL_Renderer *R, UiText &ui, const SDL_Rect &area, const std::string bus[8], int host_id,
              uint32_t accent, int mx, int my);
    // MOUNT: path on id; UNMOUNT: id
    Action click(int x, int y, std::string &path, int &id);
    void wheel(float dy);                              // (notches: up > 0)
    bool animating() const { return scroll != scroll_to; }   // (still scrolling: draw again)
    void key(SDL_Keycode k);           // (Escape closes the ID chooser first: see chooser_open())
    bool chooser_open() const { return choose >= 0; }
    void close_chooser() { choose = -1; }
    void release_textures();
    // the kinds chosen with "Mount as" (image path -> ScsiDevice::Type), and the choice of the last MOUNT (-1 = automatic)
    void set_types(const std::map<std::string, int> &t) { types = t; }
    int mount_type() const { return mount_type_; }
    std::string machine = "ASR-10";    // the host's name, on its ID and in the hints
private:
    std::map<std::string, int> types;
    int mount_type_ = -1, ch_type = -1;
    SDL_Rect ch_kind[4]{};
    struct Card { SDL_Rect r; int index; };
    std::string dir, labels_dir;
    std::vector<ScsiDrive> drives;     // (under mx)
    std::mutex mx;
    std::thread th;
    std::atomic<bool> busy{ false }, stop{ false };
    int generation = 0, drawn_generation = -1;
    std::vector<ScsiDrive> shown;      // the copy being drawn
    SDL_Texture *art[7] = {};
    SDL_Texture *gloss = nullptr;      // the CD's jewel case: the clear lid
    std::map<std::string, SDL_Texture *> pics;
    std::list<std::string> pics_order;
    SDL_Renderer *R = nullptr;
    SDL_Rect area{ 0, 0, 0, 0 }, btn_folder{}, btn_close{}, btn_rescan{};
    SDL_Rect slot[8]{};
    std::string bus_now[8];
    int host = 3;
    std::vector<Card> cards;
    int cols = 1, rows_visible = 1, n_drives = 0;
    float scroll = 0, scroll_to = 0, max_scroll = 0;   // (in rows) where the list is, where it is going, its end
    SDL_Rect clip{};                                   // the list's part of the page
    int hover = -1;
    std::vector<float> lift;
    uint32_t last_ticks = 0;
    int art_w = 0;
    // the ID chooser (after a click on a drive): the drive's index, its buttons
    int choose = -1;
    SDL_Rect ch_box{}, ch_id[8]{}, ch_unmount{}, ch_cancel{};
    SDL_Texture *picture(UiText &ui, const ScsiDrive &d);
    SDL_Texture *label_scan(const std::string &file, bool round);
    void draw_card(SDL_Texture *t, const SDL_Rect &r, float lift, float tx, float ty);
};
