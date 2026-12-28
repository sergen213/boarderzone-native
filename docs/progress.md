# Preservation progress

**Development preview. Stable release blocked.** `--self-test-json` checks assets, Village Easy replay playback, a key-driven solo finish, a Village Big Air landing and recovery repeated after restart, and a temporary save. Add `--test-audio --test-loopback` to compare silent gate playback and finish a two-peer race on the same machine. The [matched US Time Attack](#native-motion-checks) is a separate, course-specific result.

| Goal phase | Evidence and next acceptance gate |
|---|---|
| 1. Investigation | [Research](research.md), [repository audit](repository-audit.md), [reuse](reuse-matrix.md), [disc comparison](compatibility.md), [engine identification](engine.md). The same SurRender runtime is present on both media. No Cine decoder reuse. Original dynamic baselines still required. |
| 2. Foundation | C++26 data library, Qt import and catalog, SDL mesh diagnostics, CLI and private test path. Test both editions independently and keep original files read-only. No original-code runtime. |
| 3. Resources | [HX, config, trajectories, scores](formats.md), [media](media.md), [terrain](terrain.md), [material binding](hx-materials.md), [poses](poses.md), [replay blends](replay-animation.md), [sound](sound.md), [music](music.md), [menu resources](rendering.md#original-game-menus). No in-game event or mixing parity. |
| 4. Village at night | One US Village Easy Time Attack matched all 18,652 observed movement steps from keyboard input alone, including the finish and runout. Lighting, cameras, weather and the rendered picture still need matched comparisons. |
| 5. Original functionality | [Physics and replay](physics.md) cover solo runs, Practice, time trials, trick events and championship series. [Original menus](rendering.md#original-game-menus) include player selection and creation, club standings, qualification, equipment and disk options. Both editions' [Network Race](multiplayer.md) selectors and waiting rooms were checked on loopback, and result pages with archived two-round reports. The separate native protocol is not compatible with Windows. Still need matched original events beyond the solo comparison, unlocks, records, complete scenery and original save interoperability. |
| 6. Modernization | [Rendering checks](rendering.md#benchmarks) cover course/weather captures, frame timing and draw costs. Hardware budgets and original visual parity remain open. |
| 7. Studio and mods | [Studio](studio.md) creates original downhill courses and template variants and edits placements, fences, weather, surface sounds, materials, [height deltas](landscape.md) and [AI controls](route-editor.md) in separate projects. [Profiles](mods.md) support ordering, dependency checks, conflict reporting and safe mode. The starter layout is straight. |
| 8. Production | [Build and package](packaging.md) locally. Release requires original-versus-native, hardware, OS, CI, security, license and private-content gates. See [known issues](known-issues.md). |

## Whole-game reconstruction

**Linux builds from source; Windows behavior is not fully reconstructed.** Follow [Build and test](../README.md#build-and-test) to rebuild with CMake and Ninja. Only the game assets are imported. The [private analysis](../handoff/01-workspace.md#whole-image-inventory) is optional and does not generate or link game code.

The [image manifest](../tools/native_modules.tsv) pins 45 runtime images per edition: the host, two companion programs and 42 DLLs. Thirty images are byte-identical across the two editions, leaving 60 distinct binaries. This scope includes engine and renderer variants, not installers, uninstallers, Windows redistributables or duplicate copies of the same binary. A preferred address by itself is not an identity.

| Original image | Candidate starts | Zword complete | Zword partial | Native rule rewritten | Native slice only |
|---|---:|---:|---:|---:|---:|
| US BoarderZ.exe | 1,486 | 457 | 1,029 | 35 | 336 |
| EU Supreme.exe | 1,621 | 304 | 1,317 | 31 | 334 |
| US Supreme_Game.dll | 10,502 | 2,894 | 7,608 | 404 | 1,145 |
| EU Supreme_Game.dll | 10,500 | 2,892 | 7,608 | 404 | 1,145 |
| All 60 distinct images, including the four above | 47,235 | 13,774 | 33,461 | 1,011 | 4,991 |

**How the counts were obtained.** The Zword sweep found 14,645 candidates. A radare2 scan added 19,159 starts, data tables added 5,503 (including 11 single-slot tables identified by class metadata), and aligned code after padded returns added 5,930. Another 153 starts came from manual review and 1,845 from independent Ghidra discovery. Among the manually reviewed entries are 83 bodies reached by jumps over eleven padding bytes and the two sound stream workers passed to a thread launcher. For example, the high-time sort passes the constructor for 16 temporary lists as an argument (US `0045fb50`, EU `0045fa20`). Both game DLLs pass `1000a990` and `10010950` to the array constructor loop rather than calling them directly. The same pattern exposes three more element constructors in the shared renderer, software driver and Glide driver. Four other images contain the complete array loop with no direct caller identified. Each Zword result is keyed by image hash, address and artifact ID. Reading it back checks retrieval, not correctness.

**Second decompiler.** Independent discovery and a separate pass seeded from uncovered starts produced text for 47,056 non-handler entries (36,831 without reported warnings, 10,225 with warnings). Of 161 candidates inside those bodies, a fresh import produced 110 warning-free and 50 warned renderings. Across all three passes, 24,373 Zword partials have warning-free alternate text. The seven candidates without alternate text are in the EU host: five failures, `00462046` outside any recovered body and `00461836` still inside another body. The other 12 candidates are exception actions with their own text and reviewed rules. The independent scan retains 28,627 compiler exception entries including 36 failures; these are not additional game routines. No raw status has been promoted.

**Shared bodies.** The [private report](../handoff/01-workspace.md#whole-image-inventory) keeps both the containing body and the alternate entry. Of the 161 overlaps, 153 have behavior notes; eight EU host cases remain unclassified. For example the announcer jumps from US `100e3853` to `1010c8d0` and EU `100e37b3` to `1010c830`. Both queue updates have a real second entry. For 34 mixer entries, the supposed parent starts in the preceding block's relocation data. In contrast, six accelerated transform targets select paths inside loops, and a shared return at the end of an exception action does not establish a destructor.

All 60 Zword discovery indexes remain partial. For example, 46 apparent starts in the two sound libraries are mixer relocation records, not executable routines. An indirect target can be missed; a pointer, thunk or aligned branch target can look like a distinct function. “Complete” is the tool's status, not proof of the original signature or semantics. Even within the initial sweep, 2,126 of its 4,813 complete results used assumptions. Neither the candidate count nor code size is a valid denominator for percentage of the game ported.

**What has been reviewed.** The [source ledger](../tools/native_functions.tsv) links 6,002 entries to specific behavior across 219 native source files. A rewrite covers the named rule; a partial link records only part of the original routine or a deliberate difference. A test path is not a differential comparison.

Of the 41,233 entries without a native link, 21,997 have [original behavior notes](../tools/original_rules.tsv), 2,174 others jump through import slots, 3,784 handle stream lifetimes and 6,036 have a scene registration, factory or method identity. Class metadata and code identify another 3,002 teardown routines, 1,474 calls through base interfaces and 18 scene callbacks. Startup and exit registrations account for 1,424 more entries, and another 152 read the shared course context. Another 695 match reviewed container operations exactly, without identifying the object type. A further 174 identify SurRender class operations and heap helpers. The remaining 307 are unclassified. This is not a count of missing features.

**Names and behavior are separate.** The report has names for 46,948 entries, including 892 from Ghidra. Another 287 still lack names. All 21,002 indexed starts across the two game DLLs have names; 3,098 have native links. An import or class name does not establish the full behavior of a function. All 10,790 distinct indexed virtual method targets across the 60 images have names. Only 1,825 also have a native link. Eleven EU host targets are identified only by matching their 58 table positions against the US executable. Their bodies remain unresolved.

The startup tables identify 430 additional initialization and cleanup pairs. In 266 cases both ends refer to the same static string buffer, and in 24 they share a circular list sentinel. For the others, the table proves the call and exit registration but not what the callbacks do. Sixteen entries have reviewed playlist, sound configuration or safety editor rules.

**Scene objects.** Each game DLL registers 414 names with 406 distinct factories. Start, both checkpoints, finish, safe planes and collision planes share one factory, but only the first four create timing gates. The four timing marker classes also share a factory. Across both editions the private report identifies 3,312 registration and teardown entries, 812 factory entries and 2,804 methods. These counts include 892 entries in one or both ledgers.

**Class identities.** Primary and secondary virtual tables identify owners for 10,790 entries. For 2,250 pairs, the caller destroys the object and frees storage only when the low flag bit is set. The report distinguishes this caller from the destructor body. Another 110 entries restore their own table and conditionally free storage without a separate destructor call. Together these identify 4,610 entries, including 3,964 partials, without claiming to know everything each class releases.

Of 1,486 verified calls through base interfaces, 1,438 lead to destruction. In both game DLLs, `Space_Object` has separate `Geometry` and `Physics` interfaces. Their entry points subtract `0x28` and `0x2c` respectively from the object pointer before jumping to the same destructor. These are two entry points, not two different object lifetimes.

The scene loader appends each recognized initializer to its list before reading its configuration and calling its load routine. Shutdown takes initializers from the tail. Five of the six lists call a cleanup routine before unlinking and deleting each object; the sixth skips that call. Of 1,560 identified load and cleanup callbacks, 550 return immediately.

All 1,010 nonempty callbacks have original behavior notes. `Camera` places a replay shot; `Camera_Class` loads and clears editor guide resources, not chase settings. `Map` registers the course map separately from the HUD, and `Fence_Mesh` registers panel definitions for loading on first use. These findings do not establish that the native code reproduces the original caches or scene lifetimes.

The original ledger records 26,867 rules, 4,870 of which also have native links. It keeps open questions on 4,198 rules, including 572 across the two gameplay DLLs. For example, the `Tree_Fir_1`, `Tree_Fir_2`, `Train_Car` and `Train_Car_Log` classes each clean up two cached parts. Their cleanup clears a companion pointer before deleting the corresponding model, but the companion's payload type is not established.

The original solo rival selector first looks for an unused path with a recorded time of at least 600 seconds. The original empty replay contact query returns `0x38`; native playback rejects empty recordings.

The original network server awards 10, 6, 4, 3, 2 and 1 points in finish-report order. Native [network races](multiplayer.md) use the same awards, processing finishes by simulation tick and then lane. They do not receive separate Windows finish packets. The single-player championship still uses five scoring places.

For scene objects, the base geometry and physics queries report a missing interface. Concrete implementations instead return an adjusted pointer while preserving null. The triangle intersection routine at `10001730` in both gameplay images keeps the first two hits for counts two and four. With three hits it keeps the first and chooses between the next two by distance from the first. The first distance is rounded to float before the comparison; equality selects the second hit.

**Riders and finish timing.** The race manager keeps replay ghosts, local riders, remote riders and computer rivals in separate lists. Both editions place the ghost registration routine (`10094310`) immediately after the preceding return, without padding. Playback clones local riders and computer rivals, not remote riders. The post-finish clock advances after actor updates only when the rider reports positive finish seconds. Missing splits produce zero. The clock does not use the rounded result shown to the player.

Live place is one plus the number of computer or remote opponents already finished or farther ahead on the Z axis. A tie in Z alone does not count. With no tracked rider, or once results are locked, place stays unchanged. Passing a null rider to the camera selector leaves its previous target intact. The optional red overlay follows rider position and rotation at 20% opacity; it does not correct the pose.

Both editions use the same math library to initialize empty replay poses and orient the sound listener. Empty poses start with an identity matrix. The single-vector listener setter crosses forward with the positive X axis, without normalization. A parallel direction therefore produces a zero second axis. The two-vector camera path supplies both axes directly.

Of the rewritten rules, 647 have partial Zword output. For example, the pilot reset overrides the initial route cursor, the Halfpipe marker count keeps complete pairs within the low 16 bits, and the trick judge clears the caption even without a spoken verdict. The [time-trial restart](physics.md#live-downhill) follows the original distinction between replacing the last recording and pushing it out of the table. The Windows network transport and device clocks remain separate from the recovered pose and timing calculations.

**Manual resolution.** The rider controller's eleven-way dispatch table starts at G `10096c48` in both editions. Its helpers return byte decisions or x87 values that the decompiler can leave unknown. The instructions distinguish inclusive stance time from strict reverse speed, tie-breaking toward X on impact, and snapping at the last animation step (US `100d2eb0`, EU `100d2e10`). The ledger records these rules without changing the raw Zword status. Other recovered decisions include [shared route speeds and edition-specific Halfpipe judging](physics.md#exhibition-series), landing names and secondary ghost selection. Original device feedback, replay camera restarts and route statistics are not covered by those rules.

The signed projections at G `1008ed40` and `1008efb0` use the same travel plane but do not round the projected axis at the same point. Landing audio uses the transverse cosine. The board trail uses both signs to choose a diagonal and the forward magnitude to move the corners toward the middle of each edge. This is independent of the [recorded cant angle](replay-animation.md) at `1009f140`.

**Native evidence.** Replay loading accepts the complete declared samples without an unused tail. AI steering and judge settings retain their original defaults for omitted fields. Chase switching uses rider-relative transitions, and first-contact landing speech no longer depends on a known impact gain. The focused Release and ASan/UBSan sets passed 34 tests each. Fresh US and EU data-only imports passed the native checks including dummy audio and loopback; the overall self-test remains `PARTIAL`. All five archived US motion sequences matched for 26,356 ticks. Private software-rendered chase views showed the rider and clock; camera switches were tested numerically. These checks do not establish EU movement parity, exact Windows images or sound, complete AI behavior, or hardware readiness. See [release gates](#release-gate-audit).

**SurRender.** Of 3,760 indexed starts in the shared `sr.dll`, 3,359 have behavior notes. Only 74 have a native link. For example, the original renderer clamps the fog color before blending, but its sphere test rejects external tangency while the native viewer conservatively keeps touching bounds. Identifying a library operation does not show that the game uses every branch.

## Local evidence

Release CTest: 16/16 passed, including private Qt offscreen drag-and-drop import, Village Easy route playback and AI path scrub. All 15 synthetic data suites passed under AddressSanitizer and UndefinedBehaviorSanitizer. Development AppImages imported the disc ZIP and the RIP ZIP using `APPIMAGE_EXTRACT_AND_RUN=1`. The managed Boarder Zone installation contained 5,296 files and the Supreme Snowboarding import 6,339, including importer metadata. Checksums of both original ZIPs were unchanged.

| Resource check | Boarder Zone | Supreme Snowboarding |
|---|---:|---:|
| HX databases | 326 | 350 |
| Meshes | 798 | 953 |
| Vertices | 44,272 | 64,911 |
| Triangles | 72,530 | 98,267 |
| TGA files | 2,368 | 3,270 |
| Terrain grids / lighting configs | 17 / 68 | 17 / 68 |
| Material tile streams | 56 | 56 |
| Replays / AI paths | 61 / 165 | 61 / 165 |
| AU / SKL / SKN files | 337 / 182 / 19 | 337 / 182 / 19 |
| ADP files decoded | 1 | 10 |
| Missing optional disc media | 14 | 0 |
| Level configs with unresolved shadow binaries | 12 | 13 |

Both scans returned PARTIAL with no failures in these structural checks. No original game mode was run. On Village Easy the spline sample at (448,1536) was 120.00297; the central material weights for IDs 0 and 3 were 162 and 93. Replay 0 has 11,574 position samples. The route viewer selects the sample from elapsed time at 100 Hz. The sampling test spans 30, 60, 90, 120, 144, 165 and 240 Hz plus irregular sub-tick times, not a benchmark or physics test.

## Course viewer checks

- Private Xvfb with Mesa software rendering, not hardware performance evidence. `--benchmark-all-tracks 1 --renderer=opengl --width 160 --height 90` submitted terrain, scenery and nine sky draws for each of 17 courses from a clean imported RIP. This is one night view per course, not full-route coverage. Special uses the authored static start and only the primary ground pass. Missing references, fence index 26 and material binding warnings remain.
- Village Easy night, replay 0, sample 7600, 960×540 Classic: 1,477 draws and 1,202,273 triangles on both Vulkan and OpenGL. Normalized image RMSE 0.000935615, **not identical**. A direct seek matched the same backend's fifth consecutive sample starting from 7596 byte for byte. The AppImage with disc data matched the native RIP Vulkan image; the portable archive matched the native OpenGL image.
- Inspected night, day, cloudy and sunset frames. Tested a Qt launch on a private X11 display, free flight and portrait resize. The night snow appears bright cyan in places and the finish view can point into the slope. Original color balance, depth, shadows, configuration behavior and high-refresh performance are unverified. These baseline images use rasterization only.
- Vincent's neutral pose produced 34 bones and 600 high-detail vertices, with the first vertex matching the independent measurement in [poses](poses.md). Also sampled Vincent's Indy and Akiko's neutral pose. Tested one original ADP block through SDL dummy audio, not audible timing.

## Original resources and Studio checks

- The disc sound browser previewed a mono 11,025 Hz WAV and a stereo 22,050 Hz ADP. The browser now also accepts 8-bit mono and stereo PCM WAVs. The selected folder persisted. In a Vulkan ride, **Next Music** used a custom song without advancing the original playlist. Moving the folder produced a warning and resumed original music. **Restore original music** removed the setting. Checked with dummy audio, not by listening.

- In a private X11 display, used the original Main and Arcade layouts, watched the transition and inspected the four-step Time Attack sequence. At 1280×540, the same pointer mapping reached Arcade and returned via the back arrow. Both regional installations rendered the same offscreen still main page. This is not a Windows frame comparison.
- Loaded Vincent and Akiko with their respective skeletons. On both Vulkan and OpenGL, captured Vincent in his default stance and at 0.38 s of Indy. The OpenGL render of the Alpine halfpipe guide at sample 1396 matched the directly sampled Indy clip at 0.3995998204 s byte for byte. This checks authored-space selection only. Played Village Easy guide blends in the Characters viewer. The original flip and leg solver remain unapplied.
- Village Easy night, Enhanced, 512×288, sample 1800.5 with tracks, wind, another recording, smoothed camera, board powder, 150% snowfall and 30% haze: `tests/compare-renderers.sh` produced normalized RMSE 0.00938016 between software backends. Each backend's direct seek was byte-identical to the third frame starting at 1798.5. The 17-course night sweep also submitted terrain, scenery and sky on the disc import. Inspected the three chase views on OpenGL with recorded leg correction: camera 2 at sample 450 cropped the lower rider; night snow still appears too bright at full sunlight.
- Camera and snow-contact tests passed in Release and under ASan/UBSan, including a crest, a one-tick spike, no spray during flight, a single return to the surface and a discontinuity. The launcher test passed and private mouse input launched Village with the new settings. The packaged disc viewer at sample 1800 submitted 64 flakes at 25%, 512 at 200%, and 26 powder particles with snowfall disabled. Both original archives imported again with zero failed self-checks and status `PARTIAL`.
- The sound browser listed 347 disc entries and nine songs in each playlist. SDL dummy playback exercised menu and snow AU samples and stereo music. Selection stopped playback; the adjusted music level persisted on reopening. No audible timing, attenuation or spatial mixing claims.
- Studio saved a new Village tree, ambient intensity, a sculpted height delta and one AI X coordinate. Only bytes 5 and 6 changed in that 250-record route. Reopened the terrain and rendered the overlay in 3D. On Alpine Easy the shared-terrain warning named Hard and Medium; cancelling left an empty project. The [path report](path-validation.md) is geometric, not an AI completion test.
- The packaged AppImage rendered the menu, the recorded rider on Vulkan and an edited Village profile on OpenGL, and played a menu AU through dummy audio. The archive file list contained no original media extensions. Package checksum verification passed.

## Recorded Village run

Village Easy `Replay_0.dat` has 11,574 poses. At 100 Hz the first-to-last span is 115.73 seconds. Its markers (407, 2500, 11272) give 20.93 seconds at the first split and 108.65 at the finish, matching the stored `penguy` row. The second split **is not** a header marker. Independent gate geometry yields approximately 20.921, 78.152 and 108.650 seconds. These numbers describe a saved Cloudy run, not the live Night session below. The original HUD's `00:51:88` minus `+00:30:95` at checkpoint one is consistent with a 20.93 reference.

`build/test_race_timing "$GAME" "$DISC"` checked all 61 v5 recordings per installation. The two-tick plane crossing and original countdown reproduced first movement and all 270 start, checkpoint and finish markers in the 90 numbered ghosts. Score prediction agrees at both splits and the finish for **41 of 41** Boarder Zone and **45 of 45** disc entries with matching rider names. Four Boarder Zone slots had different names and were not counted as matches. Village Hard slot 0's apparent one-centisecond discrepancy is explained by truncating the accumulated float clock rather than dividing the tick count by 100. `--measure-replay` retains the independent geometric comparison.

The US and disc recordings have 179,459 and 179,516 no-contact samples respectively. Village Easy slot 0 has 24 complete losses of contact; the longest lasts 4.92 seconds. This differs from the longest terrain-clearance estimate because the recorded flag includes object hits and all four probes.

## Native motion checks

Separate US Arcade → Time Attack observations used Village Easy at night, Akiko, Rossignol Stylus and no other riders. `--verify-motion` compares numerical values exactly at each observed operation. No shipped game files or private traces are needed to run the synthetic tests.

**Full US Time Attack, simulation 3.** The original used ordinary keyboard events, with no writes to the rider or the course. `--verify-ride` reproduced 301 countdown polls, 18,347 physics steps through the finish and 305 more observed steps with the clock stopped. All positions, linear velocities, orientations, airborne flags and three board probe heights matched exactly from keyboard input alone. Four falls recovered automatically. The native gate ticks were 399, 3325, 14089 and 18647. Replaying those keys through `--play-course` also reproduced the original saved row's **29.26, 136.90, 182.45** and sixth place. The original replay table displayed `03:02,44`, not the rounded save value.

`--verify-motion` separately matched all 18,953 keyboard polls, 18,652 material lookups and 18,652 integrations. The trace-fed comparison included nine sweeps and twelve separations. An independent measurement of the 46 non-safety fences matched the panel identifiers and spans of all 893 panels. The collision bounds and first indexed vertex matched on all 652 panels with a collision mesh. This does not compare every vertex or establish the seed for randomized meshes.

**Village Easy truck contact.** With neutral controls in both editions, published speed fell from 12.94094 to 2.78342 m/s at tick 604. The US reference capture and native Classic frame both showed 00:00:73 and 040 km/h with the truck on the right. The archived 680×510 image includes a cropped window: the client was 1280×1011 at (3,22) on a 1280×960 root. Accounting for this, the left and right clocks, speed, countdown and meter border align without a manual shift. The two images still differ in lighting, snow, rider framing and text rendering. Native windows preserve aspect rather than stretching the HUD to fill the client. The original chase camera checks terrain, not a clear line of sight through scenery. Switching views during a run retains the shared velocity history; starting a new run clears it for deterministic restarts.

A separate six-event mouse script caused a fall at tick 587, dropping from 12.35 to 1.76 m/s. Removing only the truck avoided it. Removing just the van or just the nearby Landcruiser did not. Position, velocity, displayed origin, time and fall state agreed between both editions and both software graphics backends across all four scenes at ticks 586, 587 and 596. These are native cross-checks, not Windows mouse measurements.

The following shorter observations cover other controls and incomplete older trace formats:

- The first [motion comparison](physics.md#native-motion-comparison) matched 1,905 keyboard polls (including 18 simultaneous horizontal directions), 1,604 material words and 1,603 linear and angular integration calls. One material lookup had no subsequent integration before capture ended.
- The extended comparison matched 1,762 keyboard polls, 1,461 material words, filtered steering, cant and squat, 433 airborne and 1,028 ground force calls, 537 directional forces, every corrected probe position, every contact flag and 1,461 final rotation cleanups. Body reconstruction matched all 1,459 calls with sufficient history. Two swept scenery hits replaced the prior state before contact; this trace lacks the replacement inputs, so its result is **PARTIAL**. Both exported keyboard streams replayed exactly.
- A separate 389-step observation captured the post-sweep pose, controls and integration duration. One collision used a 12 ms reintegration within a 10 ms tick. All 389 response checks, force calculations, integration calls, corrected probes, final rotations and 690 keyboard polls matched. This verifies reconstruction given the post-sweep state, not detection of the obstacle itself.
- `--verify-ride` matched all observed positions, linear velocities, rotations, airborne flags and three probe heights from keyboard input alone. This includes hitting the truck and separating from it. The two coasting observations use the same neutral inputs, not two different routes.
- The separate diagnostic using observed poses and contacts passed four complete runs. The two earlier observations lack separation decisions and remain **PARTIAL** in that diagnostic. The instrumented Wine process is not a performance benchmark.

| Observation | Matching keyboard-only steps | Observed steps | Trace-fed steps checked |
|---|---:|---:|---:|
| Turn | 323 | 323 | 323 |
| Jump | 340 | 340 | 237 |
| Straight | 388 | 388 | 241 |
| Coast, model capture | 400 | 400 | 400 |
| Coast, triangle capture | 420 | 420 | 420 |
| Coast, Goofy stance | 420 | 420 | 420 |
| Full Time Attack and runout | 18,652 | 18,652 | 18,652 |

### Native playtest

`build/test_live_ride "$GAME" "$DISC"` checked countdown, push, jump, return to track and restart. Position, velocity, rotation, probe heights, clock, phase, animation state and fall flag agreed for 700 ticks at simulated 30, 60, 90, 120, 144, 165, 240 and irregular presentation schedules, including repeated pose evaluations. These are scheduling checks, not measured render rates.

`build/test_live_ride --finish "$GAME" NEW.jsonl` uses the Village Easy slot 0 line to choose **keys only**. It does not copy motion or race events. Repeat separately with the imported disc. For each edition, play the new recording with `--play-course data/levels/village/tracks/easy/resource_config.txt --ride-script NEW.jsonl --sample 20000 --headless` and optionally add `--compare data/levels/village/tracks/easy/replays/replay_0.dat`. The finish stops the simulation early.

The following 13,525-tick run and all-course checks used simulation 1. Those input recordings are not compatible with simulation 2.

Both editions reached the same night finish after 13,525 ticks, two falls and two manual recoveries. The HUD showed 00:23:96, 01:37:40 and 02:11:31; the last two checkpoint callbacks refreshed the score entries one centisecond later. Adding the ghost left the solo state unchanged. The reference ghost finished in 01:48:65; the native test driver was 22.66 seconds behind. This is **not** a time comparison using the same controls. The game did not write a score file.

The nine Alpine, Forest and Village downhill tracks on each edition reached moving play with a synchronized numbered ghost after 430 ticks, varying the six named riders, ten boards and four lighting settings across runs. The separate full-course runs below use different controls. Private software-rendered OpenGL and Vulkan replay captures agreed within 0.00176 normalized RMSE; direct seek and sequential playback were identical per backend. Neither result establishes pixel parity with Windows.

Zword shows `Supreme_Game.dll` `1004552d–1004555e` computing velocity magnitude and multiplying by 3.6 (`10166160`, float bits `40666666`). `101b8d44` and `101b8d50` hold the padded km/h and clock formats. The native [HUD](rendering.md#recorded-hud-and-lighting) uses the recording's forward position differences instead of access to the live velocity. The selected segment starts at the nearest even index in an exact half-way tie. Speed is blank if the second endpoint lies beyond the declared samples. [Placement and stance evidence](replay-animation.md#on-course-placement) is separate from this timing check.

## Native event checks

All nine downhill tracks finished on both editions as Akiko on Board 1 at night. Run `build/test_live_ride --solo GAME CONFIG INPUT.jsonl guide` and repeat the saved controls with `--play-course CONFIG --time-attack --ride-script INPUT.jsonl --headless --sample 22000`. The driver aims at the Guide's horizontal line using keyboard actions and manual recovery, never writing positions. Repeated finish positions, elapsed times and gate ticks matched the driver on all 18 runs. Steering toward `Replay_0.dat` instead did not reach the finish within the limit on Forest Hard or Village Hard.

Both installations completed the six single-run Ramp and Halfpipe venues with charged jumps and positive scores. The same action scripts on the packaged build reproduced the native results. This measures internal consistency, not original judging parity.

A native Championship series with Akiko, board 1, night, seed 123 and skipped qualifying completed Alpine, Forest and Village on both editions. Five AI riders used the course routes, not replay files. The two Alpine fields drew different routes from the editions' differing summaries. The player finished third on Boarder Zone and second on Supreme Snowboarding, then fourth on Forest and Village on both. Both round transitions kept the player in club 1 and returned to Alpine. Observed ranks are not identical-input comparisons with the Windows game. A paused six-rider race launched from a resumed Halfpipe qualifying grid and returned to that grid on exit.

Arcade mode completed all nine tracks per edition with the player on the first grid slot, five computer riders and no championship points. Eight US and seven European runs had at least one opponent finish before the player. All remaining races were player wins. The packaged build also completed Village at all three difficulties on the disc data. The native Exhibition series completed three Big Air events and three Halfpipe events on each edition; each ceremony reset just its own standings. Finishing and closing the OpenGL window preserved the score and points on resume. The original Windows results and timing remain unverified.

On both editions, three identical Village Easy trials finished in 127.89 seconds, ranking fourth, fifth and sixth. Only the first two took local replay slots. Replaying both as ghosts produced zero differences at each split and the finish. The original table remained unchanged. Loaded trick scores compare at the saved precision, so a repeated unrounded run can finish just above or below its stored score. A resumed Championship profile retained the equipped board; changing boards with a pending grid was rejected.

### Simulation 2

 Both editions finished all nine downhill tracks in Time Attack and Arcade. Steering toward the guide did not finish Alpine Hard solo or Village Medium Arcade within 22,000 ticks. Steering toward numbered line 0 finished both. Practice and all six trick venues also finished on each edition. Separate keyboard runs with charged jumps scored on all six; Forest Big Air needed an extra return to track.
 
 With seed 123, three downhill rounds after skipped qualifying placed the US rider third, fifth and fourth, and the European rider first, fifth and third. Both profiles returned to club 1. Time, Big Air and Halfpipe qualifiers each produced a grid that survived leaving a race early. Each Exhibition series reached its ceremony after three scored events.
 
 Village Easy took 127.51 seconds in Time Attack and 125.22 seconds in Arcade. Two local network riders finished in 127.51 and 125.25 seconds, with identical results on both peers for both rounds. These are native checks, not race comparisons with Windows.

### Simulation 3

Both editions started all 16 venues and finished Practice, all six trick venues and all nine downhill tracks in Time Attack and Arcade. Replaying the saved actions matched the finish tick, gate ticks and position on each run. The steering driver targets a line without copying the rider's position. On Alpine Hard solo the guide timed out; line 0 finished. On Village Medium Arcade both the guide and line 0 timed out; line 1 finished. The unassisted trick event runs scored zero and do not test successful tricks.

Separate keyboard scripts with charged jumps scored on all six trick venues on each edition. Forest and Alpine Big Air used manual returns to the course. Replaying all twelve recordings reproduced the score, finish tick and position. Windows judging has not been compared for these runs.

Village Easy took 129.48 seconds in Time Attack and 133.13 in Arcade by the saved hundredths. On the native network protocol, two riders finished both rounds over IPv4 on the US data and IPv6 on the European data. The two peers agreed on the checksum, results and standings after 13,710 ticks each round. These were local network runs, not Windows multiplayer comparisons.

### Simulation 4

With the revised opponent heading after recovery, Arcade finished all nine downhill courses on each edition. Playing back the recorded inputs reproduced gate ticks and final positions. Village Medium used line 1. Alpine Easy finished fourth on the US installation and fifth on the European one. These checks establish repeatability within an edition, not original opponent parity. Solo inputs still use simulation 3.

### Simulation 5

With camera-aware CPU recovery, both editions finished all nine downhill courses in Arcade. Replaying the same inputs matched each human finish tick, gate ticks and position. Three of the six Village Easy riders crossed by the end of the grace period. In the US run the player finished second in 133.13 seconds. The six riders and classification matched headless playback on both software renderers, at 480×360 Classic with camera 1 and 680×288 Ultra with camera 3. The original US Race independently confirmed the observer cone settings and six allowed distant recovery attempts. It was not a matched opponent trajectory comparison.

### Simulation 6

All nine downhill tracks on each edition finished in Arcade with recorded input. Replaying it matched the human's tick, gates and final position. With the player left idle for 30,000 ticks to avoid the post-finish time limit, all 45 opponents per edition physically crossed both checkpoints and the finish. The latest finish ticks were 16,106 (US) and 16,424 (European). On US Alpine Easy, Vincent crossed the second checkpoint at tick 9,364; on Alpine Hard, Ulrika crossed the first at 3,658. Both missed those gates under simulation 5. These are night, seed 1 checks, not guarantees for every draw.

On US Village Easy with idle controls, all six riders matched for 16,300 ticks at each simulated display schedule (30, 60, 90, 100, 120, 144, 165, 240 Hz and alternating 0.8/27.123456 ms frames). Compared positions, velocities, rotations, speeds, phases, clocks and recovery visibility. Peak racing CPU speed was 47.46 m/s. At ticks 4,239, 4,240 and 4,252 OpenGL submitted six, five and six riders. A zero AI slowdown overlay changed four first splits without moving the player; safe mode reproduced the stock report.

In the steered Village Easy race, the player finished third in 133.13 s. Mike and Craig crossed first, Karl and Ulrika crossed during the grace period and Vincent received an estimated time. OpenGL and Vulkan under software rendering reproduced the headless field and classification in Classic (480×360, camera 1) and Ultra (680×288, camera 3). The Windows Arcade run below had Mike and Craig first too, but a different human trajectory and unknown route draw. Timings, progression balance and opponent movement are **not** matched to that run.

### Village Big Air reference

The US Windows version under Wine completed Village Air at night with Akiko and the Rossignol Stylus. G `100855cf` reported event type 2 and x87 control word `0x027f`. The 94-sample hit reached height 2.72512722, with landing alignment 0.912906587, no grab, rotation or penalty. The stored component floats were 1.02834988 and 2.4648478, total 3.49319768. The result page displayed 1.02, 2.46 and 3.49, recorded first place and returned to Arcade with Air selected. In another session a second restart produced an unknown exception at `Error.cpp:16`; the cause is not established.

Three ramp observations diverged during falls. HTL `100054a0` computes squared endpoint distance before G `1009a8e6` / `1009a94c` rounds to float and takes the square root. Rounding the separation directly can move the rider by one float step and change subsequent velocities.

To repeat the scoring run, use Village Ramp at night, regular stance, no guide. Charge Jump on zero-based ticks 564–638 inclusive; release on tick 639. Leave all other controls neutral. The keyboard-only comparison matched all 1,892 movement steps through the finish at tick count 2,193 and the next 302 steps of runout. The interactive native results table and the three-decimal score bar matched the original numbers, not necessarily its camera or appearance.

Two other runs missed the gate and changed stance. G `1008a9f0` multiplies the default rate by `1.45f` and returns it directly to `1008d826`. Rounding before adding the previous weight changed the cached foot positions, then the probe heights at ticks 2,573 and 2,662. HTL `10005951` also adds the X and Z terms before Y when projecting the board probes. These calculations require solo simulation 5, Arcade 8 and network protocol 6. The ramp comparisons do not establish complete Halfpipe, animation or scoring parity.

With those corrections both missed-gate runs matched from keyboard input through the end of their captures (2,700 and 2,390 movement steps). All 15,270 board probe heights matched exactly. The Village Easy Goofy start still matched 420 steps and the Time Attack finish matched 18,652. These comparisons use the ordinary chase camera. They do not verify the visible board against the snow surface, or the reduced pose update frequency used by some other original cameras.

### Halfpipe movement and replay timing

Zword shows G `10098ace` testing the level’s wall-assistance flag before prediction. G `10098aff` reads the previous wall; `10098b51` checks the next wall only in the air. `--verify-ride` now accepts these observations and rejects a course or weather that disagrees with the flag. The two simulation branches keep independent landing predictions. The current forecast uses separate rounding for the velocity and gravity terms, constructs both possible landing stances and retains the last usable direction within a pass. These are source-level comparisons, not a verified original Halfpipe finish.

The landing changes introduced solo simulation 6, Arcade 9 and network protocol 7. G `10097160` prevents the alternate grab modifier during the finish turn. Original DATs still address the requested record at an exact index; fractional playback shares the same float cursor between position and pose. Original timed playback’s index rounding at exact integer boundaries is not reproduced by the explicit record inspector.

For stance and balance, G `10096d23` and `10096df5` read velocity from the previous completed step, not the working velocity after AI braking. G `10098170` clears that copy at a start or recovery; `1009ba37` publishes the next value after jump impulses. Leg reach and rotation use the original single-precision limits, but the display skeleton still uses quaternions rather than reproducing every matrix store.

The isolated US Halfpipe judge (`100ac5b0` to `100ac850`, before sound) produced a four-component score for a constructed Village card: a flat jump, two straight hits and two rotations, one fallen. The original returns those four floats unchanged at `100ac9a2`. This checks scoring from supplied hits, not the detection of hits during an original ride.

### First-person camera

Both supplied camera lists put First person before the three chase views. The native selector keeps the old chase numbers and uses 4 for First person. G `1001270b–100132e1` uses the head, shoulders and upper spine, not a bone called `fps`. G `10011f2f–100121ff` distinguishes the selected view from the safe view used in a fall. The native implementation keeps the hidden rider's ten-tick camera sampling separate from physics. The original hidden-model update counter also affects raw skeletal helpers; its effect on Windows riding physics in this view has not been measured.

The US OpenGL and European Vulkan captures at 640×360 showed the Village Ramp start shot (tick 5), first-person jump (700), safe chase during a fall (1,443) and finish shot (2,193). The installed-data test also checked restoration after recovery, finish position and score. The six paired software captures, including Village Pipe and a fractional Village Easy DAT sample, had normalized RMSE below 0.00154. These are cross-edition native comparisons, not Windows camera parity. In the paused DAT viewer, returning to the same sample after a seek or camera cycle changed zero pixels. The original DAT cursor rounding and hidden helper refresh during camera changes still need matched original traces.

### Trick displays and Practice

The Practice course tracks hits without assigning a competition score. With Akiko jumping on ticks 564–638, the US Practice runs showed `FALL!` at tick 816 in all four lighting settings. Replaying each recording reproduced its hits, caption and position. The two installations finished the separate guided Practice test at gate tick 9,946 without a score. Village Air still finished with 94 samples and 3.49319768 points.

Software OpenGL captures showed `Air` on Village Ramp and `Lien` after the same jump with Left and Trick on ticks 652–703. Software Vulkan showed `Air` on Village Halfpipe and `FALL!` on Practice at twice the normal HUD scale. These checks cover native readouts, not pixel comparisons with Windows.

### Displayed rider height

Both editions' five Village Easy timed recordings agree on the opening 325 samples of position, leg corrections and contact state. Their countdown Y is −462.168701171875; the guide starts at the uncorrected −462.1336975097656. The [leg filters](poses.md) account for the difference. Arcade and Championship simulation 14 and Network Race protocol 11 use that corrected height for other riders' observations. This comparison does not establish contact or animation parity later in the race.

The original grounded vibration changes both signed leg adjustments. In the supplied Village Easy `Replay_1.dat`, both rise from zero at sample 358 to about 0.000036 at 359, pass through −0.009916 at 378 and return to zero at 381. These are recorded poses, not an observed Windows random seed. Arcade and Championship simulation 15 includes the controller and leg draws in the race sequence.

### Opponent grip

Arcade and Championship simulation 16 uses the [race pilot's grip and tip response](physics.md#live-downhill) in both editions. The constructor called at `10092d52` sets them separately from board tuning. Solo motion traces cannot establish AI trajectory parity.

### Rider configuration

A rider’s physics and animation now share the [initial settings](physics.md#partial-rider-settings) recovered from both releases. The [sequence reader](poses.md#what-determines-the-pose) preserves row-to-row state (`1007d320`), rejects duplicate handles and resolves a grab on use. This is not a guarantee that a partial rig contains the bones, skins or clips needed to finish every event.

### Grab and landing transitions

The supplied Village Easy guide changes from clip 27 to 32, holds at phase 0.45 and begins changing to 30. Landing freezes the two clips at a weight of 0.48. Samples 8386–8520 give the phases and weights for this handoff. At samples 11770–11827 clip 27 instead follows the tumble clock from 0.25 with no direction selected. These checks reconstruct requests from the poses, not the original key presses.

In both regional game DLLs, grab release and landing compare against the target minus `0.004f` before rounding the difference (`1008b5ea`, `1008b87e`). Rounding early can send the grab backwards or delay landing by a tick. A fall during landing only shortens the wait when another state is requested; contact is still required.

### Opponent decisions

Arcade simulation 10 changes rival steering, visibility during recovery, speed compensation and the velocity other riders see at launch. It also follows the original ordering of AI path statistics. Solo recordings and network play do not simulate those pilots and retain their existing versions. The numerical comparisons do not establish matching opponent trajectories over a complete race.

Arcade simulation 11 adds [rider collisions](physics.md) to Arcade and Championship races. Pilots read the grid during countdown, but movement still waits for release. HUD rank and the selected rider's [victory line](sound.md) use forward progress, separately from the final score table. The finish wait projects the human's automatic turn with neutral keys and applies any resulting contacts during visible runout. Late manual pitch input isn't part of that projection. Original multi-rider trajectories and Windows remote-player physics remain unverified.

### Championship profiles

Windows slots can import the board order, level flags and track mask from the adjacent `Saved_Data` files. Native saves preserve stable tie order through consecutive races, including ties after the other heats are merged. Earlier native saves rebuild that order from points and roster order. The Windows reader and writer were checked against code, not a user-created Windows save.

[Windows 005 export](formats.md#saved-players) writes the current player, opponents and availability files into a separate directory. A pending qualifying grid stays in the native profile. Loading an exported slot in the Windows program remains unverified.

### Riding devices

[Controls](rendering.md#original-game-menus) remembers device and key choices. The Windows hosts initialize Keyboard and read a single device name (US `44a62d`, European `44a61d`); the save path writes that field (`44d414`/`44d404`), not a key table. Keeping the eight keyboard assignments between launches is a native convenience. The hosts initialize the bindings at `448570`/`448560`. Both `Main_Menu.dll` versions compare only the edited row at `10016a50`. The configurer handles capture separately at `10015fa0`; the normal menu trigger uses fixed keys at `10019f70`. The Controls radio buttons use the installed press cue (`1000e520`), not the text-field typing cue.

The retail Controls layouts omit the Mouse button. The native menu uses the installed label and radio artwork. Keyboard and pointer selection agreed on both installations. An isolated SDL window reproduced signed relative motion, primary-button recentering and release across menu capture. Both editions replayed a 920-tick mouse, joystick and keyboard recording byte for byte. With protocol 9, two localhost peers agreed on checksum 1637354322 through two rounds per edition. This is not a test of real LAN latency or physical controller hardware.

Private X11 input checks on both editions cancelled a dragged Joystick selection and saved `A` for Jump / Break Trick in 1000×600 and 800×720 windows. In Village Easy Time Attack, mouse motion, jump, pause, resume and Return To Menu produced six recorded samples per edition. Replaying each tape headlessly reproduced its bytes. The US OpenGL run ended at tick 702 and the EU Vulkan run at tick 596; wall-clock input was not synchronized between the two. Virtual controllers covered focus, unplug, reconnect and held commands across modal pages and ride return. DirectInput centering torque and reset pulses are not reproduced.

### Saved runs and sound

Both editions loaded 61 supplied recordings apiece with strict playback checks. A saved Village Easy run (13,454 samples) played against the same input with zero differences at the two splits and finish. The launcher opened two local opponents, exported three frames from a local file (FFV1, 1280×720, 60 Hz), and removed the library entry without deleting the recording. A separate 512×320 export decoded to an identical first frame to the direct capture.

In the Village Easy night truck impact, four sweeps started two collision clips and one Akiko hard-hit clip. The voice-muted run preserved the impact but did not start the rider clip. SDL dummy output and software-rendered views do not verify physical devices or Windows audio timing.

[Spatial stereo](sound.md) uses the chase or trackside listener's velocity for pitch. Rider sounds use the displayed pose and the velocity published to the other riders. Gate sounds originate at the individual trigger, with attenuation disabled after the initial update. Announcer rules support replacement definitions and check references before playback. Speech still draws from a separate random stream; identical words and exact Windows mixing are not established.

### Studio and diagnostics

**[Recording an AI route](route-editor.md#record-a-downhill-run).** On a new downhill with no routes, a solo run created a 65-point path. All five Arcade opponents then used it and finished without recovery on both editions. A missed checkpoint still produced the path; leaving before the finish did not. A charged jump added one control. On Village Easy, 372 sampled X/Z pairs matched the US Windows movement trace at the next physics update. The two native editions wrote identical route bytes. The trace did not record Windows’ AI path output, so this compares positions, not tags or file equality with the original.

[Studio recovery](studio.md#recover-interrupted-edits) covers terrain, snow materials, AI routes and surface sounds separately from the object and weather history. It is a native editor feature, not an extension to the game’s file formats. The original tools expose **Save all** (US `100f5736`, European `100f5696`) and separate height and binary material save paths (`100bb04c`, `100bbc7e` in both).

Studio created three courses in each edition without copying a template. The 384-unit 25%, 640-unit 35% and 1,024-unit 45% runs produced identical files across editions. Both middle courses passed **Check track** with eight start slots, four gates, 104 collision bodies, one recovery spline and eight routes. All six Time Attack runs and all 72 riders in twelve Arcade races finished. In 16 Classic views, switching between four weather settings and two renderers did not change the rider states at tick 931.

In a new US Village Easy project, **New track** created `ridge_north` with 33 AI files and no ghosts. Validation found 14 safety paths, eight grid slots and 1,488 collision bodies. The Studio playtest opened at the new start. Steering with the same button changes as the template race crossed gates at ticks 396, 2,699, 10,014 and 13,709, finishing third. On a separate project a copied fence added ten collision bodies, not a new safety path. In a European project the saved scale and sample 1's jump tag and 0.8 parameter survived undo and redo. The European Village ramp reported one grid slot, two recovery paths, 106 bodies and one replay.

Both editions passed the native start and temporary championship round-trip checks. With explicit software OpenGL and Vulkan, the four-frame replay probes also submitted a rider and visible terrain. The overall result is **PARTIAL**, not a Windows comparison. The missing-installation case returned **BLOCKED** and a nonzero exit.

## Presentation checks

**Live HUD comparisons.** The same-clock Village capture now reads `Player` against `penguy`. Across both editions an installed name, a saved empty string and an explicit name gave three distinct captions. Comparing a changed `0` glyph with the original changed 2,960 pixels on each backend, all within the numeric readouts. The missed-checkpoint test retained `00:00:23` during runout but awarded no time. In two private 585-tick network rounds (one per edition), the OpenGL host and Vulkan guest each drew both riders and confirmed checksum 319083782. These were capped rounds, not full finishes.

**Race HUD.** Both game DLLs register the same display defaults (`10043602–1004407a`). The native [HUD](rendering.md#recorded-hud-and-lighting) reads saved overrides, the FRNK font dimensions, fixed numeric gaps and the first record row. US OpenGL and European Vulkan recorded views at Village Easy sample 1800.5 matched the same backend's defaults byte for byte with a saved US HUD configuration. Hiding the bars and changing speed placement altered the image without changing the clock or speed. A missing custom texture was rejected. Isolated HUD renders exercised prompts, charge meters, map, rank, trick records and replay at 4:3, with additional 5:4 and 32:9 views. The three-second split hold now retains the last displayed clock, using the gate time only when no previous reading exists. These are offline software checks, not a matched Windows race or a LAN test.

**[Original graphics controls](rendering.md#graphics-presets).** On both editions the installed quality page and Custom controls accept mouse input and retain changes after closing and reopening. A recorded Village Easy night frame at sample 1800.5 showed distinct 8-, 16- and 24-bit choices on software OpenGL and Vulkan. Low left tracks but no spray or rider shadow; Very High enabled all three. No original-renderer or hardware comparison. Neither edition supplied compressed variants.

**Board tracks.** The Original option follows `Supreme_Game.dll`'s `Player_Trail` board override (`10051150`, `10051160`), not the general hand/body offset (`1004fd60`). It samples every other update, overwrites partial rows (`1004efb0`), lifts three points along their surface normals, shades the edges and centre separately (`100502e0`, `10050590`) and retires whole strips (`1004f830`). Native playback uses the uncorrected board frame on the 100 Hz timeline. Hand and body marks use separate strips and the rider’s information skin. Computer opponents remove these emitters and retain only the optional board strip. Network opponents use the previous published board, with hand points held relative to the predicted body. Exact activation timing and Windows pixel parity remain unverified. The longer Persistent option remains independent.

**Board powder.** The [powder switch](rendering.md) uses the original per-material dust and stream amounts and uncorrected board frame. `Supreme_Game.dll` checks the last shared probe before updating it (`10110eb0`, `10117330`, `10119e90`), samples the previous probe’s material (`101175d0`, `100c5410`), launches a single particle (`10110f30`) and moves and draws the active pool (`10114d70`, `10113da0`). The separate ribbon uses moving columns (`101199c0`, `10118fe0`), strip breaks and recycling (`10118d00`, `10118f00`), endpoint lighting, mirrored texture coordinates and per-strip triangles (`101195c0`, `1011a030`, `10119880`). Native playback uses 100 Hz updates for repeatable seeks. Original frame-dependent batching, the exact first active tick and Windows frame parity remain unverified. Crosswind is a native addition.

**Mesh lighting.** [HX smoothing and per-LOD lighting](scenery.md#vertex-lighting) replace flat scenery and camera-selected lights on course models. Rider, board, banner and scenery colors are evaluated per vertex before interpolation. Ground, meshes and falling flakes share the original 10-unit lamp lookup. Both object and fence attachments construct ordinary point lights even for a `spot` descriptor. No supported course caller of the separate spotlight constructor was found in either edition. Volumetric shadows and precise Windows frame comparisons remain open.

**Snowfall.** Live snow uses the admitted course cycles and signed speed at paint time (`Supreme_Game.dll` `10140569`, `10041a90`, `100420b0`), installed density (`10041029`), anchor clipping and additive sprites without fog (`100425e0`, `100429e0`), and point lights with inverse-square falloff (`100486c0`, `1000c770`). Lit and unlit flakes round color channels to the nearest even value on ties. [Recorded views and crosswind](rendering.md) still use absolute-time motion. Original random-stream alignment, exact camera history, flake shadows and matched Windows captures are unverified.

**Distance fog.** [Course fog](rendering.md) follows the original detail switch (`Supreme_Game.dll` `100ccd2f`, `100ceac0`) and independent weather defaults (`100dd913–100dd9d5`). The game flags the panorama (`1004dd91`) and submits unscaled distances (`1004e0ba–1004e11d`, `HMG_3DE.dll` `1000b500`). The native backends use linear eye depth. The supplied DX6 driver selects linear table fog (`10003d5a`), but DX7 ignores that range command (`10001de0`) and packs a vertex factor. Matching the original driver's interpolation and all material passes remains unverified.

**Original lens.** The default [course camera](rendering.md) uses the recovered 4:3 plane and 0.1–320 clip distances. Other aspect ratios retain vertical coverage. Saved manual angles remain in effect until the user restores Original. Matching camera motion, optical framing and the rendered image against the same original race is still required.

**Course surfaces.** [Ground](ground.md) separates the authored display levels from board contact, uses two-pass vertex weights and hides solid Void strips. Forest river motion uses the simulation clock. Region boundaries and non-binary authoring masks still need work. Special's missing material files prevent an original race comparison; the legacy texture is explicitly a native preview. Missing shadow maps are generated in memory; incompatible dimensions retain the original clear-grid behavior.

**Shadow map comparison.** With each `Tracks/Easy/night/shadow.qua.bin` omitted in memory, both editions produced the same native grids, terrain contributions and triangle hit counts. Counts below compare depth bytes only, excluding the 12-byte header. Extra means dark only in the native bake; missing means dark only in the installed file. Each cell counts once even if multiple faces hit it.

| Easy night | Samples | Extra | Missing | Native source of extra samples |
|---|---:|---:|---:|---|
| Village | 688,128 | 32 | 299 | Eight `Tree_Fir_Cross_2` pieces |
| Forest | 622,592 | 516 | 347 | Terrain 27, fir models 370, fences 119 |
| Alpine | 901,120 | 244 | 517 | First fence, panels 10 and 11 |
| Practice | 245,760 | 1,040 | 2,768 | Last fence (34), panels 10, 11 and 12 |

The extra samples involve 56, 952, 114 and 306 casting triangles respectively, including overlapping hits. In Forest the breakdown uses the last casting object; four cells had multiple object contributors. Changing only the initial panel random state by one changed 204 Forest and 395 Alpine cells. It changed none in Village or Practice. Practice's last fence has fixed dimensions. Matching an unknown authoring seed would not explain all courses.

On Practice the shipped night grid ends its dark samples at row 700. The final fence's supplied spline reaches row 707 at parameter 8; 396 native fence samples fall beyond row 700. The original registers the final nonempty group and transforms its space mesh before casting (G `1001dbd1–1001ddad`, `1001fbd2–1001fbec`, `1004b049–1004b1f5`). This rules out dropping the last group as a general fix. All 396 cells beyond row 700 are dark in the shipped sunset grid at those coordinates. That does not identify their caster at night.

On Forest the 27 extra terrain samples in columns 234–245, rows 999–1010 came from 66 launches. Nineteen samples were hit on the first step. Removing launch-height rounding or lowering the launches by one millimeter left all 27. Omitting the terrain delta also removed the 53 matching terrain samples there. Neither adjustment reproduces the installed map.

The row-700 boundary is not a universal clip. Beyond it, the Practice cloudy, day and sunset maps contain 260, 393 and 2,547 dark samples respectively. Of these, 128, 228 and 2,498 also occur in the native grids. Both editions generated identical payloads in all four conditions. Matching the original half-cell rounding for fractional control spacing left the four Easy night grids and their terrain-only contributions unchanged.

As a separate bound, extending every actual launch through all 250 steps **without** stopping at the ground still left 12 missing Village samples and 149 missing Alpine samples outside all ray paths. Night rays on these tracks have no Z step. These gaps cannot be explained just by rounding the ground intersection. The installed files do not identify the original caster, seed or authoring state. Neither changing the edge length precision nor matching the original reciprocal for grid dimensions changed any of these stock grids. Windows regeneration and visual parity remain open.

The configured maps for Alpine Hard night and Forest Medium day are missing from both installations. Forest Medium day requests `Forest/Tracks/Easy/medium/shadow.qua.bin`, not the file next to its weather configuration. Both generated grids still match the earlier native payloads byte for byte. Alpine Medium day is different: the US ZIP supplies a map but the European ISO does not. Omitting the US map gives the same generated grid as the European data. Against the **US file only**, it has 208 extra samples from one fence and 463 missing samples. There is no European reference payload for that comparison.

**Same-sun controls.** Each pair below uses the same course and sun direction. The day and cloudy native bakes have identical terrain grids, face hits and final bytes, but the shipped payloads differ. All results repeat on both editions. The last column counts the cells where *both* files disagree with the native grid. No choice between those two files explains the whole discrepancy.

| Course | Shipped day vs cloudy | Native vs day | Native vs cloudy | Both disagree |
|---|---:|---:|---:|---:|
| Forest Easy | 751 | 1,258 | 711 | 609 |
| Forest Hard | 134 | 615 | 603 | 542 |
| Alpine Halfpipe | 14 | 169 | 175 | 165 |

**Race markers and terrain.** The gate centers now follow `100d38c0` and the stored rotation rather than the diagnostic spline and a renormalized quaternion. Both original DLLs use unsigned bounds for height and gradient taps near the map edge. These and the fitted-object changes preserved the full motion prefix of five archived US keyboard observations (26,356 ticks). Offline Village Easy solo, Arcade and both network seats reached the finish in both editions. This checks the field solver, not LAN timing. Older versioned controls require rerecording; see [physics](physics.md).

**Rejected shadow explanation.** In the US game, a start is a `Point` with a `Collision_Plane` (`100518b0`, `100534a0`), not a `Polygon_Model_Space_Object` or `Basic_Mesh` accepted by `1004b049` and `1004b200`. Experimentally including both sides of the four-triangle gate plane reduced the Village Easy night mismatch to 227 samples but raised Forest's to 1,366. The release renderer does not invent gate casters. Fixing terrain borders and mesh fitting left the five previously measured grids byte-identical.

**Optical effects.** Both editions use the same marker pass for lamps and the nine sun samples (`1003bd50`, `1003ce01`). Private software views facing the sun submitted six images at Village and Alpine Easy sunset and five at Forest Easy day, where layer zero has zero size. The initial and eighth views show the exposure building. The native [marker tests](scenery.md) use scene geometry rather than framebuffer colors; Windows pixel equivalence is not established.

**Scenery range and mesh detail.** [Visibility controls](scenery.md#visibility-and-mesh-detail) use the original saved quality or a separate width. Both unmodified editions selected 225. The menu saved 450, cancelled 1200 and restored Original with Classic. At Forest Easy tick 610 the 100, 225 and 1200 settings submitted 14, 37 and 337 object batches; position and speed were identical. At sample 4350.5 forcing high-detail firs moved ten models from LOD1 to LOD0 and changed the image. Yawing all spectator placements left Village Ramp and Halfpipe images unchanged; removing them changed both. These are controlled native comparisons, not a Windows reference.

All 17 venues × four lighting variants loaded in Classic on US OpenGL and European Vulkan. Both reported the same visibility and detail counts in every pair. LOD0 through LOD4 were exercised. No named object meshes were missing. Ground data warnings and seven undeclared HX material keys remain, including the stump's lower-detail meshes. The software renderer comparison measured normalized RMSE 0.001373, or 0.008812 with shadows. AppImage and portable archive captures at Village 8120.5 matched the corresponding build-tree output from a fresh import.

**Materials and moving scenery.** The [original lookup rules](hx-materials.md) leave three Village Easy LOD0 warnings for undeclared IDs, distinct from renamed textures. The board selector cycled through four boards in both editions. Turning off only the configured reflection changed the board, not the rider. Forest Easy at night loaded eight cloth banners and 118 animated fire textures; freezing each effect independently changed the corresponding regions of the picture. This checks visible effects, not original frame parity.

On both software renderers a direct seek matched the last of 13 consecutive frames at Village Easy 8130.5 and Forest Easy 4350.5. All twelve Vulkan captures of Village 1800.5 with drift off or wind zero were byte-identical after ordering overlapping fence panels by ID and material. The renderer comparison measured normalized RMSE 0.001445, or 0.008900 with shadows. The AppImage and archive rendered Village 8120.5 from a fresh disc import identically to their respective build-tree backends. LeakSanitizer reported 240 bytes at Vulkan driver unload; the allocation stack maps to lavapipe. Keeping that driver resident produced identical pixels without the exit report.

On Mesa lavapipe the Village Easy static ray scene contains 1,407,496 triangles. The night image at 4198.5 differed from Classic by 0.03775 normalized RMSE with ray shadows alone, and 0.00260 with snow bounce alone. With sunlight off the ray option used no extra triangles and produced the same image. OpenGL warned and matched the shadow-map image exactly. The disc edition also rendered daytime Village. No physical GPU was used.

Three successive Vulkan frames ended on the same image as a direct seek in both Classic and Cinematic with ray shadows. Vulkan synchronization validation passed with and without MSAA. Switching on ray shadows, dynamic shadows and bounce together preserved the Village Easy Arcade classification and finish tick 13710. The software comparison also checked exact FFV1 playback and camera seeking on both renderers.

Village Easy at night, sample 4198.5, showed the rider shadow on both software backends. At the sampled streetlight pixel, RGB changed from (175, 191, 254) to (87, 96, 127) on both. The opening and finish cameras were checked on Village and Alpine, including a fallback when there was no authored finish camera. The wind mixer received 352 and 469 observer updates in two windowed runs versus 58 and 78 rider sound updates. Dummy output checks dispatch and gain, not audible Windows timing.

The interactive gate sound check started one beep at each of four Village Easy crossings in separate runs with dummy audio. The original US solo run's elapsed time displays `03:02:45` on the live clock and `03:02,44` on the sixth-place Time Attack row. The latter truncates the stored score again. These two readouts are intentionally different.

Studio recovered an unsaved Village object scale after an interrupted process. Painting asphalt and saving wrote a material map beside the edited object data in the project. F5 launched the saved overlay at night and returned to Studio. The original course remained separate.

Village Easy at night, sample 4198.5 with 200% snowfall: with validation on Vulkan and a separate OpenGL run, a direct seek matched the last image of three consecutive frames on each backend. At zero wind the drifting layer did not change the image. With an asphalt surface in Studio, drifting snow, contact spray and tracks left no marks. A live landing and the finish at tick 18648 retained all three crossing times.

Both editions showed the selected rider facing forward and the chosen board, logo and ratings with reduced motion on. Credits stayed still until scrolled. At 150% display scale, resizing to 1350×675 left the side bars inactive and kept the board arrows aligned. Keyboard, mouse and a virtual SDL gamepad exercised the menus, including reconnect. Copying a championship to a new profile preserved the source and reopening kept the selected copy. A missing audio output showed a warning, and selecting an available output restarted a playing preview. Output checks used SDL dummy, not physical hardware.

With speech enabled, the US original requested and started four clips for Akiko at each of Alpine Pipe, Village Pipe and Village Air. The native introductions used the same names in the same order, including the different pipe announcements. On a zero-score finish both games cleared the queue and selected the failure category. The Village Pipe failure clip differed. These checks compare requests and channel starts, not audible timing or volume.

## Windows reference gate

**Boarder Zone:** The Windows game reached a race in a networkless Wine prefix on Xvfb, without hardware graphics or audio. The tested `BoarderZ.exe` matched the executable in the supplied RIP ZIP byte for byte. In a separate working copy with `mfc42.dll` from the supplied disc, select windowed Software2, 1280×1024, 32-bit, with intro and sound off. The **Please insert Boarder Zone CD** dialog still appears. Selecting **Cancel** opened the main menu.

In Arcade → Race, Village Easy at night, Akiko on the Rossignol Stylus reached checkpoint one. The HUD showed `00:51:88` and a `+00:30:95` split. Pause and Continue worked. The first Return to track resumed riding. A second attempt near a fallen tree at `01:11:19` produced an unknown `Housemarque::Kernel::Error` (`Error.cpp:16`), then the game exited with status 1. These are visual observations, not a completed race, a diagnosis of the exception or a tick-aligned native comparison.

A separate six-rider Arcade Race finished Village Easy at night without Return to track. The keyboard-controlled rider was identified by matching the host's input object to each rider's controller, not by assuming update order. Steering used keyboard events, as in Time Attack below. The saved Player row had `41.98`, `119.81`, `158.11` and no replay flag. Playback began automatically. The table showed Mike `01:54,09`, Craig `02:04,15`, Ulrika `02:14,25`, Vincent `02:19,33`, Karl `02:24,75` and Player `02:38,11`. No headings or high-score caption. Space hid and restored the rows, not the initial footer. Return to Menu went to Arcade with Race selected. Esc at the main menu asked for confirmation with Yes selected. The debugger stopped on SIGQUIT during shutdown; this is not a clean-exit claim or evidence of matched AI.

**Completed US reference events:** Select Akiko, Rossignol Stylus, regular stance, night, no ghosts or guide. For Village Easy Time Attack and Practice, a read-only debugger observation at the end of the movement update supplied position and velocity to a keyboard driver. It followed the course guide by pressing arrows and Shift, not by writing movement. Do not benchmark under the debugger.

- Time Attack completed after a pause and Continue. The saved row contained `29.06`, `106.05`, `139.26`, Night, no ghost. The finish HUD showed `02:19:26` and `+00:30:61`; the results showed sixth at `02:19,25`. The saved hundredths and displayed results are not interchangeable.
- Village Pipe and Air finished with Up held from launch, zero points and a first-place record on each empty table. Both score files used month 11 where the same day's time file used 12. This does not validate successful trick scoring.
- All four events, including Practice, entered replay without an Enter press. Space hid and restored the Time Attack table, but not its initial caption. Esc opened Restart, Continue, music controls and Return to Menu. Returning went directly to the selected Arcade item, or to the main menu for Practice. Confirming Quit at the main menu ended the observed Wine process with code 1 and synchronization warnings.

**Supreme Snowboarding:** The European `Supreme.exe` reported **No disc inserted** with the extracted, hash-checked ISO tree mapped read-only as a CD drive. A directory of files is not physical disc access. The Boarder Zone result does not establish that this edition runs.

### Menu movies and club results

On the five European HMS clips, the US and European decoders produced identical RGB565 images for all 1,799 stored pictures and 3,618 menu steps in isolated Wine probes. The native player matched every pixel in Release and ASan/UBSan. This checks the scalar output, not the processor path chosen during a full Windows game or whole menu screenshots. The native game does not load either DLL. [Reference format and timing](media.md#menu-movies).

Inspected the moving snow backdrop, the RIP's supplied “Animation not found” movie, wide and portrait menus, reduced motion, controls and sound. Exercised all six club pages with three successive wins per club in the ranking test. Separate Big Air and Halfpipe runs finished three events per discipline per edition and retained the player's cumulative position in the final table after the saved totals reset. Ceremony pages use the installed entrance animation with the trophy movie. Reduced motion goes directly to the still layout. Timing and final composition have not been matched to a Windows capture.

## Offline comparison scope

The following checks use the original data but not the Windows programs. Only the US installation has matching Windows motion observations. Native menu actions, recorded trajectories and simulated opponents answer different questions.

| Mode or system | Measured | Not established |
|---|---|---|
| Solo and Time Attack | The five US keyboard traces match all 26,356 movement ticks, including recovery and runout. On each edition, all 45 numbered ghosts finished with 135 exact start, first-checkpoint and finish markers. Split and finish times matched all comparable rider rows (41 US, 45 EU). | Four US rows name a different rider. A recorded ghost does not prove live control or menu behavior. |
| Arcade and Championship | Installed starts, shared gate ticks, pilot steering, lane and scoring rules, qualification, retirement, tied standings and career reload have separate native checks. | Matching original draw order, lane choices, recoveries and final standings for a complete field. |
| Big Air, Halfpipe and Exhibition | The event tests cover the observed US jump score and constructed judging cards with both editions' venue settings. [Board clearance](poses.md#board-clearance) separates visible terrain from physical contact. | A full Windows competition, matching camera, progression and post-event menus. |
| Practice | Day and sunset camera selection and the separate night shadow comparison. | Matching end-to-end original behavior across weather. Special remains preview-only. |
| Network Race | Two local profiles, host and guest, on each edition. The 13,480 states of Village Easy night matched at every tick and again on rematch with recorded controls. Release was tick 301; riders finished at 13,239 and 13,479. The host sent 67 periodic checks. Both peers confirmed final checksum 850392014. TCP tests cover a truncated maximum-size message, reconnect, late Ready during Load and a rider leaving before the countdown. | Wide-area timing, real LAN, physical peers or Windows wire compatibility. Rejoining the lobby requires fresh readiness; no joining after Load. |

These checks do not include a new live race. Selection through return to menu, saving and restarting in the same session and controller behavior are **NOT TESTED** where no matching observation exists.

**Studio.** On each edition a Village downhill variant recovered a terrain edit, a material dab and an AI route move. Each survived undo, redo, save and reopen. Discard removed the pending changes. The surface sound editor restored a riding volume of 0.617 for asphalt; safe mode returned the unmodified sound report. Sound undo and redo here refer to the numeric field, not a project-wide history. The saved variant validated with 33 AI files and no errors or warnings. Optional replays and guides are not copied.

Across nine downhill tracks and six Ramp and Halfpipe sites, four lighting variants each, saved-track validation reported zero errors and 16 warnings per edition: a start outside the terrain on each Forest downhill course and a safety spline outside Village Medium. A validation result is not evidence that every AI rider crosses the finish.

**Audio.** On each edition the dummy output at 44,100 Hz stereo reproduced the archived gate starts at ticks 393, 2,794, 9,981 and 13,453. Each beep covered 21,228 sample pairs, including the finish. Adjacent crossings at 2,795 and 9,982 were suppressed. In a separate channel test, pausing after 1,024 frames and replacing the rider's line started the replacement at resume frame zero. It ended at 1,764; the independent impact played its remaining 3,386 frames. This does not measure a speaker, device switch or original mixed race. Only the European installation supplies the nine race tracks.

## Release gate audit

| Area | What has been exercised | Still unverified |
|---|---|---|
| Linux and import | Native executable, integrated importer, fresh AppImage profile, European ISO import and verification, reopening with the selected media removed, Village Easy launch. The archive verified the imported data. The AppImage completed a six-rider Arcade race without Windows programs. | Mounted AppImage, other distribution ABIs, physical Wayland session, remote CI and independent release review. |
| Resources and courses | Both editions, 17 venues including the preview-only course. All four authored lighting variants rendered per venue. The launcher found 38 character configs and ten boards on the disc. | Not every outfit, clip, material binding or mod is verified. Resources can load without reproducing original motion or appearance. |
| Gameplay and progression | Sixteen playable venues, charged tricks, progression, save/load, opponent crossings, ghost playback and two-peer local Network Race. See the individual simulation versions above. | Matched Windows scoring, original save interoperability, opponent behavior under matching random draws and a real LAN. One exact solo run is not general physics parity. |
| Audio and presentation | Dummy audio events, original speech requests, HMS playback, full disc intro with captured audio, aspect-ratio captures and deterministic simulated refresh schedules. Classic and Enhanced on both software backends. | Audible timing and spatial mix, controller hardware, original camera tracks and image fidelity. |
| Studio and community | A downhill variant with its own maps, paths and scene passed the saved-track checks and completed Arcade. Mod ordering, conflicts, dependencies and safe mode tested. | New trick events, complete Windows editor compatibility and third-party content outside the tested layouts. |
| Performance and distribution | Software timings, command-line diagnostics, paired image reports, focused Release and sanitizer checks, Clang analysis on selected sources, local release archives, checksums and content checks. | Radeon 4K targets, hardware ray tracing, Deck power and frame budgets, wider driver compatibility, reproducibility on separate machines and licensing review. |

**Opening movie.** The European disc’s 1,947-frame AVI played through to the main menu. A 640×480 window capture matched decoded frame 209 byte for byte. In the SDL disk output at 44.1 kHz and full music volume, removing 9,216 leading stereo frames and taking every other sample pair reproduced all 1,716,352 source pairs at 22.05 kHz. This checks playback against the decoded file, not physical output latency or Windows timing. Escape, Tab and mouse skip, the imported off setting, Play override, reduced motion, mute, missing media and a truncated container were exercised separately. On both editions the board selector cycled through Stylus, Twister, Pro and FRS and wrapped in both directions.

**Camera selection.** Replacing only the Halfpipe camera file with the regular offsets changed both live and recorded camera 3 at sample 460 on Practice day, cloudy and night and Village Halfpipe. Practice sunset, Village Easy and Village Ramp stayed identical. The seven headless states matched the prior build. At tick 320 on both installations, Practice day used the third Halfpipe radius and sunset the third downhill radius. This verifies file choice, not a measured match to the Windows camera.

**Rendering — native coverage PASS, exact pixels FAIL.** The 480×270 sample-zero matrix covered 17 venues × four lighting settings on each software backend for US Classic and European Enhanced. All 272 captures submitted visible objects and terrain. Both backends agreed on visibility counts and shadow-map selection. The US installation used 52 shipped maps, generated 12 and cleared four incompatible maps; the European installation used 51, generated 13 and cleared four. These totals include the Special preview. The four incompatible cases are Village Easy and Medium in day and cloudy conditions.

RGB values still differ in all 136 OpenGL/Vulkan pairs. Aligning depth, target orientation and shadow filtering reduced the number of differing pixels from 135,011 to 77,362 out of 17,625,600. The count fell in 121 pairs and rose in 15. US Classic had 31–1,453 differences per frame and European Enhanced 29–1,958. Of the remaining differences, 76,373 were one RGB code, but 482 exceeded eight codes. Vulkan images were unchanged. Neither backend changed the draw counts, clip limits or visible geometry.

Within each backend direct seek and sequential Village playback matched, including the movie check. The shadow-enabled Village comparison improved from normalized RMSE 0.008585 to 0.000889; the ordinary view changed from 0.000873 to 0.000874. On private X11 the paused 640×480 Medium replay with 2× MSAA requested matched its own offscreen capture on each backend. These are software-renderer comparisons, not Windows or physical display results.

**Menu captions — US reference PARTIAL.** The original localized title and buttons end with a glyph that looks like `!`. The menu text stream appends a zero (US `1002d4bd`, European `1002d4ad`); the installed font uses its default texture for this character. The native menu now preserves this effect without changing raw localization or player names. At 960×720 the bright title spans 248 pixels, against 227 previously and 248 in the scaled US reference. This is one measurement, not an exact frame match. There is no matching European Windows capture.

**Viewport and light checks.** On both editions and both backends, Classic and Enhanced retained the same camera, vertical field of view, two riders and primary clock at Village Easy night sample 1,800.5 across 4:3, 5:4, 16:9, 16:10, 21:9 and 32:9. The native Options button accepted pointer input at those aspect ratios on private X11. The US menu shows the missing-animation notice also present in the Windows capture; the European disc supplies the movie. The archived Windows race images are different moments, not matched frames.

In the Village Easy night comparison at tick 473, Classic submitted nine halo sprites from 182 active lamps and no sun flares. Disabling halos kept all 182 point lights; disabling lamps removed both. With the archived window crop accounted for, enabling halos reduced the mean absolute RGB error in the two lamp regions from 21.0 to 16.9 and 26.5 to 19.2 (8-bit channels, US OpenGL). It did not correct the truck logo, stone wall or snow texture. On both editions and software backends, changing lighting left movement and gate ticks unchanged. At replay sample 4,198.5, direct seeks and three-frame playback produced identical images at Standard and Low on US OpenGL and EU Vulkan.

At 720×405, toggling halos changed the image with 11 submissions at sample zero and 18 at 4,198.5. At 7,000 and 10,700 no halos were submitted and the images were unchanged. In a separate fixed-camera check with all nine probes visible, full secondary flare exposure took four views in Village day and five at sunset. The primary did not fade. Night has no sun flare layers.

**Cost.** On 4,096 synthetic draw submissions, the median CPU time per ordering pass over three batches of 250 fell from 9.63 to 3.77 µs for depth-writing draws only, and 12.60 to 8.93 µs with 5% other blends. Draw order matched the previous implementation on tied depths and mixed transparency. This is not total frame time. For six submitted Village Easy night frames starting at sample 1,800 with a rider and HUD at 512×288, median submit and present time was 274 ms OpenGL and 360 ms Vulkan in Classic, 255 and 318 ms in Enhanced. These short, concurrent software runs exercise the timing counters only; do not use them to rank renderers or estimate hardware FPS.

**Packaging — independent userlands PASS, production PARTIAL.** The earlier Arch packages failed to load on Debian 13 and Ubuntu 26.04: the former lacked required glibc and C++ runtime versions, the latter `GLIBCXX_3.4.36`. The Arch build requires `GLIBC_2.43` and `GLIBCXX_3.4.36`. A separate Debian 13 Release build with GCC 14.2 and Qt 6.8 requires `GLIBC_2.39` and `GLIBCXX_3.4.32`. Both packaging runs passed checksums. These symbol requirements are not a guarantee for other distributions.

The Debian-built AppImage in extraction mode and the portable archive were tested against three independent x86-64 userlands: Debian 13, Debian testing (Forky) and Ubuntu 26.04. The roots used packages verified against signed indexes, with no host libraries, home, network or GPU devices mounted. They shared the host kernel. Desktop runtime libraries, `C.UTF-8` and the [ZIP converter](import.md#what-to-select) are required.

All 12 combinations of userland, package and edition imported the US ZIP or European ISO and reopened offline without the source. Inventories and offscreen menu captures were identical within each edition. Checks covered 5,296 US and 6,339 European resources, silent gate audio, two local TCP peers with 69 checksums, and save round trips. Each installation rejected a damaged rider configuration; repair restored its hash, kept a backup and preserved the player name through migration. The overall self-test remains **PARTIAL**.

Both Debian packages contained the same native executable. No nonempty file matched the original installation hashes. All 101 packaged libraries and plugins were traced by build ID to 81 Debian packages. Their copyright files were collected separately for review, not included by the automatic packager in this build. License review and corresponding-source obligations remain **BLOCKED** for publication. FUSE mounting, full desktop installations, hardware validation and external CI are **NOT TESTED**. No publication is authorized.

**Rival snow.** Arcade and championship opponents each maintain their own active strip, dust and stream. The original AI visibility test uses the pre-move position, a 120-unit limit and the recovery blink. Network spray waits for two remote snapshots and uses the previous visibility decision. The drawn board follows the latest corrected animation; spray and projected shadows use separate board positions from before and after movement. This is not a claim of Windows network interpolation or image parity.

**[Rider shadows](rendering.md#rider-shadows).** Live and recorded riders use the installed shadow masks, weather tint and distance levels. The board uses the contact frame, not the corrected display pose. Original texture precision, exact refresh timing in recordings and matched Windows images remain unverified.

**[Rider detail](poses.md#on-course-detail).** On-course body geometry follows the configured pixel thresholds, including split skin files and alternate outfits. The animation inspector still shows the highest detail. The last valid recording sample is used at the end rather than reading the surplus file slot. Exact Windows transition frames have not been compared.

**Board orientation and race equipment.** Both regional game DLLs select the [local Goofy graphic](poses.md#on-course-detail) separately from per-pose reversal. Computer riders use board index zero without changing their roster entries. [Race input compatibility](physics.md) distinguishes these races from solo and multiplayer recordings. Matched Windows captures of the graphics remain unverified.

**Ride audio.** The [spatial sample controls](sound.md#original-evidence-and-limits) matched 3,072 synthetic cases per edition for integer playback rate, signed pan step and volume step. The comparison ran each `HMG_Sound` source update and HTL inverse root in isolation, with conversion and channel stepping checked separately from the device mixer. Cases included co-moving and stationary sources, opposite pans, coincident positions, disabled attenuation and the low-rate limit. On both installations the native SDL dummy check matched four 21,228-frame stereo beeps, suppressed two repeat crossings and kept the finish beep after motion stopped. Neither check compares speaker output, end-to-end latency or random song and speech order with Windows.

**Nearby riders.** Spatial stereo is now the default for new profiles. Arcade and Championship opponents have independent board and speech channels. Network riders use received motion for board sounds. With both installations, the offline checks exercised selection, departure, return, restart and disconnect. Enabling the field mix did not change the tested network checksum. The mixer check used dummy stereo output; the sound browser retained the on/off choice in isolated profiles.

With just one sample channel, the local riding and canting loops kept priority over a rival’s new loop, and an impact request preceded its rider line. A patterned wind sample continued over a same-course restart. Both editions showed **Prev Music** and **Next Music** in live pause and results replay, including the US installation without race songs. A private run starting at tick 18,620 of Village Easy entered automatic replay and switched from course shots to the rider view.

**Course objects.** Fire and [fence panels](scenery.md#fence-panels) share a deterministic placement sequence. Panel grouping uses visual face count and collision extent. Live mesh offsets are independent of scale. Use the [current recording versions](physics.md), not older inputs from before the contact and placement corrections. The original game starts its random sequence from the clock, so the exact layout of randomized panels can differ. The banner clock now follows the observer cone rather than the window edges.

## Reproducible checks

Build and run CTest as in the [README](../README.md). For each distinct media source use a separate, new `--game-dir` and run `--import`, `--validate-installation`, `--verify-assets`, `--self-test-json` and `--inventory`. Keep reports and captures outside the distributed tree. Do not retime or merge baselines across editions. In the browser, choose the Village Easy replay and AI path separately, and compare the mapped coordinates before drawing conclusions about steering. Use the [SDL inspector](rendering.md) to check mesh topology only.
