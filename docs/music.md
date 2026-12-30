# Listening to the original music

Point the command at an ADP file from your own installation, not at the game directory. For example, with `GAME` set to an imported Supreme Snowboarding disc:

```sh
build/boarderzone-native --inspect "$GAME/data/MUSIC/menu.adp"
build/boarderzone-native --play-music "$GAME/data/MUSIC/check.adp"
```

Use the spelling on disk. The Boarder Zone installation examined here has `Data/MUSIC/menu.adp` but not the nine songs. The imported disc has all ten. No game audio is included with the program.

`--inspect FILE` decodes without an audio device. It reports the sample rate, stereo frame count, duration in seconds, number of blocks, signed 16-bit sample range and the first and last `[left, right]` frames. `--play-music FILE` streams the decoded audio once to the default SDL device, waits for the end and exits. Set `SDL_AUDIO_DRIVER=dummy` to exercise playback silently; this still takes roughly the track's duration. Neither command needs a display.

**Keep the menu filename.** There is no sample rate in the blocks. `menu.adp` (case-insensitive) uses 22,050 Hz; other names use the original song default of 44,100 Hz. Renaming the menu changes playback speed. The standalone player does not read custom rate or volume overrides, apply the game's mix, loop tracks or schedule music against game events. The nine disc entries in `music_config.txt` specify volume 0.3 and do not override rate or stereo. Adjust device volume before playback.

For a configured song, omitted `tracks` and `halfpipe` flags both mean enabled. The default is stereo at 44,100 Hz, volume 0.065, with empty author and track labels. A missing filename keeps its place in the race shuffle but adds no playable browser entry. An explicitly listed `menu.adp` follows its entry; the 22,050 Hz menu convention applies to the unlisted file. The Halfpipe shuffle draws first, then the downhill shuffle. Exact Windows song order has not been verified.

The installed `Data/Sound_Config.txt` can disable race music with `enable_music`. Music defaults to on if the file or setting is absent. Selecting a song while disabled still advances the playlist without opening a stream.

Finishing a ride keeps the course music playing through replay. At the end of a Championship or Exhibition series, menu music fades in during the ceremony and continues when you return to the club or main menu. The ceremony’s entrance sound follows the **Effects** volume separately.

## Choose your own ride music

In **Sounds and music**, use **Choose folder…** to select a directory. **Custom ride music** lists the playable files in filename order (case-sensitive, by UTF-8 bytes). Use **Play** to preview a song, or **Play next song** to listen through the list. The **Music** slider applies to both previews and rides. The other collections still list the installed audio.

For a CD image use **Choose CUE…** instead. Select a `.cue` sheet beside its `.bin` files. The browser shows each audio track by its disc number and duration. A mixed disc with a data track first starts its music at **Track 02**. Missing audio files or invalid ranges reject the selection, leaving your previous choice intact.

The game remembers the folder or sheet for future rides. It does not copy music into the installation or write anything into saves. The selected songs replace both ride playlists, even if the installation has no race songs. Rides shuffle the list and loop the selected song; use the usual song controls to switch. Custom rides do not advance the original playlist positions. Menu music, voices and effects are unchanged. **Restore original music** clears the selection.

Supported files (extensions are case-insensitive):

- **`.adp`** — the game's stereo format described below, up to 16 MiB. The `menu.adp` rate convention still applies.
- **`.wav`** — standard little-endian RIFF/WAVE, **unsigned 8-bit or signed 16-bit PCM**, mono or stereo, 8,000–96,000 Hz, up to 128 MiB. Use one PCM format chunk and one audio data chunk. Floating-point, extensible and compressed WAV, MP3 and other formats are not supported.

Choose a folder with at most 4,096 ADP/WAV entries. Only direct, regular files with printable UTF-8 names are considered; links and subfolders are skipped. Bad headers are skipped at selection. Later ADP blocks are checked during playback. Choosing an empty or invalid folder leaves the previous choice intact. If a saved folder becomes unavailable or has no usable songs, rides use the original soundtrack until the folder is usable again or you change the setting.

### CD audio images

Use an audio-only or mixed-mode **BINARY** sheet with ordinary stereo **AUDIO** tracks (signed little-endian 16-bit PCM at 44,100 Hz). Each track starts at `INDEX 01` and stops at the next track's first index in that BIN or the end of the file. A stored pregap (`INDEX 00`) is not part of either song. Data sectors, synthetic gaps and adjacent tracks do not play when looping. Keep all audio BIN files beside the sheet, not in subfolders or behind links. The reader does not access an optical drive.

The reader accepts up to 100 minutes of BIN data across files containing audio. Four-channel and pre-emphasized tracks are not supported. If you move the image, select the sheet again. Rides use the original soundtrack while a saved sheet or its audio files are unavailable.

The supplied Supreme Snowboarding disc uses loose ADP files, so you do not need a CUE sheet for its original soundtrack.

## Measured files

Durations below describe the first pass through each file. Installed music repeats differently from a fresh start. On the US game the decoder still expected 244 bytes when `menu.adp` ended. It took them from the start of the file, then resumed at the next block header. The native menu follows that boundary: 1,435,784 frames on entry, 1,435,016 on the following loop. Returning from a ride starts the song and its fade from scratch.

The European game also loops the compressed input for its nine riding songs. The native player carries the unfinished block across each repeat, without changing songs. This follows the original code, not a recording of European Windows playback. Choosing a song again starts it from the beginning. Custom music still repeats from the first decoded frame.

| File | Stereo frames | Seconds |
| --- | ---: | ---: |
| menu.adp | 1,435,784 | 65.115 |
| booty.adp | 7,146,452 | 162.051 |
| check.adp | 7,025,675 | 159.312 |
| fast.adp | 8,304,216 | 188.304 |
| grind.adp | 10,767,422 | 244.159 |
| hell.adp | 7,893,013 | 178.980 |
| imontv.adp | 7,882,471 | 178.741 |
| mynd.adp | 8,189,440 | 185.702 |
| reality.adp | 7,249,957 | 164.398 |
| technik.adp | 8,062,671 | 182.827 |

## Format and evidence

All ten supplied files declare 1,024-byte blocks. The decoder reads the length of each block separately, so custom tracks can vary it. The length includes a 12-byte header and must leave room for at least one stereo frame.

Each block starts with `17 42`, the little-endian block size, a checksum byte, `06`, and two three-byte channel states (left first). Each state is a signed little-endian 16-bit predictor and an IMA step index from 0 through 88. The checksum is the sum of the other eleven header bytes modulo 256. No payload checksum was found. Every examined header passed these checks.

Each payload byte produces one stereo frame: high nibble left, low nibble right. The initial predictors are not extra samples. The IMA differences use separately shifted terms. An independent offline calculation on the first twelve complete blocks of each file matched all 240 next-header channel predictors and indices. A single multiply-and-shift difference matched only six predictors. The original stereo path saturates below −32,768 to −32,767 on the left and −32,768 on the right.

Every supplied file ends with a short block that still declares 1,024 bytes. The decoder accepts a complete header followed by at least one frame and never pads the tail. A cut within the final payload cannot be distinguished from a legitimate short ending by framing alone. Empty files, files over 16 MiB, malformed headers and partial headers are rejected.

Static evidence in the examined Boarder Zone binaries: `BoarderZ.exe` passes the menu rate at `0x43412d` and `0x4344e2`; `Supreme_Game.dll` sets the song rate default at `0x1010869a` and `0x10108bca`. `HMG_Sound.dll` checks headers at `0x10012d8d` and decodes stereo at `0x10017a72`. These observations do not establish in-game volume, interruption or event timing parity.
