# Media compatibility and import

**Static evidence, not a playability claim.** Both supplied ZIPs can be inventoried without running Windows code. The ZIP names both say Boarder Zone and English, but the disc contains **Supreme Snowboarding** and four language choices. The installed tree is **Boarder Zone** with English selected. Treat them as distinct builds. The disc also contains an unrelated `CRACK` directory; exclude it entirely. Neither archive establishes pristine retail provenance, a patch number or entitlement. No installer, game, bundled runtime or patch was run.

## Identifying a source

| Input | Observed signature | Import consequence |
|---|---|---|
| `Boarder-Zone_Win_EN_RIP-Version.zip` | `Boarder Zone/` → 5,343 regular files, 2,051 directory entries, 311,100,615 file bytes | Already laid out like an installation. Find `BoarderZ.exe`, `Supreme_Game.dll`, `Data/Levels`, `Data/Main_Menu` and `Supreme/` together. No nested setup. |
| `Boarder-Zone_Win_EN_ISO-Version.zip` | Single `Supreme snowboarding.ISO`, 539,512,832 bytes, ISO 9660 + Joliet, label `Supreme` | Open the nested image as data, no mount or autorun. 28 regular files; two sources of game content: `Setup.exe` **and** loose `data/` files. |
| Extracted disc / selected `Setup.exe` | Housemarque Installer 1.0.0.1, PE32, **MFS3**, 356,877,316 bytes | Look beside setup for `data/Supreme.exe`, language, music, movies. Setup alone lacks the main executable and disc media. Ask for that disc/folder, not another Windows installer. |
| Already installed Supreme tree | Expected from `english.lng`: `Supreme.exe` at the root, `Saved_Data/language.txt` beneath it | Detect by companion data and module hashes, not the name alone. A Windows installation may only have selected texture groups. Not tested against a post-install tree. |

Search within the selected directory, archive, Wine `drive_c` or Proton `pfx/drive_c`; offer each distinct candidate separately. The installer suggests `C:\Games\Supreme`, not necessarily Program Files. Do not merge trees just because both include `Supreme/`. No demo, official update, Limited/Enhanced Edition, standalone CAB, multi-disc, BIN/CUE or GOG package was validated here. Unknown hashes mean *unidentified/modified*, not necessarily broken.

## Disc extraction findings

- The supplied image is 263,434 sectors of 2,048 bytes. In the primary and supplementary volume descriptors (LBAs 16 and 17), volume sequence number bytes at descriptor offset 124 are `01 00 00 00`: little-endian 1, big-endian 0. `bsdtar` 3.8.11 listed zero entries; 7-Zip 26.06 reported `Incorrect big-endian headers` and exit 2 **but wrote files**. Never interpret partial output or a zero-entry listing as success.
- For this fingerprint, the Joliet `%/@` root is at LBA 433. Independent traversal checked both byte orders of directory-record extents and lengths, and image bounds. SHA-256 of all 20 selected 7-Zip outputs matched their raw extents, including `Setup.exe` at LBA 89077 and `data/Supreme.exe` at LBA 24. Use a bounded reader with an explicit diagnostic for that descriptor discrepancy; do not silently ignore other errors, rewrite the source or hardcode file locations for other images. See [ECMA-119](https://ecma-international.org/publications-and-standards/standards/ecma-119/).
- No external InstallShield CAB/HDR set was present. 7-Zip 26.06 did not recognize setup as an archive; `innoextract -i` also failed. Identify this package by structure, not the `.exe` suffix. Keep [InstallShield](https://github.com/twogood/unshield), [Microsoft CAB](https://www.cabextract.org.uk/) and [Inno Setup](https://constexpr.org/innoextract/) detection separate.

### MFS3 layout verified on this setup only

Offsets below are bytes. All integers are little-endian. Let `E` be the file length. The final 32 bytes contain 16 zero bytes, then the following fields:

| Location | Observed value | Interpretation |
|---|---|---|
| `E−16` | 6,381 | record count |
| `E−12` | −8,754,732 (signed) | directory displacement from **`E−32`** |
| `E−8` | 0 | unknown |
| `E−4` | ASCII `MFS3` | signature |

Directory base `D = E−32−8,754,732 = 0x14bfedb8`. Exactly 6,381 records × 1,372 bytes end at `E−32`. For each record:

| Relative offset | Meaning |
|---|---|
| `+0` | NUL-terminated `Sub3\…` path; all observed names ASCII, longest 94 bytes. Stop at the **first** NUL; stale text can follow it. Bound the search before metadata at `+1288`. Strip the single `Sub3\` component. |
| `+1296` | 32-bit group word. 11 records with 0 (installer scripts, runtimes, uninstaller), 3,765 with 4; remaining 2,605 have texture selection bits. |
| `+1300` | signed 32-bit displacement from **`D`**, not the current record or EOF |
| `+1304` | 32-bit payload length in bytes |

The 6,381 raw slices are contiguous in record order from `0x6e000` to `D` exclusive (347,671,992 bytes), with no case-folded duplicate filenames. All were extracted and hashed. Validate count × stride, offsets, lengths, overlap and path safety **before** writing. These are measured invariants for this build, not a general specification for other MFS versions.

All 2,605 texture records match `0x5` plus one resolution bit (`0x200` lores, `0x400` hires, `0x800` medres, `0x1000` vlores) and one colour bit (`0x2000` 24bit, `0x8000` 256). Preserve all available variants. Do not infer which groups the original installer selected by default.

### Joining the two sources

1. Keep game resources from MFS3 relative to the stripped root. `INSTALLER.LNG` identifies English, Suomi, Deutsch and Francais. Use the `.lng` files as evidence only; never execute their commands or create shortcuts, system DLLs or uninstallers.
2. The scripts reference loose `data/Supreme.exe` → root `Supreme.exe` and `data/{English,Finnish,French,German}/language.txt` → `Saved_Data/language.txt`. Trim CR/LF when detecting language; French has no newline. Preserve existing user selection. The RIP's English file matches the disc's English bytes.
3. Make loose `data/MUSIC/*.adp`, `data/Anims/*.hms` and `data/Intro/intro.avi` available under the matching `Data/` hierarchy for offline use. This is a proposed native mapping, **not** evidence that setup copies all CD media. Merge directory case (`Data/INTRO` vs `data/Intro`) but keep `Data/MainMenu` and `Data/Main_Menu` distinct. Exclude autorun, Chatnplay, DirectX installers, third-party patches and extraneous binaries from game resources.
4. Both packages contain `Data/MUSIC/menu.adp` and identical `music_config.txt`. All nine referenced tracks (`booty`, `check`, `fast`, `grind`, `hell`, `imontv`, `mynd`, `reality`, `technik`) are loose `.adp` files on disc and **absent from the RIP**. The RIP also lacks `gold.hms`, `pokaal.hms`, `silver.hms`, `snow.hms` and `intro.avi` (640×480, 25 fps, Indeo 5, stereo ADPCM 22,050 Hz). Both have `error.hms`. Report missing optional media explicitly; do not mistake menu music for a full soundtrack.

## Edition differences

Comparison uses ASCII case-insensitive relative paths, all 6,381 MFS3 entries including installer extras, plus 16 loose files (English mapping above, executable, nine tracks, four HMS movies and AVI). This **6,397-file comparison set is not an install requirement**. Against the 5,343-file RIP: **5,288 identical, 47 different at matching paths, 1,062 disc-only, 8 RIP-only**.

- The 47 differences include 14 root binaries, 12 loading screens, six English character descriptions, credits, an announcer sample, Forest Easy high times and 12 level files. Those include Alpine Easy AI summary, four race replays across Alpine/Forest, two Forest railroad tunnel material lists, and Village Hard `land_materials.txt` plus `material_map.bin`, `.bin1`, `.bin2`. Do not mix simulation inputs, saves or replay baselines between builds without checking their hashes.
- Disc-only includes 433 level object files, 416 font files, 93 `Data/MainMenu` files, 28 `Data/Main_Menu` files, 23 `Data/Intro` files and 14 `Supreme` files. RIP-only: `BoarderZ.exe`, `HMGEHLOG.TXT`, `Instrucciones.txt`, Alpine Medium Day `shadow.qua.bin`, three Forest railroad tunnel `snow00.tga` variants and a duplicate of root `srVP_KNI.dll` under `Data/snd/announcer/`. Never discover plugins recursively from asset directories.
- Both have `Data/{Levels,Characters,Boards,Objects,GENERAL,Fonts,HUD,SNOW_EFFECT,Main_Menu,snd}`, `Supreme/{game,Main_Menu}`, `Editor_Data`, `Menu_Editor_Data`, `testdata`, `images` and `Saved_Data`. MFS3 includes 3,270 TGA, 350 HX, 337 AU, 229 DAT, 96 BIN and three WAV files. Both have 76 files under level `Replays` directories and nine seeded high-time files. Do not classify shipped track replays as user saves. Network menu definitions under `Supreme/Main_Menu/Main_Menu/` and Winsock imports do not prove online service availability.
- `Data/{Low,Medium,High,Very_High}_Config.txt` are identical across builds. Neither source has `rd_config.txt` or `Data/Detail_Config.txt`, despite references in the binaries; do not require these as import markers. Preserve existing control, graphics, language and save files separately from read-only originals.

## Windows build signatures and dependencies

Both game entry points are PE32 x86. No readable `FileVersion` string was found in either. PE timestamps are build clues, not retail release dates: `Supreme.exe` 1999-10-24 (818,523 bytes), `BoarderZ.exe` 1999-12-16 (565,313 bytes); `Supreme_Game.dll` 1999-10-27 vs 1999-11-10, both **2,052,156 bytes**. Size alone cannot identify the build. Both `Display_Config.exe` resources say 1.0.0.1 despite differing hashes. The identical `sr.dll` reports SurRender3D Runtime Library **1.42.2.5**, not a game version.

- Both entry points directly import `Main_Menu`, `Supreme_Game`, `Supreme_Server`, `HMG_3DE`, `HMG_Cetsup`, `HMG_Cetsup_DI`, `HMG_Cetsup_Win32`, `HMG_Grandma`, `HMG_HTL_2`, `HMG_Kernel`, `HMG_Legacy`, `HMG_Sound`, `HMG_Tenor` and `HMG_Tenor_WSA` DLLs, plus `ADVAPI32`, `KERNEL32`, `USER32`, `WS2_32`, `MSVCP60` and `MSVCRT`.
- Across game modules and utilities, additional external PE imports include `COMDLG32`, `DINPUT`, `GDI32`, `GLIDE3X`, `MFC42`, `MSVFW32`, `OPENGL32`, `SHELL32`, `VERSION`, `WINMM` and `WSOCK32`. `HMG_Sound` contains `dsound.dll`; the DirectX 6/7 display drivers contain `ddraw.dll` strings. These are not all unconditional startup requirements. The disc packages MFC42, MSVCP60, MSVCRT, WS2_32 and WS2HELP separately from the 42 shared game DLL names. Do not install these into the host.

### SHA-256 reference

| Object | SHA-256 |
|---|---|
| ISO ZIP | `c2165724575ae57be1e38ef51e07af8f14d58200525b3119ffd21952b9b27069` |
| RIP ZIP | `af120306a38433ba7c989bd02f764fde979b6fe56dd21ac6495f0398315565f1` |
| ISO | `ac7fd32a43ff1d7b03753e94ca3b34be956adea254c8f91bc2514f5fc2f5e0d5` |
| Setup.exe | `87f8903892bffde35932971ed04e76db1005c4021486887744cdf9fda106cd8e` |
| Supreme.exe | `07fdae0d5e21073be9bb44c3ede157b7365dede8e2c475f4dc41cd351b446074` |
| BoarderZ.exe | `b1e4fff8a9095b921c8e41ea3976026ca6e2cb4137868b3464a6fbd1b730fc7d` |
| sr.dll (both) | `7eb24cee148a9cc04e97d7d39027c46ad595f33d542e660560241721a04a15df` |
| Supreme_Game.dll (disc) | `3ad6128dcf8f258d0ebc1ba4e1579b8cb5c1cf4a217715756517cf986c44a6f3` |
| Supreme_Game.dll (RIP) | `aa8ad500f5eb12f3b1eeca33a6c103ddfe16cacf7ad4a64bba190312ec278c9e` |
| Main_Menu.dll (disc) | `2844a8724c0e61256d7ce6c1e86c742aa21c7d6567dddde9d93c035e18875c5e` |
| Main_Menu.dll (RIP) | `3c27edb108c210db5b632ab8acc0aae795b223dd33885c89abc39690820af6ae` |
| Supreme_Server.dll (disc) | `5d7776b8990e3182cd34a6bcb63fd6961a101dd73c23ce609c4cd8bb16a03079` |
| Supreme_Server.dll (RIP) | `b2370e4e5ffc42aa776b9e7d8e93f58f97e3b1483dfc31adf269b5beaeed6447` |

Whole-inventory check: for every regular file form `lowercase SHA-256 hex` + two spaces + case-preserved relative path with `/` separators + LF. Sort entire lines bytewise, concatenate and SHA-256. Exclude the RIP wrapper directory and MFS3 `Sub3/` prefix; use Joliet names for the ISO.

| Inventory | SHA-256 of sorted manifest |
|---|---|
| RIP | `05dd407a4bf87b3815e23b97148b72a9551c84858fed3ac22c52edbc5ce05743` |
| MFS3 | `43aea2d163adcc987a25695549e886b85925e5da59eaab83b4feef4885791157` |
| ISO, all 28 files | `ae382a7561d1a337cb31d0537851f87306118335ff129d7accf7b930c5ab7224` |

## Data reader choices

The supplied image is readable as Joliet level 1 with `iso-info` from [libcdio](https://www.gnu.org/software/libcdio/). [libisofs](https://dev.lovelyhq.com/libburnia/web/wiki/Libisofs) also handles ISO filesystems. The native importer uses bounded reads of ISO directory records so an embedded installer and its resources can refer to slices of the same image; neither a drive nor filesystem mounting is needed. BIN/CUE adds a data-track boundary before this reader. Generic ISO readers and 7-Zip do not replace the embedded MFS3 reader.

ZIP, 7z and Microsoft CAB use libarchive; InstallShield uses libunshield. `cabextract -t` independently checks a Microsoft cabinet, not the InstallShield format. The optional Inno reader uses innoextract under bubblewrap, never the setup program. Successful tests with repacked media or synthetic installers do not establish that any of these alternative retail releases existed.

## Configuration locations

The US frontend references `rd_config.txt` at `0x401220` and `0x451db0`; Supreme_Game references `Data/Detail_Config.txt` at `0x100cc230` and `0x100daa20`. The four shipped detail presets are present even when those two files are absent. The sound settings actually supplied are **`Data/Main_Menu/Sounds/Sound_Config.txt`**, not `Data/Sound_Config.txt`. The US Main_Menu loads this path at `0x10036a56` and opens it at `0x10037920`. It pairs the focus, press and key-press samples with volumes. It is not a general mixer configuration.

Network Race menu pages under `Supreme/Main_Menu/Main_Menu` include server selection, game selection, equipment and waiting. The US Supreme_Server module references connection-port handling at `0x100093d0`. These static observations do not establish a working connection or a compatible network protocol. See [network evidence](research.md#network-race).

## Acceptance and repair policy (proposed)

Inspect without side effects. Bound nesting depth, member counts, decoded sizes and total storage. Reject absolute, drive, UNC, parent, link, special-file and conflicting case-folded paths after decoding both separator styles; preserve original spelling, spaces and non-ASCII names. Never execute media. Stage under a fresh private destination, verify each file, record source/build, selected language, omissions and digests, then publish atomically. Cancellation or error must leave the prior installation and source unchanged. Keep installations under `~/.local/share/boarderzone-native/` or the chosen portable/custom root, settings under `~/.config/boarderzone-native/`, and disposable data under `~/.cache/boarderzone-native/`. Repair only matching original content; prompt separately for user saves, mods and conflicting editions. Keep inspection, reimport and repair available after first launch.
