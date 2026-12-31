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
runtime=$work/runtime
if [[ -n ${APPIMAGETOOL_RUNTIME_FILE:-} ]]; then
    cp -- "$APPIMAGETOOL_RUNTIME_FILE" "$runtime"
else
    offset=$(env -u APPIMAGE_EXTRACT_AND_RUN "$deployer" --appimage-offset) ||
        fail 'set APPIMAGETOOL_RUNTIME_FILE to a local Type 2 runtime'
    [[ $offset =~ ^[1-9][0-9]*$ ]] || fail 'invalid linuxdeploy AppImage offset'
    head -c "$offset" "$deployer" > "$runtime"
fi
runtime_size=$(stat -c %s -- "$runtime")
runtime_end=$(readelf -h "$runtime" | awk '
    /Start of section headers:/ { start = $5 }
    /Size of section headers:/ { size = $5 }
    /Number of section headers:/ { count = $5 }
    END { print start + size * count }')
[[ $(od -An -j8 -N3 -t x1 -- "$runtime") == ' 41 49 02' &&
   $runtime_size == "$runtime_end" ]] || fail 'supply a bare local Type 2 AppImage runtime, not a complete AppImage'
# Do not inherit another application's update URL, digest or signature.
chmod u+w "$runtime"
sections=$(readelf -SW "$runtime" | sed 's/^.*] //' |
    awk '$1 ~ /^\.(digest_md5|upd_info|sha256_sig|sig_key)$/ {print $4, $5}')
while read -r start length; do
    [[ -n $start ]] || break
    dd if=/dev/zero of="$runtime" bs=1 seek="$((16#$start))" count="$((16#$length))" \
        conv=notrunc status=none
done <<< "$sections"

# A fresh stage and an explicit manifest keep the source tree, local installs,
# test fixtures and any future unreviewed install rules out of both artifacts.
usr=$appdir/usr
unset DESTDIR
cmake --install "$build" --prefix "$usr" --strip
desktop=share/applications/$id.desktop
icon=share/icons/hicolor/scalable/apps/$id.svg
installed=(bin/boarderzone-native "$desktop" "$icon"
           share/licenses/boarderzone-native/{LICENSE,THIRD_PARTY.md,volk-MIT.md})
find "$usr" ! -type d -printf '%y %P\n' | sort | diff -u <(
    printf 'f %s\n' "${installed[@]}" | sort
) - || fail 'unexpected CMake install manifest'
desktop-file-validate "$usr/$desktop"
[[ -x $usr/bin/boarderzone-native ]] || fail 'missing launcher'
machine() { readelf -h "$1" | sed -n 's/^ *Machine: *//p'; }
host=$(machine "$BASH")
[[ $(machine "$runtime") == "$host" && $(machine "$usr/bin/boarderzone-native") == "$host" ]] ||
    fail 'the runtime and launcher must target the local architecture'

# Qt loads these dynamically, outside the launcher's ELF dependency graph.
plugins=$(qmake6 -query QT_INSTALL_PLUGINS)
# Qt 6.8 ships separate generic and EGL platforms. Keep the explicit
# allow-list: never copy every platform installed on the build machine.
if [[ -f $plugins/platforms/libqwayland.so ]]; then
    wayland=(platforms/libqwayland.so)
else
    wayland=(platforms/libqwayland-{generic,egl}.so)
fi
qt_plugins=(
    platforms/{libqxcb,libqoffscreen}.so
    "${wayland[@]}"
    xcbglintegrations/libqxcb-{egl,glx}-integration.so
    wayland-decoration-client/libbradient.so
    wayland-graphics-integration-client/libqt-plugin-wayland-egl.so
    wayland-shell-integration/libxdg-shell.so
    platforminputcontexts/{libcomposeplatforminputcontextplugin,libibusplatforminputcontextplugin}.so
    platformthemes/libqxdgdesktopportal.so
    imageformats/{libqgif,libqico,libqjpeg,libqsvg}.so
    iconengines/libqsvgicon.so
)
art_setting=$(grep '^BOARDERZONE_ART_URL:[^=]*=' "$build/CMakeCache.txt") ||
    fail 'missing art pack configuration; reconfigure the build first'
art_url=${art_setting#*=}
if [[ -n $art_url ]]; then
    qt_plugins+=(tls/libqopensslbackend.so)
    art_notes='After import, click Download art pack beside Storage in Game data to
download, verify and enable the optional artwork. HTTPS needs system CA
certificates. If Qt loads OpenSSL at runtime, the system must also provide
matching libssl and libcrypto libraries.'
else
    art_notes='This build supports local art pack installation only.'
fi
deps=()
for plugin in "${qt_plugins[@]}"; do
    target=$usr/plugins/$plugin
    [[ -f $plugins/$plugin ]] || fail "missing Qt plugin: $plugins/$plugin"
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
[[ -d $appdir && ! -L $appdir ]] || fail 'linuxdeploy did not create an AppDir'
ln -sfnT -- "usr/$png" "$appdir/$id.png"
ln -sfnT -- "$id.png" "$appdir/.DirIcon"

check_elf() {
    local file=$1 relative_lib soname=
    case "$file" in
        usr/bin/*) relative_lib="\$ORIGIN/../lib" ;;
        usr/plugins/*) relative_lib="\$ORIGIN/../../lib" ;;
        usr/lib/*) relative_lib="\$ORIGIN"; soname=${file##*/} ;;
    esac
    readelf -hdW "$file" | awk -v host="$host" -v relative_lib="$relative_lib" -v filename="$soname" '
        $1 == "Machine:" { sub(/^ *Machine: */, ""); machine = $0 }
        $1 == "Type:" { type = $2 }
        $2 ~ /^\((NEEDED|SONAME|RPATH|RUNPATH)\)$/ {
            value = $0; sub(/^.*\[/, "", value); sub(/\]$/, "", value)
            if ($2 == "(SONAME)") soname = value
            if ($2 == "(NEEDED)" && value ~ /\//) bad = 1
            if ($2 ~ /PATH\)$/) {
                count = split(value, paths, ":")
                if (!count) bad = 1
                for (i = 1; i <= count; i++)
                    if (paths[i] != "$ORIGIN" && paths[i] != relative_lib) bad = 1
            }
        }
        END {
            if (filename != "" && (soname == "" ||
                (filename != soname && index(filename, soname ".") != 1))) bad = 1
            if (relative_lib != "$ORIGIN/../lib" && type != "DYN") bad = 1
            exit (bad || machine != host || (type != "DYN" && type != "EXEC"))
        }' || fail "unexpected ELF or loader search path: $file"
}

# Check deployed files, not only CMake's input to linuxdeploy. Compare a
# content manifest after appimagetool too, without executing either package.
payload_manifest() (
    cd -- "$1"
    local phase=$2 row kind path target parent magic
    local library='^lib[[:alnum:]_.+-]+\.so(\.[0-9]+)*$'
    local -A required=() directories=() links=(
        [.DirIcon]="$id.png" ["$id.png"]="usr/$png"
        ["$id.svg"]="usr/$icon" ["$id.desktop"]="usr/$desktop"
    )
    local -a files=()
    for path in AppRun "${installed[@]/#/usr/}" "usr/$png" usr/bin/qt.conf "${qt_plugins[@]/#/usr/plugins/}"; do
        required[$path]=1
        parent=$path
        while [[ $parent == */* ]]; do
            parent=${parent%/*}
            directories[$parent]=1
        done
    done
    find . -mindepth 1 -printf '%y %P\0' | sort -z > "$work/payload.paths"
    while IFS= read -r -d '' row; do
        kind=${row:0:1}
        path=${row:2}
        [[ $path =~ ^[[:alnum:]_./+:-]+$ ]] || fail "unexpected AppDir path: $(printf '%q' "$path")"
        [[ ! $path =~ ^usr/lib/libc\.so(\.|$) ]] || fail "system libc must not be bundled: $path"
        if [[ $path == "$id.desktop" && $phase == image && $kind == f ]]; then
            # appimagetool may replace the root symlink with an annotated copy.
            diff -u -- "usr/$desktop" <(awk -v tag="X-AppImage-Version=$version" '$0 != tag' "$path") ||
                fail 'AppImage changed the desktop entry'
            target=${links[$path]}
        elif [[ $kind == l ]]; then
            target=$(readlink -- "$path")
            if [[ ${links[$path]:-} ]]; then
                [[ $target == "${links[$path]}" ]] || fail "unexpected symlink target: $path -> $target"
            elif [[ ${path%/*} != usr/lib || ! ${path##*/} =~ $library ||
                    ! $target =~ $library ]]; then
                fail "unexpected symlink: $path -> $target"
            fi
            [[ -f $path ]] || fail "dangling AppDir symlink: $path"
        elif [[ $kind == f ]]; then
            [[ -s $path && ! -u $path && ! -g $path ]] || fail "invalid AppDir file: $path"
            if [[ ${required[$path]:-} ]]; then
                unset 'required[$path]'
            elif [[ ${path%/*} == usr/lib && ${path##*/} =~ $library ]]; then
                :
            elif [[ $path =~ ^usr/share/doc/[^/]+/copyright$ ||
                    ($path =~ ^usr/share/licenses/[^/]+/[^/]+$ && ${path%/*} != usr/share/licenses/boarderzone-native) ]]; then
                # Preserve notices collected by linuxdeploy, not arbitrary binaries.
                grep -Iq . -- "$path" || fail "non-text dependency notice: $path"
            else
                fail "unexpected AppDir file: $path"
            fi
            if [[ $phase == archive ]]; then
                case "$path" in
                    usr/bin/boarderzone-native | usr/lib/* | usr/plugins/*) check_elf "$path" ;;
                    *)
                        IFS= read -r -n 2 -d '' magic < "$path" || :
                        [[ $magic != MZ ]] || fail "Windows executable in AppDir: $path"
                        ;;
                esac
            fi
            files+=("$path")
            continue
        elif [[ $kind == d ]] &&
            [[ ${directories[$path]:-} || $path == usr/lib || $path == usr/share/pixmaps ||
               $path =~ ^usr/share/icons/hicolor/[0-9]+x[0-9]+(/apps)?$ ||
               $path =~ ^usr/share/(doc|licenses)(/[^/]+)?$ ]]; then
            printf 'd %s\n' "$path"
            continue
        else
            fail "unexpected AppDir entry: $path"
        fi
        unset 'links[$path]'
        printf 'l %s -> %s\n' "$path" "$target"
    done < "$work/payload.paths"
    [[ ! ${required[*]:-} && ! ${links[*]:-} ]] ||
        fail "incomplete AppDir (missing: ${!required[*]} ${!links[*]})"
    if [[ -n $art_url && ! -f usr/lib/libQt6Network.so.6 ]]; then
        fail 'missing Qt Network library for art pack downloads'
    fi
    [[ -x AppRun && -x usr/bin/boarderzone-native ]] || fail 'AppDir launcher is not executable'
    cmp -s -- AppRun "$root/packaging/AppRun" || fail 'unexpected AppRun'
    sha256sum -- "${files[@]}"
)

# Only ELF version needs count; exported symbol versions are not requirements.
print_abi() {
    awk '/^Version / { needs = ($2 == "needs") }
         needs && $2 == "Name:" && $3 ~ /^(GLIBC|GLIBCXX|CXXABI)_/ { print $3 }' | sort -Vu |
        awk '/^GLIBC_[0-9]/ { libc = $0; next }
             /^GLIBCXX_[0-9]/ { libcpp = $0; next }
             /^CXXABI_[0-9]/ { cxx = $0; next }
             { extra = extra " " $0 }
             END {
                 if (libc != "") printf "%s ", libc
                 if (libcpp != "") printf "%s ", libcpp
                 if (cxx != "") printf "%s", cxx
                 if (extra != "") printf "%s", extra
                 if (libc libcpp cxx extra == "") printf "none declared"
                 print ""
             }'
}

# ISA "used" can include optional dispatch paths. Only "needed" is a requirement.
print_isa() {
    awk '/x86 ISA needed:/ {
             sub(/^.*x86 ISA needed: */, "")
             gsub(/,/, "")
             for (i = 1; i <= NF; ++i) print $i
         }' | sort -Vu | awk '{ level = $0 } END { print (level == "" ? "none declared" : level) }'
}

# Add only the report and the package notices selected for this payload.
# Require the exact same files in the archive and the unpacked AppImage.
notice_summary=$(bash "$root/packaging/collect-notices.sh" "$appdir" "$runtime" "$plugins" "$work")
license_dir=share/licenses/boarderzone-native
[[ $(realpath -e -- "$usr/$license_dir") == "$usr/$license_dir" ]] || fail 'unexpected project license directory'
for notice in "$work/notices/"*; do
    entry=$license_dir/${notice##*/}
    [[ ! -e $usr/$entry && ! -L $usr/$entry ]] || fail "duplicate license entry: $entry"
    mv -- "$notice" "$usr/$entry"
    installed+=("$entry")
done

# Create the archive first: appimagetool may annotate the desktop entry.
payload_manifest "$appdir" archive | sort > "$work/archive.manifest"
find "$usr/bin" "$usr/lib" "$usr/plugins" -type f \
    \( -name boarderzone-native -o -name '*.so*' \) -exec readelf --version-info --notes --dynamic {} + > "$work/elf"
payload_abi=$(print_abi < "$work/elf")
payload_isa=$(print_isa < "$work/elf")
host_libs=$(awk '$2 == "(NEEDED)" { sub(/^.*\[/, ""); sub(/\]$/, ""); print }' "$work/elf" |
    sort -u | while IFS= read -r lib; do
        if [[ ! -f "$usr/lib/$lib" ]]; then printf '%s\n' "$lib"; fi
    done | paste -sd ' ' -)
tar -C "$work" --sort=name --mtime="@$SOURCE_DATE_EPOCH" --owner=0 --group=0 --numeric-owner \
    -cf - "$name" | zstd -q -T1 > "$work/$name.tar.zst"
find "$appdir" -exec touch -h -d "@$SOURCE_DATE_EPOCH" {} +
(
    cd "$work"
    ARCH=$arch VERSION=$version appimagetool --runtime-file "$runtime" --no-appstream \
        --mksquashfs-opt=-processors --mksquashfs-opt=2 "$appdir" "$work/$name.AppImage"
    [[ -x $name.AppImage && $(machine "$name.AppImage") == "$host" ]] || fail 'invalid AppImage runtime'
    unsquashfs -no-progress -no-xattrs -strict-errors -processors 2 -offset "$runtime_size" \
        -d image "$name.AppImage"
    payload_manifest "$work/image" image | sort > "$work/image.manifest"
    diff -u archive.manifest image.manifest || fail 'AppImage and portable archive payloads differ'
    runtime_abi=$(readelf --version-info --wide "$name.AppImage" | print_abi)
    runtime_isa=$(readelf --notes "$name.AppImage" | print_isa)
    cat > RELEASE-NOTES.txt <<NOTES
Boarder Zone Native $version — Linux $arch, test preview

Experimental downhill, Arcade races, Practice, time trials, Big Air, Halfpipe,
Championship and Exhibition. Use Discipline in the profile for Exhibition events.
This is not the full game. Select a numbered replay on Tracks for a time trial.
For a single race, check Arcade race. In Tools > Championship, use a new
folder or import a copy of a version 005 Savegame_N.sav. Try the preview on a
copy of your native profile: versions 1–3 of native Championship snapshots
still load, but older builds cannot open newly written version 4 snapshots.
Local records keep your scores and optional Time trial ghosts separate from
the original data.

Start on Village Easy. Arrows ride, Ctrl jumps, F3 returns you to the track.
Esc or Backspace opens the pause menu with the default keyboard bindings.
With Joystick selected, supported gamepads rumble on snow based on the
local rider's speed and steering. This is vibration, not force steering.

For multiplayer use Tools > Network Race on a trusted LAN with matching
native builds and game editions. Any player can pause the race by opening
the menu, and it resumes when everyone has closed theirs. Update all peers
to protocol 21 together. Connected riders can still make contact after finishing.
Earlier network recordings are incompatible. Saved standings and original DAT
replays are unaffected. Windows clients cannot join.

Studio can create downhill, Big Air and Halfpipe courses from scratch.
The trick courses are standalone events. Keep game-derived files private.
Self-tests check a Village replay and solo finish plus a
temporary championship save. Add --test-audio to --self-test-json for silent
gate playback, --test-loopback for a two-rider local TCP race, or
--test-gameplay for equipment selection, a collision, Practice and Halfpipe.
These checks use the installed courses and do not establish game-wide parity.
Full original-game parity, live LAN play, physical controller and Steam Deck
testing, and hardware performance remain unverified.
Install ffmpeg on PATH for the disc opening movie and replay export.
Supply your own original installation or supported media in the importer.
No original game files, Wine or Windows executable are included.

$art_notes
The art pack is separate and applies only to Enhanced rendering.
For offline installation, open Game data > Storage > Choose art pack
and select BoarderZone-Native-Art-2.tar without extracting it.

Mark $name.AppImage executable to launch it. For systems without FUSE,
extract $name.tar.zst and open $name/AppRun instead.
After import, choose Boarder Zone Native in the Applications menu.
The installed AppImage no longer needs the download. If you extracted the
archive instead, keep its folder in place. For an existing installation use
Game data > Storage > Install application shortcut. Pass --portable to keep
data beside the app and skip the shortcut.
ELF C/C++ version needs and highest declared x86 ISA requirement:
  Shared payload (launcher, libraries and Qt plugins): $payload_abi; ISA: $payload_isa
  AppImage runtime (not used by the portable archive): $runtime_abi; ISA: $runtime_isa
Direct library dependencies not bundled in the payload (including plugins):
  ${host_libs:-none declared}
These are not distribution or CPU compatibility guarantees. Both packages
still rely on compatible system libraries, graphics drivers, fonts, and
a Wayland or X11 desktop session for interactive play. Rebuild in an
appropriate older userland for an older system ABI.

Project license and attribution are under usr/share/licenses/boarderzone-native.
$notice_summary
See BUNDLED.tsv there for build IDs, package versions, notice files and gaps.
Package notices may be incomplete. The AppImage runtime is unreviewed.
Corresponding source is not bundled. License, source and relinking review
is still required before redistribution. This preview is not publication approval.
NOTES
    sha256sum "$name.AppImage" "$name.tar.zst" RELEASE-NOTES.txt > SHA256SUMS
    mv -- "$name.AppImage" "$name.tar.zst" RELEASE-NOTES.txt SHA256SUMS "$dist/"
)
printf 'Created %s/%s.{AppImage,tar.zst}, RELEASE-NOTES.txt and SHA256SUMS\n' "$dist" "$name"
