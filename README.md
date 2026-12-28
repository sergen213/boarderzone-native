# Boarder Zone Native

[Download the Linux x86-64 preview](https://github.com/sergen213/boarderzone-native/releases/tag/v0.2.0) · [Build from source](#build-and-test) · [Known issues](docs/known-issues.md)

The system-linked preview requires an **x86-64-v3** CPU and current Arch Linux or CachyOS system libraries, including `libcrypto.so.4`. Install the [runtime dependencies](docs/packaging.md#linux-preview-download), verify the download against `SHA256SUMS`, then run the executable AppImage or extract the archive and run `AppRun`. On other systems, build from source. The download does not include game data.

Native Linux development preview for user-owned **Boarder Zone** and **Supreme Snowboarding** installations. Includes experimental solo and championship races, time trials, trick events, an importer, replay viewer and editing tools. This is **not** the complete game. The original program still runs under Wine for developer comparisons only. The native program uses your data, not the Windows executables or DLLs.

Run the AppImage or `build/boarderzone-native`. Choose a game folder, archive, ISO, CUE sheet or the disc's Setup.exe, then **Import**. Use **Storage** to choose a drive or migrate an installation. By default data goes to `$XDG_DATA_HOME/boarderzone-native/game`. Pass `--game-dir PATH` for a specific folder or `--portable` for storage beside the application. Never install over the original game folder. [Supported media, languages and repairs](docs/import.md).

Choose **Tools → Original game menus** to play Arcade or Practice through the installed selectors. Alternatively choose a rider, board, course and lighting on **Tracks**, then **Ride solo (test)**. Check **Goofy** to start with the opposite foot forward. Without saved settings the game starts on Alpine Easy in daylight. Try Village Easy at night for the truck approach. Hard courses are previewable before they unlock. **Characters** and **Boards** browse all installed assets independently of your racing selection. Movement, falls, camera, sound and results are experimental.

- Left/Right steer, Up pushes or tucks, Down brakes. Hold Shift to edge.
- Hold Ctrl to charge, release to jump. Alt modifies airborne gestures.
- Use **Original game menus → Options → Controls** to rebind the keyboard or choose **Keyboard**, **Joystick** or **Mouse**. The initial choice comes from `Saved_Data/Control_Config.txt` when present. The native app remembers your choices separately and leaves that file alone. Unplugging a joystick temporarily returns control to the keyboard. **Hall of Fame** shows course times and trick scores.
- **Options → Graphics** selects the game's original detail level. Choose **Custom** to adjust textures, shadows, lighting and board trails. **Display and effects → Accessibility** adjusts menu and HUD size, focus highlighting and reduced motion. With motion reduced, pages change immediately and previews and background movies stand still. Use Up and Down to scroll results. Display settings are also in the launcher’s **3D settings**.
- The disc opening movie plays before the original menus if installed and enabled. It needs `ffmpeg` on your PATH. Press a key or click to skip. Set **Opening movie** under **Accessibility** to override the imported preference. Reducing motion skips it unless you explicitly select **Play**.
- The original menus play the snow movie from your disc. If the supplied background says **Animation not found**, your installation has the original error movie but not the snow movie. Import the full disc for snow and trophy animations.
- Navigate with the D-pad or left stick. Use the bottom face button (A) to accept and the right button (B) to go back. In forms the right shoulder moves focus forward and the left shoulder moves back.
- With **Joystick** selected, steer, tuck and brake with the left stick or D-pad. Hold A to charge, release to jump. B combines edging and trick selection. X changes camera, Y returns to the track, the left shoulder pauses, and Start opens the menu. On supported pads, the local rider’s speed and steering control vibration on the snow. This uses the rumble motors, not force steering. For a direct launch, set `BZ_JOYSTICK=1`.
- With **Mouse** selected, press the left button to center the controls and charge a jump. Release to jump. Move left or right to steer, forward to tuck or back to brake. The controls hold their position when you stop moving. A fresh mouse starts at the upper-left limit, not the center. Space pauses and frees the pointer. For a direct launch, set `BZ_CONTROL_DEVICE=Mouse`.
- Esc opens the in-game menu. Use the mouse or arrows and Enter. Esc declines a confirmation or closes the menu. In a Network Race, the race stays paused until every player closes their menu.
- F1 moves nearer (including first person), F2 moves farther and C cycles views. During a fall, first person temporarily switches to a chase view. Space pauses, Backspace returns to the course and R restarts. If a riding action uses C, Space, Backspace or R, the displaced shortcut takes priority on F1, F2, F3 or F5 respectively, unless that function key is also bound.
- If the chase view crops the board, select **3D settings → Smooth follow and clear terrain crests**. This also removes camera roll.

For **Arcade race**, select a downhill track and check **Arcade race**. You start first on the grid against computer riders. The results include estimated times for rivals still racing after the finish window. This is a one-off race: no qualifying, ghosts, championship points or changes to the installed record table.

For **Practice**, select **Practice / Easy** on Tracks. Choose the lighting and optionally enable **Guide rider**. Follow the guide or take your own line through both checkpoints and the finish. The guide is also available in Time trial. It cannot collide with you or affect your time.

For a **Big Air** or **Halfpipe** run, choose a Ramp or Halfpipe on Tracks. Hold Ctrl to load a jump and release at takeoff. In Halfpipe, launch near a marked wall to qualify for points. Crossing a finish gate shows the score. These are experimental single runs, not a tournament. The optional Guide rider shows a line but does not supply your score.

Practice, Big Air and Halfpipe show the landed trick below your speed for up to five seconds. A fall can replace the name with **FALL!**. Practice doesn't award trick points.

From **Championship**, choose a player or use **Create Player** to pick a name, rider, board and stance. **Exhibition** asks for Pipe or Air first. Select a row and press **OK** to open that player's events. Windows players marked **(005)** open as new native copies after confirmation. **Delete Player** removes a native entry from the list only. It never erases saved rounds or changes Windows files.

The club page shows your next venue and the standings. Choose **Next Race** to qualify by Pipe, Air or Time Race, or **Skip** to set the grid without riding. Once the grid is set, **Next Race** starts the race and **Change Board** is locked until you finish. **Esc** on the club page opens **Load / Save / Quit**. Save adds a snapshot. Load returns to player selection. Neither overwrites earlier rounds.

**Tools → Championship (test)** opens the profile window. Choose a name, rider and board, then **New** and a new folder outside your installation. You can also import a copy of a version 005 `Savegame_N.sav`. Choose **Resume folder** to open a native profile, **Profiles** to switch between previously opened players for this installation, or **Copy as** to continue with a different name in a new folder. A copy starts its own save history with the current progress, not earlier snapshots.

Try the preview on a copy of your native profile. It reads versions 1–3 of native Championship snapshots, but older builds cannot read the new version 4 snapshots.

**Export .sav** writes a [Windows 005 save](docs/formats.md#saved-players) under a new folder, without changing the open profile. The command-line equivalent is `--export-career PROFILE NEW_DIR`. The export contains only one player in slot 0. **Do not replace an existing `Saved_Data` folder with it.** Keep the native profile for qualifying results and save history.

Practice leaves the standings alone. Qualify by time to the first checkpoint, Big Air or Halfpipe, or skip qualifying. At the finish, press Esc and choose **Race!** after qualifying or **Next Race** after racing.

Exhibition results show each rider’s judged scores, separate from club points. Every third race or Exhibition event opens the completed club's ceremony instead. Its ranking shows the series totals before the next club starts. Press Enter or click the forward arrow to continue.
 
**Retire Race** and **Quit Championship** both consume a live championship race. Retire scores the incomplete field; Quit uses the times already posted. To leave an unfinished race without advancing, close the window instead. Each round adds a native snapshot and leaves older snapshots intact.

For **Exhibition**, open that same profile and use **Discipline** to choose Big air or Halfpipe. **Practice** does not count. **Compete** ranks your run against other club members. After three events on the same mountain, your standing determines the next club. Each discipline has separate points and progress. Downhill promotions unlock boards. Choose an available board and click **Equip** before qualifying. Finish any qualified race before switching boards or competing in Exhibition.

To **race the course record**, select a numbered replay on Tracks and check **Time trial**. Choose up to five ghosts, **Select all**, or clear every box to race the record alone. Ghosts start at the countdown and cannot collide with the rider. **Next** counts down to the next record split. **Record** shows your gap to the fastest saved run; the right clocks compare individual ghosts. Positive means you're behind. Finish rank compares your time to the course's saved times, not just the selected ghosts.

**Records** shows local standings, starting with the installed table. **Local records** adds completed Arcade races, trials and trick runs at the finish, before a restart. If a Time trial qualifies for the local Top Five, choose **Yes** to save the ghost or **No** to keep just the time. Use the mouse, arrows and Enter, controller, or Y/N. Esc keeps just the time. Uncheck Local records to race the original ghosts again. The profile window records finished races and Exhibition events automatically. Results are separate for each edition, outside the installation.

Arcade Race, Time Attack, Practice, Big Air, Halfpipe and Championship events automatically replay after the finish and any ghost prompt. The replay shows the riders' recorded motion, including the short wait for the standings in a field race. In Time qualification the first checkpoint counts as the finish. Outside a field race, Enter starts playback immediately at the finish.

During playback, use `-` and `=` to change speed through a stop and into reverse. Enter rewinds, Space hides or shows results, C switches camera and Esc opens the finish menu. Continue resumes where you left off. Replaying does not post a second score. Championship races, qualifications and Exhibition competitions cannot be restarted in place. A completed replay with a named output file also needs a new launch to record another attempt.

To save your own run, check **3D settings → Save completed ride as a replay**. Choose a new `.dat` file when starting. Finish with all checkpoints and exit the race to save. Restart discards the current attempt.

To open saved runs, select their course on **Tracks** and choose **Add replays**. Local DATs do not identify the course. Check the map, rider and duration before playing. **Remove** forgets an entry without deleting the file. Select a local run and choose **Time trial → Local ghosts** to race up to five. **Export video** saves a lossless MKV from the current timeline position with FFmpeg.

To **watch** instead, choose an original replay or guide, click **Play route**, and select 0.25× to 4×. Drag the timeline or use its arrow keys to inspect individual samples. AI paths have no verified playback clock and are scrub-only. The Missing tab distinguishes required files from optional disc music and movies.

Select a replay or guide on **Tracks**, then **View course in 3D** to watch the selected rider and board follow the recording. Use **Compare** to add a tinted ghost. Space pauses, R toggles riders, H toggles the replay HUD, C switches chase cameras, F toggles free flight and Esc closes the view. **3D settings** controls HUD size, lighting, filtering, shadows, field of view, camera, crosswind and board tracks. The [course viewer](docs/rendering.md) plays recorded motion, not live input.
 
**Characters** opens [animated riders and boards](docs/poses.md). Select an installed recording on Tracks first to see its **Replay blend** in the clip list. The animation viewer uses the selected rider's own skeleton, not a guessed match for the name in the replay.
 
**Tools** opens the [original game menus](docs/rendering.md#original-game-menus), [sound and music browser](docs/sound.md), [mod profiles](docs/mods.md) and [Boarder Zone Studio](docs/studio.md). Studio edits course objects, weather, [terrain](docs/landscape.md) and [AI paths](docs/route-editor.md) in a separate project folder. Keep original game data and private changes out of distribution packages.

## Network Race

Choose **Network Race** in the game menus or **Tools → Network Race** in the launcher. Two to eight players can race downhill using the same native build and edition. In the game menus, use **Connection settings** to choose an IP and port or **Search LAN** to look for advertised races. Choose a rider and board, then select **Ready**. The host chooses the course and starts the race. Esc opens the command menu and pauses the race for everyone. The race resumes when the last player closes that menu. Confirm **Quit network game** to disconnect. A host can schedule multiple rounds. Windows multiplayer is not compatible.

Use a trusted network. The default bind address is local to your computer. Update all peers to network protocol 19 together. Scenery collisions have changed, so record new inputs for solo, Arcade, Championship and network races. Saved progress and original DAT replays still work. [LAN setup, private sessions, CLI and protocol](docs/multiplayer.md).

## Build and test

The Linux build is from C++ source. It does not require Windows binaries, a decompiler or the private reference workspace. Import game data separately to play. See [reconstruction coverage](docs/progress.md#whole-game-reconstruction) for what has and has not been recovered.

See [dependencies and packaging](docs/packaging.md). With C++26, CMake 3.30+, Ninja and the dependencies installed:

```sh
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build --parallel 6
ctest --test-dir build --output-on-failure
build/boarderzone-native --help
```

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
 
`--self-test-json` scans the installation, then checks the Village Easy countdown, push, jump, rider pose, recovery and restart. With the course's `Replay_0.dat` it checks the recorded clock, gate crossings, transforms and sampled poses. A separate rider follows that line using only keys, crosses both checkpoints and finishes. Missing that recording blocks those two probes, not the installation scan. A changed course or recording may prevent the test rider finishing. On Village Big Air, a second input sequence checks a judged landing, a fall and recovery, the finish and a repeat after restart. This probe needs the original checkpoint-free layout. The check also creates and reloads a temporary Championship outside the game, without opening your profile.

Optional checks work with either `--self-test` or `--self-test-json`, separately or together:

- `--test-audio` compares all four Village gate sounds against the installed `beep.au` on a silent SDL dummy output. It uses the solo run's actual crossing events and a simulated clock. No speakers or saved device preferences are used.
- `--test-loopback` races two native peers through both splits and the finish using `guide.dat`. It opens a temporary TCP listener only on `127.0.0.1`, without discovery.
- `--renderer=opengl` or `--renderer=vulkan` submits four hidden Village replay frames on a working display. Otherwise no display is needed.

Inspect `native_checks`, `failed_tests` and `skipped_tests`. Skipped checks include nested paths such as `native_checks.big_air`. A successful run returns zero and **PARTIAL**: two Village scenarios do not establish game-wide parity. Failures, blocked scans and blocked requested audio, loopback or rendering checks return nonzero.

Use `--pose PLAYER_CONFIG SKL_OR_DAT SECONDS` for skinned vertices, `--replay-pose FILE INDEX` for the [recorded animation fields](docs/replay-animation.md), `--measure-replay CONFIG DAT` for [motion and timing measurements](docs/physics.md) and `--check-paths CONFIG` for [course-relative path checks](docs/path-validation.md). None of these commands simulates gameplay.

`--check-clock`, `--ride-surface CONFIG X Z` and `--jump-charge PLAYER_CONFIG TICKS` inspect individual movement calculations. [Compare measured movement](docs/physics.md#native-motion-comparison) with `--verify-motion`, or use `--record-input` and `--play-input` for original keyboard polls. They do not turn recorded routes into live races.

[Progress](docs/progress.md) · [Known issues](docs/known-issues.md) · [Engine](docs/engine.md) · [Formats](docs/formats.md) · [Architecture](docs/architecture.md) · [Research](docs/research.md) · [Compatibility](docs/compatibility.md) · [Third-party software](THIRD_PARTY.md)
