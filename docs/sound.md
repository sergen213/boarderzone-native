# Listening to original sounds

Open the sound browser from the launcher after loading a game. It uses the same installed files and enabled overlays as the viewer. Opening the dialog, searching or selecting a row does not start audio. Select a row and press **Play**. **Stop**, changing the selection or closing the dialog stops playback. **Loop** repeats the selection. In Music or a playlist, **Play next song** advances through the displayed rows; with Loop on, the list wraps to the first row. A search narrows that list.

The effects, voices and music controls change playback independently and are saved in the launcher's user settings, not the game folder. Effects and voices start at 50%, music at 75%. The browser multiplies the slider setting by the clip's configured volume when present. The command-line players use unity gain, so check your device volume first.

Choose **Audio output** to route previews, menus and rides to a named device. **System default** follows the normal system routing. **Refresh outputs** rescans devices after a reconnect. Changing or refreshing the output restarts a playing preview. If the saved device is unavailable, playback tries the default without replacing your choice.

In the original **Options → Sound** menu, choose one of five levels from Off to full volume with the arrows and Enter, or click a volume button. **Sound** sets effects and voices together; **Music** changes music only. Opening this page leaves finer adjustments from the sound browser intact.
 
The original menus loop `menu.adp` with a two-second fade-in. A ride loops one shuffled song, even during pause and restart. Esc opens **Prev Music** and **Next Music** if track songs are installed. Both buttons use the downhill playlist, including in Halfpipe. Initial selection follows the level flags: even Practice uses different lists at sunset and at night. Missing songs keep their slots but play silence. The native shuffle is independent of race simulation; the exact Windows song order is unverified.

With `GAME` set to your installed game folder:

```sh
build/boarderzone-native --inspect "$GAME/Data/Main_Menu/Sounds/Focus.au"
build/boarderzone-native --play-sound "$GAME/Data/Main_Menu/Sounds/Focus.au"
build/boarderzone-native --play-sound "$GAME/Data/snd/announcer/04AS01A.au"
build/boarderzone-native --play-sound "$GAME/Data/snd/snow_crunch.au"
```

Use the spelling on disk. `--play-sound` takes one AU file, plays once through the selected output and waits for the end. For a silent playback check prefix a command with `SDL_AUDIO_DRIVER=dummy`. `--inspect` needs no device. For standalone ADP commands and the menu rate convention see [Music](music.md).

`boarderzone-native --self-test-json --test-audio` records the gate crossings from the Village Easy solo check. It replays the requests on a 100 Hz simulated clock with SDL’s dummy driver, not the selected output. `native_checks.gate_audio` lists the gate hits, audible starts, suppressed repeats and stereo frames compared against the decoded AU. The comparison covers both channels and the quiet tail, including playback after the finish. It does not measure device latency or the full gameplay mix.

## Rider sounds

A sideways hard landing can trigger a rider line even on the first ground contact. The voice uses its own cooldown. If the previous velocity is unknown, the game does not invent an impact volume.

Interactive rides use the **Effects** volume for board sounds, impacts, wind and gate beeps. **Voices** controls the rider and announcer independently of effects and music. Pause suspends these sounds; restart clears them. Silent headless runs and single-frame captures do not require an audio device. If a device cannot be opened the ride continues with a diagnostic. Missing wind, gate, scenery and rider speech samples are reported separately.

**Spatial stereo during rides** in **Tools → Sound and music** is on by default. It adds nearby opponents, distance, pan and Doppler pitch changes. The chase listener shares the rider's velocity, so the board does not change pitch just because the camera moves. A trackside camera hears the rider approach and recede. Struck objects and race beeps stay at their own locations. Wind, music and commentary do not pan with the board. Turn it off for a flat mix with only your own rider. A saved choice takes effect at the next start.

Riding, canting, impacts and speech share the sample budget in `Data/Sound_Config.txt` (`sample_channel_num`, default 16). Music streams are separate. When all slots are busy, board loops outrank wind, and wind outranks one-shot effects and speech. A new sound can replace a sound of equal or lower priority; it takes the lowest priority first, then the earliest matching slot. In Arcade and Championship, computer riders share the course's scenery cooldowns. In Network Race, remote board sounds follow the received position and velocity after two samples, not the locally simulated controls. Disconnecting stops that rider. The original receiver supplies zero edge angle, so remote canting does not follow the other keyboard's Cant button.

A solid hit uses the winning object's `collision_sound_file`, not a generic crash sample. Meshes of one placed object share the same two-second real-time delay; hitting another object with the same sound is independent. A fall can trigger the selected rider's voice on the next control update. The installed `speech_cfg.txt` supplies the clips and volume. Push, jump, recovery and stop reactions share a two-second timer; high-air calls use eight seconds. These intervals run from the last accepted request, not from the end of a clip. A new line replaces the previous rider line without cutting off the announcer.

The **Get Ready** and **Go** prompts are visual. No matching countdown sound was found in the examined Windows prompt code. The first race beep is triggered by the start gate, **not** by releasing the rider. `Data/snd/beep.au` plays at the shared start, at the local rider's checkpoint crossings and at the finish, even with a missed checkpoint. The finish beep can continue after the board stops. Each gate has a two-second real-time delay after initialization and after each beep. Crossing the same plane again during that time does not extend the delay. Starting partway through a ride with `--sample` skips earlier sounds and starts fresh audio timers.

Wind hum and whistle loop from `Data/snd` when both WAVs and `Wind_Sound` are installed. Unlike rider sounds, wind follows every 100 Hz camera update. Height above the snow and distance from the previous eye control the mix; a camera jump over one world unit in a tick counts as zero speed (G `101100e0`). The first tick starts with zero speed. `--wind` changes drifting particles, not this mix.

`build/boarderzone-native --game-dir "$GAME" --ride-audio data/levels/village/tracks/easy/resource_config.txt` reports material cues, missing files, AU sample information and the configured speed and impact thresholds. This command is silent. It does not add a soundtrack to the recording viewer.

An omitted riding, canting, jump or landing sample uses the original literal name `<not set>`. The report marks it missing unless that resource exists. It does not substitute another material’s sample. Volume, frequency and effect each start at 1. Only volume and frequency affect the binding. Use the exact lower-case keys, for example `sound_riding_volume`. See [ground material files](physics.md#ground-material-files).

A missing or unreadable replacement stops only that sound, not the entire ride mix. Missing files are reported once per filename during a ride. A request for an unavailable rider line also stops the old line, whereas no request leaves it playing. An explicit zero material frequency selects the 200 Hz rate floor, not silence. Use zero volume to mute a cue.

The original observer dispatches selected objects every sixth **enabled observer call**, not every six presentation frames. Restarting a ride keeps that cadence. The greater material weight selects the cue; the second wins ties. Takeoff uses projected clearance and landing uses the previous vertical velocity. The original constructor does not initialize that saved velocity, so the first grounded observation alone cannot establish a landing. The native implementation does not invent one.

The spatial observer checks shared scene cells, not a spherical distance cutoff. Its search box extends 100 units along each axis. The indexed rider box extends two units and refreshes every five updates. Leaving the list stops that rider's channels; returning clears the volume envelopes but preserves connected sample names, ground contact and previous vertical speed. A stopped loop needs a different sample name to restart. The original uses two bits of the allocation address to stagger box updates; the native version uses the starting lane instead, so the exact boundary tick can differ. These rules come from `100a0ec2`, `100a1570`, `10007730`, `10109d30` and `100a1520` in the US game library. The European observer starts at `10109c90`.

## Trick commentary

**Voices** controls the announcer independently of board sounds. Big Air and Pipe courses with an installed speaker use the level’s phrase file, samples and rider name. Listen for the event and rider introduction on entering a live run. Alpine uses the Quarterpipe line and the other two Pipe venues use Halfpipe. Pause suspends commentary. Restart clears it without repeating the introduction. Starting partway through a run skips earlier calls. The automatic replay does not repeat live announcements.

A line can contain several clips or be deliberately silent. A busy announcer can skip a jump remark. An interrupting call clears pending words and stops the current clip. Missing samples are reported without silencing other sounds. The native voice selection uses an independent random sequence; the exact words, timing of interruptions and final mix need comparison with Windows.

The announcer keeps the last assigned trick name even if the spoken line is interrupted. Before the first landing, the phrase file’s own `TRICK_NAME` rule applies.

## What the browser lists

- The two installations examined each contain 337 AU files at 22,050 Hz: 333 mono and four stereo. The stereo files are `Change_Page.au`, `New_Page.au`, `falling2.au` and `snow_crunch.au`. See [Media](media.md) for AU framing. The listener and inspector consume the same whole frames, including the final stereo pair in the four files whose declared size is odd. They do not play the extra mono trailer.
- `Data/Main_Menu/Sounds/Sound_Config.txt` sets separate cues for focus, presses and typing. An omitted cue or the exact name `<NO>` disables that action’s sound. Omitted volume defaults to 1. Each action can play over the other two. Page sounds keep the first volume assigned to each name. The six rider folders and the announcer folder under `Data/snd` use the voices control. In the announcer list, labels are rules directly naming a clip in `lines.txt`, not transcripts. The examined speech file has 132 literal references to 108 installed clips; the remaining clips are still selectable by filename. The browser plays single clips, not the weighted combinations used in an event.
- Music lists installed ADPs in `music_config.txt` order, followed by unlisted ADPs such as `menu.adp`. The Tracks and Halfpipe lists use the corresponding flags. Both lists on the examined disc have nine songs by Knocking Boots Productions with volume 0.3. The examined Boarder Zone folder has the menu but not the nine songs; missing entries are not playable rows. The browser supports a configured integer rate through 44,100 Hz and stereo ADP only. Standalone playback does not consult the playlist.

## Original evidence and limits

Zword inspection of the supplied Boarder Zone `HMG_Sound.dll` places the `.snd` check in `Sample::Load` at `0x100023c8`. Five calls to `0x10002900` read big-endian 32-bit fields. The loader checks offset ≥24 (`0x1000242c`), μ-law encoding 1 (`0x100024c2`), rate ≤44,100 (`0x10002569`) and one or two channels (`0x10002608`). The read at `0x100026d9` uses the declared size. Completing the final pair from a byte actually present on disk is the native inspector's framing policy, not evidence that MIDAS played that byte.

In `Supreme_Game.dll`, string references identify `data/snd/announcer/lines.txt` at `0x101c6f38` and `Data/Music/Music_Config.txt` at `0x101cd684`. Playlist field references include `halfpipe`/`tracks` at `0x1010852d`/`0x10108566`, `author`/`track` at `0x101085b6`/`0x10108631`, and `rate`/`stereo`/`volume` at `0x10108679`/`0x101086ef`/`0x10108729`.

The `Player` settings in `Data/GENERAL/Object_Classes.txt` put Get Ready at 0.1–1 seconds, Go at 2–3 and release after 3, before lane delays. G `100a527b`, `100a546d` and `100a5665` compare those times. The `debug` rule in `announcer/lines.txt` is not evidence of an announcer countdown. The four direct references to `data/snd/beep.au` in the examined G code are at `1005224c`, `100526dd`, `10052aef` and `10052ef9`. Playback requests follow the race callbacks at `100523ef` (qualification) or `100524dc`/`1005257f` (shared start), `1005278f` and `10052ba0` (splits, even when no new time is accepted), and `10052fd6` (finish).

G `101068ab` sets a two-second period and `10106a8e` checks `Timeout_Reset`. `HMG_OSD.dll` `10015070`, `100151f0`, `10015250` and `100152b0–100152fa` use the system clock and reset only on expiry. The gate request uses the file rate and unity base volume. Its first spatial update (`10106b26` → `10106b30`) precedes `Toggle_Attenuation(false)` (`10052504`). Later updates retain panning and Doppler without distance loss.

`HMG_Sound` `100043a0–100043b6` enables all three spatial effects. `10004903–10004976` scales the base sample rate by the ratio of listener to source radial speeds, each offset by 331.45 m/s, truncates to integer Hz and applies a 200 Hz minimum. The chase listener uses the player's published velocity (`10013ace`); the spectator and authored start and finish shots set zero (`10011ee3`, `10013d59`). Material sounds read the current display position (`100a16f4`). The high-air voice reads the older pose after the buffer swap (`10084a3d`, `10096435`). The camera right vector (`100140bf`) and direction to the sound (`HMG_Sound` `10004874`) use HTL's approximate inverse root. Original mixer latency, remote riders' individual crossings and the audible Windows mix are unverified.

Zword on the US `Supreme_Game.dll` shows `Speaker` loading phrases at `100e34de`, `CHARACTER_NAME` substitution at `10092a92` and `EVENT_NAME` at `10141ad7` and `10141d66`. `10141b5e`, `10141dee` and `10141e85` request the welcome and next rider when the mode object changes. `1010c87c–1010c8c1` picks a weighted alternative and expands it recursively. `1010c8d0` waits for the active sample to stop before taking the first pending clip, with volume 0.8 at `1010c9d7`. The busy check at `1010ca20` includes pending words. `1010c680` clears the queue and releases the active handle.

With Akiko selected, the US Windows game under Wine requested `welcome_to`, `EVENT_NAME`, `next_up` and `CHARACTER_NAME` in that order. Both Pipe runs started four clips: `04AS01A`, the venue line (`04AS01D` for Alpine, `04AS01C` for Village), `04AS01E` and `05CN05A`. The comparison at `10141be3` imports `operator!=` on the string `Alpine`. These are debugger observations of the requests and start calls with output disabled, not an audible comparison.

Zword: G `1009988c` selects the swept object. `100d7130` and `100e5850` request its own sound, `10106a8e` checks the timer and `10106ab6–10106b0d` sets position and zero velocity. `10096c1a` consumes the fall flag. `100a3820` and `100a3870` enforce separate speech intervals. `falling2.au` is loaded, but no playback trigger has been established. The spatial mixer uses the distance curve and cubic pan from `HMG_Sound.dll` `10004888–100049bd` with native stereo balance; it does not reproduce the MIDAS output stage. Exact Windows mix, random variants and crowd behavior remain unverified.

Rider contact requests a line after the impulse, even without a fall. G `100a3ac0` checks the two-second timer before drawing a variant. Victory (`100a3aa0`) always draws. G `100855f0–10085680` checks the local rider's previous HUD rank against opponents, not the final result. In Time Attack it compares the unrounded finish callback with the record, strictly faster only. Even a missed checkpoint can produce a cheer: G `1007fa5b` passes zero while the result remains invalid. The gate beep and rider speech can both finish after motion stops.

In both regional sound libraries, the sample handle converts volume and signed pan into steps of 1/64 by truncating toward zero (`10001aa8`, `10001ba6`). During rides this happens separately for each source, after attenuation, clipping and the category slider. A very quiet sound can therefore disappear before the slider reaches zero. Wind uses the same volume steps. The music and preview players are separate.

The browser previews individual files, not gameplay events. Wind loops are not browser entries. The supplied disc soundtrack consists of loose ADP files, not CD audio tracks. The player does not read CD-DA.
