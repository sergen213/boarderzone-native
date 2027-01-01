# Boarder Zone Native

[Download the v0.6.0 Linux x86-64 test preview](https://github.com/sergen213/boarderzone-native/releases/tag/v0.6.0) · [Build from source](#build-and-test) · [Known issues](docs/known-issues.md)

The system-linked preview requires an **x86-64-v3** CPU and current Arch Linux or CachyOS system libraries, including `libcrypto.so.4`. Install the [runtime dependencies](docs/packaging.md#linux-preview-download), verify the download against `SHA256SUMS`, then run the executable AppImage or extract the archive and run `AppRun`. On other systems, build from source. The download does not include game data.

Native Linux development preview for user-owned **Boarder Zone** and **Supreme Snowboarding** installations. Includes experimental solo and championship races, time trials, trick events, an importer, replay viewer and editing tools. This is **not** the complete game. The original program still runs under Wine for developer comparisons only. The native program uses your data, not the Windows executables or DLLs.

Run the AppImage, the extracted archive's `AppRun` or `build/boarderzone-native`. Choose a game folder, archive, ISO, CUE sheet or the disc's `Setup.exe`, then **Import**. Use **Storage** to choose a drive or migrate an installation. By default data goes to `$XDG_DATA_HOME/boarderzone-native/game` (normally `~/.local/share/boarderzone-native/game`); pass `--game-dir PATH` to select a specific folder. Never install over the original game folder. [Supported media, languages and repairs](docs/import.md).

A normal import adds **Boarder Zone Native** under Games in your Applications menu. The shortcut uses an installed copy of the AppImage, so you can remove the download. If you use the extracted archive, keep its folder in place. To install or update the shortcut without reimporting, open **Game data → Storage → Install application shortcut** from the new build.

Run with `--portable` each time to keep data, settings and cache in `BoarderZoneData` beside the AppImage, `AppRun` or standalone executable, without installing a shortcut. If an older extracted archive stored it under `usr/bin/BoarderZoneData`, back it up and move the whole directory beside `AppRun` before starting. Leave **Storage** at its default to keep the game on that drive.

If you moved your imported game, the startup warning identifies the folder that could not be opened. Choose **Storage → Open existing game folder** and select its new location. You don’t need to reimport the original media.

After import, **Play** opens the original game menus for Arcade, Practice and other events. The launcher reads the ice backdrop, buttons, rider and snowboard from your copy of Boarder Zone or Supreme Snowboarding. **Game data** brings back import, repair, storage and the **Tools** menu. Choose **Home** to return to the title screen.

Races started from the game menu stay in that window. In **3D settings → Resolution**, **Automatic** follows your current screen. Choose a fixed size for a smaller window. Widescreen expands the view to the sides without stretching the rider or the menu controls. New graphics settings start on **Enhanced**. To try it on an existing installation, select **Enhanced** under **Modern graphics preset**.

**Optional enhanced artwork:** After import, open **Game data** and click **Download art pack** beside **Storage**. The launcher downloads, verifies, installs and enables [Art Pack 2](docs/rendering.md#enhanced-art-pack) in one step. This separate download (about 281 MiB) adds sharper banners, panoramas, scenery, snowboards, rider outfits and menu illustrations. Choose **Enhanced** to see it. Classic and Classic Plus keep the original artwork.

**Offline installation:** Copy [BoarderZone-Native-Art-2.tar](https://github.com/sergen213/boarderzone-native/releases/download/v0.5.0/BoarderZone-Native-Art-2.tar) to the computer without unpacking it. Open **Game data → Storage → Choose art pack…** and select the file. If it’s beside the executable, AppImage or `AppRun`, choose **Install BoarderZone-Native-Art-2.tar** in **Storage** instead.

Choose **Tracks & replays** to select a rider, board, course and lighting, then **Ride solo (test)**. Check **Goofy** to start with the opposite foot forward. Without saved settings the game starts on Alpine Easy in daylight. Try Village Easy at night for the truck approach. Hard courses are previewable before they unlock. **Characters** and **Boards** browse all installed assets independently of your racing selection. Movement, falls, camera, sound and results are experimental.

- Left/Right steer, Up pushes or tucks, Down brakes. Hold Shift to edge.
- Hold Ctrl to charge, use the arrows to build rotation, then release Ctrl to jump. In the air, use the arrows for a grab or Alt + arrows for an alternate grab. Press Ctrl to release a grab early. Use Shift + arrows to line up your landing.
- Open **Controls** on the launcher Home screen or **Options → Controls** in the game. Choose **Auto** to use either the keyboard or a gamepad mapped for both directions of movement, Jump and Cant. Both Classic and Enhanced use the same saved settings.
- In **Configure Keyboard**, select a row and press the new key. **Restore defaults** resets all eight keys without changing the device. Esc always opens the ride menu. When riding with the keyboard, Jump wins if it shares Ctrl with Menu.
- **Hall of Fame** shows course times and trick scores.
- **Options → Graphics** selects the game's original detail level. Choose **Custom** to adjust textures, shadows, lighting and board trails starting from the current preset. **Display and effects → Accessibility** adjusts menu and HUD size, focus highlighting and reduced motion. With motion reduced, pages change immediately and previews and background movies stand still. Use Up and Down to scroll results. Display settings are also in the launcher’s **3D settings**.
- The disc opening movie plays before the original menus if installed and enabled. It needs `ffmpeg` on your PATH. Press a key or click to skip. Set **Opening movie** under **Accessibility** to override the imported preference. Reducing motion skips it unless you explicitly select **Play**.
- The original menus use a still ink background if the snow movie is missing. Import the full disc for snow and trophy animations.
- On a mapped gamepad, navigate with the D-pad or left stick. Use the bottom face button (A) to accept and the right button (B) to go back. In forms the right shoulder moves focus forward and the left shoulder moves back.
- To enter a player name without a keyboard, focus the name and press X. Choose a letter with the D-pad and press A. X changes case, Y erases one character and the left shoulder clears the name. Use the right shoulder to apply or B to cancel.
- Steer, tuck and brake with the left stick or D-pad. Hold A to charge, release to jump. B combines edging and trick selection. X changes camera, Y returns to the track, the left shoulder pauses, and Start opens the menu. These are Xbox button positions. Supported pads vibrate with speed and steering. Unplugging the last usable controller returns control to the keyboard.
- For a stick with no mapping or an incomplete mapping, choose **Joystick** instead of **Auto**. Navigate with the first two axes or the first hat. Button 1 accepts and button 2 goes back. While riding, the axes steer and control speed, button 1 jumps and button 2 edges or selects tricks. Use Esc or Backspace to open the pause menu.
- With **Mouse** selected, press the left button to center the controls and charge a jump. Release to jump. Move left or right to steer, forward to tuck or back to brake. The controls hold their position when you stop moving. A fresh mouse starts at the upper-left limit, not the center. Space pauses and frees the pointer. For a direct launch, set `BZ_CONTROL_DEVICE=Mouse`.
- Local rides sample SDL3 keyboard, stick and mouse input at 100 Hz. Holding an activation key to resume won't also trigger a riding action. Keep the default `Native` timing for normal play. `BZ_KEYBOARD_TIMING=Original` reproduces the Windows keyboard queue's tendency to skip an adjacent press until the next tick, which can leave a turn held after a quick chord. In replay this setting samples the keypad speed keys, C, F1 and F2 as held keys, so a quick tap between polls can be missed.
- Esc or Backspace opens the in-game menu. Use the mouse or arrows and Enter. Both keys also decline a confirmation or close the menu. In a Network Race, opening the menu requests a shared pause. The race stays paused until every player closes their menu.
- F1 moves nearer (including first person), F2 moves farther and C cycles views. During a fall, first person temporarily switches to a chase view. Space pauses, **F3 returns you to the track** and R restarts. If you bind Backspace or F3 to a riding action, use Esc and choose **Return to track**. When an action uses C, Space or R, the displaced shortcut takes priority on F1, F2 or F5 respectively, unless that function key is also bound. With `BZ_KEYBOARD_TIMING=Original`, use F5 instead of R and release it promptly: holding it repeats the restart.
- If the chase view crops the board, select **3D settings → Smooth follow and clear terrain crests**. This also removes camera roll.

For **Arcade race**, select a downhill track and check **Arcade race**. You start first on the grid against computer riders. The results include estimated times for rivals still racing after the finish window. This is a one-off race: no qualifying, ghosts, championship points or changes to the installed record table.

For **Practice**, select **Practice / Easy** on Tracks. Choose the lighting and optionally enable **Guide rider**. Follow the guide or take your own line through both checkpoints and the finish. The guide is also available in Time trial. It cannot collide with you or affect your time.

For a **Big Air** or **Halfpipe** run, choose a Ramp or Halfpipe on Tracks. Hold Ctrl to load a jump and release at takeoff. In Halfpipe, launch near a marked wall to qualify for points. Crossing a finish gate shows the score. These are experimental single runs, not a tournament. The optional Guide rider shows a line but does not supply your score.

Practice, Big Air and Halfpipe show the landed trick below your speed for up to five seconds. A fall can replace the name with **FALL!**. Practice doesn't award trick points.

From **Championship**, choose a player or use **Create Player** to pick a name, rider, board and stance. **Exhibition** asks for Pipe or Air first. Select a row and press **OK** to open that player's events. Windows players marked **(005)** open as new native copies after confirmation. **Delete Player** removes a native entry from the list only. It never erases saved rounds or changes Windows files.

The club page shows your next venue and the standings. Choose **Next Race** to qualify by Pipe, Air or Time Race. **Skip** saves the grid and starts the race immediately, with your rider last. If you return to the club with a grid already set, **Next Race** starts that race. **Change Board** is locked until you finish. When it is available, leaving the board page with **Esc** keeps the displayed board. To keep your previous board, select it again before leaving.

**Esc** on the club page opens **Load / Save / Quit**. Save adds a snapshot. Load returns to player selection. Neither overwrites earlier rounds.

**Tools → Championship (test)** opens the profile window. Choose a name, rider and board, then **New** and a new folder outside your installation. You can also import a copy of a version 005 `Savegame_N.sav`. Choose **Resume folder** to open a native profile, **Profiles** to switch between previously opened players for this installation, or **Copy as** to continue with a different name in a new folder. A copy starts its own save history with the current progress, not earlier snapshots.

Try the preview on a copy of your native profile. It reads native Championship snapshots from versions 1–3 and writes version 4. Builds that predate version 4 cannot read those snapshots.

**Export .sav** writes a [Windows 005 save](docs/formats.md#saved-players) under a new folder, without changing the open profile. The command-line equivalent is `--export-career PROFILE NEW_DIR`. The export contains only one player in slot 0 and rounds opponent ratings to six significant digits, like the Windows game. **Do not replace an existing `Saved_Data` folder with it.** Keep the native profile to preserve full ratings, the qualifying grid, lighting, random state and save history.

Practice leaves the standings alone. In the original downhill Club menu, leave Practice before qualifying and choose **Next Race → Skip** to race on the course you just rode. You can change boards or save in between. Reopening the profile or retrying the race loads the course afresh.

In **Time Race**, choose **Skip Qualification** during the run or **Start Race** from the results to keep the loaded course. Snow continues moving during the replay. Reopening the saved grid restores the qualifying placement and camera history, not the live snowfall.

You can also qualify by time to the first checkpoint, Big Air or Halfpipe. At the finish, press Esc and choose **Race!** after qualifying or **Next Race** after racing. In the original menus, **Next Race** on the results page returns to the updated club standings. Choose **Next Race** there to pick a qualifying method for the next venue.

Exhibition results show each rider’s judged scores, separate from club points. Choose **Next Event** to return to the club standings, then **Exhibition** to start another run. Every third race or Exhibition event opens the completed club's ceremony first. Its ranking shows the series totals before the next club starts. Press Enter or click the forward arrow to continue.
 
**Retire Race** and **Quit Championship** both consume a live championship race. Retire scores the incomplete field and returns to the club. Quit uses the times already posted and returns to the main menu, after the ceremony if this was the third race. To leave an unfinished race without advancing, close the window instead. Each round adds a native snapshot and leaves older snapshots intact.

For **Exhibition**, open that same profile and use **Discipline** to choose Big air or Halfpipe. **Practice** does not count. **Compete** ranks your run against other club members. After three events on the same mountain, your standing determines the next club. Each discipline has separate points and progress. Downhill promotions unlock boards. Choose an available board and click **Equip** before qualifying. Finish any qualified race before switching boards or competing in Exhibition.

To **race the course record**, select a numbered replay on Tracks and check **Time trial**. Choose up to five ghosts, **Select all**, or clear every box to race the record alone. Ghosts start at the countdown and cannot collide with the rider. **Next** counts down to the next record split. **Record** shows your gap to the fastest saved run; the right clocks compare individual ghosts. Positive means you're behind. Finish rank compares your time to the course's saved times, not just the selected ghosts.

**Records** shows local standings, starting with the installed table. **Local records** adds completed Arcade races, trials and trick runs. In a Time trial, wait for the results before restarting or quitting. If the time qualifies for the local Top Five, choose **Yes** to save the ghost or **No** to keep just the time. Use the mouse, arrows and Enter, controller, or Y/N. Esc keeps just the time. Uncheck Local records to race the original ghosts again. The profile window records finished races and Exhibition events automatically. Results are separate for each edition, outside the installation.

Arcade Race, Time Attack, Practice, Big Air, Halfpipe and Championship events automatically replay after the finish and any ghost prompt. The replay shows the riders' recorded motion, including the short wait for the standings in a field race. In Time qualification the first checkpoint counts as the finish. Neither Space nor Enter skips the runout.

During playback, tap `-` and `=` or the numeric keypad’s `−` and `+` to change speed through a stop and into reverse. Release the keypad key before the next speed change. Space hides or shows results and Esc opens the finish menu. Press C to switch between course and rider cameras. In rider view, F1 moves nearer and F2 farther. Enter rewinds to the course cameras. On long Arcade score and time tables, hold **Up** or **Down** to scroll toward the top or bottom. The table keeps moving when you release the key.

Continue resumes where you left off. Replaying does not post a second score. To restart a repeatable ride from the countdown, press F5 or R (F5 only with Original timing). A key assigned to a riding action or Menu keeps that assignment instead of restarting, including during automatic replay. Championship races, qualifications and Exhibition competitions cannot be restarted in place. A completed replay with a named output file also needs a new launch to record another attempt.

On a gamepad, use the shoulder buttons to slow down or speed up the results replay. Y rewinds, A toggles results, X changes camera and B opens the finish menu.

To save your own run, check **3D settings → Save completed ride as a replay**. Choose a new `.dat` file when starting. Finish with all checkpoints and exit the race to save. Restart discards the current attempt.

To watch a saved Time Trial ghost, select the course on **Tracks**, open **Records**, select a result and choose **Open replay**. **Export replay DAT…** saves a separate copy. Both actions require a recording; a time alone isn’t enough.

For other saved runs, select their course on **Tracks** and choose **Add replays**. Local DATs do not identify the course. Check the map, rider and duration before playing. **Remove** forgets an entry without deleting the file. Select a local run and choose **Time trial → Local ghosts** to race up to five. **Export video** saves a lossless MKV from the current timeline position with FFmpeg.

To **watch** instead, choose an original replay or guide, click **Play route**, and select 0.25× to 4×. Drag the timeline or use its arrow keys to inspect individual samples. AI paths have no verified playback clock and are scrub-only. The Missing tab distinguishes required files from optional disc music and movies.

Select a replay or guide on **Tracks**, then **View course in 3D** to watch the selected rider and board follow the recording. Use **Compare** to add a tinted ghost. Choose **Course cameras** for trackside shots, or press J during playback to switch between those shots and the rider. Space pauses, R toggles riders, H toggles the replay HUD, C switches rider cameras, F toggles free flight and Esc closes the view. **3D settings** controls HUD size, lighting, filtering, shadows, field of view, camera, crosswind and board tracks. The [course viewer](docs/rendering.md) plays recorded motion, not live input.

In the course viewer, press **F12** or the controller’s **Share** button to save a PNG under **Pictures → Boarder Zone**. Click the left stick to fly, move with the left stick, look with the right stick and use the triggers to change height.
 
**Characters** opens [animated riders and boards](docs/poses.md). Select an installed recording on Tracks first to see its **Replay blend** in the clip list. The animation viewer uses the selected rider's own skeleton, not a guessed match for the name in the replay.
 
**Tools** opens the [original game menus](docs/rendering.md#original-game-menus), [sound and music browser](docs/sound.md), [mod profiles](docs/mods.md) and [Boarder Zone Studio](docs/studio.md). In Studio, choose **From scratch…** to build a Downhill, Big Air or Halfpipe course. Edit objects, weather, [terrain](docs/landscape.md) and [AI paths](docs/route-editor.md) in a separate project folder. Keep original game data and private changes out of distribution packages.

## Network Race

Choose **Network Race** in the game menus or **Tools → Network Race** in the launcher. Two to eight players can race downhill using the same native build, edition and entry mode. In the game menus, use **Connection settings** to choose an IP and port or **Search LAN** to look for advertised races. Choose a rider and board, then select **Ready**. The host chooses the course and starts the race. After the results, **OK** returns everyone to the waiting room with their points. The host can change course or lighting before the next start. The launcher and CLI instead run scheduled rounds. Windows multiplayer is not compatible.

Esc opens the command menu and pauses the race for everyone. The race resumes when the last player closes that menu. Confirm **Quit network game** to disconnect. In the game menus, a rider who leaves before the round ends drops out of both results pages. Riders who stay connected but do not finish still appear as DNF.

Use a trusted network. The default bind address is local to your computer. Update all peers to network protocol 21 together. Earlier `.bzrace` network recordings are incompatible; record new Network Race inputs. Riders can now collide during the coast after finishing. This protocol change does not affect saved progress or original DAT replays. [LAN setup, private sessions, CLI and protocol](docs/multiplayer.md).

For a race that goes out of sync, add `--record-network NEW.bzrace` to the host or join command. [Replay all riders offline or compare two peers](docs/multiplayer.md#checking-a-recorded-network-race) to find the first differing tick.

## Build and test

The Linux build is from C++ source. It does not require Windows binaries, a decompiler or the private reference workspace. Import game data separately to play. See [reconstruction coverage](docs/progress.md#whole-game-reconstruction) for what has and has not been recovered.

See [dependencies and packaging](docs/packaging.md). With C++26, CMake 3.30+, Ninja and the dependencies installed:

```sh
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build --parallel 6
ctest --test-dir build --output-on-failure
build/boarderzone-native --help
```

Fresh builds offer the same optional art download as the preview. To keep only local installation, add `-DBOARDERZONE_ART_URL=` to the first command. Building does not download artwork.

For the private offscreen launcher test, add `-DBOARDERZONE_TEST_SOURCE:FILEPATH=/absolute/path/to/game.zip` at configure time. It imports into a temporary directory, selects Village Easy recordings and writes private captures in the build tree. No original assets are needed by the default tests or included in packages.

## Record a solo run

```sh
course=data/levels/village/tracks/easy/resource_config.txt
build/boarderzone-native --play-course "$course" --record-ride run.jsonl
build/boarderzone-native --play-course "$course" --ride-script run.jsonl --sample 500 --headless
build/boarderzone-native --play-course "$course" --compare "${course%/*}/replays/replay_0.dat"
build/boarderzone-native --view-course "$course" --local-replay "my run.dat" --hud
build/boarderzone-native --play-course "$course" --compare-local "my run.dat"
```

The first command writes a new input file on exit. Restarting discards the previous attempt. The second runs five seconds without rendering; add `--dump-frame NEW.png` for a rendered frame. The third starts an interactive time trial. The last two commands watch or race a saved v5 recording. Use the same edition, installation, mods, course, rider, board, stance and weather when repeating [recorded inputs](docs/physics.md#live-downhill). Incompatible input simulation versions are rejected. Game DATs are unaffected.

## Inspect an installation

```sh
build/boarderzone-native --inspect-archive "$SOURCE"
build/boarderzone-native --import "$SOURCE"
build/boarderzone-native --self-test-json
build/boarderzone-native --list-tracks
build/boarderzone-native --terrain data/levels/village/tracks/easy/resource_config.txt
build/boarderzone-native --inventory > build/local-inventory.json
```

`--inspect FILE` takes a file on disk. `--terrain` takes a game-relative path. The inventory is private: it can include user files.
 
`--self-test-json` scans the installation, then checks the Village Easy countdown, push, jump, rider pose, recovery and restart. With the course's `Replay_0.dat` it checks the recorded clock, gate crossings, transforms and sampled poses. A separate rider follows that line using only keys, first solo and then in Arcade against computer riders following their own routes. `native_checks.arcade` reports the starting opponents, how many crossed the finish, and the final classification, including any estimated times. Missing that recording blocks the replay and both race checks, not the installation scan. A changed course or recording may prevent the test rider finishing.

On Village Big Air, another input sequence checks a judged landing, a fall and recovery, the finish and a repeat after restart. This probe needs the original checkpoint-free layout. The check also creates and reloads a temporary Championship outside the game, without opening your profile.

Optional checks work with either `--self-test` or `--self-test-json`, separately or together:

- `--test-audio` compares all four Village gate sounds against the installed `beep.au` on a silent SDL dummy output. It uses the solo run's actual crossing events and a simulated clock. No speakers or saved device preferences are used.
- `--test-loopback` races two native peers through both splits and the finish using `guide.dat`. It opens a temporary TCP listener only on `127.0.0.1`, without discovery.
- `--test-gameplay` exercises rider and board selection, a Village Easy vehicle impact, Practice and Halfpipe. It also takes the temporary Championship through timed qualification and a six-rider race on Alpine, Forest and Village Easy, reopening the save after each session. See `native_checks.championship` for the starting grids, splits, points and next club. Each course needs its original `Replay_0.dat` as a steering reference. A modified track can change the outcome.
- `--test-motion TRACE.jsonl` compares a full original US Village Easy night run (Akiko, Board 1, regular stance) against native movement driven by the recorded keys. Supply a private [Windows observation](handoff/check-motion.md), not a replay DAT or native input log. No recording is bundled. This check is blocked on other editions.
- `--renderer=opengl` or `--renderer=vulkan` submits four hidden Village replay frames on a working display. Otherwise no display is needed.

Inspect `native_checks`, `failed_tests` and `skipped_tests`. Skipped checks include nested paths such as `native_checks.big_air`. A successful run returns zero and **PARTIAL**: the checked scenarios do not establish game-wide parity. Failures, blocked scans and blocked requested checks return nonzero.

Use `--pose PLAYER_CONFIG SKL_OR_DAT SECONDS` for skinned vertices, `--replay-pose FILE INDEX` for the [recorded animation fields](docs/replay-animation.md), `--measure-replay CONFIG DAT` for [motion and timing measurements](docs/physics.md) and `--check-paths CONFIG` for [course-relative path checks](docs/path-validation.md). None of these commands simulates gameplay.

`--check-clock`, `--ride-surface CONFIG X Z` and `--jump-charge PLAYER_CONFIG TICKS` inspect individual movement calculations. [Compare measured movement](docs/physics.md#native-motion-comparison) with `--verify-motion`, or use `--record-input` and `--play-input` for original keyboard polls. They do not turn recorded routes into live races.

[Progress](docs/progress.md) · [Known issues](docs/known-issues.md) · [Engine](docs/engine.md) · [Formats](docs/formats.md) · [Architecture](docs/architecture.md) · [Research](docs/research.md) · [Compatibility](docs/compatibility.md) · [Third-party software](THIRD_PARTY.md)
