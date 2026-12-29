#!/bin/sh
# Puts the Linux package together from a build (see .github/workflows/linux.yml):
#   <dist>/<SHORT>-Linux/                         the folder (the program runs from it, nothing to install)
#   <dist>/<ZIPBASE>-Linux-x86_64.tar.gz          that folder, packed
#
#   installer/linux/package.sh <app build dir> <VST3 bundle> <dist dir>
# The ROMs, OS disks and disk images are never put in it.
set -e
HERE=$(cd "$(dirname "$0")" && pwd)
ROOT=$(cd "$HERE/../.." && pwd)
. "$ROOT/installer/product.conf"
APPB=${1:?usage: $0 <app build dir> <VST3 bundle> <dist dir>}
VST=${2:?}; DIST=${3:?}
mkdir -p "$DIST"; DIST=$(cd "$DIST" && pwd)
P="$DIST/$SHORT-Linux"
rm -rf "$P"
mkdir -p "$P/VST3" "$P/licenses" "$P/roms" "$P/scsi"
strip -o "$P/$EXE" "$APPB/$EXE"
strip -o "$P/$EXE-cli" "$APPB/$EXE-cli"
cp -R "$VST" "$P/VST3/"
find "$P/VST3" -name "*.so" -exec strip --strip-unneeded {} \;
cp "$ROOT/roms/README.txt" "$P/roms/"
cp "$ROOT/scsi/README.txt" "$P/scsi/"
cp "$ROOT/src/mac/${EXE}_icon.png" "$P/$EXE.png"
"$ROOT/installer/fill-readme.sh" "$HERE/README-LINUX.txt" "$P/README.txt"
sed -e "s|@PRODUCT@|$PRODUCT|g; s|@SHORT@|$SHORT|g; s|@EXE@|$EXE|g; s|@ID@|$ID|g; s|@MACHINE@|$MACHINE|g; s|@NOTICE@|$NOTICE|g" \
    "$HERE/install.sh" > "$P/install.sh"
chmod 755 "$P/install.sh" "$P/$EXE" "$P/$EXE-cli"
cp "$ROOT"/LICENSES/*.txt "$ROOT/musashi/LICENSE-Musashi.txt" "$ROOT/third_party/RtMidi-LICENSE.txt" \
   "$ROOT/third_party/rtaudio/RtAudio-LICENSE.txt" "$P/licenses/"
rm -f "$P/licenses/NSIS-LICENSE.txt" "$P/licenses/AudioUnitSDK-LICENSE.txt"   # (Windows installer / macOS only)
if find "$P" -iname "*.bin" -o -iname "*.img" -o -iname "*.iso" -o -iname "*.hfe" | grep .; then echo "ROM or disk image in the package"; exit 1; fi
( cd "$DIST" && rm -f "$ZIPBASE-Linux-x86_64.tar.gz" && tar -czf "$ZIPBASE-Linux-x86_64.tar.gz" "$SHORT-Linux" )
echo "Linux package: $DIST/$ZIPBASE-Linux-x86_64.tar.gz"
