// Sizes offered by SCSI > Create Formatted Drive (MB). Plain C++11: also used by the macOS menu code.
#pragma once
static const int NEW_DRIVE_MB[] = { 50, 100, 200, 250, 500, 750, 1024, 1536, 2048 };
static const int N_NEW_DRIVE_MB = (int)(sizeof NEW_DRIVE_MB / sizeof NEW_DRIVE_MB[0]);
static inline const char *new_drive_label(int i) {
    static const char *const L[] = { "50 MB", "100 MB", "200 MB", "250 MB", "500 MB", "750 MB", "1 GB", "1.5 GB", "2 GB" };
    return i >= 0 && i < N_NEW_DRIVE_MB ? L[i] : "";
}
