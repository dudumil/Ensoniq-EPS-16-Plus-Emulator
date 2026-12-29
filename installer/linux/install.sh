#!/bin/sh
# @PRODUCT@ for Linux: adds it to your applications menu and puts the VST3 plug-in where hosts look
# for it, for you only (no root needed). The program itself stays in this folder.
#   ./install.sh            add the menu entry and the plug-in
#   ./install.sh --remove   take them away again (this folder, your ROMs and settings stay)
set -e
echo "@NOTICE@"
echo
D=$(cd "$(dirname "$0")" && pwd)
DATA=${XDG_DATA_HOME:-$HOME/.local/share}
DESK="$DATA/applications/@ID@.desktop"
ICON="$DATA/icons/hicolor/256x256/apps/@ID@.png"
VST="$HOME/.vst3/@SHORT@.vst3"
if [ "$1" = "--remove" ]; then
    rm -f "$DESK" "$ICON"
    [ -L "$VST" ] && rm -f "$VST"
    echo "Removed the menu entry and the plug-in link. This folder is still here: delete it to remove the program."
    exit 0
fi
mkdir -p "$DATA/applications" "$(dirname "$ICON")" "$HOME/.vst3"
if command -v convert >/dev/null 2>&1; then convert "$D/@EXE@.png" -resize 256x256 "$ICON"; else cp "$D/@EXE@.png" "$ICON"; fi
cat > "$DESK" <<E
[Desktop Entry]
Type=Application
Name=@PRODUCT@
Comment=Emulator of the Ensoniq @MACHINE@
Exec="$D/@EXE@" %f
Path=$D
Icon=@ID@
Terminal=false
Categories=AudioVideo;Audio;Music;
E
if [ -e "$VST" ] && [ ! -L "$VST" ]; then
    echo "$VST is already there (not a link to this folder): left as it is."
else
    ln -sfn "$D/VST3/@SHORT@.vst3" "$VST"
fi
command -v update-desktop-database >/dev/null 2>&1 && update-desktop-database "$DATA/applications" >/dev/null 2>&1 || true
echo "Added: the menu entry (@PRODUCT@) and the VST3 plug-in ($VST)."
echo "Put your ROMs and OS disk in $D/roms and start the program once, so that the plug-in finds them."
