#!/usr/bin/env bash
# Constraint Vector - SPDX-License-Identifier: LGPL-2.1-or-later
# SPDX-FileCopyrightText: 2026 rredford
#
# Builds Constraint_Vector-x86_64.AppImage (and its .zsync file for delta updates) in the top folder.
#   tools/make-appimage.sh            (needs what ./build.sh --deps installs, plus curl)
# The AppImage carries update information: AppImageUpdate / appimageupdatetool (or cov's own
# Help > Check for updates) fetch the newest one from this project's latest GitHub release.
# Uses linuxdeploy and its Qt and AppImage plugins, downloaded into build-appimage/tools.
set -euo pipefail
cd "$(dirname "$0")/.."

BUILD=build-appimage
OUT=Constraint_Vector-x86_64.AppImage
TOOLS="$BUILD/tools"
mkdir -p "$TOOLS"
for tool in linuxdeploy linuxdeploy-plugin-qt linuxdeploy-plugin-appimage; do
    f="$TOOLS/$tool-x86_64.AppImage"
    [ -x "$f" ] && continue
    case "$tool" in
        linuxdeploy) repo=linuxdeploy ;;
        *) repo=$tool ;;
    esac
    curl -fsSL -o "$f" "https://github.com/linuxdeploy/$repo/releases/download/continuous/$tool-x86_64.AppImage"
    chmod +x "$f"
done

cmake -S . -B "$BUILD" -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX=/usr -Wno-dev
cmake --build "$BUILD" -j"$(nproc 2>/dev/null || echo 4)" --target constraint-vector
rm -rf "$BUILD/AppDir"
DESTDIR="$BUILD/AppDir" cmake --install "$BUILD"

# linuxdeploy collects the Qt libraries and plugins the program uses (platforms, image formats,
# SVG icons, TLS for the update check) and the other libraries; the AppImage plugin packs it.
export PATH="$PWD/$TOOLS:$PATH"
export APPIMAGE_EXTRACT_AND_RUN=1          # the tools themselves run without FUSE (containers, CI)
export QMAKE="${QMAKE:-$(command -v qmake6 || command -v qmake)}"
export EXTRA_QT_PLUGINS="iconengines;tls;networkinformation"
export EXTRA_PLATFORM_PLUGINS="libqwayland-generic.so;libqoffscreen.so"   # offscreen: for the smoke test
export LDAI_UPDATE_INFORMATION="gh-releases-zsync|rredford|constraint-vector|latest|Constraint_Vector-*x86_64.AppImage.zsync"
export LDAI_OUTPUT="$OUT"
export NO_STRIP=1                          # keep function names for crash.log
rm -f "$OUT" "$OUT.zsync"
# OpenSSL comes from the user's system, never the bundle. Qt loads it only when needed (so linuxdeploy
# can't see it) and asks for the system's first; a bundled libcrypto (pulled in through libssh) next to
# the user's newer libssl made the update check fail with "TLS initialization failed". Every system
# new enough for this AppImage (glibc 2.39) has OpenSSL 3, and newer 3.x keep the older symbols.
SSL_LIBS=(--exclude-library 'libssl.so*' --exclude-library 'libcrypto.so*')
"$TOOLS/linuxdeploy-x86_64.AppImage" --appdir "$BUILD/AppDir" --plugin qt "${SSL_LIBS[@]}" \
    --desktop-file "$BUILD/AppDir/usr/share/applications/constraint-vector.desktop" \
    --icon-file "$BUILD/AppDir/usr/share/icons/hicolor/256x256/apps/constraint-vector.png"
# (linuxdeploy still copies libcrypto as libssh's dependency; take it out again)
find "$BUILD/AppDir" \( -name 'libssl.so*' -o -name 'libcrypto.so*' \) -delete
# the AppImage's own icon (.DirIcon) must be a PNG; linuxdeploy prefers the SVG
( cd "$BUILD/AppDir" && rm -f constraint-vector.svg .DirIcon \
  && ln -sf usr/share/icons/hicolor/256x256/apps/constraint-vector.png constraint-vector.png \
  && ln -sf constraint-vector.png .DirIcon )
"$TOOLS/linuxdeploy-plugin-appimage-x86_64.AppImage" --appdir "$BUILD/AppDir"
# smoke test: it starts and knows its version
QT_QPA_PLATFORM=offscreen "./$OUT" --version
# and secure connections work (the update check), with the system's OpenSSL
TLS=$("./$OUT" --check-tls) || { echo "$TLS"; echo "TLS does not work in the AppImage"; exit 1; }
echo "$TLS"
if [ -n "$(find "$BUILD/AppDir" -name 'libssl.so*' -o -name 'libcrypto.so*')" ] \
   || echo "$TLS" | grep '^loaded:' | grep -q '/tmp/\|/\.mount_\|squashfs-root\|AppDir'; then
    echo "OpenSSL is in the AppImage: it must come from the system"; exit 1
fi
ls -l "$OUT" "$OUT.zsync"
