#!/usr/bin/env bash
# Package a configured and built native tree. No network, game files or signing keys.
set -euo pipefail
umask 022
export LC_ALL=C TZ=UTC SOURCE_DATE_EPOCH=${SOURCE_DATE_EPOCH:-0}

fail() { printf 'Packaging: %s\n' "$*" >&2; exit 1; }
(( $# <= 1 )) || fail 'usage: packaging/build-appimage.sh [build-directory]'
root=$(cd -- "$(dirname -- "$0")/.." && pwd -P)
build=$(realpath -- "${1:-$root/build}")
version=$(sed -n 's/^CMAKE_PROJECT_VERSION:STATIC=//p' "$build/CMakeCache.txt")
[[ $version =~ ^[0-9]+(\.[0-9]+){0,3}$ ]] || fail 'missing CMake project version'
[[ $SOURCE_DATE_EPOCH =~ ^[0-9]+$ ]] || fail 'SOURCE_DATE_EPOCH must be a Unix timestamp'
arch=$(uname -m)
name=BoarderZone-Native-$version-$arch
id=io.github.sergen213.BoarderZoneNative
dist=$root/dist
mkdir -p "$dist"
work=$(mktemp -d "$dist/.package.XXXXXXXX")
trap 'rm -rf -- "$work"' EXIT
appdir=$work/$name

# Supplying the runtime explicitly prevents appimagetool fetching one. A local
# linuxdeploy Type 2 AppImage already has a native runtime before its SquashFS.
deployer=$(type -P linuxdeploy) || fail 'install linuxdeploy first'
runtime=${APPIMAGETOOL_RUNTIME_FILE:-}
if [[ -z $runtime ]]; then
    runtime=$work/runtime
    offset=$(env -u APPIMAGE_EXTRACT_AND_RUN "$deployer" --appimage-offset) ||
        fail 'set APPIMAGETOOL_RUNTIME_FILE to a local Type 2 runtime'
    [[ $offset =~ ^[1-9][0-9]*$ ]] || fail 'invalid linuxdeploy AppImage offset'
    head -c "$offset" "$deployer" > "$runtime"
    # Do not inherit another application's update URL, digest or signature.
    sections=$(readelf -SW "$runtime" | sed 's/^.*] //' |
        awk '$1 ~ /^\.(digest_md5|upd_info|sha256_sig|sig_key)$/ {print $4, $5}')
    [[ -n $sections ]] || fail 'unrecognized runtime metadata layout'
    while read -r start length; do
        dd if=/dev/zero of="$runtime" bs=1 seek="$((16#$start))" count="$((16#$length))" \
            conv=notrunc status=none
    done <<< "$sections"
fi
[[ -s $runtime ]] || fail "missing local runtime: $runtime"
runtime=$(realpath -- "$runtime")

# A fresh stage and an explicit manifest keep the source tree, local installs,
# test fixtures and any future unreviewed install rules out of both artifacts.
usr=$appdir/usr
unset DESTDIR
cmake --install "$build" --prefix "$usr" --strip
desktop=share/applications/$id.desktop
icon=share/icons/hicolor/scalable/apps/$id.svg
find "$usr" ! -type d -printf '%y %P\n' | sort | diff -u <(
    printf 'f %s\n' bin/boarderzone-native "$desktop" "$icon" share/licenses/boarderzone-native/{LICENSE,THIRD_PARTY.md,volk-MIT.md}
) - || fail 'unexpected CMake install manifest'
desktop-file-validate "$usr/$desktop"
[[ -x $usr/bin/boarderzone-native ]] || fail 'missing launcher'
machine() { readelf -h "$1" | sed -n 's/^ *Machine: *//p'; }
host=$(machine "$BASH")
[[ $(machine "$runtime") == "$host" && $(machine "$usr/bin/boarderzone-native") == "$host" ]] ||
    fail 'the runtime and launcher must target the local architecture'

# Qt loads these dynamically, outside the launcher's ELF dependency graph.
plugins=$(qmake6 -query QT_INSTALL_PLUGINS)
qt_plugins=(
    platforms/{libqxcb,libqwayland,libqoffscreen}.so
    xcbglintegrations/libqxcb-{egl,glx}-integration.so
    wayland-decoration-client/libbradient.so
    wayland-graphics-integration-client/libqt-plugin-wayland-egl.so
    wayland-shell-integration/libxdg-shell.so
    platforminputcontexts/{libcomposeplatforminputcontextplugin,libibusplatforminputcontextplugin}.so
    platformthemes/libqxdgdesktopportal.so
    imageformats/{libqgif,libqico,libqjpeg,libqsvg}.so
    iconengines/libqsvgicon.so
)
deps=()
for plugin in "${qt_plugins[@]}"; do
    target=$usr/plugins/$plugin
    install -Dm755 "$plugins/$plugin" "$target"
    deps+=(--deploy-deps-only "$target")
done
printf '[Paths]\nPrefix=..\nPlugins=plugins\n' > "$usr/bin/qt.conf"

# AppImage file managers require a raster .DirIcon, not the desktop SVG.
png=share/icons/hicolor/256x256/apps/$id.png
mkdir -p "$usr/${png%/*}"
rsvg-convert --width 256 --height 256 "$usr/$icon" > "$usr/$png"
# CMake already stripped our executable. Do not rewrite system libraries with
# the deployer's bundled strip; it may be older than the host ELF format.
export APPIMAGE_EXTRACT_AND_RUN=1
NO_STRIP=1 "$deployer" --appdir "$appdir" --custom-apprun "$root/packaging/AppRun" "${deps[@]}"
[[ -x $appdir/AppRun && -f $appdir/$id.desktop ]] ||
    fail 'linuxdeploy did not create a complete AppDir'
ln -sfn "usr/$png" "$appdir/$id.png"
ln -sfn "$id.png" "$appdir/.DirIcon"

# Create the archive first: appimagetool may annotate the desktop entry.
tar -C "$work" --sort=name --mtime="@$SOURCE_DATE_EPOCH" --owner=0 --group=0 --numeric-owner \
    -cf - "$name" | zstd -q -T1 > "$work/$name.tar.zst"
find "$appdir" -exec touch -h -d "@$SOURCE_DATE_EPOCH" {} +
(
    cd "$work"
    ARCH=$arch VERSION=$version appimagetool --runtime-file "$runtime" --no-appstream \
        --mksquashfs-opt=-processors --mksquashfs-opt=2 "$appdir" "$work/$name.AppImage"
    cat > RELEASE-NOTES.txt <<NOTES
Boarder Zone Native $version — Linux $arch, development preview

Experimental downhill, Arcade races, Practice, time trials, Big Air, Halfpipe,
Championship and Exhibition. Use Discipline in the profile for Exhibition events.
This is not the full game. Select a numbered replay on Tracks for a time trial.
For a single race, check Arcade race. In Tools > Championship, use a new
folder or import a copy of a version 005 Savegame_N.sav. Local records keep
your scores and optional Time trial ghosts separate from the original data.
For multiplayer use Tools > Network Race on a trusted LAN. Use matching
native builds and game editions. Windows clients cannot join these sessions.
Start on Village Easy. Arrows ride, Ctrl jumps, Backspace recovers, Esc pauses.
Studio can create downhill variants in separate projects. Keep game-derived
files private. Self-tests check a Village replay and solo finish plus a
temporary championship save. Add --test-audio for silent gate playback or
--test-loopback for a two-rider local TCP race. These are not parity tests.
Install ffmpeg on PATH for the disc opening movie and replay export.
Supply your own original installation or supported media in the importer.
No original game files, Wine or Windows executable are included.

Mark $name.AppImage executable to launch it. For systems without FUSE,
extract $name.tar.zst and open $name/AppRun instead.
The two packages use the build host's system ABI and need compatible Linux
system libraries, graphics drivers, fonts and a Wayland or X11 session.
NOTES
    sha256sum "$name.AppImage" "$name.tar.zst" RELEASE-NOTES.txt > SHA256SUMS
    mv -- "$name.AppImage" "$name.tar.zst" RELEASE-NOTES.txt SHA256SUMS "$dist/"
)
printf 'Created %s/%s.{AppImage,tar.zst}, RELEASE-NOTES.txt and SHA256SUMS\n' "$dist" "$name"
