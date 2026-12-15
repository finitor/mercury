#!/usr/bin/env bash
# Packs the built plugin into the zip a Solo user unpacks into their plugin
# folder: mercury/ with the two modules, the mode list, the licences and a
# short README.
#
#   solo_plugin/make-bundle.sh PLATFORM [OUT_DIR]
#
# Build first: make -C solo_plugin bundle. PLATFORM names the zip: linux-x86_64,
# macos-arm64, macos-x86_64 or windows-x86_64 (which packs build-w64). OUT_DIR
# defaults to dist/ in the build folder. Writes
# mercury-solo-plugin-<version>-<PLATFORM>.zip and its .sha256 there.
set -euo pipefail

PLATFORM=${1:?usage: make-bundle.sh PLATFORM [OUT_DIR]}
HERE=$(cd "$(dirname "$0")" && pwd)
ROOT=$(cd "$HERE/.." && pwd)

case "$PLATFORM" in
    windows-x86_64) BUILD=$HERE/build-w64; LIBS="mercury_protocol.dll mercury_phy.dll" ;;
    linux-x86_64|macos-arm64|macos-x86_64) BUILD=$HERE/build; LIBS="libmercury_protocol.so libmercury_phy.so" ;;
    *) echo "unknown platform $PLATFORM" >&2; exit 1 ;;
esac
OUT=${2:-$BUILD/dist}

# The zip must hold what its name says.
for f in $LIBS mercury_mdl.json; do
    [ -f "$BUILD/mercury/$f" ] || { echo "no $BUILD/mercury/$f: build the bundle first" >&2; exit 1; }
done
case "$PLATFORM" in
    linux-x86_64)   want="ELF 64-bit.*x86-64" ;;
    macos-arm64)    want="Mach-O 64-bit.*arm64" ;;
    macos-x86_64)   want="Mach-O 64-bit.*x86_64" ;;
    windows-x86_64) want="PE32\+.*x86-64" ;;
esac
for f in $LIBS; do
    kind=$(file -b "$BUILD/mercury/$f")
    echo "$kind" | grep -qE "$want" || { echo "$f is not a $PLATFORM build: $kind" >&2; exit 1; }
done

VERSION=$(make -s --no-print-directory -C "$HERE" print-version)
MERCURY=$(sed -n 's/^#define MERCURY_VERSION "\(.*\)"/\1/p' "$ROOT/common/mercury_version.h")
COMMIT=$(git -C "$ROOT" rev-parse HEAD)
[ -n "$VERSION" ] && [ -n "$MERCURY" ] || { echo "no plugin or Mercury version found" >&2; exit 1; }
[ -z "$(git -C "$ROOT" status --porcelain --untracked-files=no)" ] ||
    echo "warning: uncommitted changes, so commit $COMMIT is not this build's whole source" >&2

NAME=mercury-solo-plugin-$VERSION-$PLATFORM
STAGE=$(mktemp -d)
trap 'rm -rf "${STAGE:?}"' EXIT
DIR=$STAGE/mercury
mkdir -p "$DIR" "$OUT"
OUT=$(cd "$OUT" && pwd)
cp "$BUILD/mercury/mercury_mdl.json" "$DIR/"
for f in $LIBS; do
    cp "$BUILD/mercury/$f" "$DIR/"
    # Symbols out: smaller files.
    case "$PLATFORM" in
        windows-*) "${MINGW_STRIP:-x86_64-w64-mingw32-strip}" --strip-unneeded "$DIR/$f" ;;
        macos-*)   strip -x "$DIR/$f"
                   # Apple Silicon runs only signed code: an ad hoc signature, as Solo's own bundles have.
                   codesign --force --sign - "$DIR/$f" ;;
        *)         strip --strip-unneeded "$DIR/$f" ;;
    esac
done

# The first comment of a source file: its licence.
notice() { sed '/\*\//q' "$1"; }

cp "$ROOT/LICENSE" "$DIR/LICENSE-GPL-3.0.txt"
cp "$ROOT/LICENSE-freedv" "$DIR/LICENSE-LGPL-2.1.txt"
{
    echo "Mercury plugin for Solo $VERSION: notices"
    echo
    echo "The plugin as a whole is licensed under the GNU GPL, version 3 or later"
    echo "(LICENSE-GPL-3.0.txt). It contains Mercury $MERCURY by Rhizomatica"
    echo "(https://github.com/Rhizomatica/mercury), with changes."
    echo
    echo "Its source, the changes included: https://github.com/finitor/mercury"
    echo "at commit $COMMIT"
    echo
    echo "It includes these parts, which carry their own licences:"
    echo
    echo "- The FreeDV modem (modem/freedv), under the GNU LGPL 2.1 (LICENSE-LGPL-2.1.txt)."
    echo
    echo "- KISS FFT (modem/freedv/kiss_fft.c and kiss_fftr.c):"
    echo
    notice "$ROOT/modem/freedv/kiss_fft.c"
    echo
    echo "- iniparser (common/iniparser):"
    echo
    cat "$ROOT/common/iniparser/LICENSE"
    echo
    echo "- kvec (datalink_broadcast/raptorq/include/kvec.h):"
    echo
    notice "$ROOT/datalink_broadcast/raptorq/include/kvec.h"
} > "$DIR/NOTICE.txt"

cat > "$DIR/README.txt" <<EOF
Mercury plugin for Solo $VERSION ($PLATFORM), built from Mercury $MERCURY

Rhizomatica's Mercury HF modem as a plugin for the Solo HF modem runtime. It
needs Solo 0.5.0 or later; it is not a standalone program.

Install: put this mercury folder in Solo's plugin folder, then restart Solo.
  macOS:   ~/Library/Application Support/solo/plugins/
  Linux:   ~/.local/share/solo/plugins/   (or \$XDG_DATA_HOME/solo/plugins/)
  Windows: %LOCALAPPDATA%\\solo\\plugins\\
On macOS, clear the download quarantine first:
  xattr -dr com.apple.quarantine mercury
Solo then lists MercuryV2 under Settings > Plugins and in the Chat tab.

Which Mercury versions it talks to, and more: https://github.com/finitor/mercury
Licences: NOTICE.txt, LICENSE-GPL-3.0.txt, LICENSE-LGPL-2.1.txt
EOF

rm -f "${OUT:?}/${NAME:?}.zip"
(cd "$STAGE" && zip -qr -X "$OUT/$NAME.zip" mercury)
(cd "$OUT" && { command -v sha256sum >/dev/null && sha256sum "$NAME.zip" || shasum -a 256 "$NAME.zip"; } > "$NAME.zip.sha256")
echo "$OUT/$NAME.zip"
