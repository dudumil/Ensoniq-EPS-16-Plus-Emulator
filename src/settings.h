// Front-end settings (audio, MIDI), stored as "key=value" lines in eps16.cfg.
#pragma once
#include <map>
#include <string>

struct Settings {
    // audio
    std::string audio_api;             // "" = first available driver
    std::string audio_out;             // device name, "" = default
    std::string audio_in;              // device name, "" = no input
    unsigned rate = 0;                 // 0 = device default
    unsigned buffer = 256;
    int in_left = 0, in_right = 0;     // input channel (0-based) of the sampler (mono: in_right = in_left)
    int main_pair = 0;                 // output pair for the main outputs (0 = outs 1-2)
    int aux_pair[3] = { -1, -1, -1 };  // AUX1, BUS2, BUS3 output pair; -1 = none (AUX1: mixed into main), -2 = AUX1 off
    // MIDI (port names, "" = none)
    std::string midi_in, midi_out;
    bool midi_in_set = false;          // false: use the first input port, like earlier versions
    int kbd_channel = 9;               // MIDI channel of the on-screen keyboard and wheels (1-16)
    bool midi_remap = true;            // MIDI In channel messages go to kbd_channel
    // window
    int colour = 0;                    // display colour, index in DISPLAY_COLOURS (display_colours.h)
    bool show_keyboard = true;         // strip with the wheels, Patch Select and the keyboard
    // SCSI drives: folder with ZuluSCSI-style images (HD0.img, CD5.iso ...); "" = the "scsi" folder
    // next to the program
    std::string scsi_dir;
    // SCSI page (Drive Library): its folder ("" = the drives folder above), and the drive mounted on each
    // ID from it ("" = what the drives folder gives, "-" = nothing on that ID)
    std::string scsi_library;
    std::string scsi_mount[8];
    std::map<std::string, int> scsi_type;          // Drive Library > Mount as: image path -> ScsiDevice::Type (absent = automatic)
    // Floppy page: the folder with the floppy disk images ("" = not chosen yet)
    std::string floppy_dir;
    // a folder of pictures of real labels and CD covers, for the Floppy and SCSI pages ("" = only the
    // images' own folders and their "labels" folders)
    std::string labels_dir;
    // the program's own folder, recorded at start so that the VST3 plug-in finds the same files
    std::string app_dir;
    // folder of the ROMs chosen by the user when they were not found ("" = none)
    std::string rom_dir;
    // start-up: false = the OS is loaded from the OS disk image (floppy); true = no floppy at start, the machine
    // boots from a SCSI drive
    bool boot_scsi = false;
    // the FB-2 Flash Bank is always fitted (its contents: flashbank/fb2.bin next to the program, see
    // FlashBank::file_for); no longer a choice, so J2 never has the memory mod's RAM (only eps16-cli -B)
    bool flash_bank = true;
    bool bank0_ram = false;
    // fast disk access: while a file is loaded or saved (floppy, SCSI or FB-2, sequencer stopped) the machine
    // runs as fast as the computer allows, without sound (see Eps16::disk_busy)
    bool fast_disk = true;

    std::string notice_seen;           // version whose "free software" notice was closed (free_notice.h)

    std::string path;                  // file the settings were loaded from / are saved to
    bool load(const std::string &file);
    void reset_audio_midi();            // safe start: the audio and MIDI settings back to the defaults
    bool save() const;
};
