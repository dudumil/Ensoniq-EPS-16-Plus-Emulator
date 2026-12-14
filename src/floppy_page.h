// Floppy page (menu Floppy): the disk images of a folder shown as 3.5" floppy disks, each with a
// label carrying the disk's ID (the 7-character name the ASR-10 gives a disk: DISK000, ED-001,
// WBOY101...) and the files on it. A picture of the real label (a scan or photo, PNG or JPEG)
// next to the image, or in a "labels" folder there, named after the image file or the disk ID,
// is shown instead of the drawn label, which is in the style of the Ensoniq sound disk labels (the
// yellow corner, the disk ID and the files with their sizes in two columns, in a serif). A click puts the disk in the drive.
#pragma once
#include <SDL.h>
#include <atomic>
#include <list>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

class UiText;

struct FloppyDisk {
    std::string path, file;            // full path, file name
    std::string id;                    // the disk ID (7 characters, trailing spaces removed); "" if none
    std::string format;                // "DD" / "HD"
    bool ensoniq = false;              // an Ensoniq disk (device ID block found)
    bool os = false;                   // holds an operating system
    std::vector<std::string> files;    // the root directory (sub-directories end in "/")
    std::vector<int> blocks;           // the size of each, in 512-byte blocks
    std::string scan;                  // a picture of the real label, or ""
    long long stamp = 0;               // the file's modification time
};

// reads one disk image (.img, .ede, .eda, .hfe); false if it is not one
bool floppy_read(const std::string &path, FloppyDisk &d);

class FloppyPage {
public:
    int label_style = 0;   // the drawn labels: 0 ASR-10 (Essential Sound Disks), 1 EPS-16 Plus (sound library), 2 EPS
    enum Action { NONE, INSERT, CHOOSE_FOLDER, EJECT, CLOSE, RESCAN };
    ~FloppyPage();
    void set_folder(const std::string &dir);
    // another folder with pictures of the labels (and CD covers), besides the images' own "labels" folders
    void set_labels_folder(const std::string &d) { if (d != labels_dir) { labels_dir = d; if (!dir.empty()) rescan(); } }           // and scans it (in the background)
    const std::string &folder() const { return dir; }
    void rescan();
    // the page fills x, y, w, h (window units); `in_drive` = the image in the drive ("" = none)
    void draw(SDL_Renderer *R, UiText &ui, const SDL_Rect &area, const std::string &in_drive, uint32_t accent, int mx, int my);
    Action click(int x, int y, std::string &path);     // path: the disk to insert (INSERT)
    void wheel(float dy);                              // (notches: up > 0)
    bool animating() const { return scroll != scroll_to; }   // (still scrolling: draw again)
    void key(SDL_Keycode k);
    void release_textures();                           // (renderer about to go away)
private:
    struct Card { SDL_Rect r; int index; };
    std::string dir, labels_dir;
    std::vector<FloppyDisk> disks;                     // (under mx)
    std::mutex mx;
    std::thread th;
    std::atomic<bool> busy{ false }, stop{ false };
    int generation = 0, drawn_generation = -1;
    // textures: the two floppies, and one picture per disk (floppy + label), the most recent kept
    SDL_Texture *art[3] = { nullptr, nullptr, nullptr };   // DD, HD, the label paper
    std::map<std::string, SDL_Texture *> pics;
    std::list<std::string> pics_order;
    SDL_Renderer *R = nullptr;
    // layout
    SDL_Rect area{ 0, 0, 0, 0 }, btn_folder{}, btn_eject{}, btn_close{}, btn_rescan{};
    std::vector<Card> cards;
    int cols = 1, rows_visible = 1, n_disks = 0;
    float scroll = 0, scroll_to = 0, max_scroll = 0;   // (in rows) where the list is, where it is going, its end
    SDL_Rect clip{};                                   // the list's part of the page
    int hover = -1;
    std::vector<float> lift;                           // hover animation, per disk
    uint32_t last_ticks = 0;
    int art_w = 0;                                     // width of the pictures (window pixels of a card)
    SDL_Texture *picture(UiText &ui, const FloppyDisk &d);
    SDL_Texture *label_scan(const std::string &file);
    void draw_disk(SDL_Texture *t, const SDL_Rect &r, float lift, float tx, float ty);
};
