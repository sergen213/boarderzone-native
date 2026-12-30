# Inspecting rider poses

`--pose PLAYER_CONFIG SKL_FILE SECONDS` reads the installed game, without running its code or opening a window. Both paths are relative to the game directory. For example:

```sh
boarderzone-native --game-dir "$GAME" --pose data/characters/vincent/plrcnf.txt data/characters/bone_player_2/turn_base.skl 0 > bind.json
boarderzone-native --game-dir "$GAME" --pose data/characters/vincent/plrcnf.txt data/characters/bone_player_2/indy.skl 0.38 > indy.json
boarderzone-native --game-dir "$GAME" --pose data/characters/akiko/plrcnf.txt data/characters/bone_player_1/turn_base.skl 0 > akiko.json
```

The JSON contains the sampled interval (`first_key` is zero-based), local and accumulated bone transforms, each configured LOD's vertex positions and bounds, and the board's helper points, orientation and origin. Positions are XYZ in the **authored skeleton axes**, with the player's `uniform_scale` already applied. `global` means relative to the skeleton scene, not to a course. Quaternions are `[w,x,y,z]`. LOD positions are in SKN vertex-index order, not a triangle list.

## Viewing a rider and board

`--view-rider PLAYER_CONFIG SKL_FILE BOARD_CONFIG` opens a model viewer, not a race. Supply three game-relative paths. For a still image at a specific time:

```sh
boarderzone-native --game-dir "$GAME" --view-rider data/characters/vincent/plrcnf.txt data/characters/bone_player_2/indy.skl data/boards/board_1/boardcnf.txt --seconds 0.38 --paused --dump-frame indy.png
```

The viewer uses the same bone, skin and attachment calculations as `--pose`. It displays the highest-detail skin only. The configured `skin_mesh_name_lod0` selects the HX faces and UVs; `skin_name_lod0` independently selects SKN positions. Single-detail characters use the corresponding unsuffixed names. A vertex count mismatch is an error. The body does **not** receive the HX bind transform a second time. The viewer converts authored `(x,y,z)` to `(x,-z,y)` after posing, with up along negative Y. It retains authored root movement rather than re-centering the character at each frame.

The board comes from `boardcnf.txt` → `tri_file` and `mat_file`, not from the menu model. For example, `Board_1` uses `rossignol_stylus162_lod0`. `Supreme_Game.dll` reads the board angles and vertical offset near `0x1007ba2a`. The loader at `0x1007bbb0` gets the mesh bounds, adds the negative box midpoint and `y_offset` to its vertices, applies a `Rot_ZYX` matrix, then scales along the rotated board axes (`0x1007be55`, `0x1007be65`, `0x1007be8d`). Its caller at `0x10085fbf` multiplies `uniform_scale` by each component of `board_scale`. The viewer places the result at the reported attachment, without scaling the attachment translation. The disc boards specify only Y rotation (`-1.570796` radians), with zero `y_offset`; mixed-axis rotations on custom boards have not been compared to the original.

### Board files

Both the simulation and the viewer open `mat_file` before `tri_file`. Missing paths use the original `not_defined` name, not another board’s resources. The first visual mesh specified in slots `hx_mesh_name_lod0` through `hx_mesh_name_lod7` supplies both the board and its lighting slot. Omitted slots and `not_defined` are skipped. A broken mesh name is an error, and the space model is not a visual substitute.

The triangle scale defaults to 0.01 on every axis. Race angles and `y_offset` start at zero. On a fresh rider `uniform_scale` starts at 0.01, `board_offset` at zero, `board_scale` at one per axis and `shadow_file` at `testdata/bone_shadow_points`. The shadow loader stops at the first absent `_lodN.txt`. These are initial values, not the overrides in the supplied files.

The viewer follows the original [HX material list rules](hx-materials.md). All 13 boards use the installed `testdata/Envi_soft.tga` for reflections. The highlight moves with the view and board normals in the selector, model viewer and course. Ghost opacity affects the base image, not the reflection. Lighting and material coefficients still need a matched Windows comparison. There is no game-state blending, board flex, terrain alignment or trick timing in this view.

The deck's working half-width and half-length are the **positive X and Z maxima after rotation and scale**, not half the range (`1007bea1–1007bf77`). This matters for asymmetric models. The same corners govern tracks, spray and shadows. The width also adjusts foot height; it does not resize the fixed terrain probes or collision hull.

Choosing Goofy turns the local board graphic half a turn about its own Y axis when the ride starts (`10083977`, `100887b0`). The graphic keeps that orientation through tricks, recovery and in-memory playback. Network players, computer opponents and newly loaded DATs do not get this extra turn. The [animation flip](replay-animation.md#on-course-placement) still applies to every rider. A saved DAT contains the flip for each pose, not the initial deck choice.

## On-course detail

Races and recordings select the body mesh independently from the board and [projected shadows](rendering.md#rider-shadows). For each `skin` slot, `skin_mesh_name_lodN` selects HX faces and `skin_name_lodN` selects SKN weights. `mesh_file_lodN` and `skin_file_lodN` override the base files **as a pair**. Karl, Keith, Mike and their alternate outfits use Vincent's `gen_lods.skn` for the two most distant levels, not Vincent's mesh or clothing.

The switch distance is the projected pixel scale times the scaled bind-mesh sphere radius, divided by `visible_pixel_radius_lodN`, minus one. The original 4:3 pixel scale equals the screen width. Wider views retain vertical scale. The nearest covering threshold wins, including equality; ties keep file order. Beyond the last distance the body disappears, not the board. Distance uses the observer and the destination record of the [display pair](replay-animation.md#native-sampling), not the blended position (`Supreme_Game.dll` `1008d084–1008d174`, `1008de5e–1008deb6`; `HMG_3DE.dll` `1001aa10–1001aaca`). Capture reports count bodies by authored slot in `rider_skin_lods`. `riders_submitted` includes boards without a body.

## Recorded clip blends
 
Both `--pose` and `--view-rider` also accept the game-relative path to an original v5 `.dat` in place of a `.skl`. For example:
 
```sh
build/boarderzone-native --game-dir "$GAME" --view-rider data/characters/vincent/plrcnf.txt \
  data/levels/alpine/halfpipe/easy/replays/guide.dat data/boards/board_1/boardcnf.txt \
  --seconds 13.96 --paused
```
 
On **Tracks**, choose a guide or replay and scrub to a sample. On **Characters**, choose the **Replay blend** at the top of the animation list, a rider and a board. Click **View animation**, then Space to play or Left/Right to step by 10 ms. Drag to orbit and scroll to zoom.
 
Each tick resolves only the active [recorded leaves](replay-animation.md) by handle on the selected rig. Each phase selects a time within its own clip. Pairwise local rotations and translations are blended before composing parent transforms. For recorded riders the signed leg adjustments bend both legs and realign the feet before evaluating skin weights and board helpers. The animation and course viewers blend adjacent evaluated poses at fractional ticks; `--pose` instead reports the discrete `sample`, `recorded_animation` and `leg_correction` status at or before the requested time. The standalone view applies the recorded stance reversal to the rider and board in place. Only [course playback](rendering.md) adds the world transform. Neither view reproduces the runtime key optimization or verifies scoring or landings.
 
## What determines the pose

In `sequence_data`, each `seq` row keeps the previous row’s `filename` and `break_point` unless replaced. The first break point starts at zero. Even a non-trick row can change the next grab’s hold phase. Handles are case-sensitive and must be unique. A rig can omit unused tricks; selecting an absent clip reports its handle. This applies to blended poses, not the explicit SKL file viewer.

- `Data/Characters/player_types.txt` links the player, mesh and bone configs. `bone_config.def_skl` supplies parents. The requested sequence supplies local keys **by bone name**, not by record order. The imported disc has 60 clips in `Bone_Player_1` and 85 in `Bone_Player_2`; each family has the same 34 bone names as its own default skeleton. One family-1 clip has a different order. Choosing a file is explicit: matching names do not establish that a clip belongs to a particular rider's move set.
- Times are seconds, clamped to `[0, declared duration]`. Keys carry their own times. In particular `Bone_Player_1/spin_blah1.skl` has a duration shorter than the final key time. No playback rate, looping or trick-state timing is inferred. `HMG_BNI.dll` sequence import at `0x10001120`, `Get_Frame_Time` at `0x10002e40` and frame update at `0x100033e0` show Euler ZYX composition (`Rz Ry Rx` on column vectors), sign-corrected normalized linear quaternion interpolation, linear translations and parent-first composition. This diagnostic keeps the root translation.
- A SKN contribution is `weight * (bone_rotation * stored_offset + bone_position)`. The offset is already in bone space. Sum contributions before applying the uniform scale. Unused bone table names need not exist in the rig; a missing bone actually used by a record is an error. A LOD may override the SKN file. A missing named skin is not replaced with another mesh (notably the disc's `Ghost_1` config points to an absent `p_bear.skn`).
- In `Supreme_Game.dll`, `0x1008c3e0` resolves the three attachment handles. `0x1007c6d0` scales helper offsets; `0x1007cc80` scales bone translations and accumulates weighted positions. `0x1008e240` forms the board basis from left foot `L`, right foot `R` and `point_board_triangle` `T`. With direction reversal off: `Z = normalize(L - R)`, `Y = normalize((R - T) × Z)`, `X = Y × Z`. The reported columns are `[X,Y,Z]`; the origin is `(L + R)/2 + [X Y Z] * board_offset`. `board_scale` is reported separately, not folded into the axes. The triangle helper is a weighted point, not three vertices: in `helpskin_2.skn` it combines the left foot and left toe.

For live and recorded riders the local root key still has its authored translation, but the accumulated root has zero offset. G `1008d39c` passes true to the frame constructor; BNI `1000341d` suppresses that offset without discarding rotation. Raw SKL inspection keeps the translation.

For recorded and live blends, G `1007d403–1007d41e` reduces each bone separately before rotating the retained root keys. BNI `100026c0` uses a signed quaternion dot threshold of `0.99996` and a translation tolerance of `0.05`. The retained times are shared by rotation and position within one bone, not across bones. BNI `1000341d` suppresses global root translation but keeps its rotation. A raw SKL inspection deliberately shows the authored keys instead.

For a local rider G `1008d9b9` and `1008eb70` refresh the uncorrected skeleton every fourth update. The three helper points are transformed into world space **before** constructing the physics board axes each tick. The corrected pose never supplies the next physics transform.

G `1008d6ad` primes both legs on startup and recovery. The countdown holds the rider 3.5 cm above the physics origin. The first movement keeps that correction; the second updates it. Foot contacts then update every other tick (`1008e5d0`). The game stores the height after the common leg lift **before** subtracting the fall lift (`1008e9b9`, `1008dad7`). The ride report gives the physical `position`, the recorded `display_position` and their signed Y difference `display_shift`.

For a live rider or computer opponent, the visible model uses the previous captured position and leg corrections with the newest animation, stance and orientation. The first capture supplies both. Map markers follow the visible riders, but the map arrows use the published velocity. `display_position` in a ride report is the latest capture, not the earlier position used to draw the model. Neither the camera nor the recording is delayed by a frame.

### Board clearance

The collision spline and the triangles drawn near the rider are different surfaces. In the US Village Ramp night drift observation, control reversed at frame 2,562 and the display flip followed at 2,612. At frame 2,573 the latest movement sample still had the preceding update's 114.21 mm lift. Its deck origin cleared the near mesh by 48.65 mm. All 40 vertices cleared the spline by at least 5.06 mm, but eight intersected the triangles by up to 15.06 mm. At the next movement sample all cleared the triangles by at least 3.07 mm.

The displayed pose is different. Reconstructing the vertices submitted for frame 2,573 put ten below the near mesh. Enabling board clearance raised the deck and rider together by 22.28 mm, leaving less than 0.001 mm of numerical overlap. This is a display correction, not a change to the collision surface or independent foot placement.

At a recovery, neighboring positions can be tens of metres apart. In one US Alpine Air replay the rider reset across 42.56 m. The board passed more than a metre below the reconstructed surface using either the original game's submitted transforms or the native ones. This is a transition between positions, not a continuous ride through the terrain. Across 24 matched frames from grab to recovery the submitted board origins differed by at most 0.035 mm when both used the original recording. An independently generated recording gave slightly different leg adjustments at two of those frames.

The three physical probes are not deck vertices. Matching their heights does not establish visual clearance, and the measured intersection alone does not justify adding a lift to the rider. These measurements use the native near mesh, not a recovered Windows camera or terrain detail selection.

### Ground vibration

On the ground, both legs receive the same additional motion (`1008e9d0`). Speed sets the frequency; speed and acceleration scale the amplitude. A fall or loss of contact pauses the cycle. Recovery starts a new, initially quiet cycle. This affects displayed joints and saved DAT poses, not the rider's height or the contact probes. DAT playback uses its stored corrections without adding vibration again.

`Data/Characters/plrgencnf.txt` controls the effect with `tremor_max_amplitude`, `tremor_min_amplitude`, `tremor_relative_freq`, `tremor_damp_start_speed`, `tremor_damp_end_speed`, `tremor_damp_start_acc`, `tremor_damp_end_acc` and `tremor_damp_rel_min_acc`. Either pair of endpoints can descend, but they must differ. Use zero maximum amplitude to mute the motion without changing the next random draw.

## Independent data checks

For Vincent at `turn_base.skl` time zero, direct measurements using axis-by-axis rotations on the imported disc data give these approximate values (allow 0.00001 after scaling):

| Field | Expected |
| --- | --- |
| `bone_count`, `keys_per_bone` | 34, 2 |
| `lods[0].vertices`, `lods[0].influences` | 600, 1165 |
| `lods[0].positions[0]` | `[-0.104486, 0.164304, 1.458833]` |
| `lods[0].bounds.min` | `[-0.460921, -0.181457, -0.001493]` |
| `lods[0].bounds.max` | `[0.430608, 0.184783, 1.803723]` |
| `board.origin` | `[-0.002505, -0.003632, 0.025024]` |

A second check compares the *unweighted* positions obtained from each influence against the first influence of that vertex. At the first default key, the maximum distance over Karl's 240 multi-influence LOD0 vertices was 0.00019 **unscaled** units, versus 48.92 with the opposite rotation order. Akiko's 320 gave 0.00088 versus 51.81. Vincent's maximum was 2.55 versus 64.29; do not assume every exported bind is exact or force the offsets to agree.

These are data checks and static code observations, not a comparison with rendered Windows frames. `--pose` samples the supplied keys directly. It does not apply game-side key reduction, model-axis conversion, state blending, root suppression, stance changes, terrain placement or board mesh deformation. It cannot establish what time the running game selects for a move. Secondary reference: [Absolute Supreme animation research, sections 1–2](https://github.com/wdcossey/absolute-supreme/blob/1d37b05d0996ffbb43c306a6d7ced4fba7bc88b6/docs/research/formats-animation.md).
