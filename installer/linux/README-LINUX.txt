%PRODUCT% %VERSION% FOR LINUX
%LINE%

%NOTICE%

For 64-bit PCs (x86_64) with a recent distribution (Ubuntu 22.04, Debian 12, Fedora 36 or later,
or any with glibc 2.35 or later). Sound through ALSA, PulseAudio, PipeWire or JACK; the window
through X11 or Wayland. Nothing else to install.

1. Unpack the folder anywhere (for example in your home folder):
     tar xzf %ZIPBASE%-Linux-x86_64.tar.gz

2. Copy into its "roms" folder your own ROMs and OS disk (they are not included):
     %ROM_LO%
     %ROM_HI%
     %OS%
   (the two ROM files can be put there in either order).

3. Start it: double-click %EXE% in the folder, or from a terminal:
     ./%EXE%                  (a disk image can follow: ./%EXE% mydisk.img)

4. Optional: ./install.sh adds the program to your applications menu and the VST3 plug-in to
   ~/.vst3 (a link to the one in this folder), for you only, no root needed.
   ./install.sh --remove takes them away again.

MENUS AND KEYS
   The menu bar at the top of the window has File, View, Settings, OEX, Floppy, SCSI and States
   (also Alt+F, Alt+V...). The same with keys:
   Ctrl+O / F10      Settings (audio, MIDI, input, folders, SCSI drives, loading speed)
   Ctrl+Shift+X      the OEX (Output Expander) page
   Ctrl+D            the Floppy Disks page (your disk images; click one to put it in the drive)
   Ctrl+Shift+D      the SCSI Drives page (click a drive image to mount it)
   Ctrl+Shift+1...8  save the machine in state slot 1-8; Ctrl+1...8 loads it again
   Ctrl+W            record a song to WAV; Ctrl+Shift+W exports the samples to WAV
   Ctrl+Shift+C      the next display colour
   Ctrl+S            save the disk's changes; Ctrl+Shift+E ejects the disk
   Ctrl+R            reset; F9 shows or hides the on-screen keyboard
   Drag disk images (.img and others) or instrument files onto the window to load them.
   File and folder choosers use zenity or kdialog: install one of them if they do not open.

VST3 PLUG-IN
   VST3/%SHORT%.vst3, for hosts such as REAPER, Bitwig Studio or Ardour (./install.sh puts it in
   ~/.vst3, or copy it there yourself). It uses the program's ROMs, OS disk and settings: start
   the program once first. Each project keeps the whole machine and carries on where it was.

SETTINGS
   Kept in ~/.local/share/Ensoniq/%CFGDIR%. %EXE%-cli is a command-line version without a window
   (for tests and rendering to WAV).

Free software under the GNU GPL v3; the licences of its parts are in the "licenses" folder.
Source code and help: %REPO_URL%
