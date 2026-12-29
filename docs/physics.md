# Movement, input and replay evidence

**Status: PARTIAL — static analysis, supplied recordings and a limited Windows reference.** The Boarder Zone host schedules **100 simulation ticks per second**, separately from painting. Its v5 recordings contain sampled poses, not enough evidence to reconstruct the original input stream. They provide a reference for playback and trajectory measurements, not proof that a new movement solver behaves like the game.

Under [isolated Wine](progress.md#windows-reference-gate), Boarder Zone completed Village Easy in Arcade Race and Time Attack. In another race Pause, Continue and one Return to track worked. A second return attempt near a fallen tree ended in a `Housemarque::Kernel::Error`. This is a visual observation, not a diagnosis. Separate solo runs supplied keyboard, force, contact and integration observations for [individual calculations](#native-motion-comparison). The European edition stopped at its disc prompt. Closed-loop handling **differs** from the original.

## Scope and reproducibility

The evidence below is for the supplied extracted Boarder Zone copy only. Paths are relative to the game directory. Addresses are hexadecimal preferred virtual addresses, **not** offsets into another release. Subtract `00400000` for the EXE or `10000000` for either DLL and add the actual module load address when tracing. SHA-256:

| Source | Digest |
|---|---|
| `BoarderZ.exe` (B) | `b1e4fff8a9095b921c8e41ea3976026ca6e2cb4137868b3464a6fbd1b730fc7d` |
| `Supreme_Game.dll` (G) | `aa8ad500f5eb12f3b1eeca33a6c103ddfe16cacf7ad4a64bba190312ec278c9e` |
| `HMG_Kernel.dll` (K) | `814b7c5f32a17553c168cade2474e5ae9caec8b7fff4bd41090312ad097fdf15` |
| `Data/Characters/plrgencnf.txt` | `d09179749180ff9261c97e94beb656b57186aadf8d6cf2c26801c192572ddf97` |
| `Data/Levels/Alpine/Tracks/Easy/replays/Replay_0.dat` | `d38f87bf247868bfbcd9f345005176be554ecc38b5b32bf0890ae508b1d99aa8` |

Zword string references, MSVC RTTI, export decompilations and instruction windows were checked against PE imports, disassembly, constants and user files. Its function index was partial; internal routine roles below are inferred from the instructions, not original symbol names. Recheck every address and data invariant against the European disc installation, demos and patched executables before applying these findings to them.

## The two clocks

1. K `10003900` (`Time::Current`) has both `QueryPerformanceCounter` and `timeGetTime` paths. `100039b0` subtracts clock values and scales the difference, `100039e0` adds a duration converted to clock units. Capture the clock source, frequency and returned values, not just presentation timestamps.
2. B `00425c46–00425c96` takes the elapsed time, multiplies by **100.0f** (`0046db0c`), converts via `_ftol` and compares the result with **20**. For positive elapsed time this counts whole 10 ms intervals. Zero skips the update loop. Above 20 the branch at `00426000` caps the loop count to 20, **not** the elapsed count.
3. B `00425ca6–00425d5b` adds the loop index times **0.01f** (`0046db08`) to timestamps. In order: timed virtual dispatch (`+20` at `00425d05`), conditional `Menu::Cycle`, game-state dispatch (`+10` at `00425d51`). The active race slot enters `00426570` and calls `Supreme::Cycle(Time)` at `004265b8`; `00426550` handles restart. At `00425d65–00425de3` one clock advances by executed ticks, the elapsed baseline by **all** due ticks; there is a separate conditional menu catch-up path. Thus a 250 ms stall can drop five gameplay updates rather than stretch the step or queue all five for later. `Supreme::Paint` is called separately at `00425e3f`.
4. G `1013fe40` (`Supreme::Cycle`) stores `0.01f × [101c274c]` at context `+140` (instructions `1013fe5e–1013fe85`); the scale starts at 1. There are enable/pause gates before the update. The replay path at `1009eb72` adds this **scale**, not wall time, to a floating sample cursor and can zero the scale. `10140650–10140872` contains replay mode/save calls and signed speed changes. Do not assume one sample per paint, or apply a live physics step for each replay seek.

For automatic replay, the rider keeps moving after crossing the finish while the score and standalone export stay fixed. Missing a checkpoint still allows this offline replay, but the run remains a DNF and cannot be exported as a completed recording. A frame that ends with the finish latched counts **all** its due ticks toward the wait, including any above the 20-step cap. The host adds the batch once before painting (B `425dfa–425e34`). A subsequent race cycle switches to results when the stored time is **greater than** three seconds. Neither Space nor Enter shortens the wait. Space controls table visibility (B `4538fc`, E `4538ec`), not the pending event command tested alongside the clock (both hosts `42668b–4266b2`). This is separate from the four-second delay checked on the basic controller in G `1013ff32`.

The interactive offline replay records each active rider from the first countdown update through the actual runout, even when the camera cannot see them. It does not run the input script, physics or judges a second time. The replay clock uses the recorded markers, not the frozen score. Playback speed changes the next recorded position, not the rate of scene updates. To limit memory, attempts longer than 180,000 updates (30 minutes including countdown and runout) lose the in-memory replay, not their results or input logs. A new attempt starts a fresh recording. This limit is independent of the v5 export format.

**Design implication:** schedule gameplay on a 100 Hz clock, retain the sub-tick remainder and reproduce the two-clock stall policy for compatibility. Test the exact boundary rounding before substituting integer arithmetic. Rendering can interpolate adjacent states but must never advance the simulation, input queue, AI, RNG, animation events or scoring. Preserve x87 rounding and single-precision stores as comparison variables; repeated `0.01f` additions need not hit decimal thresholds exactly.

## Input is part of the handling

B imports both `HMG_Cetsup_Win32` (message translation, keyboard, mouse) and `HMG_Cetsup_DI` (driver, mouse). Its `Input_Keyboard`, `Joystick_Input` and `Mouse_Input` derive from the game's `Input` interface. Vtables `0046d80c`, `0046d864`, `0046d8a0` have distinct slot-1 targets `0040e1f0`, `0040e9c0`, `0040f2b0`. G `Supreme::Enter` (`1013ea70`) accepts an `Input` pointer; the separate `AI_Player_Input::Update` export is `1012b3b0`. These are useful observation points, not evidence of identical device curves.

- **Key timing:** B installs the `Time_Compensated_Keyboard` table `0046d8e8` at `0040f677`. Slot `+20` leads to `0040f7a0`, which increments a counter and compares a queued timestamp with the passed time (`0040f803`, `Time::operator>`). This matches the per-tick dispatch above; confirm the live receiver and equality case. Independently, G `Supreme_Keyboard::State` (`100d0c00`) polls the underlying device, applies a nonzero per-key override at `+30 + 4×key`, and clears it when the device agrees. Logging only the latest OS key state per frame would miss this behavior.
- **Bindings:** B `004485f3–00448be3` pairs menu label IDs with offsets in the keyboard mapping. In ascending byte offsets `00,04,08,0c,10,14,18,1c` these are **Cant (Sharpen / Boost), Jump / Break Trick, Trick, Left, Right, Forward (Crouch / Jump forward), Backward (Slow down), Menu**. Jump appears before Cant in the UI, not in memory. See `Supreme/Main_Menu/Main_Menu/English/Menu_Strings.txt` lines 312–319. These are actions, not hardcoded physical keycodes.
- **Digital steering:** B `0040e1f0–0040e30b` starts at zero, assigns −1 for left, then +1 for right. Without Cant the target is halved. With Jump it becomes zero unless Cant is held, in which case it is multiplied by 0.3. Output at input `+0c` approaches the target by **at most 0.03 per update** (`0046d830`), including release and reversal. From rest, 0.5 takes 17 updates and 1 takes 34, assuming one poll per tick. The raw axes at `+1c,+20` are evaluated separately (`0040e30e–0040e3c5`): left wins over right, backward over forward. Thus opposite-key handling differs between raw and smoothed steering. Bytes `+06,+07,+08` carry Cant, Trick, Jump; `+04,+05` are set together when the forward axis exceeds 0.2. Capture both raw and processed values, not just the final turn amount.

- **Joystick:** Both supplied hosts have identical `0040e9c0–0040eb56` input updates. The two raw normalized axes are amplified by 1.25 and saturated for trick direction and pitch. Steering instead uses half of the unscaled horizontal deflection, increasing to full strength at maximum braking. During jump load only the outer 20% steers, multiplied by 1.1. Forward past 0.2 requests push and crouch. Button A charges or breaks a trick, B sets both cant and trick. G `10096592` approaches each deflected axis by 0.011 per tick (keyboard: 0.01); within 0.2 it resets immediately. The air gesture uses the full two-dimensional direction and a circular neutral area (G `100970d0`).

- **Mouse:** The US host recognizes a third device (`00442f86`, `00447f19`), although the retail menu omits its button. `HMG_Cetsup_DI` starts both counters at zero (`10009471`), adds signed relative counts one for one and clamps each counter to 0–1023 on read (`10002790`, `10001190`). B `0040f2b0` centers both at 512 on a fresh press of the first button, **after** refreshing the device. The second button's result is discarded. X and Y are divided by 512 after subtracting the center. Steering follows X; holding jump removes the inner 0.2 and multiplies the rest by 1.2. Gesture axes X and −Y have a 0.1 dead zone. Charge offsets change at 0.01 per tick, not the joystick rate.

## Movement evidence

The best live probe is G `10084ab9` calling `10098360`, immediately after `10095f40` and `1008d670`. At the call, `ECX = [player+110]`, the first stack argument is `[player+118]`, the second `[player+a8]`. The update's exception path references “Error catched in physics update” at `1009bbdf`; nearby routines reference `Player_Physics.cpp`. Capture these objects before and after the call, rather than measuring camera motion.

- **Contact and material:** `1009839c–10098404` samples the vector at physics `+288`. `1009bd30` scales components 0 and 2, converts with x87 `fistp`, clamps to the grid and uses 16×16 tiles with local index `16×row + column`. Bits 16–23 and 24–31 of the returned word index a table (`100bcee0`); the two low bytes are independently multiplied by `1/255`. These look like two material entries and weights. Do not assume the weights sum to one, or equate this runtime word with the disk encoding. Correlate with `Land_Materials.txt` and `Material_Map.bin` at snow/rock/ice/powder boundaries. Height interpolation, collision normals and board flex are not established by this lookup.
- **Gravity:** `10098e47` and `10099487` multiply by **9.81f** (`10169c48`); `1009948d–100994a1` builds `(0,9.81,0)`. This supports a Y-axis gravity term; signed world-to-display convention, forces in flight and exact integration order still need traces. Do not infer a free-fall trajectory from this constant alone.
- **Jump:** G `100915d8–100916a5` registers `jump_init_magnitude_factor`, `jump_max_load_time` and `jump_move_time_len` at general config `+120,+124,+128`; `1009022b` registers `max_jump_impulse` at rider config `+6c`. The charge timer increments by `0.01f` at `10096575`. `100966b4–100966ef` computes `initial + (1 − initial) × min(timer / max_load, 1)`. The following branch **overwrites** the value with `0.7f` when the timer is below `0.08f` and sets state 4 instead of 5. At `10096bdd–10096c03` a second timer gates transfer to `+80` against `jump_move_time_len`. In the gated impulse path `1009b634–1009b6ea`, the `+80` value times a contact-dependent factor is limited above by 1 and below by `initial`, multiplied by the rider's maximum impulse and applied along a negated vector. This is not a simple linear key-hold to vertical velocity mapping. The reachable states and exact release tick remain unverified.

### Partial rider settings

The general rider, individual rider and morph files must exist. An omitted numeric setting uses the registered initial value, not the value from another rider or an installed copy below a mod. For instance, omitting `mass` selects 70 and omitting `max_jump_impulse` selects 450. An explicit zero `jump_max_load_time` gives full charge without waiting, but does not skip the short-tap test or jump movement. Omission instead selects two seconds. Invalid numeric text is an error.

The original registers these values before applying the file (`Supreme_Game.dll` `100904f0`, `1008ff20`, `1008f4d0`; `HMG_HTL_2.dll` `10001950`). The values below describe the supplied **overrides**.

### Supplied tuning values, not measured outcomes

`Data/Characters/plrgencnf.txt` supplies the following controls. Preserve the file values rather than assuming the executable's registration defaults (for example `+124` is initialized to 2.0, not 0.85).

| Group | Values from this copy |
|---|---|
| Start and tuck | Initial speed 3.5; push minimum time 0.8; start push limit 9.7, impulse speed 5.5; squat limit 12, control 0.4, fluid factor 0.5 |
| Turn and grip | Turning factor 0.16; normal friction 0.075; board/canting coefficients 0.5/0.5, scale 3.3; canting damping speed range 17–60, maximum 0.15 |
| Course and surface | Halfpipe board/canting 1/0.75; reference speed 20, halfpipe 16; ice normal/fluid/directional factors 0.5/0.3/0.35; rock fall limit 8, factor 0.7 |
| Jump and air | Initial fraction 0.4, maximum load 0.85, move time 0.04, move up 0.3; spin/flip scales 1/2.5; trick-break angular momentum scale 0.3; air fluid coefficient 4, falling 14 |
| Landing and recovery | Landing reaction 0.5, prediction offset 0.8, start height 2.8; tumble/fall impulse limits 200/700; fall end speed 8, wait 2.5 |

`Data/Characters/player_types.txt` references 38 configurations. In the named riders' `plrcnf.txt`, mass/maximum jump impulse pairs are Akiko and Mike **50/250**, Karl and Ulrika **55/275**, Keith **60/300**, Vincent **60/310**. `Ghost_1` is **50/350**; it is not a generic player preset. `Data/Boards/board_types.txt` references 10 boards (1–5, 8, 10–13); all 13 on-disk `boardcnf.txt` files set `norm_friction_scale`, `dir_friction_scale` and `speed_compesation_scale` (original spelling) to 1.0. This does not prove identical handling. `Data/Characters/morph_cnf.txt` separately sets e.g. ollie transition 0.45 and landing transition 0.055; do not substitute those for physics durations.

A short, nonzero start heading is normalized **before** checking whether it points along the surface. A heading perpendicular to the slope still fails. For board contacts, the terrain height is scaled before subtracting the probe height. The difference can be smaller than a single step in the stored world position.

On the first contact after flight, the rider can tumble or fall even without striking an obstacle. The impact rating uses the initial momentum loss in the incoming rider frame, not the full speed reduction after landing. Sideways landings amplify the loss. An already queued tumble is not replaced, and an upper-body fall takes priority (G `1009ab6f`–`1009aff6`).

### Ground material files

Each ground material starts with name `default`, all three friction factors at one, no fall hazard, player snow depth zero, snow depth 0.4 and solidity 0.1. Material field names are case-sensitive; a later assignment replaces an earlier one. This is separate from resource paths, where ASCII case does not matter. An omitted multiplier is not equivalent to an explicit zero. The material file itself is still required for riding.

### Return to track

**Return to track** also works during the countdown. It keeps your stance and the remaining countdown. The safety marker follows the rider every ten updates, including the wait at the start. An automatic opponent warp resets that opponent to regular stance.

Safety paths, visible fences and placed objects use `object_location_offset_x` and `object_location_offset_z` from the installed graphics preset, with `Data/Detail_Config.txt` taking precedence for each supplied axis. Custom detail uses only the latter file. The offset moves objects before terrain sampling and fence knots before spline construction. It is independent of the fence panel offset.

Only fences marked `safety_spline` contribute recovery paths. An empty fence or a single control point cannot supply a return position. A missing class scale adds no search margin. The lower bounds are inclusive and the upper bounds exclusive; a missed lookup keeps the last successful return marker.

### Board files

Every `boardcnf.txt` starts with normal friction, directional friction and reference-speed multipliers of one. Omission does not carry over the previous board. The fields use the original spelling, including `speed_compesation_scale`. A zero is an explicit value; repeated assignments take effect in order. The speed multiplier changes both downhill and halfpipe target speeds, not their compensation factors or initial velocity. See [board geometry](poses.md#board-files) for the separate display settings.

## Live downhill

`--play-course CONFIG` runs the experimental native solo controller. The default is Akiko, board 1, night. Use `--rider PLAYER_CONFIG BOARD_CONFIG` and `--weather` to change them. `--headless --sample N` advances at most N whole simulation ticks including the countdown. Crossing the finish freezes the result. With `--dump-frame NEW.png` the same command also draws the course. No trajectory file feeds the race.

Repeat `--compare DAT` for up to five distinct timed v5 ghosts from the course. A group uses numbered recordings `Replay_0.dat` through `Replay_4.dat`. Each starts on the same countdown clock but never enters collision or scoring decisions. Live playback advances before drawing: at normal speed the first update reaches sample 1, and the first moving sample (301) appears after 301 updates. At the end a Guide or comparison rider holds its last playback position and remains subject to the camera’s visibility test. This does not shift the indices in the recording or change split times. G `1007ab98` tests slot flags; `1007ae41`–`1007ae56` creates each ghost with roster indices zero and zero (Vincent and board 1 on the supplied installations), not the live rider or a model inferred from the saved name.

The HUD identifies each selected slot and compares the latest split or finish with that recording. The `ghosts` report follows argument order. Each `player_minus_ghost_centiseconds` array is in course order, positive when behind, null before crossing. These compare displayed clocks, not the score file's repeated checkpoint callbacks.

Numbered recordings use the gates the ghost actually crosses before playback stops. Missing or out-of-order markers do not block the race. A recording without a complete lap still plays, but provides no finish time or comparison gaps. Positions beyond the point where the rider holds still cannot supply a finish. An out-of-range marker is an error. Explicit local comparisons still require a complete lap with matching, ordered markers.

For a saved run outside the installation, use `--compare-local FILE.dat` instead of `--compare`. This also starts Time Attack. Select up to five local ghosts in display order. Each must complete the chosen course's gate sequence with matching marker ticks. Local files are not numbered score slots: finishing a trial cannot replace, shift or delete them.

`--time-attack` races the course record without a ghost. `--compare` implies it. The target is the fastest valid saved row, regardless of replay flag; with no records it is 120, 240 and 360 seconds (B `004610e0`). The top-center countdown turns red as soon as the next target is exceeded, even if the counter still reads zero (G `100463a1–10046510`). In a race the same area shows the current place (G `10046545`). The left clock holds the split for three seconds, with the gap underneath; the right clock advances to the next target. `player_minus_record_centiseconds` subtracts the two float times **before** truncation, unlike the optional right-hand ghost clocks (G `10046133`).

The pause menu leaves the live instruments visible. During the short runout after crossing the finish, Escape still opens the live menu. Continue resumes the runout. The Guide keeps moving. A pending landing can still bring up a trick caption or commentary, but cannot add to the posted score. During the automatic replay, press Escape, either Ctrl key or Backspace to open the finish menu. Space hides or shows the results without stopping playback. At the end of a replay loop, the camera keeps your choice of rider view or course shots, but resets the rider view to its starting distance. The lower-left meters show jump load and the signed spin and flip inputs, not the eventual trick score. On downhill courses the installed route map shows the riders' positions and travel directions. Local riders and computer opponents turn their markers when the new velocity is published, not during launch or collision calculations. A disconnected network rider leaves a gap in the marker numbers rather than changing other riders' colors.

While a ride menu is open, press Enter, Space or either Ctrl key to activate the focused command. Releasing the key that opened the menu does not select anything.

After a valid time-trial finish, `high_times` reports placement against the active table. On load the frontend discards rows without increasing splits, orders by finish and keeps up to 100. Before each new merge it reloads the saved times, so a tie after rounding stays behind earlier entries. The replay shows and highlights only results in the top 100. A 101st placement can still qualify for a ghost slot: only earlier rows with a replay flag count toward the slot. With `--record-book DIR`, the new time is published before asking whether to save an eligible ghost. `--keep-ghost` accepts it without prompting. Without a record book the run changes no table. The merge and flag lookup are at B `0045da84`, `0045df20`, `0045df80`, `0045eb71` and `0045fcfd`; G `1008540a` produces the hundredth-second score.

In a live Time Attack, the clock stops at the finish. The table updates and the ghost prompt appears **after** the runout. Restarting or quitting before results skips the submission. Declining the ghost keeps the time. Saved numbered ghosts include the last movements before the prompt, not the wait for an answer. A standalone `--record-replay` still ends at the crossing. Headless simulations have no live runout and submit at the finish.

The original checks the **posted** times at results: checkpoint one must be nonzero, checkpoint two over five seconds and the finish over ten. A custom course with a checkpoint just beyond the line can therefore show a missed checkpoint yet offer a ghost. The late split uses the stopped clock. The table discards equal or reversed splits when reloaded; the numbered recording remains playable. A missed finish still cannot produce a standalone `--record-replay`.

An older high-time file can omit replay flags throughout. Its rows count as flagged when assigning slots, but comparison requires an actual recording. A missing file or a symbolic link is not offered as a ghost.

The original selectors start with slots 0–2 on and the guide off unless `Defaults.txt` or a native choice says otherwise (B `449fcc`, `448c56`). Restart uses the new numbered recordings. If `attack_plrs_locked` is enabled, selected slot numbers shift with their recordings for this race only (B `419f9d`, `41a3a4`). Directly replacing slot 4 leaves its selection unchanged (B `419d2a`, `419fe5`). The original table and DATs remain untouched. Standings truncate the stored float after multiplication by 100 (B `45898a` and `45d232`): the US Village Easy entries `112.38` and `131.03` display as `01:52,37` and `02:11,02`.

`--goofy` reverses the initial stance. G `100844ba` negates both the direction and the configured launch speed; G `10095e98` stores the controller flag. Returning to track retains the current stance. Restart restores the selected one. For `--verify-ride`, add `--goofy` only if that stance was chosen on the original board page. The independent ride never takes its stance from a recorded pose.
 
The US Village Easy Goofy observation matched 420 movement steps from keyboard input alone, including a swept impact and the subsequent fall. The live speedometer uses the magnitude of the last published three-dimensional velocity, not the signed speed along the board. G `10045526–1004555e` reads `10084f80` through the motion interface. Before the first publication the meter reads zero, even when the rider has launch momentum.
 
Arcade, Time Attack and single trick events default to `Player` if there is no `Saved_Data/Arcade_Player.txt`. A saved empty name instead uses the rider’s character ID. A name set for this run takes precedence. Clearing the name in the menu selects `Your Name`.

The same rider appears as Craig in Boarder Zone and Keith in Supreme Snowboarding. This applies to the selector (B `458eb9`, E `458d97`), Arcade opponents (B `418ddb`, E `418dda`) and the Practice HUD. Practice uses the selected rider’s name rather than a saved Arcade name. The installed character directory is `Keith` on both.

`--record-replay NEW.dat` exports the last completed attempt on exit. It records one pose per tick from countdown through finish, using the selected character's name. It requires every checkpoint, never replaces an existing file and does not synthesize post-finish motion. `--record-ride` is separate: it records input changes for simulation, not a visual replay.

### Arcade races

`--play-course CONFIG --arcade` runs a single downhill race. `--arcade-seed N` selects the route draw (default 1); use that same seed when playing recorded inputs. B `41887e–418f52` enters the same race mode as Championship but puts the player first. **All Arcade riders start together.** The one-second delay between grid positions applies only to Championship downhill. The other characters keep their positions in the original character/board pairing, even when the selected character is skipped. Ratings cycle through the five course entries, also counting the skipped slot. In both Arcade and Championship, a missing `AI_Ratings.txt` or missing rating uses 1.0. Invalid values still produce errors. Finishing a race does not change the installed ratings. The finish does not advance a profile.

In Arcade the displayed place stops changing when the game registers your finish. Other riders keep racing. The final results replace the held place when the race is classified.

The roster pairing is distinct from the board used on the slope. In both Arcade and Championship, `field.riders[].board` gives the roster ID and `board_config` gives the actual equipment. Computer opponents use the **first board in `board_types.txt`** for motion and drawing, not the first unlocked board. Only the human uses the selected board (G `1007a241`, `1007a659–1007a6a6`, `10092cb9–10092cc2`).

Computer opponents get 1.5 times the regular directional grip and skip the extra drag when only one tip digs in. This does not remove falling drag, change the halfpipe coefficient or apply to remote humans. The race constructor sets both properties on the rider, not the deck (US `10129bc6`, EU `10129b26`; consumers `100990b2`, `1009a187`). `max_slowdown_ai` defaults to 13 if absent from `handicap_cnf.txt`.

### Championship races

After Big Air or Halfpipe qualifying, the replay shows your judged scores alongside the other downhill starters. **Start Race** uses that qualifying order. The qualifying run does not award club points.

Before choosing the rivals’ routes, a Championship race shuffles the installed Halfpipe and Tracks playlists, in that order. Each enabled entry takes one random draw in each list it belongs to, even when the song file is missing. Muting the game or choosing custom music does not change the grid. Restarting the current race does not repeat the shuffle. An explicit Arcade route seed already starts at route selection.

The opponent steering file `Data/Characters/ai_steering_tweak_config.txt` is optional. An absent file or omitted field keeps the built-in steering values. Invalid supplied numbers are errors. A rival recovering on a custom route needs a point strictly less than 100,000 world units away; the game reports an invalid route instead of selecting an arbitrary distant point.

`--new-career NEW_DIR NAME` creates a separate series. `--import-career NEW_DIR FILE` reads a version 005 `Savegame_N.sav`. Set `--career-seed N` on either to repeat a draw. Use `--career DIR` to see the grid, or `--career-run DIR ACTION` with `practice`, `time`, `air`, `pipe`, `skip` or `race`. These use the saved rider and board, not ghosts. `--headless --sample N --ride-script FILE` applies the same controls as a windowed run; completing an event also updates this profile in headless mode.

A new Time Race draws the weather first. Loading the course starts a new random sequence from the clock, not from the weather draw. `--career-seed N` supplies a repeatable clock for profiles created or imported with that option. The original snowfall at the course origin, fence panels, music shuffle, ride and ride-out all precede the five opponent times. The following downhill race reuses the course placement, even if you reopen the grid. These details stay in the native profile, not in Windows 005 saves.

- B `41c280` schedules Alpine, Forest and Village. Practice is on the current track. G `1007f995` ends time qualifying at the first checkpoint. After release, even a crossing before the start clock runs ends qualifying with zero time. In a full race a zero split remains open for another crossing. B `4214f2` and `421d12` generate qualifying marks for the other riders, not their race times. Qualifying changes the grid without awarding points.
- If you miss that checkpoint but reach the finish, the ride still reports `missed_checkpoint`. The replay shows your actual finish time but sorts by the qualifying split (`seconds`). That split is zero unless you cross the checkpoint during runout, in which case it receives the stopped clock. A rider shown first in replay can start last: the downhill grid uses `finish_seconds`. B/E `424e4f` sorts by split first; `41e723` sorts by finish, keeping that first order on ties. Earlier saves keep their stored grid and use the one recorded time for both.
- Choosing **Skip** directly at the club stages the grid without loading the course. The race itself starts from the course-load clock, places the fences and shuffles music before choosing routes. Returning from Big Air or Halfpipe also loads a new course, even if the weather is unchanged. **Skip Qualification** from inside a Time Race instead keeps that course's placement and the running random sequence. Older saved grids keep their earlier launch behavior.
- The downhill race also keeps the chase camera’s recent velocities from Time qualifying, including the last update before judging. The starting shot resets, but the first chase view still uses this history. Watching the automatic spectator replay does not replace it. A native save keeps the samples and their order with the starting grid; a recording supplies its own history instead. Older grids and recordings without samples start with an empty history.
- G `1007a0c0` sets up the grid. Start markers cycle and release is staggered by a second. The first rider across starts all clocks, including riders waiting for release. Riders who already moved that tick start counting on the next update (`100524d1`, `10052574`, `10084c02`). The shared start marker can therefore be the same even when `field.riders[].elapsed` differs by one tick.
- Each rival follows a numbered AI path using the common 100 Hz movement step, not a replay. G `1012b3b0` steers between points, charges jumps and requests recovery. Leaving a trick releases the button but keeps the pitch and spin inputs until another choice or reset. G `1012a2e0` reduces the route speed penalty with distance behind the leader.
- Numbered routes stop at the first file that cannot be opened. With no routes, computer entries keep their place in the start delay and results table but use no start markers. They have no rider, sound or collision on the course.
- Attaching a pilot at the start resets the route cursor to point zero without losing the first jump marker (US `1012c880`, EU `1012c7e0`). A repeated opening point can therefore delay the first steering input. The same reset applies on restart.
- The grid is created in order, but CPUs are inserted at the head (G `10094440`). They move from the last CPU slot to the first, before the human. Avoidance reads the human first and then the other CPUs in that same reverse order, including finishers. It sees movement earlier in this tick. The position includes the rider's display height correction; the steering axes use the previous integration orientation (G `10084de9`, `10084e90`, `1009ba94`).
- Speed compensation uses the pre-movement field, the route's shared bucket and `max_slowdown_ai` in `data/characters/handicap_cnf.txt`. Both supplied editions set it to 13. G `100949a3` subtracts the nearest stored distance before rounding the gap; the distance cap is a fixed 60, not the setting with a similar name. Missing path statistics start at 600 seconds. Malformed entries are not treated as missing.
- Rivals assigned the same path learn from each other. A pilot writes speed limits at its updated cursor and the next point (US `1012bacf`, EU `1012ba2f`). A later pilot can brake against them in the same tick. **Restart** draws routes again from the current random stream. It remembers the last unranked choice but discards learned limits and restores the file values. Restarting a scripted run repeats its starting draw instead.
- `finished_routes` reports the route number, unrounded seconds and cumulative teleport count after a finished rival’s next steering update. Each route keeps the latest result, not the fastest. Retiring does not publish estimated times. Restart clears the results without writing to the installation.
- Hidden rivals, including the hidden part of a recovery flash, refresh the foot skeleton every ten simulation updates instead of four. The pre-movement view uses an inclusive 120-metre range independent of scenery contacts. A visibility change preserves the counter until the end of the pose update; board placement and terrain adjustments still run on every step (G `1008d9b9`, `1008eb70`).
- `field.riders[].steering_velocity` is the velocity visible to other pilots, not the launch momentum. Both rider types read the last completed step (G `10084f80`). This vector is zero before the first movement update. The pilot applies its brake to the working velocity instead (G `1009de9c`). Passing corrections accumulate in list order before the final steering clamp at `1012c22c`.
- The handicap is applied before steering. A tied field keeps its previous reference speeds (G `10094914`). Recovery recalculates launch speed from that last published velocity and restores the board's reference speed for the reset step (`1012a0ae`, `10098342`).
- Simplified scenery collisions use the previous steering request. Within 5 metres of the observer, or within 80 metres in its view, riders return to full collisions once clear of geometry (G `10129efc`, `1009875f`). A CPU warp resets movement and the collision hull but preserves the two-tick gate sweep (G `1012a060`, unlike `1008486b`); a recovery can therefore cross a gate. The recovering model flashes on a 25-tick cycle. Neither drawing nor the display frame rate advances it.
- On recovery, rivals can skip type-3 points when choosing where to respawn, but start looking for a heading two points beyond the nearest point, **not** beyond the new spawn (G `1012c411`, `1012c641`). This can point back up the path. G `1012a380` prevents recovery when the rival is within 30 units of the **camera** and inside its cone. G `10014d10` shifts the apex for a radius of 2.5. In a US Village Easy Race, the observer at `+a8/+ac/+b0` held squared cosine 0.390243918, reciprocal cosine 1.60078096 and depth 200 from countdown into chase. Native races use this reference cone and the course's default chase and rail cameras at 100 Hz, even headless. Switching views, zoom and aspect ratio never alter a recorded race. The match to other Windows camera settings is unverified.
- Rider contact is separate from steering and scenery. After each countdown step G `10094ae1` checks the released human, then released CPUs in reverse creation order. Recovering rivals can't collide during their 500-count cooldown, including visible blink frames. Ghosts don't collide. G `10002560` tests four board and four body spheres per rider, using the animated board before display correction. Each pair reads published velocity; impulses change live momentum, not that snapshot. G `10083bd0` doubles the local velocity change for the fall test only. `rider_contacts` counts applied impulses per rider, not overlapping spheres. Native network races don't simulate the Windows remote snapshot model.
- Live rank counts rivals with a greater Z coordinate or a finish signal (G `10094b61–10094c14`). Distance to the finish still affects the handicap. The first crossing under the player's exact name starts a wait of just over three seconds (B `425dfa`, `426645`). In Arcade a rival may share that name. During interactive play, opponents can finish on any update actually run before the transition. A slow frame counts toward the wait but does not give them extra simulated movement. A headless simulation that stops at the crossing instead projects the remaining field at a steady 100 Hz. The local rider can still finish during the wait; otherwise the ride ends as `timed_out` without a local crossing. The original posts each split to the **first** matching name (G `1013daa0`), but uses the **last** matching row as the reference for missing clocks (B `424a10`). Each missing CPU clock gets a separate random offset. `field.riders` reports physical crossings; `field.classification` marks estimated clocks and determines awards. B `43bef0` awards 10, 6, 4, 2, 1 and 0. The next series begins after the club changes, including for a top-three player already in club 3.

The last checkpoint crossing wins on the standings sheet, even for a repeated gate, a zero time or a namesake. A gate during the finish wait can change this sheet without changing the rider’s frozen replay or repairing a missed finish (G `100528c9`, `10052cda`, `1008540a`).

 In a live race, **Retire Race** runs the scorer immediately, without the post-finish wait. An unfinished human retains real splits but gets 99999 for missing clocks. Opponents use 80-second reference sectors. **Quit Championship** skips that scoring pass. Already posted results go directly to awards, so a zero finish time can retain its grid position. Neither path posts a high time. Closing the window without confirming either command leaves the grid intact.

**Skip Qualification** keeps the lighting already drawn for the ride. Before the finish it leaves the starting order alone. If you finish Big Air or Halfpipe and choose Skip during the ride-out, your posted score still counts for the grid. The rivals haven't been judged, so a positive score puts you ahead of their zeroes. Skipping a timed qualifier during the ride-out leaves the starting order alone.
 
 B `421060`, `424a10` and `41f202–41f243` distinguish scoring from awards. This is static evidence for the original in-memory standings, not an automatic numbered save. The native profile stores each confirmed round as a new generation.

Championship scoring matches riders by exact name. If two riders share a name, the first matching live standings row receives the heat awards. When the game copies the table back to the roster, the last matching row supplies the saved points. The live table and the saved roster can therefore differ.

The ceremony predicts promotion for the first three places and relegation from tenth place on, subject to club limits. Actual relegation uses the bottom three. In a six-rider club, sixth can therefore move down even when the ceremony says the rider stays.
 
Club ties keep the previous order. For imported grids with duplicate rider names, qualification and Exhibition post the human result to the first matching name but skip the last match when judging opponents. Distinct names avoid assigning the mark to the wrong rider. Starters are ranked first, then the other heats are merged and ranked again (B `41f275`, `42097f`, `43786e`, `438b83`). The native profile keeps this order across consecutive rounds. Changing series or finishing a club rebuilds the table. If a course is present but its opponent settings are missing, qualifying and exhibition use the original defaults and report the missing filename. Malformed settings are errors.

### Exhibition series

Use `--career-run DIR air-event` or `pipe-event` to compete and `air-practice` or `pipe-practice` to practice. Each launch draws lighting, even if you leave early. Closing an unfinished event leaves points alone. **Retire Race** judges the other riders against your posted score, or zero if you have not finished. **Quit Exhibition** before judging consumes the event without drawing opponent marks. These actions are distinct from `air` and `pipe`, which qualify for downhill and give no points. `--weather` overrides the displayed conditions without changing the draw. Downhill races retain the selected daytime when skipping qualification and draw the next one after awards. Older profiles without a stored daytime start in daylight.

B `435be0`, `436206` and `43772d` schedule three Big Air or Halfpipe events on one mountain per club (Alpine, Forest, Village). B `4395b0` uses the venue's `AI_OEE_Club` scores for opponents, not the downhill qualification tables. The human score comes from the live jumps. B `43c120` ranks the results and awards the same points as downhill. B `437c00–43841c` handles the ceremony and club changes. Only the selected discipline's standings and event count reset. The ceremony shows the completed club’s trophy, names and points before the transfer. Caption wrapping can differ from Windows.

In Halfpipe qualification and exhibitions, a computer rider's **technical merit can exceed 10 in Supreme Snowboarding**. The European host rechecks non-rotation instead of technical merit (`421e58`, `439d8a`). Boarder Zone transfers the excess to non-rotation. This changes the component marks, not the total or draw order.

If the venue lacks the opponent settings file, the game reports the missing path and uses the original defaults without interrupting **Next Event**. After the ceremony, the next event belongs to the new club. Judged tables truncate marks to hundredths before displaying them: an imported mark of −0.005 displays as `0`, not `-0`. This does not change the score used for ranking.

### Practice and the guide

`--play-course data/levels/practice/tracks/easy/resource_config.txt --guide` follows the dedicated Practice line. Omit `--guide` for an unassisted run. Practice uses the selected rider and board, the authored player start and the normal checkpoint clock. There are two alternative second checkpoint gates and two finish gates. Race results do not update a leaderboard. R restarts both riders. Esc returns to the launcher when started from Tracks.

The original Practice menu leads to mode 0, fixed to this course (US B `0043a94b`, `0043ad0c`; European B `0043ad07`). Championship and exhibition practice are different controllers. The separate guide switch at offset `+89` applies both here and in Time Attack. G `100797a1` and `1007b2f8` look up the Guide character and use board zero, not the recording's name. The guide follows the v5 samples independently of the five numbered ghosts. It is not a scored opponent and disappears after the final sample.

Practice tracks jumps even when wall assistance is off. G `1007940c` creates the same trick observer as Big Air (`10076a7c`) and Halfpipe (`10077f37`). Practice uses the course's `Pipe_Amplitude` for wall hits but does not award a final trick score. The `hits` array records attempts and `trick_caption` reports the current readout.

### Big Air and Halfpipe

A venue's `judge.txt` can override just part of the scoring rules. Missing blocks and fields retain their initial values. Names are case-sensitive and repeated assignments apply in file order.

Use `--play-course data/levels/alpine/ramp/resource_config.txt` for Big Air or replace `ramp` with `halfpipe`. Forest and Village also have both venues. These are single runs with a start and alternative finish gates, no checkpoint requirement. The `hits` report lists live jump observations. `score` appears only at the finish. A guide is not a source of steering or trick inputs.

- G `1009b89f` starts a hit on the jump impulse, not just loss of contact. `1009bb37` observes clearance, spin, inversions and grabs. A landing under half a second does not close the hit. A fall can reduce a score after landing.
- The HUD shows the landing name below the speed (G `10044569`, `100aaf97`). An eligible fall replaces it with `FALL!` (`100ac587`). A new takeoff or finish clears the caption. The five-second expiry counts from accepted landing, not from the fall (`100aa81d`), even on a wall where the penalty window is only two seconds.
- Big Air grades the hit with the most samples, keeping the first tie, not the best grade. Halfpipe counts wall launches and combines mean amplitude, non-rotation, rotation and a technical component with minimum hit counts. Course `judge.txt` values differ. G `10085472` selects the judge and `1008553f` / `10085577` call it. One US Village Big Air landing and score were observed directly. Successful Halfpipe scores remain unverified.
- `Variable.halfpipe` in the selected lighting configuration enables wall assistance separately from scoring. Practice sets it for day, cloudy and night, not sunset. G `10097404` takes the first two complete marker pairs, ignoring Forest's extra marker. A missing or incomplete pair leaves that wall at its initial coordinates (X 0–1 or 2–3). Assisted motion uses a narrow band around each finite wall; the independent launch test at `1009d914` accepts distances strictly below 3.6.
- Landing suspends wall assistance without clearing an armed forecast. Riding off the next lip can resume it without another jump. A new jump restarts the forecast; a recovery clears it.
- The landing forecast samples the flight arc one millisecond apart. At G `10080e37–10080e9c`, the second time rounds to float for linear motion but stays in the register for gravity. G `100807f0` builds both stances separately. A vertical approach with no usable lateral axis keeps the preceding correction from the same forecast pass. These are instruction-level findings, not measured Halfpipe score parity.

`--record-ride NEW.jsonl` records changes to effective controls. `--ride-script FILE.jsonl` supplies them instead of the live device. A recording starts with a `boarderzone-ride` header. The reader checks format and simulation versions, 100 Hz rate, edition, course, rider, board, starting stance, weather, Arcade seed and event count. [Network recordings](multiplayer.md) also check lane and player count.

| Event | Simulation | Extra launch information |
| --- | --- | --- |
| Championship race after direct Skip, Big Air or Halfpipe | 38 | Course-load clock, initial route draw and rider sound phases |
| Other Championship races | 37 | Initial route draw and rider sound phases |
| Arcade race | 36 | Arcade seed, initial route draw and rider sound phases |
| Championship Time qualification | 31 | Course-load clock, starting sound phase and number of ride-out updates |
| Network Race | 21 | Lane and player count |
| Other solo rides | 15 | — |

Arcade 29 and 33 and Championship 30, 32, 34 and 35 still play with their earlier voice timing. Versions 29, 30 and 32 also keep synchronized rider sound updates. Use a grid that loads a new course for versions 32, 35 and 38. Version 30 still uses the earlier launch rules even on a new Skip grid. Re-record older timed qualifiers and pre-30 Championship races. Plain control scripts without a header, saved standings and original DAT files remain usable.

New Arcade and Championship recordings store `race_draw_seed` and `race_draw_last_unranked` from the first start. Restart replaces them with the new draw in either race mode. When available the file also records the chase camera's recent velocities and next sample slot: these can change when another rider comes into view and how often their board pose updates. Keep the original `--arcade-seed` when replaying. `ticks` is the elapsed tick count after the last restart. Use it as `--sample` to reproduce the endpoint; a longer run continues holding the last keys. Installation contents and mods are not fingerprinted. Use the same data. Camera switches and pauses are not recorded.

When you retry an Arcade race from results, the automatic spectator shots leave that recent velocity history alone. Switching to the rider view with **C** updates it as the replay runs, even if you switch back before **F5**. Looking at a paused menu does not update it. A scripted retry uses the recorded start instead.

The game checks for jump and landing sounds every sixth update. These checks can consume the same random numbers as the opponents. Continuing from qualifying, watching a replay or retrying a race can therefore affect the next start, even with the volume down. Arcade and Championship recordings store `race_draw_sound_phase` when the start falls partway through this six-update cycle. Missing means a fresh clock. This is session state, not part of the saved career.

New Arcade and Championship races use the 10 MHz counter precision measured in the Windows game for rider speech. At exactly two simulated seconds a fall can now claim the voice before the next landing. The race still advances speech time at 100 Hz, not according to how fast the computer draws frames. This keeps playback repeatable; it cannot reproduce arbitrary Windows stalls.

Separately, each rider updates their position in the sound system every five ticks. When several riders land together, their update order can change who gets which line. New recordings store six starting phases in `race_sound_indices`, in grid order. The original chose the phases from allocation addresses. Native play uses the grid lane instead, so the same inputs work across processes.

In Arcade and Championship the pilots, grounded feedback (`1009618f`), [leg vibration](poses.md#ground-vibration), rider voice choices (`100a3906`), snowfall (`10041a90`, `100420b0`) and result estimates share a random stream. The original seeded it from time (`10125d49`). It also advanced the stream when painting snow and used real time for speech cooldowns. Two Windows races with the same starting seed can therefore produce different tricks.

When a race is scored, estimating the missing splits advances that stream. A live restart after results continues from the resulting draw, not the last movement update. Quitting without estimates uses no extra draws. Playing a recorded retry uses the starting draw stored in its header.

The native race advances its own course snow and rider speech decisions at 100 Hz, even headless or muted. A display frame can cover several ticks without changing the draw order. Changing the visible snow density or audio output does not change AI decisions. This is a repeatable timing policy, **not** a reconstruction of an arbitrary Windows machine's frame and audio timings. Outside Championship Time qualification, solo and network riders start their own sequence at 1.

For a private cold US Village Easy night Arcade comparison, build `test_field_reference` and run `python3 tools/compare_field.py build/test_field_reference GAME CAPTURE SEED_HEX`. Use Akiko, Board_1, regular stance and neutral controls. `SEED_HEX` is the state immediately before drawing routes. `CAPTURE` holds tab-separated `paint.tsv` (`completed_tick`, `cycles` per normal-speed snow update, including those with no random draws) and `lanes.tsv` (`completed_tick`, `lane`, and `position`, `posted_velocity`, `working_velocity` with `_x_hex`, `_y_hex`, `_z_hex` suffixes, each an eight-digit float word). Record all six riders **after** the field update at every sampled tick. A `reference-manifest.json`, if supplied, binds the seed and both file hashes and can mark a final unpainted tick with `last_field_tick`. The runner receives no camera poses, rider samples, control decisions or random draws. `--fixed` repeats the comparison using the game's one-tick intervals. Exit 0 means an exact match at the sampled ticks, 1 a difference, 2 an invalid comparison.

For Championship, add `--championship PROFILE` to the comparison command. Use a copy of the native profile immediately after qualifying or skipping, before starting the race. The runner reads the profile's course, weather, equipment and starting order, and uses the installed default stance. All six lanes must be active. Supply the **pre-route** seed, not the earlier playlist seed. Add `--ride-script FILE` for player input. A versioned recording must match this start; restarts with retained camera or route history are not fresh starts. Without a script the rider stays neutral. Neither comparison writes to the profile.

For a fresh course comparison after direct Skip, Big Air or Halfpipe, import with `--career-seed N` set to the observed **course-load clock** in decimal or supply the matching version 32, 35 or 38 recording. The runner checks that scenery and both music shuffles lead to the supplied `SEED_HEX`. It never substitutes the local wall clock for missing capture data.

For the preceding Time Race, `build/test_time_reference GAME PROFILE WEATHER LOAD_SEED_HEX SOUND_PHASE INPUTS LAST_TICK` uses a profile **before** qualification. Supply the cold load's clock, not the pre-route word or the result of the weather draw. The trace lists the random state after each completed update through the ride-out; the separate summary includes the states before and after judging. No expected samples are inputs.

By default snow advances every simulation tick. To compare an original snowfall capture, append `--paint-ticks` and pipe in the completed tick of each Windows Paint, one decimal integer per line. Count from zero, advance 1–20 ticks at a time and include Paints that drew no random numbers. At most 20 updates can follow the last Paint. On those boundaries compare `pre_paint_crt_hex` before snow and `crt_hex` after it; `-1` under `pre_paint_crt_hex` means there was no Paint. This changes only snow cadence in the comparison, not camera updates, speech timing or the native ride-out timer.

For automatic spectator playback in snow, append `--review-paints FILE` after `--paint-ticks`. End the live trace on the judging update. The second file contains **cycle counts**, not tick numbers, one decimal value from 0 to 20 per Paint. The first count includes any live updates since the last qualifying Paint. The replay trace uses the actual recorded ride and the post-judging random state. It covers normal-speed playback without camera or speed commands.

Use `--sound-phase N` or the manifest's `sound_phase` to supply the number of completed observer calls since the last dispatch (0–5) before the first update. It must agree with a versioned recording. Use the original counter, not the qualifier time: the latter omits the countdown, ride-out and replay.

For a field comparison use `--sound-indices 230113` or the manifest’s `"sound_indices": [2,3,0,1,1,3]` **only if measured for that run**. Read `(address >> 9) & 3` from each original rider’s sound object address in starting order (G `100a0d10`, store to `+27c`), not the actor or speech provider address. The six digits set initial spatial refresh timing, not which voice to play.

An optional `crt.tsv` records the live random state. Give one row per sample with columns `completed_tick` and `crt_hex` (eight hexadecimal digits). Include this file's checksum in the manifest. The comparison reports the first differing state separately from rider motion. These words never drive the simulation. Without this file `crt` is null, not a successful comparison.

Match the manifest's `crt_stage` to the original probe. Both stages use the same completed rider positions and velocities.

- `completed` (default): after contacts and any Paint, before the next sound check.
- `before_next_movement`: the rank handler at G `10094453` still sees the previous positions but the next sound check **has already run**. Capture through at least one update beyond the final sample. A speaker counter read here also includes the next call; subtract it before deriving `sound_phase`.

The race clock stops at a physical finish. `after_finish_seconds` counts actor updates from that crossing, not the host's separate replay wait. Timing out does not start it. After a missed finish a late checkpoint can refill the raw `timer_results` without changing the frozen `results`, eligibility or standalone replay markers.

A hand-written test script can omit the header; it has **no compatibility checks**. Each event replaces the complete key set **before** a zero-based tick. Use increasing ticks. A return request is a pulse, not a held key. Example:

```jsonl
{"tick":340,"keys":["forward"]}
{"tick":441,"keys":["jump"]}
{"tick":500,"keys":[]}
{"tick":520,"keys":["left","cant"]}
{"tick":541,"keys":["recover"]}
```

Other keys are `right`, `backward` and `trick`.

Keyboard-only recordings use format version 1. Version 2 adds joystick events, for example `{"tick":340,"keys":["jump"],"stick":[8192,-32768]}`. The two samples are signed integers from −32768 to 32767; positive is right and down. A stick event accepts only `jump`, `cant` and `recover`. `[0,0]` centers the stick.

Recordings containing mouse input use version 3. For example, `{"tick":350,"keys":["jump"],"mouse":[512,512]}` holds jump at center. The pair contains the sampled counters after recentering, each an integer from 0 to 1023. Only `jump` and `recover` are allowed. A single event cannot contain both `mouse` and `stick`. Omitting both selects the keyboard. All three formats use the same simulation version for a given event.

The `movement` report uses simulation ticks, not displayed frames. It measures three-dimensional distance excluding returns to track, time from release to speed thresholds and signed speed loss across the tightest qualifying half-second of grounded steering. A negative loss means the rider gained speed. Incomplete or absent measurements are null.

- `first_braking_stop` requires a Backward request beginning at a pre-step speed of at least 10 units/s, maintained on the snow without a fall or scenery contact. The first of 25 consecutive ticks at or below 0.5 units/s is `stopped_tick`. Distance ends there, not at `confirmed_tick` 24 ticks later. This measures motion while slowing down, not how much of the speed change the input alone caused.
- A flight requires loss and return of contact. A charged jump requires a transfer one tick before takeoff, at takeoff or while airborne. Holding Jump alone doesn't count. Obstacle contact can end a flight. Neither the contact interval nor the landing speed determines whether a trick scored.

### Measuring the same inputs at different frame rates

Run `build/test_ride_schedules "$game"` with an installed directory. It records controls on a direct run, then repeats them with simulated 30, 60, 90, 120, 144, 165 and 240 Hz paints and an irregular uncapped schedule. It checks each movement tick, gate crossings, results and post-finish motion, with additional pose checks on frames without a simulation update. This tests the separation of clocks, not physical display performance.

On both supplied editions, Village Easy at night with Akiko and Board 1 reached 5 and 10 units/s in 0.26 and 0.83 seconds following recording 0 as a steering target. Switching to Left + Backward + Cant at tick 410 gave a 29.395744-unit stop at 1187, confirmed at 1211. On Village Ramp, holding Jump on ticks 564–638 produced takeoff at 641, transfer at 643 and landing at 736. The 0.95-second flight covered 16.428754 horizontal units and ended at 29.190338 units/s. The judge counted 94 samples, not 95.

An optional second argument accepts the private US Village Easy keyboard observation as a headerless ride script, including runout. The same 18,953 dispatches gave gate ticks 399, 3325, 14089 and 18647 and a saved time of 182.45 seconds across the eight schedules. The separate `--verify-ride` comparison checks the trajectory against the Windows observation. The steering-target run uses different inputs and is not a Windows reference.

## Native motion comparison

Use the command-line checks on a managed installation. The native program does not need Wine. Supply the **same course and rider** that produced the private observation, not the name of a high-score ghost.

```sh
native=build/boarderzone-native
course=data/levels/village/tracks/easy/resource_config.txt
player=data/characters/akiko/plrcnf.txt
"$native" --check-clock
"$native" --game-dir "$game" --ride-surface "$course" 448 1536
"$native" --game-dir "$game" --jump-charge "$player" 8
"$native" --game-dir "$game" --ride-controls "$player" 34
"$native" --game-dir "$game" --ride-forces "$player" 20
dat=data/levels/village/tracks/easy/replays/replay_0.dat
"$native" --game-dir "$game" --board-contact "$course" "$dat" 450
"$native" --game-dir "$game" --race-timing "$course" "$dat"
"$native" --game-dir "$game" --verify-motion "$course" "$player" "$trace" --record-input "$new_input"
"$native" --play-input "$new_input"
"$native" --game-dir "$game" --verify-ride "$course" "$player" data/boards/board_1/boardcnf.txt night "$full_trace"
```

`--verify-motion` compares calls, not just the final state. A difference returns nonzero and reports the first failing line, number of unequal scalar values and largest absolute difference for each field. The optional `--record-input` saves keyboard observations to a **new** file. `--play-input` replays those polls through the steering ramp starting at rest, checking forward flags and steering against the observation. This is neither raw hardware event recording nor a way to steer the current course viewer. The two sampled axes preserve the horizontal simultaneous-key case; the vertical axis cannot distinguish Backward from Backward plus Forward.

Each comparison starts with the observed inputs to that operation. The integration check takes inverse mass and gravity from the installed rider and other forces from the trace. It compares momentum, linear and angular velocity, position and rotation before collision response. A material word is checked at its query point. The game can poll controls during the countdown without integrating. Version 1 stops at these checks.

Version 2 additionally checks steering, squat and cant using the most recent keyboard poll, observed speed and preceding output state as the entry-state hypothesis. It compares force generation **separately** with observed processed controls, board scales, material query, velocity, orientation and state. Four dynamic probe tests use the observed local offsets and scenery candidates, not a mesh intersection algorithm. The body reconstruction check uses native corrected probes and observed post-sweep state. Rotation cleanup is compared independently after the subsequent game adjustments. If a swept hit invalidated the previous pose and an early capture lacks the replacement, the response check counts `missing_swept_inputs` and returns **PARTIAL** (nonzero) rather than treating a skipped check as a pass. The comparison cannot establish free-running drift, input latency, original object intersection, animation state transitions or race parity.

`--verify-ride` requires a full observation including dispatch and post-step state. The trace-fed comparison starts from the selected course's spawn only once. It uses observed pose inputs, static contacts, sweep candidates and separation decisions, and checks the native static mesh probes independently. On leaving a fall, it uses the marker found along its own path, not an observed position. If an old trace lacks a required separation, the comparison stops at the missing observation rather than reseeding the body.

The report’s `halfpipe` flag describes movement assistance, not the scoring mode. The selected course and weather determine it, including on Practice. A different flag in any observed step stops comparison at that line. Each branch tracks its own wall contacts and landing predictions. A movement match does not verify the judges’ scores.

`keyboard_only` supplies just the keyboard polls to the live player, including countdown and runout. `exact_motion_prefix` counts consecutive ticks with identical position, linear velocity, rotation and airborne flag. The three probe heights are reported independently. A matching trace-fed branch does not imply a matching live trajectory.

Crossing the finish sets a separate steering request to −1 (G `100855cf`). Physics has already advanced, but the standing animation reads the override on that same tick (`10084b97`, `1008aa56`). From the next update it also replaces keyboard steering for physics and disables squat, push, jump and cant. The raw pitch axis and the keyboard observations remain separate. The clock and score freeze while motion continues. `--verify-motion` uses observed positions to detect that crossing for its isolated checks; the live ride detects it from its own positions.

### Placed scenery

Each rider retains the order of nearby obstacles until a query extends beyond the previous search area. The search adds a 1.7-unit margin, but each probe still checks the current distance. An exact tie can therefore depend on the approach. Restarting or repositioning a rider discards the old order. The original permits one swept collision per tick; resolving overlap after impact is not a second bounce. For baked class models, disabling `enable_melt` prevents that part and subsequent parts from inheriting the placement’s terrain adjustment.

Use the installation's `Data/General/System_Classes.txt` when comparing collisions. Both editions specify a model X angle of `1.5708` radians, not an exact quarter turn. The difference changes the truck face on Village Easy. G `100dcbd5` uses HTL `10006450` (XYZ); 3DE `1001afd6–1001b0a5` rounds after the HX linear transform, translation, model rotation and scale separately.

G `10133990` fits the visual detail levels and space model to the snow, then transforms them into world coordinates. At `10133650` their **combined** bounds determine the origin and radius. Only the collision mesh is moved back by that origin (`10133dcb`). The accepted face at `10002cc7` in the US coasting observation used the same vertex array as the terrain pass, but no longer the same coordinates. Testing in the original unplaced model's axes can hit the right face with the wrong impulse.

For [fences](scenery.md#fence-panels), G `1001d419` compares the point count minus one against zero. `1001d5dc` checks progress over the whole repeating pattern, not each panel. `1001f7ff` advances along the curve and `1001f940` bends the vertices. `1001d8cd` starts a new group before exceeding 256 visual faces or a collision radius of 10. The combined origin affects rounding even if all panels share the same orientation.

### Private capture protocol

Use the US build above, a disposable copy and a private software-rendered Wine desktop with no networking, sound or access to the source installation. Only the developer observation requires a debugger. Start GDB with the game directory as its working directory. Copy [the observer](../tools/observe_motion.py) into the **parent** directory. Select the actual `BoarderZ.exe` process, not `start.exe`, `Display_Config.exe` or the Wine server. With WoW64 the game may be a grandchild; follow forks until the game preloader exec, then leave subsequent setup processes detached. Confirm the selected process maps both files. Before entering the race, interrupt and run:

```text
set displaced-stepping off
source ../observe_motion.py
continue
```

The observer fingerprints both files and gets the loaded bases from `/proc`. It never writes a game file. Start with all directions released. On the original, select Arcade → Time Attack, Village Easy, Night, Akiko, Rossignol Stylus, and clear all opponent and guide selections. Avoid comparing elapsed wall time under instrumentation. Stop at a pause, check `python print(motion_trace.steps, motion_trace.pending is None)`, and finish at a completed step. Close the trace with `python motion_trace.stream.close()` and end the disposable run. Keep `motion.jsonl` private. A logger ending mid-call has no output for that call; counts are independent. A second capture requires a new destination. Do not reuse these addresses with the European edition.

Each newline-terminated JSON record follows a version and build header. B `0040e249` records the horizontal request before modifiers. B `0040e422` captures raw axes and filtered values. G `100983aa` captures the material query result and world coordinates. G `100994e6` and `100994eb` bracket the first integration call. The trace contains numeric state only, not an executable snapshot.

G `10098b58` samples the force branch inputs. G `10099f7f` observes the four corrected probe positions before body reconstruction. `1009b0e4` records adjusted targets on the balancing branch, `1009b265` captures the response before later scenery separation, and `1009b8ad/1009b8bb` bracket final orthonormalization. The probe slots alternate, so the offsets are not fixed body constants. A v5 DAT has the resulting pose and one contact flag, **not** those three board heights. `--board-contact` reports terrain at the recorded body origin and the fixed upper probe only.

A sweep can replace the pose, velocity, control flags and integration duration. G `10099d04–10099d20` subtracts time to impact from the remaining interval and adds **0.002 seconds** (`1016acb4`) to the next integration call. A 10 ms clock tick can therefore contain a 12 ms reintegration. The observer records the previous transform and duration at contact rather than assuming the original pre-step transform still applies.

The later capture ends at G `1009baee`, after the final velocity and motion caches. G `1009cb10` builds six board points plus two body points for moving segments. At G `1009b28d` an overlapping move is kept; a clear move is rolled back and halved until five clear attempts. The native solver bounds malformed geometry rather than hanging on an unbounded overlap. This does not establish the correct candidate set for random or spline scenery.

### Recovered calculations

- Controls: `--ride-controls` compares a held right arrow alone, with cant, and with cant and forward at a fixed speed. G `10096223–100962a6` tests the entry state, push flag, steering override and strict speed threshold. G `10096ac9–10096af7` applies the squat multiplier to steering, then halves it for cant.
- Forces: `--ride-forces` isolates lateral motion at unit board and material scales. G `10098b58–10098eca` selects air, regular, squat or fall resistance. G `10098f28–10099112` projects velocity onto a steered lateral axis and applies speed damping, material, board and cant factors. The inverse-root seed coefficients for HTL `10001590` are generated mathematically. Normal and fluid resistance use float-rounded material blends. Contact response uses the unrounded friction blend. Directional grip rounds **after** multiplication by `dir_friction_scale` (`10098f2f–10098f4b`), which matters for custom boards on mixed ground.
- Contact: G `10098483–100986ed` smooths board heights. G `10099d53–10099f7a` evaluates the two tips, middle and upper body in order **positive Z, middle, negative Z, upper**. The joint spline query `100ca9f0`, derivative-only `100ca690` and height-only `100c8e30` have different intermediate stores. The normal used when correcting a penetrated probe can differ from the initial surface normal. `1009a398–1009b265` separates grounded response from airborne balance; this is not a generic rigid-body engine.

- Clock: B `00425a7c`, `00425bde–00425bf5` initialize the state and input timelines separately. The first input in a batch uses index zero. G `1013fe8b–1013feae` gates updates until first paint; the single-credit mode belongs to the original F3 video grabber, not Pause. F4 separately requests a full-resolution screenshot. The native scheduler uses integer nanoseconds, not a claim about every Windows counter conversion. `--check-clock` exercises the seven target rates, irregular frames and 190/200/210/250 ms stalls.
- Jump: on the eligible branch, G `1009626a` enters state 3 without incrementing the load. The timer advances before the release test. At eight held ticks, repeated float additions are still below 0.08; nine ticks exceed it. G `10096bb9–10096c03` includes the release tick in the move timer, compares the unrounded sum strictly against the configured duration and transfers once. Stock transfer takes four further ticks. The reported impulse assumes a contact factor of one, not guaranteed lift.
- Material: G `1009bd30` multiplies each float coordinate by the stored reciprocal world extent and sample count, rounds to float, then uses `FISTP` and clamps. The independent weights feed `1009be00`, `1009bde0` and `1009bdc0` for normal, fluid and directional factors. The surface normal follows the spline derivatives at `100ca768`, `100ca990` and `100cb640`, using negative Y for up. No binary material map is supplied for Special.
- Body: G `100158b0` copies the old state, sums force triples, updates momentum and uses the resulting velocity to advance position. G `10015b20` constructs the cross-product matrix. `HMG_HTL_2.dll` `10006aa0`, `10006d40` and `100058f0` give the row-major products `R I⁻¹ Rᵀ` and angular velocity. The update adds `dt × [ω]× R` without orthogonalization at this stage. The reference x87 control word `0x027f` selects 53-bit precision. The float stores between calls matter, as does the order of additions.

## Original replay and ghost format

B `00419c06–0041a494` references the top-five save message and `Replay_4.dat`, then calls G `Save_Replay` (`10141fa0` → `1009fe10`). G `1007a9e0` references `Replay_` and the ghost-found diagnostic. Menu strings expose Watch Replay, five ghost slots and saving best races. G `10142530` also references benchmark replay messages and calls `Set_Replay_Mode` at `101426bb`; this is a potential reference path, not a verified command-line option.

**Measured corpus:** 61 `Data/Levels/*/*/*/replays/*.dat` files: five numbered ghosts on each of nine race tracks (45), 9 race guides, a practice guide and 6 ramp/halfpipe guides. Match `Guide.dat`/`guide.dat` and track path case without modifying the installation. Do not treat `AI_Paths/*.dat` as replays.

### What the v5 playback code consumes

G `1009ff62–100a0019` writes an 8-byte version/count pair and a 16-byte table of element counts and widths, then the name and marker array. `1009f784–1009f7ae` reads the first two words and dispatches by version. Only v5 (`1009fa12`) is evidenced by the supplied recordings.

- **Trailing slot:** The writer steps through **112-byte** in-memory objects and writes `0x6d` bytes per iteration (`100a0038–100a0096`, inclusive bound). The loader iterates **N** times (`1009fba1–1009fcb1`), not N+1. All 61 extra slots have zero position but only 52 are entirely zero. Never animate a final jump to the origin or demand all-zero padding.
- **Motion:** G `1009ef79–1009efb8` blends adjacent three-float vectors at sample byte 44. `1009f00b–1009f058` computes `(next − current) × 100`, independently supporting the 100 Hz cadence.
- **Orientation:** `1009f0b5–1009f129` scales the adjacent matrices at sample byte 56 by complementary weights, adds, then calls `M3x3_Gram_Schmidt`. Across **667,539** declared samples the largest measured absolute determinant error from +1 was below `4.12e−7`. This alone does not establish axis order.
- **Other state:** G `1009f19f–1009f1aa` blends the float at byte 104; `1009f1e8` reads the byte at 108 discretely. The constructor at `1009f47a–1009f480` initializes two words but only one byte at `+64` hex. Do not interpret padding as input.
- **Contact:** G `10099f0a` sets the no-contact byte at physics `+370` before the four probe calls; `1009c32d` clears it on terrain **or object** contact, including contact with separating velocity. The recording path at `10084bb1–10084bd9` passes the value via `1009e8f0`, `1009f410` and `1009f487` to byte 108. All declared samples in both supplied editions have 0 or 1 here. `--measure-replay` reports complete recorded gaps separately from geometric jump estimates. The initial countdown and an unfinished tail do not count as complete gaps.

The [animation decoder](replay-animation.md) identifies the two pairs of clip handles, phases, weights, leg corrections and flip. For visual trails the reader interprets the stored rotation as row-major. In 45 numbered recordings, after the lead-in and above 10 world units/s, the normalized travel direction had median dot product **0.99033** with the third column and **0.42069** with the third row (494,071 moving samples). This supports using the columns for visual orientation; it is not a proof of board contact or of the original camera convention.
 
### Downhill race clock

`--race-timing` applies the start, split and finish callbacks to a v5 recording. Unlike the independent quad test in `--measure-replay`, G `10051c70`, `10053565–10053586` and `10084ae6–10084b78` check a strict 90-unit radius and a signed plane crossing against the position **two ticks** earlier. Either direction can cross, and the same gate may notify more than once. Only the first accepted crossing latches a timer split. Repeated callbacks can refresh the score entry and checkpoint markers. The finish writes the last marker slot, even before the start. If a checkpoint writes that slot later, its marker wins without changing the latched finish time. G `1008540a` truncates the accumulated float clock times 100; 8,303 ticks can therefore produce 83.02 seconds. Preserve the stored times and markers rather than rewriting them.

This diagnostic assumes zero delays, one active rider and a score entry. It does not infer a multiplayer start, score tricks or replace the official result. The clock checks the configured checkpoint count and clears invalid finish results.

### A repeatable baseline without running the game

Alpine Easy `Replay_0.dat` is 1,259,433 bytes: N = 11,553, L = 11, M = 3, sample base 47. Markers are **450, 2958, 11252**. The differences from 450 divided by 100 are **25.08** and **108.02**, matching the first split and finish in the first `Saved_Data/Alpine_Tracks_Easy_high_times.txt` row. The row's other split (63.59) is not another header marker. Treat marker roles as inferred. Across 45 numbered files, first position change is always zero-based sample **301**, not the first marker. By course and slot, 41 first-split differences and 40 finish differences match the score files exactly in centiseconds. Alpine Easy slots 2–4 and Forest Easy slot 4 also have different names; Village Hard slot 0 yields 83.03 vs 83.02. Never silently retime a ghost to a leaderboard row.

| Sample | Stored position (rounded) | Sum of 3D step lengths since sample 300, in game units |
|---:|---|---:|
| 300 | 642.7110, −842.5753, 97.7609 | 0 |
| 450 | 642.6818, −832.5672, 110.1053 | 16.007353 |
| 2958 | 486.7533, −535.6503, 677.3238 | 711.961818 |
| 11252 | 624.4139, 364.0469, 2564.2830 | 3127.775651 |

## Measure one installed recording

```sh
boarderzone-native --game-dir DIR --measure-replay \
  Data/Levels/Alpine/Tracks/Easy/Resource_Config.txt \
  Data/Levels/Alpine/Tracks/Easy/replays/Replay_0.dat
```

Both names are game-relative. Select a v5 DAT directly in **that course's** `replays` folder, not an AI route. The report checks the header, markers, positions, rotation matrices and animation records, and requires at least two declared samples. It does not need other recordings or a score table.

- `movement` covers the **whole file**, including lead-in and run-out. Time zero is sample 0. Distances are game units, not asserted metres; speed is the 3D step length × 100, attached to the **end** sample. `motion_start_sample` is the beginning of the first nonzero step. Threshold times are relative to that beginning. A null result means no observation, not a zero time.
- `first_stop_estimate` measures the path from the last step ending at 10 units/s or faster to the beginning of the first subsequent 25 consecutive steps at or below 0.5 units/s. It cannot identify a brake press.
- `tightest_arc_estimate` fits a horizontal circle through the beginning, middle and end of each 0.50 s window near the terrain. Both half-window chords must be at least one unit long and turn 5–90° relative to each other. The smallest radius wins; `speed_loss` is the first step's 3D speed minus the last's, negative for a gain. This can include slowing down **after** a finish. It is not evidence of carving, steering or friction.
- Near terrain means sampled height minus pose Y in [−0.1, 0.9]. A jump estimate requires at least 12 consecutive samples above 0.9, a peak of at least 1.2, and a near sample on **both** sides. Off-grid positions interrupt the estimate. The longest such interval gives horizontal displacement and time from first above to first near, and speed on the incoming landing step. These are clearance estimates, not observed contacts. Bridges, scenery, teleports and the pose origin can all distort them.
- `course_estimate` uses the [course gate geometry](path-validation.md), not the marker array. Unlike the closest-plane diagnostic, it takes the **first** forward crossing inside each stage's local square after the previous observed stage, considering alternative placements. Times interpolate between adjacent positions. A configured but unobserved stage is null; an unconfigured stage is absent. `start_to_finish_seconds` is null without both endpoints and all configured intermediate crossings in order. Even a complete sequence is not an official result.
- `cursor_checks` compares the route viewer's normal-speed sample at **every** scheduled presentation against elapsed whole 10 ms intervals, clamped at the last declared position. Schedules are 30, 60, 90, 120, 144, 165 and 240 FPS plus an irregular sequence with sub-tick and multi-tick gaps representing uncapped presentation. The final presentation can be later than the final sample time. A mismatch is an error. Repeated frames and undisplayed samples are expected; neither changes the measured path. This is a clock check, not a rendering benchmark, a check of interpolated poses or a comparison of simulation state.

### Measured examples

From the supplied Boarder Zone `Replay_0.dat` files, measured directly with the motion reader. Both reached the last sample without a cursor mismatch in all eight schedules.

| Course | 3D distance | Seconds from first motion to 20 units/s | Peak speed | Geometric splits and finish from start (s) | Longest clearance interval (samples, seconds, XZ distance, incoming speed) |
|---|---:|---:|---:|---|---|
| Alpine Easy | 3163.1522 | 2.05 | 41.7931 | 25.0675, 63.4311, 108.0154 | 5533–5995, 4.62, 128.3180, 37.3400 |
| Village Easy | 3039.7371 | 5.76 | 43.7368 | 20.9214, 78.1517, 108.6502 | 6966–7475, 5.09, 147.7778, 38.8604 |

For Alpine Easy, 30 FPS displayed 3,467 frames and skipped 8,086 samples, while 240 FPS displayed 27,726 frames with 16,173 repeats. The tightest eligible arc (radius 3.7649, speed loss 2.0513, samples 11431–11481) was in the run-out. Neither recording met the stop criterion. The Village ghost's splits are **not** the Wine player's HUD times.

## Validation plan and decision gates

1. **Replay reader first.** Independently verify the header counts, sample offsets, markers, trajectory and exceptional tails above from user-owned files. Exercise short headers, bad widths, missing terminators, overflowing counts and truncated last records. Compare fractional positions and orientations with the original at normal speed, slow motion, pause, reverse, seek and camera switch. Verify endpoint behavior and ghost selection separately from racing.
2. **Capture the original.** Use a private copy/profile and isolated Windows or software-rendered Wine display. Wait for the actual race state, not a sleep. Record build and asset hashes, course, mode, weather, rider, stance, board, bindings, seed, clock returns, FP mode, tick index, queued input with event times, post-filter controls, pre/post physics state, contacts, surface IDs, orientation, velocity, angular motion, pose/animation, trick validity, score and crossing events. Pair a saved v5 run with that trace to measure the offset from simulation tick to recorded pose. Repeat the same input twice before treating any trace as deterministic.
3. **Exercise boundaries.** Compare single taps and opposite keys, Cant + Jump combinations, releases around 0.08/0.85 and delayed take-off at 0.04, steering reversals, brake-to-stop, slope changes, snow/ice/rock seams, halfpipe lips, spins, flips, grabs, broken tricks, off-axis landings, crashes and recovery. Repeat across rider mass/impulse groups and boards. Check real keyboard/joystick/mouse events against processed input; direct injection alone cannot validate event delivery.
4. **Measure motion, not screenshots.** Per tick, compare time to common speed thresholds, path length, horizontal turning radius over the same arc, carve speed loss, braking distance, take-off/landing ticks and separation, airtime, landing angle and speed, contact state, recovery tick, checkpoint splits and complete finish time. Use signed differences, maxima and first divergent tick. Derive tolerances from repeated original traces rather than guessing. Require exact ordering of discrete events. A v5 trajectory match validates playback, not resimulation.
5. **Separate presentation from simulation.** Repeat a versioned input trace headless and at 30, 60, 90, 120, 144, 165, 240 and uncapped FPS. Require equal per-tick native state hashes across renderers, aspect ratios, camera and audio settings. Inject 19/20/21-tick gaps separately and compare the clock policy with B. Save simulation version, content/config hashes, tick rate, initial state, RNG and event timing in a separate input recording; reject incompatible runs explicitly. Report missing reference data as BLOCKED or NOT TESTED, not a pass.

[Hotrod-native's per-tick reference approach](https://github.com/sergen213/hotrod-native/blob/1900dc56a494867e5af72ccd9b7a46e5697fe968/tools/physref/physref.py) is useful for trace comparisons, not for vehicle equations or cadence. For optional collision acceleration, [Jolt v5.3.0 narrow-phase queries](https://github.com/jrouwe/JoltPhysics/blob/v5.3.0/Jolt/Physics/Collision/NarrowPhaseQuery.h) offer ray and shape casts. Its [height field](https://github.com/jrouwe/JoltPhysics/blob/v5.3.0/Jolt/Physics/Collision/Shape/HeightFieldShape.h) uses quantized samples and per-cell material indices; that is not the two-index lookup above. Compare hit time, point, normal, seam behavior and material against original traces before adopting any query backend. Keep board handling and all score-affecting contacts in the verified game model; isolate secondary visual physics.
