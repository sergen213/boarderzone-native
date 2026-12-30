# Inspecting textures, sounds and character data

Pass a single file from your own installation. The extension is case-insensitive; the path on disk must use the actual spelling. For example, with `GAME` set to the game directory:

```sh
build/boarderzone-native --inspect "$GAME/Data/Boards/Board_1/hires/256/Rossignol_Stylus162.tga"
build/boarderzone-native --inspect "$GAME/Data/Main_Menu/Sounds/Focus.au"
build/boarderzone-native --inspect "$GAME/Data/Characters/Bone_Player_1/fall_roll.skl"
build/boarderzone-native --inspect "$GAME/Data/Characters/Vincent/vincent_lod.skn"
```

The inspector returns JSON, not a playable clip or rendered image. The texture, sample and character readers reject files over 16 MiB. TGA images are limited to 16,777,216 pixels, character tables to 512 bones or parts, and character resource names to 255 printable ASCII characters. Counts for TGA and AU below describe the **Boarder Zone** installation, not every release or mod.

## Other textures, sounds and movies

- **JPEG:** `--inspect` reads the outer 8-bit baseline, extended sequential or progressive Huffman frame, skips embedded thumbnails and follows scan boundaries to the end marker. It reports width, height, component count (1, 3 or 4) and `pitch_bytes`, the tightly packed decoded row size before conversion to a display texture. It does not decompress the scan data.
- **WAVE:** the three supplied samples are PCM, with an unextended format chunk and a single data chunk. The reader checks the rate, channel count, alignment and complete frames. The mono whistle ends on an odd byte without padding.
- **HMS:** the inspector walks the 185-byte `HMGM` header, three planes per frame, block masks, group sizes and the end marker. It reports file timings without decoding the payload. [Menu playback](#menu-movies) also decompresses the images.
- **AVI:** the European disc intro uses IV50 video and stereo MS ADPCM audio. The inspector checks stream headers, packet boundaries, index offsets, lengths and timing for this layout. It is not a general-purpose AVI decoder.

### Opening movie

**Tools → Original game menus** and `--menu` play `Data/Intro/intro.avi` before starting the menu music. Any new key or mouse button skips it. **Options → Graphics → Display and effects → Accessibility → Opening movie** controls future launches. **Use game setting** respects `play_intro` in `Saved_Data/intro_cfg.txt` (default on) and skips the movie when reducing motion or when no movie is installed. **Play** overrides both preferences and reports a missing file. **Skip** goes straight to the menu. Screen captures and direct event launches never play the intro.

Install `ffmpeg` on PATH with Indeo 5 and MS ADPCM decoding. Playback uses the music volume and selected output. Muting music plays the picture alone. A playback failure displays an error in the menu. The native window fits the picture without stretching, rather than switching the display mode.

Zword shows both regional game executables waiting for Display_Config at `401285`. In the supplied utilities, Display_Config initializes and reads the checkbox at `402307` and `40246c`, then launches Intro_Video if checked at `403225`. Intro_Video searches for the movie on disc (`40101f`), requests full-screen MCI playback (`4012b6`) and polls for input (`40132b`). The native player uses the imported file. Windows audio levels and scaling have not been measured.

### Menu movies

The menu player also handles solid 8×8 tiles (MONO) and six-bit differences (6BD). A difference wraps within the six-bit range rather than clipping at black or white. The supplied movie comparisons cover the scalar color conversion, not every Windows processor path.

Zword traced the US `hmsDecod.dll` reader (`10001aa0`), group lengths (`10001d70`), MSB-first masks (`10002300`), literal 8×8 tiles (`10002220`) and signed motion vectors (`10002020`). Motion tiles sample the previous plane before any tile is replaced. The three six-bit channels are full-size luma and two quarter-width, quarter-height chroma planes. The comparison target is `getRGBRect` (`100032b0`) with the full image rectangle and pitch in pixels, as requested by `Main_Menu.dll` at `1001c117`.

The HMS stream accumulates the per-frame milliseconds (`100014af`), but the menu steps once per 40 ms without catching up (`1001c080`). With `loop_animation = 0`, the movie holds its last presented picture instead of rewinding. By default it loops. Stopping preserves the picture, and restarting waits for the next 40 ms interval. Its first step converts blank planes. The cursor increments even on rewind, so playback holds the preceding image for two steps and does not present every stored image. The menu looks for `snow.hms` as its disc indicator (`1001f450`) and resolves names from the HX mesh (`100222b0`). The six authored movie planes are 1024×768 with a small UV inset, behind the controls.

For each original animation, `test_movie_data FILE.hms FRAMES.rgb565 MENU.rgb565` accepts two private, headerless little-endian RGB565 references. The first contains every image, the second two menu cycles plus four steps starting at the first timer tick. No original media or Windows libraries are bundled.

## TGA textures and maps

The inspector and texture loader accept `.tga`, `.icb`, `.vda` and `.vst` regardless of case. In addition to the installed formats below, they read raw and RLE 8-bit grayscale and 16-bit RGB555 textures. Grayscale is opaque. With one declared attribute bit, the high bit of a 16-bit pixel selects transparent or opaque; otherwise it is ignored. The terrain height-map reader has separate format limits.

Of 2,368 files, 768 use an 8-bit index into a 24-bit BGR palette (types 1 and 9). The other 1,600 use 24-bit BGR or 32-bit BGRA (types 2 and 10), including 12 zero-area records. Types 9 and 10 use run-length encoding. The inspector checks the image ID, palette indices, packet lengths, decoded pixel count and trailer. It accepts files without a footer, with a Truevision footer alone, or with a 495-byte extension immediately before that footer. The extension's size field is 494 in three files and 495 in three. Developer areas and interleaving are not supported.

`top_left_rgba` and `bottom_right_rgba` are samples in display order after applying the origin flags. `alpha_range` covers all pixels. The fourth byte is retained for BGRA; palette and BGR pixels are reported opaque. These values do not establish the game's material color keys or blending rules. The twelve `Illegal_Map.tga` records contain a 0×0 header and a `cubeConv` ID, not pixels. ID-only zero-area true-color records report `empty: true` with no invented colors.

## AU sounds

All 337 AU files examined are `.snd` with big-endian header fields, encoding 1 (G.711 μ-law) at 22,050 Hz. There are 333 mono and four stereo files. `Data/Main_Menu/Sounds/Sound_Config.txt` associates the focus, press and key-press actions with individual AU files. `Data/snd` includes the announcer, rider voices, board sounds and other effects.

The inspector decodes the sample bytes to signed linear PCM and reports their extrema as `pcm16_range`. `frames` counts complete sample frames, not individual channel samples. `duration_seconds` is the frame count divided by the header rate, not a measurement of in-game playback.

- Five files have a 24-byte header and exactly the declared data size.
- The other 332 have a 29-byte header (`none` plus NUL) and one more byte than declared. For mono, the declared payload is decoded and the extra byte reported as `trailing_bytes`. All four stereo files declare an odd byte count. The extra byte completes the last stereo frame and is included in `decoded_bytes`, the number of **encoded input bytes consumed**. The inspector never pads an incomplete frame.

[Playback and loops](sound.md) use only whole frames within the declared size. For example, `snow_crunch.au` declares 24,029 bytes but contains 24,030 bytes of audio. The inspector reports 12,015 stereo frames; playback stops or loops after 12,014.

See [ADP music](music.md) for separate decoding and playback. WAV, movies, looping, gain, event timing and AU device playback are outside this inspector.

## SKL skeleton tracks

Skeleton parents, skin weights and animation tracks match bone names without regard to ASCII case. The first matching bone in hierarchy order wins, even if a later name matches the case exactly. This does not change file or skin-part names.

The 182 clips under `Data/Characters/Bone_Player*` use `BONE` plus NUL, a little-endian 32-bit bone count and a binary32 duration. Each track begins with `SIGN` plus NUL, two NUL-terminated names (bone and parent), a 32-bit key count and a 32-bit root flag. A key is seven little-endian binary32 values: time and six transform components. Two consecutive `SIGN` markers terminate the file. Counts are 34, 38 or 76 bones in this set. The 76-bone `stance_change.skl` contains two roots. A root's parent is an external name, not necessarily `Scene Root`.

The inspector checks parent order, unique names, finite values and a shared, increasing time sequence starting at zero. `bones` reports each parent and `first_transform` in stored order. The observed spacing is 0.04 time units. `duration` and `last_key_time` are separate because some headers end between the last two samples. The transform axis convention, interpolation, events, playback clock and attachment behavior are not established by these records.

## SKN skin weights

The 19 files use `SKIN` plus NUL, a part count, a bone count, and an indexed table of NUL-terminated bone names. Each part starts with `SIGN` plus NUL, a name and an influence count. Each 24-byte influence contains a bone index, three coordinate values, a weight and a vertex index. Indices and counts are little-endian 32-bit integers; coordinates and weights are little-endian binary32. The same double `SIGN` terminator closes the file.

The inspector checks references against the bone table, consecutive vertex groups from zero, finite coordinates, weights in [0, 1] and a weight sum within 0.0001 of one per vertex. `parts` distinguishes vertices from influences. `Data/Characters/plrbnecnf_1.txt` pairs a default skeleton with a helper skin and names its points. `Vincent/plrmshcnf.txt` pairs a skin with an HX mesh and names four levels of detail. A valid standalone SKN does not prove that those indices match a particular mesh or that the rider deforms correctly.
