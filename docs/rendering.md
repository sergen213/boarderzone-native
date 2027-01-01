# Course viewer

Select **View course in 3D** from Tracks or pass a game-relative configuration from `--list-tracks`:

```sh
build/boarderzone-native --game-dir "$GAME" \
  --view-course data/levels/village/tracks/easy/resource_config.txt \
  --weather night --sample 1800.5 --renderer=vulkan --width 960 --height 540 --hud \
  --rider data/characters/akiko/plrcnf.txt data/boards/board_1/boardcnf.txt \
  --dump-frame village-night.png
```

Omit `--dump-frame` for an interactive window. The default follows replay 0, then the course guide if there is no replay 0. `--recording` selects another game-relative recording in the same course. If neither exists, the camera starts at the authored player start. No racing or input simulation runs.

Use `--local-replay FILE.dat` instead of `--recording` to watch a saved v5 run outside the installation. Select the original course explicitly: the file contains no course identifier. Use `--compare-local FILE.dat` for local comparisons or `--compare GAME_RELATIVE_DAT` for installed ones. Either can accompany either kind of primary recording, but a set of comparisons must use a single source. Primary and comparison must be distinct. AI routes are not timed recordings.

To export a silent, lossless FFV1 movie, install `ffmpeg` on `PATH` and replace `--dump-frame NEW.png` with `--export-video NEW.mkv`. The output must be a new file. The viewer renders from `--sample` at `--speed` through the recording, independent of rendering speed. Use `--video-fps 60` (default, range 1–120) and `--video-frames 300` for a five-second clip if enough samples remain. Use a short clip first: lossless video can take substantial disk space. `--paused`, `--benchmark` and still capture are separate modes.

On recordings the default chase view uses the race camera's velocity history, offset, ground clearance, target filter and bank. It estimates velocity from successive positions at 100 Hz. Seeking backwards rebuilds the history; presentation interpolation never feeds a later tick. Static views and `--smooth-camera` use the viewer's separate framing model.

For trackside views, select a recording on **Tracks** and choose **Course cameras**, or use `--course-cameras` instead of `--camera` with `--view-course`. Press **J** or click the **right stick** to switch between the course shots and the previous rider view. **C** returns to that rider view; **F1** and **F2** pick a nearer or farther one. **F** temporarily frees the camera. A course needs at least one spectator shot, not just a start or finish camera.

The viewer follows the course's own camera positions, moving rails, zoom and roll. During interactive playback, a course camera can slow down or speed up your chosen rate. Try the start of the Alpine Big Air guide: the camera speed rises from 88% to 100% over three seconds. Switch back to the rider or free camera for unmodified speed. A DAT does not store the camera choices made by the person who rode it. Seeking, frame stepping, benchmarks and video export use the specified samples, not the camera’s speed cues.

Live and recorded views use the selected weather's `Variable.halfpipe` setting. Practice uses Halfpipe offsets in day, cloudy and night, but downhill offsets at sunset. The US game's reader (`0x100db8e7`, `0x100dba5e`) stores this flag separately from `stadion`. Both camera selectors (`0x100105b7`, `0x1001191a`) use that byte. This verifies the settings choice, not exact camera motion.

Live rides use the course's start shot until the last part of the countdown, then blend into chase. The finish shot takes over at the course finish, not at a qualifying checkpoint. If the course lacks the requested shot, it uses a nearby spectator camera; courses without cameras keep chase. Post-race playback uses the course's spectator cameras. Classic keeps the authored view even when a ridge cuts across it. Replay clearance raises the camera when terrain blocks the view of the rider. Press C to follow the rider instead.

During a ride, switching between chase views blends from the current view relative to the moving rider. Changing again during the blend starts from the view on screen. Entering or leaving first person cuts directly. The first-person camera uses the rider’s last published head position. Previewing the view while paused does not advance its motion filters.

Chase, shot selection and aim follow the [displayed rider](poses.md), including the leg and fall corrections. A moving rail uses the previous displayed position for zoom and for the two-unit minimum distance, but looks at the current rider.

Space toggles playback. Left and Right pause and step a sample, or one second with Shift. Home and End go to the endpoints. F toggles free flight: mouse looks around, W A S D move, E and Q rise and descend, Shift accelerates. Esc closes the window. `--paused` starts still.

In the course viewer, **A** pauses and resumes, **B** exits, **X** cycles rider views and **Y** toggles a loaded HUD. Use the shoulders to change speed. D-pad Left and Right pause and move one second; Up and Down pause and move one sample back or forward, like Page Up and Page Down. Click the left stick to enter or leave free flight. The left stick now moves the camera instead of seeking. Look with the right stick, rise with the right trigger and descend with the left.

Press **F12** or **Share** on a mapped pad to save the next rendered frame, including any visible HUD, as a new PNG in the **Boarder Zone** subfolder of Pictures. The window title shows the filename or the reason a capture failed. Pause and hide the HUD first for a clean shot.

**Field of view.** `--fov original` is the default. It gives a 90° horizontal view at 4:3 and keeps the same 73.74° vertical view at every size. Wider windows show more on the sides instead of stretching the picture. `--fov 20` through `--fov 120` override the vertical angle in degrees. An existing saved angle, including 60°, stays selected. In **3D settings** or **Display and effects**, step below 20° to restore **Original**. Launcher preferences do not override the CLI.

The original six perspective scenes share a plane at distance 1 with horizontal bounds ±1 and vertical bounds ±0.75 (`Supreme_Game.dll` `1013dd62–1013dee9`, `1013e685`). The scene wrapper passes these values and the 0.1–320 clip distances to SurRender (`HMG_3DE.dll` `1000d450`, `1000d3d0`; `sr.dll` `100507d0`, `100506f0`, `10050223`). This is static evidence, not a matched Windows frame. The native width adjustment follows the [community FOV correction](research.md). When an explicit scenery width exceeds 320, the native far clip expands to that width. The optional clouds stay behind the course at either range.

Live starts and restarts use the first `camera_default` view in file order, or the first entry if no view is marked. A numbered camera preference or `--camera` overrides it. Recorded-course viewing keeps its own selection.

**F1** moves nearer, **F2** farther. They follow the order in the camera file and stop at either end. **C** cycles by camera number in a live ride or the recording viewer. During automatic results replay, **C** switches between course shots and the rider view when course shots are available. With the supplied files, `--camera 1`, `2` or `3` selects a chase view with optional `--distance SCALE` (0.25–8). `--camera 4` selects **First person**. In the course viewer this needs a recording and `--rider PLAYER BOARD`.

For custom camera lists, chase views keep their relative order and first person gets the last number, even when it appears first in the file. The viewer skips first person when no rider is loaded. In a live ride, falling in a view marked `camera_unsafe` temporarily selects the first `camera_safe` view in file order, if present. Start and finish cameras still take priority.

First person hides only the followed rider and board. The eye follows the animated head, with upper-spine lean, shoulder direction in flight and terrain clearance. Chase distance and the chase filter do not apply. The native camera samples the hidden rig every ten ticks without changing board contact or the physics clock. In a DAT, the camera uses the recorded contact bit; it does not infer falls.

DAT files do not label returns to track. The viewer treats a single step longer than one metre and more than five times the length of each neighboring step as a cut. With `--smooth-camera`, the rider and camera stay on the departure side until the destination sample, including in first person and trackside views. Comparison riders follow their own cuts. With smoothing off, the original position interpolation remains visible. The clock and raw recording do not change.

`--speed RATE` accepts 0.125–8. Press minus repeatedly to slow playback, stop and rewind. Equals steps back toward forward playback. At zero speed, Space resumes normal forward playback. `--wind SPEED` adds horizontal particle drift from −30 to 30 units per second.
 
On **Tracks**, select a timed recording, not Terrain only or an AI path. Choose the rider and board on **Characters**. The checkbox on Tracks shows the current selection. Compare adds a ghost from the same course. **R** hides or shows the loaded models. The recorded name is not a rig identifier: both the primary and comparison riders wear the selected model and board.

`--sample` accepts fractional 100 Hz ticks, e.g. `1800.5` is 18.005 seconds. `--rider PLAYER_CONFIG BOARD_CONFIG` draws the animated model on the recorded path. Following a route without a rider requires no character assets unless you enable original tracks or powder. `--compare data/levels/village/tracks/easy/replays/replay_1.dat` adds a short colored path and, with `--rider`, a matching translucent model. Supply up to five distinct other recordings from the same course. They share the primary clock and disappear when their recordings end; these are not opponents.

### Recorded HUD and lighting

The HUD reads the installed `Data/Fonts/Frnk/Frnk.dat` cell and baseline, `frnk.chs` character bounds and the original glyph images. Names use proportional spacing; clocks and speed use fixed slots. Changing a character’s left bearing affects proportional text without moving fixed digits that keep the same right edge. A saved or modded `Data/General/HUD_Config.txt` can override the two side bars, their UVs, positions of readouts, place scale and replay labels. The file is optional. `bg_enabled = 0;` hides the bars, not the text. `speed_pos = {36,365,0};` moves the speed readout down. Bar textures are relative to `Data/Objects/hud/`. Put overrides in an [overlay](mods.md), not the installation. The two side stacks stay at their respective edges on wide displays.

In races, Get Ready and Go use the player's configured zoom and time windows. At a split the current clock holds its last displayed reading for three seconds while the next target advances. Practice shows only the target: with an empty book it moves from two to four to six minutes as you cross the two checkpoints. Time qualification runs alone to the first checkpoint, so the HUD shows first place before the other qualifiers are scored. Network Race shows the placing without a record comparison.

Arcade Halfpipe and Big Air show the standing record to three decimals, not a continuously updated personal score. A new best replaces it in replay, after the finish runout. The corresponding qualification events also show the running clock. On the race map, a ghost or guide keeps its last heading when its recording ends. The recording viewer below is a separate display, not a reconstruction of all race state from a DAT.

`--hud` shows the recording name, clock and speed. `--hud-scale 0.5` through `2` also enables it. In the launcher, select a replay or guide and use **3D settings** to choose the HUD size. **H** hides or restores a loaded HUD. The first comparison's name and own clock appear at the right. The clock stops at the last marker in three-marker downhill recordings; other layouts show **File time**. Speed uses the selected segment’s forward velocity, even when rewinding. At an exact odd tick the segment starts one sample earlier. Speed is blank across a cut or when the segment has no second declared sample. These are not live scores, rank or simulated input.

The capture report distinguishes `hud.elapsed_ticks` (100 Hz ticks, including fractional progress for marked runs) from `hud.centiseconds` (the digits on screen). The original marked replay clock stores seconds at single precision, then truncates the hundredths. For example, 26 ticks after the start it shows `00:00:25`, but at 26.75 ticks it shows `00:00:26`. Unmarked **File time** shows `00:00:26` at sample 26.

`--sunlight 0` through `200` scales the configured directional light as a percentage. The default is 100. Ambient, lamps and the panorama are independent. [Ground lighting](ground.md#baked-shadows) uses the original sun color rather than applying a second intensity multiplier.

Additional **3D settings** (off or unchanged by default):

- `--smooth-camera` filters recorded motion over a symmetric 0.24-second window. On a live ride it keeps the filtered chase position, centers the rider, backs away to fit the narrower view angle and removes roll. Both modes lift the view over sampled terrain crests. Neither checks buildings or trees.
- **Flakes relative to course** (`--snow-density original`) uses the installed `amount_of_snowflakes` by default. Low, Standard, High and Very High request 20%, 50%, 70% and 100% respectively. An explicit `--snow-density 25` through `200` replaces that multiplier, not the course count. Step below 25% in the launcher to restore Original. Fractional counts are truncated. A clear sky stays clear. The native limit is 16,384 flakes.
- In live rides the flake box follows the camera in steps. Snow wraps horizontally and returns to the top at ground contact. Retrying on the same course keeps the field. During a finish replay, snow follows the speed at the instant the picture is drawn: it stops at zero and rises in reverse. The local command menu holds the weather. Waiting for a network input or another player’s pause does not.
- Recorded-course seeking and custom crosswind instead calculate positions directly from time. The random stream is private to the display, not shared with racing. Reports distinguish the field size (`snowflakes`) from submitted sprites (`visible_snowflakes`). The camera tests each flake’s anchor, so a sprite can extend past the edge while its anchor is still in view.
- **Course fog → Original** follows `enable_fog` in the installed detail settings. The supplied presets leave it off. Select **On** (`--course-fog`) or **Off** (`--no-course-fog`) to override that choice. The supplied weather files start fog at 700 and end at 1400, beyond the original far clip of 320. Enabling it alone usually makes no visible difference. A course overlay can set `fog_start`, `fog_end` and `fog_color` independently in `Light_Class`; omitted values default to 700, 1400 and black. The end must exceed the start. Each fog color component is limited to 0–1 before blending. The authored file is not changed.
- **Additional haze** (`--haze 0` through `100`) is independent of course fog and mountain fog. It blends distant objects and terrain toward the course background color, starting at 30 units and reaching the selected percentage at 300. It leaves the panorama and HUD alone.
- **Board tracks → Original** (`--original-tracks`) follows the board’s corners, angle and distance to the surface. A rider can also leave separate left-hand, right-hand and body marks. In a live ride, the Guide and comparison ghosts can leave all four marks, but no spray. Computer opponents keep only their board marks. Snow depth and solidity control opacity. The original settings keep five finished strips for each hand and the board, three for the body, plus the active strips. These limits count strips, not seconds.
- `original_track_segments` counts board sections as before. `hand_track_segments` totals both hands; `body_track_segments` counts the body separately. Counts include transparent ends. They show what was submitted, not how many pixels are visible. A recording shown without a rider has no hand or body marks.
- **Persistent** (`--tracks`) follows the terrain with a packed centre and raised edges. It checks proximity at the centre, nose and tail and widens marks on skids and landings. Airborne samples and large position jumps break the strip. The oldest sections are recycled after about 32,000 moving samples in a live ride. These marks do not change handling or collision. The previous persistent-tracks checkbox maps to this choice.
- **Game settings** uses persistent tracks and spray with **Wobble FX snow surface**. Otherwise it follows `player_trail` and `player_snow_particles` independently in rides and recordings with a rider. Explicit choices take priority, including **Off** (`--no-tracks`, `--no-powder`). Bare course previews do not enable these effects automatically. They are unavailable on AI path previews.
- With Wobble FX, look just behind the board for a smoother, darker groove with raised shoulders. In a turn, more snow piles up on the loaded edge. To see the cut without spray, set **Board tracks** to **Persistent** and **Board spray and powder** to **Off**. **Original** tracks draw a short trail instead of deforming the surface, even with Enhanced selected.
- The cut follows the nose and tail as the board swings across the direction of travel, including turns in place. Crossing an older track pushes loose snow back into that groove. A landing presses a new hollow instead of connecting the track across the jump. Wind and fresh snow soften the marks. `snow_trench_mm` and `snow_rim_mm` measure the deepest and highest points in the local snow field, not the collision surface.
- With Wobble FX, spray replaces the original dust and ribbon. Look for a low sheet and a taller crown of grains at touchdown, then a fine cloud that lingers behind the rider. A fast landing spreads the spray along the board and its path through the snow. A straight drop leaves a round splash. Larger pieces settle into the ruts and new snow gradually buries them. In live rides, a collision with a snow-covered fir can also shake snow off its branches. `--no-powder` leaves the carved surface intact.
- With Wobble FX, the rider’s body also touches the snow in rides, races, network races and recordings. A falling, sliding or dragging body leaves a dent or furrow with a raised rim and throws up powder. The cloud flows around the legs and torso. Snow sticks to the clothes where they touched the ground and shakes off within a few seconds of riding. Legs above the board don’t press the snow, and ghosts and comparison riders don’t affect it. None of this changes steering, falls or results.
- A sharp turn keeps pushing loose snow even where the trail doubles back. Nearby grains fade into the visible snow, and larger pieces hit a raised rim sooner or fall deeper into a rut. Turning tracks off leaves the spray on the original slope.
- Your own board and the main rider in a recording keep up to 140,000 grains and 6,000 clumps, as in the demo’s full setting. A second landing can throw fresh snow while the first spray is still settling. What you see depends on speed, snow depth and sunlight. Other riders throw a lighter spray.
- The cloud follows the board. **Enhanced** uses the demo’s mobile spacing of 10 cm across a 6.4 m region. **Cinematic** uses the desktop spacing of 5.5 cm across 6.6 m, so smaller curls survive as the wind stretches the cloud. The graphics card simulates the cloud and the loose grains, so the finer cloud costs GPU time. Use `--enhanced --fine-powder` to try it without the other Cinematic effects, or `--preset cinematic --no-fine-powder` to keep the lighter cloud. The choice applies only to Wobble FX spray. Pausing a recording freezes the cloud with the rest of the spray.
- In daylight and at sunset, the spray casts a moving shadow on the snow. Dense clumps of airborne powder block more sunlight than the thinning edges of the cloud. `--no-powder-shadows` keeps the spray and the board’s contact shadow. This setting has no effect at night, in cloudy weather or on the original surface.
- Snow sticks to the rider’s board in patches. The edge in the snow picks up powder, a hard landing splashes the board, and fresh flakes settle on the exposed face at rest. Turning the board does not transfer a patch to the opposite side. Speed sheds the coating. In the frame report, `board_snow_coat` is the thickest patch and `board_snow_mean` gives the averages for `top` and `sole`. These are visual amounts from 0 to 2.6, not depths in metres.
- With the original surface, `--powder` enables both board effects. Contact and distance control individual dust particles; speed and board angle also control the continuous ribbon of snow in turns. Each surface has separate `dust_amount` and `stream_amount` settings. Dust picks up the local light at launch and drifts with crosswind. The ribbon follows the light as it moves. The ribbon also casts a separate shadow onto the terrain. The shadow follows the sun and the strongest local lamp at each column tip. Its mesh budget counts vertices and stops at the first strip that does not fit. Custom ribbons with fewer than six rows still draw, but omit the shadow: the original has no defined slope for those short grids. The frame report counts `powder_particles`, `stream_triangles` and `stream_shadow_triangles` separately.
- In a recording without `--rider`, the viewer uses Akiko and Board 1 for board motion without drawing a rider. Turning off snowfall does not disable either tracks or powder.
- The contact board and the deck drawn under the rider are different. Original tracks and spray use the previous contact board with the current rider’s speed and ground slope. Hand marks use the last saved hand and elbow positions relative to the moving rider. The viewer rebuilds these effects at whole recording ticks, starting at sample zero, even when you seek or skip frames. Changing camera does not rewrite that history.
- Each riding tick can launch spray. When several ticks run before the next picture, the snow moves by the accumulated time, with new particles moving only from their launch time. Redrawing a paused frame does not age them again. During reverse results playback the original loose snow keeps drifting forward. Wobble FX tracks follow the recording: rewinding removes later cuts, and playing forward restores them without piling up a second layer.
- In a race each rider has separate tracks and spray. Original marks stop at the edge of the opponent's visible run; already-launched snow keeps moving. While the rider is hidden, the ribbon ages without spending emission intervals. It splits when emission resumes. In Network Race, the other rider's spray and marks use the position and board motion seen by that camera. Recovering starts a new strip. Persistent tracks also record travel off camera. Restart clears the old tracks. These effects do not change collisions, landing judgments or stored terrain.
- Falling snow honors `texture_use_mipmap` independently of the flake shadow setting. The original flake draw path does not submit shadows for individual flakes. Like the original, the renderer extends each flake upward from its projected anchor.
- The selected track style and spray switch override the installed player's settings. `ai_trail=0` and `ai_particles=0` in the installed graphics configuration suppress Original tracks and spray respectively for computer riders only. `ai_lit=0` uses model-space lighting for them. Network riders retain the player's settings. The top-level frame counts are for the local rider; `rival_effects` lists the other connected lanes separately.
 
Vulkan 1.3 is tried first, then OpenGL 4.5. `--renderer=opengl` and `--renderer=vulkan` never fall back. Both share shaders and receive the same draw list. For hidden benchmarks or PNG readback without a display, set `SDL_VIDEO_DRIVER=offscreen` on systems with that SDL driver. In this mode Vulkan renders directly into a texture without creating a presentation surface or swapchain. Output must be a new file. `--benchmark N` submits N frames at successive recorded sample positions, holding at the end. The JSON includes last-frame draw counts and mean submission and presentation time; GPU timings are only reported if available. Neither the benchmark nor a renderer comparison establishes parity with Windows.

### Graphics presets

**Options → Graphics** selects Low, Standard, High, Very High or Custom from the original menu. To adjust a preset, select it, then choose **Custom** and press Enter on **Configure**. For example, starting from Low keeps its short visibility range and lighter snowfall even if you change the texture depth. You can also change texture resolution, player shadows, board trail, player lighting, volumetric shadows and snowflake lighting. Individual edits save immediately to native preferences. A preset change alone saves on Back or Display. Neither writes to the installation. The launcher's **3D settings** also lets you return to the installed default.

`--game-detail installed|low|standard|high|very-high|custom` selects the same level for a single run. For example, `--game-detail custom,base=low,depth=24` changes only Low’s texture depth. Omit `base` to start from the game’s Custom files. Resolution values in increasing order are `very-low`, `low`, `medium`, `high`. Depth `8` prefers palette textures, `16` uses reduced color precision and `24` requests full color. The original Compressed choice is unavailable on both supplied editions. Switches `player-shadow`, `player-trail`, `player-lit`, `volumetric-shadows` and `snowflakes-lit` take `on` or `off`.

**Display and effects** opens the native renderer settings. Choose **Automatic** to follow the current screen or pick a resolution from the list. Moving the settings window to another monitor updates the choices. A previously saved window size stays selected until you change it. Renderer presets leave original detail, resolution, weather, field of view, HUD size and controller settings alone. Changing a setting to a combination outside the list shows **Custom**. Saving keeps the individual choices. Classic uses the installed artwork; it is not a claim of Windows picture parity.

| `--preset` | Anisotropy | MSAA | Smooth recorded turns | Lit flakes and replay camera clearance | Local shadows | Smooth follow |
|---|---:|---:|---|---|---|---|
| `classic` | Off | Off | No | Original / No | No | No |
| `classic-plus` | 4× | 2× | No | Original / No | No | No |
| `enhanced` | 8× | Off | Yes | Yes | No | Yes |
| `low` | 2× | Off | Yes | No | No | No |
| `medium` | 4× | 2× | Yes | Yes | No | No |
| `high` | 8× | 4× | Yes | Yes | Yes | No |
| `ultra` | 16× | 4× | Yes | Yes | Yes | No |
| `cinematic` | 16× | 4× | Yes | Yes | Yes | Yes |

Every preset enables the course’s lamp halos by default. A saved opt-out still takes precedence when you reopen the launcher. Enhanced, Ultra and Cinematic enable smooth surface lighting, terrain ambient occlusion and board contact shadows. Enhanced and Cinematic also add snow bounce lighting and Wobble FX snow. No preset enables ray tracing.

**Bloom** (`--bloom`) spreads bright highlights into nearby pixels. **Auto exposure** (`--auto-exposure`) brightens dark scenes or reduces glare using the current picture, before the HUD. Neither uses previous frames, so pausing, seeking or cutting to another camera does not carry over a brightness adjustment. Both are optional SDR effects, not HDR output. They cannot restore detail already clipped in the source picture. All presets leave both off. Use `--no-bloom` or `--no-auto-exposure` to disable them independently.

For carved tracks, choose **3D settings → Modern graphics preset → Enhanced** and **Board tracks → Persistent**. On the command line use `--enhanced --tracks --powder`. `--enhanced` and `--classic` select their named presets. Put a preset before individual overrides, for example `--preset high --no-shadows --msaa 2 --width 2560 --height 1440`. Filtering and sample counts are requests, not measured hardware capabilities.

- `--anisotropy` accepts 1, 2, 4, 8 or 16. `--msaa` accepts 1, 2 or 4. Use 1 to disable either. If the device cannot provide the requested multisampling, OpenGL uses a supported count no higher than requested. A request for 2× does not imply that 2× is available.
- **Filter tree edges** (`--foliage-mips`) and **Filter other transparent scenery** (`--transparent-mips`) reduce color bleed from invisible pixels in distant textures. The first applies to static `Tree_` objects, the second to other static scenery such as fence panels. Both need a blended material with mipmaps enabled. They do not change the original full-size texture, animated textures, collision shapes or draw order. Both start off in every preset. Use `--no-foliage-mips` or `--no-transparent-mips` to turn either off independently.
- `--visibility-width original` follows the installed [scenery settings](scenery.md#visibility-and-mesh-detail), as do Classic and Classic Plus. Use `--visibility-width 100` through `1200` to set the full width around the camera. Low uses 200, Medium 225, High 300, Ultra and `--enhanced` 600, Cinematic 900. A wider setting also draws the ground farther. This does not extend fog or change collision.
- `--smooth-rider` interpolates [recorded headings](replay-animation.md#on-course-placement). While the camera holds a rider before a return to the course, lighting and model detail stay with that rider rather than jumping ahead to the recovery point. `--replay-clearance` lifts race replay cameras over terrain. These are separate from `--smooth-camera`.
- **Light falling snow → Original** reads the installed `snowflakes_lit` switch. `--light-snow` adds ambient light and nearby lamps from the flake’s [light grid cell](scenery.md#vertex-lighting) to the sunlight. `--no-light-snow` uses sunlight alone. `--shadows` and `--no-shadows` control local sun shadows separately.
- `--terrain-occlusion` shades hollows according to how much sky the surrounding slopes block, without dimming the sun or lamps. Use `--no-terrain-occlusion` to disable it. `--no-lamp-halos` hides only the light sprites, leaving point lighting active. `--lamp-halos` turns the sprites back on.
- **Board contact shadows** (`--contact-shadows`) darken the ground where a snowboard blocks the sky. The shading follows the board’s tilt and fades as it lifts away. Visible opponents cast it too; translucent ghosts and boards hidden in first person do not. `--no-contact-shadows` removes it without changing sun shadows, tracks or snow deformation.
- `--no-lamps` disables point lights. [Mesh lighting](scenery.md#vertex-lighting) uses lamps near each model; `active_lamps` counts enabled course lights, not lights visible on screen. Drifting snow uses the nearest eight lamps to the camera. Low detail (`player_lit=0`) lights each board and all body detail levels once in model space. The same applies to translucent ghosts and computer opponents with `ai_lit=0`. For live lighting, board and body use the same rider pose. In a recording that is the destination sample, even when the drawn pose is interpolated. `--weather` accepts day, cloudy, sunset and night. `--no-snow` hides snowflakes without changing the riding surface.
- `--snow-bounce` adds light reflected from nearby snow. Sheltered slopes pick up cooler sky light alongside the warm light from lamps. `--no-snow-bounce` disables it. It works on both renderers and does not change the riding surface.
- **Wobble FX snow surface** (`--wobble-snow`) replaces ordinary snow and powder. Look for wind-worn ledges, blue hollows and individual grains close to the camera. The board deforms the visible snow nearby; farther away, a strip continues the track. The course keeps its own lighting, slopes, steering and collision heights. Red markings, ice, rocks and water retain their installed textures. Use `--no-wobble-snow` for the original ground. For settings saved before this option existed, reselect Enhanced or tick the box.
- **Keep the board above the visible snow** (`--deck-clearance`) corrects small intersections for upright grounded riders during live play, race review and playback of a recording. It moves the visible board and rider together, not the simulation. On Wobble FX snow the board can also settle into its own cut, but not on a fixed surface such as a snow-dusted road. Neither effect changes saved poses.
- **Fade ghosts that obscure your rider** (`--fade-ghosts`) reduces the opacity of nearby guides and comparison recordings when they would block your view during a ride. It does not change their times or positions.
- **Smooth surface lighting** (`--smooth-normals`) hides facets and seams on snow, rocks, trees, vehicles and riders. Edges of houses, signs, fences, boards and other sharp shapes stay sharp. Only the lighting changes: shapes, collisions, riding and shadows do not. Use `--no-smooth-normals` for the original flat look. For settings saved before this option existed, reselect Enhanced or tick the box.
- **Sun glints on snow** (`--snow-glints`) is on in Enhanced and Cinematic. Nearby ice crystals reflect the sun as the viewing angle changes. Glints stay in place when paused, and are absent at night, under overcast skies and with sunlight turned off. `--no-snow-glints` disables them without affecting falling snow or tracks.

Computer opponents appear only within 120 world units and inside the original camera cone, except when blinking during recovery. The test runs before the opponent moves, even with tracks, spray and shadows switched off. It hides both board and body. [Body mesh detail](poses.md#on-course-detail) is a separate distance test.

In Network Race the camera tests each other rider’s predicted position. A rider can go out of view without disappearing from the course map. The first position update brings the rider into the scene; after a recovery, the last picture holds until a new update arrives. The capture report’s `rival_effects` lists opponents in reverse joining order, identified by `lane`. `gameplay_visible` reports the camera decision, `sample_valid` says whether the position can update, and `model_submitted` says whether the board and any selected body mesh were sent to the renderer.

### Enhanced art pack

Art Pack 2 includes the earlier banners and adds Alpine, Forest and Village panoramas in all four lighting conditions, buildings, trees, rocks, tunnels, vehicles, signs, barriers and ski lifts. It also covers all 13 snowboards, rider clothing and equipment, menu artwork, track illustrations and the loading screen for each edition. Faces, fonts and video clips use the original assets. The pack does not change terrain, physics, scenery placement or collisions.

The pack is optional and separate from the program. You still need to import your own game. Pack 2 includes Pack 1; install only Pack 2.

- **From the launcher:** Open **Game data** and click **Download art pack** beside **Storage**, or choose **Storage → Download and install art pack**. Either action downloads about 281 MiB from GitHub and installs and enables the pack. The launcher only downloads artwork when you ask.
- **From a file:** Transfer [BoarderZone-Native-Art-2.tar](https://github.com/sergen213/boarderzone-native/releases/download/v0.5.0/BoarderZone-Native-Art-2.tar) without unpacking it. Open **Game data → Storage → Choose art pack…** and select it. If the file is beside the executable, AppImage or `AppRun`, you can choose **Install BoarderZone-Native-Art-2.tar** from **Storage** instead.

In both cases the launcher checks the file size and SHA-256 before installing the archive in `$XDG_DATA_HOME/boarderzone-native/art` (normally `~/.local/share/boarderzone-native/art`). In portable mode the pack stays with the portable data. The original installation is untouched.

Use **Storage → Use art pack (Enhanced rendering only)** to switch it off or on. Choose **Enhanced** in **3D settings** or use `--enhanced` in the course viewer. Low through Cinematic also use the pack. Classic, Classic Plus, safe mode and courses launched with mod overlays use the supplied textures. A missing or damaged pack does not prevent a race. Move a damaged copy aside before reinstalling.

The frame report lists the replacement textures uploaded for the scene in `art_pack_resources` and their count in `art_pack_textures`. Not every uploaded texture is visible from the current camera.

### Rider shadows

**Volumetric shadows** shade the lit rider and board using the course's [ground shadow grid](ground.md#baked-shadows). They affect direct light, not ambient light or lamps. They do not turn on modern shadow maps.

Classic reads `player_shadow` from the installation's graphics settings. Low turns it off. `ai_shadow` can turn off opponents' shadows separately. Each visible rider projects the configured body segments and board onto the slope. The stock observer changes detail beyond 5 and 10 units. First person keeps the rider’s shadow, but translucent guides and comparison ghosts don’t cast one. In a recording, projection follows the interpolated rider position and orientation independently of Smooth Rider. The board shadow uses the ground-contact board, not the corrected display deck.

`--no-lamps` removes the extra projections under streetlights. `--shadows` replaces the sunlight projection with the moving shadow map when the rider mesh is shown. `--no-shadows` disables that enhancement, not the installed game's shadows. Captures report the number of projected quads as `rider_shadow_quads`, including per-lane counts in `rival_effects`.

### Optional ray shadows

Use `--renderer=vulkan --ray-shadows` for directional shadows from static opaque scenery and terrain. `--ray-occlusion` independently shades ground where nearby geometry blocks the sky. It replaces terrain horizon shading rather than applying it twice. Board contact shading is separate.

`--ray-bounce` replaces the baked snow bounce with a single bounce of light from static surfaces. `--ray-reflections` adds reflections on snow and reflective materials. These effects use an approximate color per triangle, not a second rendering of the entire scene. Moving riders aren't in the ray scene. `--ray-denoise` filters these two effects spatially, without reusing previous frames. It does not enable tracing by itself.

All four effects use Vulkan 1.3 with KHR ray queries, acceleration structures, deferred host operations and buffer device addresses. On OpenGL or unsupported hardware the game warns and uses shadow maps, terrain occlusion, baked snow bounce or existing environment reflections instead. Prefix an option with `--no-` to turn it off. No preset requests tracing; Classic alone skips the extra device features and geometry.

Use `--shadows` as well to include nearby moving riders and alpha-tested foliage in the shadow map. Overlapping shadows do not combine to darken a surface twice. Directional rays check the first 160 world units toward the light, fading out between 160 and 200 units of view depth. Sunlight at zero skips directional rays, not sky occlusion.

Choose `--ray-samples 1`, `4` or `8` **per enabled effect**. One shadow ray gives a hard edge and one sky ray checks straight up from the local slope. Higher settings sample across the sun or the sky hemisphere. Sky rays reach eight units and fade out between 48 and 80 units of view depth. Increasing the budget alone does not turn on ray tracing.

Capture reports distinguish requests (`requested_ray_*`) from `ray_shadows`, `ray_occlusion`, `ray_bounce`, `ray_reflections`, `ray_denoise` and `ray_samples` actually used. `ray_samples` is zero when no rays are active; all four effects share `ray_triangles`. Check `terrain_occlusion`, `snow_bounce` and `dynamic_shadows` for raster alternatives.

### Weather

In `Light_Class`, omitted background and ambient colors are black. Sun and sun-shadow colors default to white, the direction to `{0,1,0}` and both intensities to 1. Use exact field names. A later assignment replaces an earlier one. Ambient intensity scales ambient RGB; `sun_intensity` does not multiply the scene’s sun color.

The panorama’s `Environment_Cube.type` selects `normal`, `transparent` or `additive` for a uniform shader. Different panel textures alone do not make a mixed shader. If the materials themselves select different shader states, their individual states take precedence. Blended skies draw before the course, not over the foreground.

- `--clouds` adds a moving cloud layer to the original panorama. Mountains painted into the background have no depth, so they cannot hide the clouds. `--mountain-fog` adds mist to distant terrain and scenery. The mist is denser at lower elevations and picks up the color of the directional light. The first 32 world units stay clear of this extra fog. **Additional haze** and the authored fog still work separately.
- `--drifting-snow` blows loose snow over the ground in gusts. It catches more light when you look toward the sun. Set **Crosswind** or pass `--wind` with a nonzero speed, for example `--wind -12`. A negative speed reverses the drift. With no wind there is no drift.
- `--no-snow` hides falling flakes only. Drifting snow, board spray and trails can still appear on a clear day. Use `--no-drifting-snow`, `--no-clouds` and `--no-mountain-fog` to switch off the new layers individually. All three are opt-in.

Snowfall uses the course's flake size, speed and volume ahead of the camera. In Studio, `flake_scale` can be zero to collapse the flakes or negative to extend them in the opposite direction along both camera axes. Terrain cuts off the falling column. Seeking reconstructs the field from time and camera position using a private random sequence, rather than replaying every earlier gust and camera move. This keeps captures repeatable but does not reproduce the original sequence of individual flakes.

For a custom flake image, set `texture_width` and `texture_height` independently in the snowfall settings. Zero keeps that dimension of the source image. Use powers of two for overrides. The image is resized before color precision is reduced, so a small translucent texture can look different from a large one with the same `flake_scale`. When doubling an image, the native renderer extends the last row where the original left pixels unwritten.

### Live race startup

The first grid picture is part of loading. The countdown waits for its graphics work to finish. In Network Race each player reaches this point before reporting ready to the host. Later frames can overlap as normal. Recorded course views and benchmarks do not wait at a starting grid.

### Benchmarks

Use `--benchmark-all-tracks N` instead of `--view-course` to measure every installed course in sorted path order, starting at sample zero. The test stops on an error. Percentiles include the first frame and any pipeline warmup. Peak RSS is the Linux process high-water mark across all preceding courses, not a VRAM counter.

[Ground](ground.md) · [Sky and textures](textures.md) · [Scenery](scenery.md) · [HX binding](hx-materials.md)

For a chronological plot, redirect a benchmark to JSON, then run `python3 tools/frame_times.py < run.json > times.svg`. The graph accepts either one course or the all-track array. Frame numbers start at 1. `gpu_ms` and `gpu_pass_ms` are reported when the result arrives. The chart uses `gpu_source_frame` to put each delayed measurement on the submission it timed. Older reports without that field are plotted in arrival order. A gap means no reading, not zero time.

For a single `--view-course` run, `--benchmark N` accepts up to 36,000 frames (six minutes at one recording tick per frame). The all-track limit stays at 6,000 per course. Use the recording's sample count to avoid measuring repeated frames at the end.

In the launcher's **3D settings** or **Options → Graphics → Display and effects**, set **Frame limit** to 40 FPS to save power on a handheld, or 60 FPS for a smoother ride. The display default adds no cap. From the command line use `--frame-limit 40` (30–1000 FPS, or 0 for the display default). The limit applies to visible rides, 3D previews and windowed benchmarks. It doesn't change the 100 Hz race clock, the speed of a recording, or the frame rate of exported video. A cap is a ceiling, not a guarantee that the hardware can sustain it.

Benchmarks normally use a hidden window without requesting VSync. Add `--benchmark-window` to a single-course benchmark to show the replay and request VSync. The window doesn't request keyboard focus. Closing it interrupts the run. Don’t combine it with `--headless`, `--paused`, a frame capture or video export.

A windowed run reports the SDL `video_driver`, the final display’s nominal `display_refresh_hz` if known, and `presentation_interval_ms`. The first interval is `null`; each later value measures elapsed time between returns from presenting consecutive frames, including preparation and event handling. These are application timings, not evidence that the monitor displayed every frame. The replay still advances one recording tick per submission.

Add `--profile-frames` to a single-course benchmark to get `frame_profile`, in submission order. Each entry gives the recording sample, CPU stage times, visibility, draw and triangle counts, cumulative uploads and builds, and available memory readings. Difference consecutive counters to isolate a spike; the first includes loading. Reading memory after submission is outside the CPU timer but may change how far the GPU gets before the next frame. Compare timings with the option off.

- `frame_ms` runs from frame acquisition through submission and presentation. `mean_cpu_ms` splits that interval into passes and lists earlier `prepare` work separately. Deferred rendering, waits and queue flushes can fall in a later pass. These are CPU wall times, not per-pass GPU durations.
- In an OpenGL benchmark, if four frames of timer results are still outstanding, the next frame waits for the oldest result before reusing its slot. That wait counts toward frame acquisition. Ordinary play does not wait for timing queries. Up to four measurements may still be pending when a run ends.
- `gpu_pass_ms` lines up with the delayed readings in `gpu_ms`. Each available entry adds up draw batches for `shadow`, `scene` and `sprites` separately, in milliseconds. Zero means the measured frame spent no measurable time in that category. A missing measurement is `null`, including when a frame exceeds the pass query capacity. These intervals need not add up to the whole frame: clears, transfers, resolves and presentation are not separate draw batches.
- `last_frame_draws` separates scene, shadow and sprite draws. It sums to `draw_calls`; visibility and triangle counts describe the last frame, not the whole benchmark. `triangles` leaves out the airborne snow, whose visible grains and clumps only the graphics card counts; `powder_triangles` reports them.
- `camera_eye` is the final camera position in world coordinates, not the rider’s `display_position`. `camera_forward`, `camera_right` and `camera_up` are the three world-space directions used for the picture, including bank. Each is an `[x, y, z]` array. Compare those values, the field of view and the framebuffer dimensions before attributing a picture difference to textures.
- `uploads` totals texture and mesh creations and uploaded bytes, including updates and CPU-generated mips. Powder updates count the rows transferred, including the area cleared when the cloud moves or shrinks. These are not live allocations. `builds` counts OpenGL shader compilation and program linking or Vulkan shader module and graphics pipeline creation. Vulkan cache hits count application pipeline lookups, not driver hits.
- `process_rss_kib` is current process RSS. On Vulkan, `device_heap_usage_bytes` and `device_heap_budget_bytes` report the driver's estimated usage and current budget across device-local heaps. They can include shared memory. The budget may change during a run and is not the card's installed VRAM. Both fields are omitted when unavailable.

In a four-frame Village Easy landing with fine powder and wind, updating the affected cloud rows reduced total texture transfers from 63,659,716 to 48,152,836 bytes. The last picture on each software renderer matched its own full-upload reference exactly. A seven-frame moving wake saved only 3.4% because it occupied more of the volume. These are transfer measurements, not hardware frame rates.

### Software comparison
 
With Xvfb, Mesa llvmpipe and lavapipe, jq and ImageMagick installed, run the comparison below. If `ffmpeg` is available, it also compares a decoded movie frame with a direct seek on each backend.
 
```sh
tests/mesa-display.sh tests/compare-renderers.sh build/boarderzone-native "$GAME"
```
 
Set `LVP_ICD` to the lavapipe JSON manifest if it is not `/usr/share/vulkan/icd.d/lvp_icd.json`. This checks direct seeking against successive samples on each backend and compares the camera and final pictures between backends. It does not compare against the Windows game. The test starts its own display, uses dummy audio and removes its temporary captures.

The original Software2 driver is a different reference. It selects one mip level for the triangle using the largest texture slope, then chooses point or filtered texels from the draw state. Native Classic follows the original hardware sampler. A screenshot alone does not identify the software draw state or internal resolution. In particular, the word “finish” and the line on the course map are part of the same texture. Disabling mipmaps can sharpen the letters while making the line too harsh.

To keep local captures of every installed course and authored weather, choose new output directories:

```sh
tests/mesa-display.sh tests/course-matrix.sh build/boarderzone-native "$GAME" opengl gl-scenes classic
tests/mesa-display.sh tests/course-matrix.sh build/boarderzone-native "$GAME" vulkan vk-scenes classic
python3 tools/compare_frames.py gl-scenes vk-scenes scene-diff
```

Inspect each `report.json`, then open `scene-diff/index.html` for the pairs and white changed-pixel masks. `metrics.json` records counts. The comparison is exact by default; different renderers can legitimately differ. Use `--max-changed-pixels N` for an explicit allowance per image. Missing, extra or differently sized frames still fail. You can also supply matching trees of privately captured menu, rider, HUD or original-game PNGs. Match camera, frame, settings, dimensions and edition yourself. Keep all images and reports private.

The comparison requests all four ray effects on OpenGL and checks their raster fallbacks. On a lavapipe build with ray-query support, set `BOARDERZONE_TEST_RAY_QUERIES=1` to require active Vulkan ray effects and compare sampling budgets and camera cuts.
 
## Original game menus

When you start a solo event, the menu shows the course and event names over the installed loading picture until the race returns control. A course can replace any of `Load0.tga` through `Load11.tga` in its content folder. Tiles run left to right across three rows of four. Missing tiles use `Data/General/Loading` individually.
 
Choose **Tools → Original game menus** or pass `--menu`. Use the mouse or arrow keys and Enter, Ctrl or Space. The forward arrow is selected by default on setup pages. Outside text entry, Esc or Backspace goes back. At the main menu, Quit or Esc asks for confirmation. Choose No or press Esc to stay. Arcade Race, Time Attack, Halfpipe, Big Air and Practice follow the installed page sequences. The board page offers only unlocked equipment. Time Attack has five independent ghost checkboxes and a separate guide. Click the checkbox, not the record date, to select a ghost. Results are stored outside the installation; overlays disable local records.

In Arcade, select the name field and type up to nine characters. Backspace erases a character. Arrow keys or the D-pad move focus away; Enter and Esc do not close the field. Choose the forward arrow to continue. Edits are remembered even if you back out of setup. Clearing the field sets the race name to “Your Name”.

**Player names with a gamepad.** Focus the name and press **X** to open the on-screen keyboard. Move with the D-pad or left stick. **A** enters the selected character, **X** switches case and **Y** erases one character. The left shoulder clears the draft. Choose **Done** or press the right shoulder to apply the name without advancing to the next page. **B** discards the draft. The original menus allow nine characters, including Å, Ä and Ö.

Setup remembers individual selections even if you go Back. Practice changes the weather without replacing the downhill course. Time Attack keeps checked ghost slots and the Guide across tracks. A missing recording is skipped for that start, not unchecked. If you save a ghost in a previously empty checked slot, a restart can now use it.

Pressing a main-menu button lowers it and its label. Drag away to cancel, or move back over the same button before releasing to activate it. In the track selector, either the track button or its plate is clickable, but the gap between them is not.

Championship and Exhibition use the installed player pages. Exhibition offers Pipe and Air before selecting a player. Click a name or use the arrows to change players and see the next track, club and points. **Create Player** accepts up to nine characters. A blank name or a name already used by another player or opponent disables **OK**. Backing out before confirmation creates no profile, but keeps your rider, board and stance choices for solo events. **OK** opens the current club with its standings table. Your row is highlighted. Use the mouse wheel or Page Up and Page Down to scroll a long table. **Change Board** commits the chosen board and stance when you use the forward arrow or Esc. The downhill qualification menu remembers the last method you chose, including **Skip**, across players and launches. Going back without choosing leaves it unchanged. Without a saved choice it uses the installation’s preferred method, or Half Pipe if none matches. **Practice** does not award points. **Exhibition** starts the selected trick event. For folder management or a Windows export, use **Tools → Championship (test)** in the launcher.

The player chooser remembers your selection until you close the game menus, including when you switch between Championship and Exhibition. If that profile is gone, it selects the first available player. A Windows slot and a native copy with the same name are separate choices.

On the club page, choose **Load / Save / Quit** or press Esc. **Save** asks for confirmation and keeps Disk Operations open. **Load** returns to the player chooser after confirmation. **Quit** asks before returning to the main menu. Choose **Continue** to get back to the club.

After an **Exhibition** finish, the replay shows your score against the other club riders, without Arcade’s separate personal score message. **Next Event** awards points in that order and returns to the club standings. Choose **Exhibition** there to ride again. After the third event, confirm the ceremony first.

**Quit Exhibition** asks for confirmation. **No** leaves the results menu open. **Yes** ends the event and returns to the main menu after any ceremony. Quitting practice returns to the club without consuming an event.

Opening the replay menu hides the standings but leaves the initial messages on screen. Closing the menu restores the standings unless you hid them with Space. After Space hides the messages, showing the standings again does not bring those messages back.

At the end of a Championship or Exhibition series, the ceremony shows the final standings. Choose **OK** to save the last event and any new club or equipment unlocks. Esc leaves the ceremony open. Closing it without confirming keeps the previous save, so you’ll need to ride the last event again. Headless runs and frame captures have no confirmation step.

**Network Race** uses the installed server and game lists, name, character, board, host track and waiting-room pages. The host opens the listener after choosing the course. In the waiting room, Back lets the host change course without disconnecting. Stop on the course page closes the room. Use **Connection settings** for IP addresses, ports and privacy. **Ready** and **Search LAN** are native actions. Back from total results reviews rounds, most recent first. The launcher still offers a tabbed lobby; `--network-menu=join` opens its Join tab directly. `--menu --headless --dump-frame NEW.png` captures the main page without starting audio.

**Hall of Fame** lists times for Easy, Medium and Hard and scores for Pipe and Air in each environment, even before the harder tracks unlock. It shares the venue with Arcade but remembers its own track. Choose a venue, then the forward arrow. Back from results returns to track selection; forward returns to the main menu. The Credits button reads the installed credits. Use Up/Down to scroll a long list manually.

**Options → Graphics → Display and effects** shares display settings with the launcher's **3D settings**. If you change a different effect in each window, saving or returning to the launcher keeps both changes. The event still selects its own weather. **Sound** sets effects and voices together, and music separately, in five steps from Off to Max.

Open **Controls** from launcher Home, **Options → Controls** in the original menus, or `--controls`. The same settings apply to Classic and Enhanced. Press a different device to preview it, then release on it to confirm. Moving off the button restores the old choice.

- **Auto** lets you ride with the keyboard or a gamepad mapped for both axes, Jump and Cant. The D-pad can supply either axis. Move the left stick past 20% on either axis, press the D-pad, Jump or Cant to take control. Held riding keys take priority. A centered stick does not cancel keyboard input.
- **Joystick** prefers a gamepad with those controls, even when connected during the ride. If none is available, sticks with missing or incomplete mappings can use the first two physical axes for steering, tuck and braking, and buttons 1 and 2 for Jump and Cant. Only **Joystick** enables unmapped menu input: the first two axes or first hat move the selection, button 1 accepts and button 2 goes back. Release the buttons and center the stick after a selection. In replay button 1 toggles results and button 2 opens the menu. While riding, use Esc or Backspace to pause. Unmapped sticks do not vibrate.
- **Keyboard** and **Mouse** keep the selected riding controls even when a controller is connected.

To rebind keys choose **Configure Keyboard**, press a row, then press a key. While assigning a key, Esc cancels that assignment and Backspace binds Backspace. Both keep the row selected. Press Esc again to leave the page. **Restore defaults** asks before resetting all eight keys and leaves the selected device alone.
 
**Menu button** opens the in-game menu while riding. Esc always works. If you assign the same key to a riding action and Menu, the riding action wins. Both default to Ctrl for Jump and Menu, so use Esc until you change one. Mouse riding uses the mouse for Jump and still accepts the Menu key. Replay and menu navigation keep their own shortcuts.
 
Saving keyboard changes and honoring the Menu key during a ride are native extensions. In a US Windows Time Attack, assigning M to Menu left Esc as the working shortcut. After relaunch the original kept the device but restored the default keys. Native bindings can also distinguish left and right modifiers.

Number pad keys keep their physical bindings with Num Lock off. For example, assigning Jump to keypad 1 does not also bind the separate End key.

Release a held controller button or return the stick to center before using it on a newly opened menu. One press cannot open a confirmation and accept it. Losing focus during a ride stops controller vibration and neutralizes its input. Unplugging a controller discards its pending button presses. If no suitable replacement is connected, control returns to the keyboard.

With Auto or Joystick selected, a vibration-capable gamepad receives a short pulse at ride start, restart and entry into replay. Rewinding the replay does not repeat the pulse. This is motor vibration, not the original joystick’s directional centering force.

The native app remembers both the device and the eight keyboard rows across launches. It reads the installed `Saved_Data/Control_Config.txt` for the initial device and uses Auto if the file is absent. It never writes there. Set `BZ_CONTROL_DEVICE=Auto`, `Keyboard`, `Joystick` or `Mouse` for a single session. `BZ_JOYSTICK=1` also selects Joystick. Likewise, `BZ_KEYBOARD` overrides the key table for one session, for example `CONTROL,SHIFT,ALT,A,D,W,S,CONTROL` in menu order.
 
The original 1024×768 coordinate space is scaled uniformly and centered. Drawing and hit testing share the same transform. The viewer uses the supplied HX button planes and material bindings, `Frnk` glyph images and widths, localized labels, `MainMenu_Black.vue` translations, page durations and AU cues. Typography, draw order, focus and transition timing still need comparison with the original.

Main, rider and board pages share `snow.hms`. Sound and keyboard settings keep that background. Without the snow movie, the native menus use the installed ink artwork instead of playing “Animation not found” behind the controls. Club ceremonies use `pokaal.hms`, `silver.hms` and `gold.hms` for the completed club, not the player's position. They still use `error.hms` if the snow movie is missing. A missing individual trophy on a full installation is an error. **Reduce menu motion** freezes playback; a still capture shows the first picture rather than the initial empty surface. See [movie evidence](media.md#menu-movies).
 
The board selector shows just the selected board, even after unlocking more. The original hides the other meshes (`Main_Menu.dll` `10010f9d–10010fec`, `sr.dll` `1005769f–10057766`) and snaps the ring to its target (`10010820`). **Options → Graphics → Accessibility** changes the initial game menu size, focus outline and motion independently of the course graphics preset. Manual window resizing keeps the original aspect ratio and mouse mapping.

The selector uses `menu_board_cnf.txt`, not the board’s race handling. Sidecut radius, friction and flexibility bars start at 1, 2 and 3 respectively when unspecified. Preview scale is fixed at 0.013 per axis, replacing the triangle scale. The ring has radius 2, center Z 2.5 and tilt 0.4 radians regardless of the saved page values (`100347a7–1003480b`, `1002a511–1002a54f`). These overrides do not affect [the board on the slope](poses.md#board-files).

## HX mesh preview

Open a SurRender `.HX` file from your own installation. This is a geometry inspection tool, not a playable scene. **Actual game rendering and visual parity with the Windows game are unverified.**

```text
build/boarderzone-native --preview FILE [--renderer=software] [--dump-frame FILE.bmp]
```

For example, from the build tree's parent directory:

```sh
build/boarderzone-native --preview "$GAME/Data/Objects/zeppelin/zeppelin.HX"
```

Set `GAME` to your installation directory. The preview rotates automatically. Drag with the left mouse button to turn the model and stop the spin, scroll to zoom, press **Space** to pause or resume, **R** to reset, and **Esc** to close. Resizing keeps the same scale on both axes, including on ultrawide and portrait displays.

## Capturing a frame

`--dump-frame` writes the starting view as a BMP and exits without opening a visible window. Use a **new** output filename; the viewer does not overwrite existing files. To capture on a machine without a display or GPU:

```sh
SDL_VIDEODRIVER=dummy build/boarderzone-native \
  --preview "$GAME/Data/Objects/zeppelin/zeppelin.HX" \
  --renderer=software --dump-frame zeppelin.bmp
```

Omit `--renderer` for automatic SDL driver selection. `--renderer=opengl`, `--renderer=vulkan` and `--renderer=software` select an SDL presentation driver explicitly; availability depends on the SDL build and video environment. A requested driver that cannot start produces an error.

## What the picture means

The viewer fits all triangle meshes together using raw HX positions and an orthographic camera. It draws both sides of each face, using a CPU depth buffer, flat lighting and diagnostic colors. SDL displays the resulting image; selecting OpenGL or Vulkan does not change how the triangles are drawn. Captures read the SDL renderer output before presentation.

The viewer does not apply object transforms, materials, textures, animation or the original camera. Parts may overlap or appear in the wrong orientation. The preview cannot establish original scene placement, shading or gameplay behavior. A file with no triangle geometry to fit is reported as an error.
