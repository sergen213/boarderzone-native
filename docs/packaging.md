# Building and packaging Boarder Zone Native

This development build contains a Linux launcher, graphical importer, experimental races and trick events, and inspection tools. It is not a complete game release. No original game files are required to build or run the synthetic tests. A player supplies their own [installation or supported media](import.md) **after** starting the launcher.

## Optional enhanced artwork

[Art Pack 2](rendering.md#enhanced-art-pack) is a separate, optional download for both editions. Neither the application packages nor the source archive contain the artwork. The launcher checks `BoarderZone-Native-Art-2.tar` against the expected size (294,451,200 bytes) and SHA-256 in [`src/art_release.hpp`](../src/art_release.hpp), whether downloaded or selected locally.

Fresh source builds use the [v0.5.0 release asset](https://github.com/sergen213/boarderzone-native/releases/download/v0.5.0/BoarderZone-Native-Art-2.tar) by default. Only the launcher downloads it, at the player's request. This requires Qt Network, Qt's OpenSSL TLS plugin, system OpenSSL and CA certificates. To offer **only local installation**, pass `-DBOARDERZONE_ART_URL=` when configuring. To restore the default in a build directory with a cached empty or custom URL, configure with `-UBOARDERZONE_ART_URL`. A different direct HTTPS URL must serve the same verified archive.

### Preparing a new pack

Keep working images and unpublished archives private. With both game directories available, `python3 tools/banner-inventory.py "$US" "$EU"` inventories placed banners, not every file in the texture folders. Prepare one image per logical `assets` key under a private root, preserving the normalized path and appending `.jpg` for opaque images or `.png` for cutouts. Reassemble the four rows of wide banners in reading order before redrawing, then split them back into the original texture layout. Preserve the fence alpha from the original. Check logos and lettering before packaging.

For pack 2, use a fresh private `$WORK` directory with the prepared banner tree in `$WORK/pack/data`. The other inventories and image tools require Python, Pillow and NumPy. Use an unmodified US and European installation for `$US` and `$EU`.

```sh
mkdir -p "$WORK/lists" "$WORK/masters"
python3 tools/banner-inventory.py "$US" "$EU" > "$WORK/banners.json"
python3 tools/world-art.py "$US" "$EU" "$WORK/banners.json" > "$WORK/lists/world.json"
python3 tools/rider-art.py "$US" "$EU" > "$WORK/lists/rider.json"
python3 tools/menu-art.py prepare "$US" "$EU" "$WORK"
python3 tools/sky-art.py prepare --us "$US" --eu "$EU" --work "$WORK"
python3 tools/texture-art.py prepare "$WORK" "$US" "$EU" rider world menu
```

Redraw each PNG from `queue` with LocalSR’s Kandinsky ImageSR 2.0 Q8 at 4×, creativity 0. Save each result as `masters/<input stem>_localsr_4x.png`. Keep the assembled panoramas and menu panels together until the final cuts. Inspect the sky join measurements in `sky/all-seams.json`, lettering and silhouettes before packing.

```sh
python3 tools/sky-art.py finalize --us "$US" --eu "$EU" --work "$WORK"
python3 tools/menu-art.py finish "$US" "$EU" "$WORK"
python3 tools/texture-art.py finish "$WORK" "$US" "$EU" rider world menu
python3 packaging/make-art-pack.py "$WORK/pack" dist src/art_release.hpp --version 2
```

Use a new number for changed artwork. Build the application with the generated header and keep the tar separate. Verify the real archive with `build/test_art_pack "$PWD/dist/BoarderZone-Native-Art-2.tar"`. Do not publish game-derived artwork without permission.

## Build dependencies

Use a recent C++26 compiler and standard library, CMake with C++26 support, Ninja and pkg-config. Package names below are for current distributions, not a promise that every stable or LTS toolchain is new enough. If configuration rejects C++26 or SDL3, use a newer toolchain or distribution rather than lowering the language standard or substituting SDL2.

For the optional [opening movie](media.md#opening-movie) and replay export, install `ffmpeg` on PATH separately, including when running an AppImage. The packages do not bundle it.

**Arch Linux and CachyOS** (also installs the standard packaging dependencies):

```sh
sudo pacman -Syu --needed base-devel cmake ninja pkgconf qt6-base qt6-wayland qt6-svg libxcb \
  ttf-dejavu sdl3 libarchive unshield openssl ca-certificates glm nlohmann-json vulkan-headers vulkan-icd-loader shaderc \
  desktop-file-utils librsvg squashfs-tools tar zstd
```

**Fedora** ([SDL3](https://packages.fedoraproject.org/pkgs/SDL3/SDL3-devel/), [unshield](https://packages.fedoraproject.org/pkgs/unshield/unshield-devel/), [JSON](https://packages.fedoraproject.org/pkgs/json/json-devel/), [GLM](https://packages.fedoraproject.org/pkgs/glm/glm-devel/)):

```sh
sudo dnf install gcc-c++ cmake ninja-build pkgconf-pkg-config qt6-qtbase-devel qt6-qtbase-private-devel libxcb-devel \
  qt6-qtwayland qt6-qtsvg SDL3-devel libarchive-devel unshield-devel \
  openssl-devel ca-certificates glm-devel json-devel vulkan-loader-devel vulkan-headers glslc
```

**Ubuntu** (enable Universe for [SDL3](https://packages.ubuntu.com/resolute/libsdl3-dev) and [unshield](https://packages.ubuntu.com/source/resolute/unshield)) **and Debian** ([SDL3 availability](https://packages.debian.org/search?keywords=libsdl3-dev)):

```sh
sudo apt update
sudo apt install build-essential cmake ninja-build pkg-config qt6-base-dev qt6-base-private-dev libxcb1-dev libxcb-xinput-dev \
  qt6-qpa-plugins qt6-wayland libqt6svg6 libsdl3-dev libarchive-dev \
  libunshield-dev libssl-dev ca-certificates libglm-dev nlohmann-json3-dev libvulkan-dev glslc
```

## Compile, test and install

From the project root:

```sh
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTING=ON
cmake --build build --parallel 4
ctest --test-dir build --no-tests=error --output-on-failure
build/boarderzone-native --help
```

For a debugger, use `-B build-debug -DCMAKE_BUILD_TYPE=Debug`; for optimized development with symbols, use `-B build-dev -DCMAKE_BUILD_TYPE=RelWithDebInfo`. Substitute the same directory in subsequent commands. For an ordinary per-user installation, run `cmake --install build --prefix "$HOME/.local"` and ensure `$HOME/.local/bin` is on the desktop session's `PATH`. The launcher, desktop entry and scalable icon install under `bin`, `share/applications` and `share/icons/hicolor/scalable/apps` respectively. No per-user installation is needed to build either portable package.

A normal game import in a current source build registers **Boarder Zone Native** for the current user. See [Starting from the Applications menu](import.md#starting-from-the-applications-menu) for the installation paths, updating a shortcut and opting out with `--portable`.

## Linux preview download

The [v0.5.0 Linux test preview](https://github.com/sergen213/boarderzone-native/releases/tag/v0.5.0) requires an **x86-64-v3** CPU and current Arch Linux or CachyOS system libraries, including `libcrypto.so.4`. Both the AppImage and the portable archive use your system libraries; the local packaging recipe below builds a different AppImage with bundled dependencies. Install `qt6-base qt6-wayland qt6-svg libxcb libxkbcommon ttf-dejavu sdl3 libarchive unshield openssl ca-certificates vulkan-icd-loader` and a suitable graphics driver.

Download either package and `SHA256SUMS` to the same folder, then run `sha256sum --check --ignore-missing SHA256SUMS`. To use the AppImage, mark it executable and run it:

```sh
chmod +x BoarderZone-Native-0.5.0-x86_64.AppImage
./BoarderZone-Native-0.5.0-x86_64.AppImage
```

If FUSE is unavailable or you prefer the portable archive:

```sh
tar --zstd -xf BoarderZone-Native-0.5.0-x86_64.tar.zst
./BoarderZone-Native-0.5.0-x86_64/AppRun
```

Supply your own media in the importer. A normal import adds an Applications menu shortcut. It uses an installed copy of the AppImage or the extracted archive's own `AppRun`; you can remove the AppImage download but must keep the extracted folder in place. To update the shortcut from the new build without copying your game again, use **Game data → Storage → Install application shortcut**.

For the optional artwork, open **Game data** and click **Download art pack** beside **Storage** to install and enable it. For offline installation, transfer `BoarderZone-Native-Art-2.tar` separately and select it with **Game data → Storage → Choose art pack…**. Do not unpack the art archive. See [Art Pack 2](rendering.md#enhanced-art-pack) for graphics settings and limits.

The archive does not turn on portable storage by itself. Add `--portable` to either launch command each time to skip shortcut installation and keep data, settings and cache in `BoarderZoneData` beside the AppImage or `AppRun`. For an older extracted archive, back up any `usr/bin/BoarderZoneData` and move it beside `AppRun` before launching; the application does not move or merge it. See [import and storage](import.md).

On other systems, use the matching source archive and build locally instead of replacing system libraries.

## Offline packaging on Arch Linux

For a package intended for several distributions, build on the oldest compatible userland you plan to support. Running the packager on a newer machine does not lower the ABI of an existing executable. Build the game and package its dependencies in the **same** environment. Arch is one option; a Debian 13 build can also use the commands below with these additional packages:

```sh
sudo apt install qt6-svg-plugins qt6-xdgdesktopportal-platformtheme desktop-file-utils \
  librsvg2-bin squashfs-tools tar zstd
```

Use either the combined Qt Wayland platform or the split generic and EGL plugins provided by that build's Qt. Check the `GLIBC_`, `GLIBCXX_` and declared x86 CPU requirements in `RELEASE-NOTES.txt` before copying a build to another machine. A missing CPU declaration does not guarantee baseline compatibility. The list of direct system dependencies includes optional plugins but not libraries they open at runtime or graphics drivers. The AppImage runtime is listed separately and is not required for the archive. Rebuild for an older baseline rather than replacing system libraries.

**Running the Debian-built package:** use a desktop system with X11 or Wayland, OpenGL, fonts, ALSA and PipeWire client libraries. The package is not a self-contained operating system. For minimal Debian or Ubuntu installations, see also the [ZIP converter requirement](import.md#what-to-select). Debian 13 and Ubuntu 26.04 could not load the earlier Arch build; the [compatibility checks](progress.md#release-gate-audit) apply only to the tested binaries.


Provision the build machine with trusted local copies of `linuxdeploy` and `appimagetool` on `PATH` (the Arch package names used here are `linuxdeploy-appimage` and `appimagetool-bin`, not official repository packages). The script does not fetch them or the runtime. By default it takes the Type 2 runtime from the local `linuxdeploy` AppImage and clears that tool's digest, signatures and update address in the staged copy only. For a standalone `linuxdeploy` binary, set `APPIMAGETOOL_RUNTIME_FILE` to an unpopulated, matching local Type 2 runtime file. Do not point it at a complete AppImage.

Use a clean Release build and the matching system `qmake6`. The package includes Qt's X11 (`xcb`), Wayland and offscreen platforms, input, shell, image and SVG plugins and their library dependencies. No `linuxdeploy-plugin-qt` is required. The packager accepts only the launcher, licenses, attribution, desktop entry and icon from CMake. It never copies the source tree, game directories or a pre-existing AppDir. The packager checks the deployed files, loader paths and symlinks, then uses `unsquashfs` to compare the AppImage contents with the archive payload before replacing any output. The raster icon comes from the project's SVG. These checks do not establish license clearance.

```sh
packaging/build-appimage.sh build
(cd dist && sha256sum --check SHA256SUMS)
```

`dist/` receives `BoarderZone-Native-<version>-<arch>.AppImage`, `BoarderZone-Native-<version>-<arch>.tar.zst`, `RELEASE-NOTES.txt` and `SHA256SUMS`. Each checksum list covers that invocation, not earlier versions. Run the executable AppImage or extract the archive and open its `AppRun`. Use the archive if FUSE mounting is unavailable. Both retain the host's system ABI and rely on compatible system libraries, fonts and graphics drivers. A build on a new Arch system is not a compatibility guarantee for older distributions or CPUs.

For repeat builds use identical source, toolchain, library packages, runtime and target architecture. Set `SOURCE_DATE_EPOCH` to the same Unix timestamp before configuring and packaging (e.g. `export SOURCE_DATE_EPOCH=$(git show -s --format=%ct HEAD)` in a checkout). Packaging defaults to zero for source trees without a timestamp. Compare both SHA-256 lists from separate clean builds before claiming byte-for-byte reproducibility. Rolling Arch mirrors are not a pinned build environment.

## CI and release checks

[Native Linux CI](../.github/workflows/ci.yml) compiles and tests Debug and Release on pushes and pull requests in Arch containers. Debug runs Clang static analysis; Release checks shell scripts, the installed launcher, desktop metadata and icon. The tests use no original game data. The mouse test uses a private X11 display and checks actual button presses and releases. To include it locally, install Xvfb and the `xcb-xtest` development files before configuring.

To create artifacts, manually dispatch **Native Linux** from the default branch with **package** enabled. This requires a dedicated, disposable Arch Linux runner labelled `self-hosted`, `linux`, `boarderzone-packaging`, with the dependencies above, Git and both packaging tools. Restrict runner access to trusted workflows; do not give it private game files, credentials or a persistent developer workspace. The job rebuilds and tests, packages and checks the hashes, then stores workflow artifacts for seven days. It does not execute the packages, sign, tag, push or publish releases. After downloading a workflow artifact, restore the AppImage's executable bit if needed.

In either package, `usr/share/licenses/boarderzone-native/BUNDLED.tsv` records the bundled libraries and plugins, their build IDs and available package and notice evidence. Keep it with the adjacent notice files. An offline build without the distribution package database may leave ownership or notices unresolved. The AppImage runtime needs separate review. The report does not supply corresponding source or establish permission to redistribute.

For an unpacked build root without a package database, `BOARDERZONE_NOTICE_INDEX` can point to an **absolute** path to a trusted inventory from the exact verified package archives. This replaces the installed file lists. Use one tab-separated row per file, no header: package name, version, lowercase SHA-256 of the unmodified file, absolute path. Include the real `/usr/lib/` files behind symlinks and each `/usr/share/doc/PACKAGE/copyright`. For a shared documentation directory, include a package's own copyright path with the resolved text's hash only after verifying ownership and versions of both the link and its target. Packaging checks the files against those hashes and the deployed ELF build IDs. It cannot authenticate the inventory.

Before distribution, review the archive contents, dependency licenses and corresponding source obligations. Check the packaged launcher on both Wayland and X11 with a fresh user profile. Verify a real import from your own media, close the launcher and reopen it without the source attached. For a command-line check set `IMAGE` to the exact AppImage path and `SOURCE` to the original source path:

```sh
work=$(mktemp -d)
"$IMAGE" --help
"$IMAGE" --game-dir "$work/game" --import "$SOURCE"
"$IMAGE" --game-dir "$work/game" --self-test-json
```

If mounting is blocked, use `APPIMAGE_EXTRACT_AND_RUN=1` for these checks. This does not verify desktop mounting or interactive input. Keep imports, captures and reports outside release artifacts.
