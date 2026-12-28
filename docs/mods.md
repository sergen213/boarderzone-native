# Mod profiles

A mod is a folder containing **only** replacement or additional game resources. A profile is a separate UTF-8 JSON file listing those folders in load order. Nothing is installed into the game, backed up, patched or deleted. Use your own assets and only distribute files you have permission to share.

## Preview a profile

1. [Import your game](import.md). Run `build/boarderzone-native --game-dir "$GAME" --mods`, with `GAME` set to the installed game folder.
2. Name the new profile or **Open** an existing `.json` file. **Add** a folder containing `Data` (not `Data` itself), give it a unique ID and enter its version. **Edit** changes the folder or metadata. Check or uncheck entries to enable or disable them. Removing an entry does not delete its files.
3. Use **Move up** and **Move down**. Dependencies have to come first. If several enabled mods supply the same resource, the last one wins. The report lists all providers of each conflicting path in order. Replacing a stock file alone is expected and is not a conflict. **Recheck** after editing external files.
4. **Save** outside the game and all mod folders. Use **Save as** for another combination. Choose a course configuration and weather, then **Preview course**. A normal preview asks to save unsaved changes first. Close the viewer to return to the manager.
5. To restore the original view, select **Safe mode** and preview again, or start the viewer without a profile or overlays. Safe mode checks and previews the base game without changing the saved profile. The manager remembers the course separately for each view, so returning to the profile can restore a mod-only course. There is no persistent global load order.

```sh
viewer=build/boarderzone-native
course=data/levels/village/tracks/easy/resource_config.txt
"$viewer" --game-dir "$GAME" --profile "$HOME/Mods/evening.json" --view-course "$course" --weather night
"$viewer" --game-dir "$GAME" --overlay "$HOME/Mods/snow" --overlay "$HOME/Mods/lamps" --view-course "$course"
"$viewer" --game-dir "$GAME" --safe-mode --profile "$HOME/Mods/evening.json" --view-course "$course"
```

Choose either one `--profile FILE` or one or more `--overlay DIR` arguments. Raw overlays are applied left to right without profile metadata or dependency checks. `--safe-mode` ignores profiles and overlays, even if a specified file is missing or broken. These are read-only viewing options, not changes to the imported game. See [course viewer](rendering.md) for controls and capture options.

### Check a rider mod

The ride diagnostics use the same load order. For example, compare the modified jump to the base game without editing either file:

```sh
player=data/characters/akiko/plrcnf.txt
"$viewer" --game-dir "$GAME" --overlay "$HOME/Mods/rider" --jump-charge "$player" 10
"$viewer" --game-dir "$GAME" --overlay "$HOME/Mods/rider" --safe-mode --jump-charge "$player" 10
```

`--ride-forces`, `--ride-controls`, `--start-body`, `--board-contact`, `--race-timing`, `--verify-motion` and `--verify-ride` also accept profiles and overlays. A modified rider can diverge from a stock motion trace. Compare against the same data or use safe mode. See [partial rider settings](physics.md#partial-rider-settings).

## Resource layout

For example, a profile and two directories might look like this. Filenames below illustrate the structure, not a complete course or a set of bundled assets.

```text
Mods/
  evening.json
  snow/
    Data/Levels/Village/Tracks/Easy/Night/Level_Data.txt
  lamps/
    data/levels/village/tracks/easy/night/level_data.txt
```

The second file replaces the first **in full**. There is no field merge, deletion marker or basename search across directories. Match the game's relative paths. ASCII letter case and slash direction are normalized for resource lookups; two equivalent filenames inside a single folder are an error. Keep roots separate, not inside one another or the installation. Do not include links, saves, scripts, executables, installers, archives or metadata in the resource folders.

- Track packages use `data/levels/.../resource_config.txt` plus the terrain, material, object and weather files they reference. New configurations appear in the course list. For weather and lighting presets replace the corresponding `day`, `cloudy`, `sunset` or `night` files. See [terrain](terrain.md) and [scenery](scenery.md).
- For characters, boards and objects, match the paths used by their configuration files, including any model, skeleton or material dependencies. For [textures](textures.md), check the exact filename and resolution variants. [Configuration files](formats.md) retain their original format and relative references.
- [Sound data](media.md) and [music](music.md) can be supplied under their original paths. Indexing a file does not mean the course viewer plays it, draws it or supports every original feature. Standalone commands taking a filesystem filename read that file directly.

Allowed top-level directories: `data`, `testdata`, `images`, `editor_data`, `menu_editor_data`, `supreme`. Allowed suffixes: `.tga`, `.jpg`, `.jpeg`, `.txt`, `.hx`, `.au`, `.dat`, `.skl`, `.skn`, `.bin`, `.bin1`, `.bin2`, `.bin3`, `.adp`, `.wav`, `.vue`, `.lst`, `.chs`, `.mat`, `.opt`, `.cnf`, `.phy`, `.avi`, `.hms`. Acceptance into the resource index is not a full file-format or reference check. Keep directories unchanged while a preview runs.

## Profile format 1

```json
{
  "format": 1,
  "name": "Village evening",
  "mods": [
    {
      "id": "snow",
      "directory": "snow",
      "enabled": true,
      "version": "1.10.0"
    },
    {
      "id": "lamps",
      "directory": "lamps",
      "enabled": true,
      "version": "2.0.0",
      "min_native": "0.1.0",
      "dependencies": {"snow": "1.9.0"}
    }
  ]
}
```

`format`, `name` and the ordered `mods` array are required. Each entry requires `id`, `directory`, `enabled` (a boolean) and `version`. Only `min_native` and `dependencies` are optional. Duplicate JSON keys and unknown fields are errors.

- `directory` is a Linux path, either absolute or relative to the profile's folder, **not** the working directory. No shell expansion is performed. The manager writes relative paths for folders below the profile's directory and absolute paths otherwise. Check paths before sharing. A profile can point to directories outside its own folder; review downloaded profiles before opening.
- IDs must be unique even for disabled mods. Use 1–64 lowercase ASCII letters, digits, dots, underscores or hyphens, starting with a letter or digit. Dependencies refer to IDs, not folder names.
- Versions are three nonnegative decimal integers (`major.minor.patch`, each at most 4294967295), without leading zeros or suffixes. Comparison is numeric; `1.10.0` satisfies `1.9.0`. `min_native` is the minimum native program version, default `0.0.0`. `dependencies` maps each required mod ID to its minimum version; enter `snow:1.9.0, trees:2.0.0` in the dialog. No dependency is installed or reordered automatically. Missing, disabled, late, cyclic or too-old dependencies prevent activation. These are author declarations, not automatic compatibility inference.
- Disabled entries retain their metadata but do not need an installed directory, compatible native version or active dependencies. Open a broken profile to edit the directory or disable the offending entry before saving. A profile can contain up to 128 mods and 127 dependencies per mod. The name is limited to 128 UTF-8 bytes, resolved directory paths to 4095 bytes and the whole file to 1 MiB. Do not use control characters.
