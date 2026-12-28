# Importing an original game

Choose a game folder or package in the launcher, or drop it there. The destination is a **new game folder**, not the folder containing your original files. The default is `$XDG_DATA_HOME/boarderzone-native/game` (normally `~/.local/share/boarderzone-native/game`). A custom destination may be on another drive. The destination filesystem must support atomic Linux directory renames.

Use **Storage → Install or migrate to another drive** to pick a parent directory. The new destination is `BoarderZone/game` inside it. With a game already open, that game becomes the proposed source. Click **Import** to copy it; the old folder stays in place. **Open existing game folder** selects an existing installation without copying it. The launcher remembers a successfully opened complete folder. An explicit `--game-dir` overrides the saved choice; CLI tools use the XDG default unless given `--game-dir`.

With `--portable`, the application uses the `BoarderZoneData` directory beside the executable or AppImage for XDG data, configuration and cache. Keep it next to the application, on a writable filesystem, and start with `--portable` each time. Leave **Storage** at its default to keep the game on that drive.

## What to select

- **Installed game:** choose the folder containing `Data`, its parent, or a Wine or Proton prefix. If several installations are found, choose the specific game folder. An already imported folder also works as a migration source.
- **Archive:** choose a ZIP or 7z containing the game or a single game package. The supplied ZIP containing an ISO can be selected directly. There is no need to mount the disc or run the installer.
- **Supreme Snowboarding disc:** choose the ISO, extracted disc folder or its `Setup.exe`. Keep the adjacent `data` folder: it supplies the language selection and the disc's standalone music and movies. The importer reads the Housemarque MFS3 resources, including the different texture sets. **Auto language** selects English on first import and keeps the current selection on reimport. Select English, Finnish, French or German explicitly to copy that disc language file instead (`--disc-language French` with `--import` on the CLI). This does not translate the native launcher. For installed games leave the picker on Automatic.
- **BIN/CUE:** choose the CUE sheet with its sibling BIN files. You can choose the data BIN directly if its CUE has the same stem. The reader accepts one ISO data track in MODE1/2048, MODE1/2352 or MODE2/2352 Form 1. It skips audio tracks. The game soundtrack is on the original disc as ADP files, not supplied by the RIP.
- **Companion media:** select a directory or archive containing sibling ISO or CUE images. Only one can supply `Setup.exe`. The others can add loose ADP music, HMS animations and the AVI intro, not replace existing files or combine separate games. No split retail release is confirmed.
- **Offline Inno Setup packages:** choose the installer `.exe` itself. Keep all numbered `-1.bin`, `-2.bin`, … parts alongside. This optional reader needs the host's `innoextract` and `bubblewrap` with descriptor mounts and user namespaces enabled. The Linux extractor runs in isolation without network access. A compatible GOG/Inno package must contain installed game paths and require no secondary external unpacker. There is no confirmed GOG edition of this game.
- **Cabinets:** select a Microsoft CAB with installed game paths, or `data1.cab` from an InstallShield package with its `.hdr` and numbered cabinets alongside it. `Setup.exe` alongside those cabinets selects the cabinet reader. Only packages retaining a recognizable game hierarchy can be used. These are separate formats from the supplied Housemarque disc; no InstallShield game release is confirmed.

Windows setup programs are never executed. If a package needs installer scripts, passwords, extra RAR archives or a different disc layout, choose an installed copy instead. The launcher identifies [known data revisions](compatibility.md) by matching the menu credits and Village Hard terrain materials. A match identifies these two files, not the version of every asset or the Windows program. Changed or unknown pairs show **Unverified**.

ZIP filenames may require the CP437 character converter even in a UTF-8 session. If the importer reports `Cannot handle CP437`, install `libc-gconv-modules-extra` on Ubuntu 26.04 or Debian testing. Debian 13 supplies this converter with `libc6`. Minimal installations also need the `C.UTF-8` locale from `libc-bin`.

## Inspect without installing

`--inspect-archive SOURCE` lists the edition, selected language, resource count, relative paths and sizes the importer would select. It accepts the same sources and `--disc-language` as import. It uses private temporary space for unpacking, never publishes a game or merges existing saves, and omits programs and unrelated files. This is a selection report, not validation of every resource. After import, use **Verify** or `--verify-assets` for content checks and `--inventory` for file hashes.

## Safety, cancellation and reimport

Files are copied to private staging next to the destination. The importer accepts game resource and save formats under the game's data directories, not arbitrary files in a prefix. It ignores filesystem links inside source folders, refuses links in the selected path or archive, rejects unsafe names and conflicting case-insensitive resources, and excludes Windows programs, libraries, shortcuts and the disc's `CRACK` folder. It does not run or patch the original game. Keep the source in place until the operation finishes. Nested packages require extra temporary space; decoded and copied data together are limited to 8 GiB per operation.

Cancellation and verification failures leave the previous installation in place. The importer checks the staged game before publishing it. A missing roster, course, referenced asset or unreadable mesh can prevent installation. Select the complete source and try again. A folder not created by the importer is never replaced, even if empty. Choose a new destination instead.

To repair or reimport, select a complete source again. An identical verified installation is left alone. Existing recognized files in `Saved_Data` and `Mods` take precedence except when explicitly changing disc language. Mod resources are copied, not automatically enabled. Other local modifications are not merged. The old tree, including those changes, is kept under `<destination>.previous.XXXXXX/game` next to the new installation. Check your saves and modifications before removing a backup. The new copy no longer needs the source archive or disc.

## Native interface

`boarder::import_game(source, destination, progress, disc_language)` in `installation.hpp` is synchronous. Omit the last argument for automatic selection. The caller runs it on a worker thread. `progress(message, bytes)` receives a phase and cumulative bytes unpacked or copied, not a percentage or the final installation size. The message is valid for the call only. Return `false` to cancel at the next checkpoint, including the last checkpoint before publication, or pass an empty callback. Success returns normally; failures, including cancellation, throw an exception with a diagnostic. Only the optional Inno path uses external helpers.
