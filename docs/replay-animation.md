# Rider animation in v5 replays

A record describes **a blend of two pairs of sampled clips**, not a move number and elapsed seconds. The four clip phases are independent. `--replay-pose FILE INDEX` reports this recorded recipe for one zero-based sample, including the signed `cant_angle` and the `no_contact` flag. It does not choose a rider, interpolate between samples or return rendered vertices. See [replay layout and cadence](physics.md) and [single-clip poses](poses.md).

## Record and decoder

Pass `decode_replay_animation` exactly one declared 109-byte sample, excluding the surplus slot at the end of the file. `describe_replay_animation` reports `pose.first` and `pose.second`, each containing `first` and `second` clips. At every node, `second_weight` is the weight **toward the second child**. A clip has an integer `index`, a configuration `handle` and a normalized `phase`. `ReplayClip::seconds` takes the selected sequence's duration in seconds.

Offsets here are decimal bytes from the start of a sample. Words and IEEE binary32 values are little-endian, often unaligned.

| Bytes | Meaning |
| --- | --- |
| 0, 4 | Pair A: two 32-bit clip IDs |
| 8, 12 | A's two phases, in ID order |
| 16 | A's second weight |
| 20, 24 | Pair B: two 32-bit clip IDs |
| 28, 32 | B's two phases, in ID order |
| 36 | B's second weight |
| 40 | Weight toward B, after both pair blends |
| 44–91 | Position and orientation, not clip parameters |
| 92, 96 | Signed floats for left and right leg adjustments, respectively, before scale conversion |
| 100 | One byte: flip output Z; **not** the flag at 108 |
| 101–103 | Not part of the flip. Can be nonzero even when 100 is zero. |
| 104–107 | Signed cant angle from the control state, outside the animation frame copy (G `10096ae7`, `10096cf0`, `10084bc3`) |
| 108 | Physics no-contact byte, not the pose flip |

The diagnostic accepts finite adjustments, IDs 0–43, phases and weights in `[0,1]` and flip 0 or 1. It validates even inactive clips so it can describe the complete tree. This is a reader policy based on the supplied files, not a claim that the game rejects every malformed record.

## How the game reads it

Evidence is static, not a running-game frame comparison. G denotes the Boarder Zone `Supreme_Game.dll` identified in [physics.md](physics.md); addresses are preferred hexadecimal VAs. Zword instruction windows in G were checked against the local PE imports and constants. The supplied disc setup DLL (SHA-256 `3ad6128dcf8f258d0ebc1ba4e1579b8cb5c1cf4a217715756517cf986c44a6f3`) has identical bytes in the clip table, pair and outer evaluators, `10080290–1008040f` replay caller and `1008dcd0–1008e149` frame routine. BNI denotes the supplied `HMG_BNI.dll` (SHA-256 `85b2fbf5758a1fea36dfea1004d32df8ef96bece4f7c780a77081a7b93ae3821`, identical in both copies); its export addresses and machine instructions were read directly from the PE.

1. **No field remapping.** G `1009fbd2–1009fca5` reads `0x6d` bytes. `1009f560` copies 26 words of four bytes, then a word at `+0x68` and a byte at `+0x6c`. G `1009f2ce` and `1009f3de` address in-memory records by `112*i` and `112*(i+1)` and each copy only the first 104 bytes for posing.
2. **Clip selection.** G `10088a00–10088ae4` computes `10169f28 + 50*id` and calls the string table lookup at `1007d4d0`. This is a handle, **not** the ordinal of `seq` in `sequence_data`. For example ID 5 is `push`, whereas the sixth `seq` in `plrbnecnf_2.txt` is `landing`. Both `plrbnecnf_1.txt` and `plrbnecnf_2.txt` resolve all 44 handles to installed SKLs. Resolve by the selected player's bone configuration. The replay name is not a reliable rig selector.
3. **Time.** The first phase is passed unchanged at G `10088a2c–10088a36`, the second at `10088a63–10088a6d`. The mixed path uses the same operands at `10088a95–10088acd`. Import `10163150` is `Sequence::Get_Frame`, **not** `Get_Frame_Time`. BNI `10002e10` calls the exported `Sequence::Lenght` (original spelling, `10002e00`), multiplies that float by the phase at `10002e1b`, stores binary32, then calls `Get_Frame_Time` at `10002e27`. Thus time = phase × sequence duration. Do not use the replay tick, file key count, last key time or a trick's `break_point` as a substitute.
4. **Blend order.** G `10088a00` selects the first child at weight zero, the second at one, otherwise evaluates both and calls BNI `Interpolate` (`10163160` import, BNI `10003610`). G `10088af0–10088b8e` repeats the same operation on the two pair results at `+0` and `+0x14`, with weight at `+0x28`. Keep this nesting: the quaternion path checks the dot-product sign and normalizes each interpolated result. A flat weighted sum of four quaternions, or a blend of already skinned vertices, is not equivalent.

| IDs | Handles, in order |
| --- | --- |
| 0–4 | `canting_down0`, `canting_down0_tilt`, `canting_down1`, `canting_down1_tilt`, `canting_squat` |
| 5–10 | `push`, `b_flip_push`, `f_flip_push`, `bs_spin_push`, `fs_spin_push`, `ollie` |
| 11–16 | `landing`, `landing_left`, `landing_right`, `on_air`, `stance_simple`, `start_push` |
| 17–22 | `fall_roll`, `fall_roll_air`, `fall_ground_face`, `fall_ground_back`, `fall_falling_face`, `fall_falling_back` |
| 23–27 | `tumble_front`, `tumble_back`, `tumble_left`, `tumble_right`, `null_trick` |
| 28–43 | `trick0` through `trick15` |

## Temporal and model-space boundaries

The per-record recipe is not the whole display path. The following distinctions matter when comparing it with Windows:

- **Sequence preparation:** G `1007d3fd–1007d41e` calls `Import`, `Optimize` with float arguments `0x3f7ffd61` and `0x3d4ccccd`, then `Rotate`. Both `1008c329–1008c381` and `1008c8f6–1008c95f` construct the matrix using `M3x3_S_S_Rot_ZY` with arguments `+π/2, −π/2` in call order. A raw authored-space sample is not proof of the resulting pose.
- **Frame selection:** on the enabled path at G `100803aa–100803e4`, the second record is fetched first, but arguments to `1008dcd0` are `(current, next, fraction)`. G `1009ef00` returns the floating cursor at `+0x18` minus the integer index at `+0x10`. `1009eba9–1009ebbe` obtains that index using `FISTP` after subtracting `0.5f`. Rounding mode and end-of-replay handling matter; this alone does not prove a floor rule at every integer boundary.
- **Temporal blend:** when the gate at `1008dcd9` permits the update, `1008dcef–1008dddc` compares the two flip bytes. If they differ **or the fraction is exactly zero**, the direct path evaluates the **second** record (`ebp`), not the first (`ebx`). Otherwise both full trees are evaluated and `Interpolate` receives current, next and the fraction. Do not interpolate IDs or phases between records. This describes that call path, not an instruction to offset every file sample by one.
- **Legs and flip:** `1008dde1–1008de45` interpolates the two adjustments independently as `(1−fraction)*current + fraction*next`, then multiplies each by the reciprocal of the scale at `[[esi+0x170]+0x70]` (`uniform_scale` binding at `10090264–100902a8`). G `1007e550` sends the second adjustment to the first thigh/calf/foot chain and the first adjustment to the second. `1007da89–1007de86` and `1007dff7–1007e07c` map these to right then left by default. The foot-frame correction continues through `1007e7e7`. If the **next** flip byte is set, `1008de4a–1008de58` calls `Frame::Flip_Output_Z` (BNI `10003340`) after this correction. It is not a negative clip phase.

## Native sampling

`--replay-pose` stops at the decoded recipe. `--pose` evaluates a single record at or before the requested time and reports its index and recipe. Both diagnostics stay discrete.

Classic on-course playback selects a pair of declared records. It subtracts 0.5 from the single-precision cursor and rounds to the nearest even index on a tie. That rounding mode was observed in US gameplay, not directly in the replay handler. At ticks 0 and 1 the pair is 0/1, with weights 0 and 1. At tick 2 it becomes 2/3, with weight 0. The viewer holds the last declared pose if no successor exists. It never uses the surplus disk slot.

At a nonzero fraction with matching flip bytes the viewer evaluates each complete clip tree independently. It then linearly blends local translations and blends local quaternions with hemisphere correction and normalization. Parent composition, skinning and board placement from the foot helpers happen **after** this blend.

Across a flip, an intermediate pose uses the destination clip tree and stance but **still interpolates both leg corrections**. G `1008dcfe–1008dddc` selects the tree separately from the two adjustments at `1008dde1–1008de45`. This matters at 21 of 33 stance changes on the US recordings and 20 of 33 on the European recordings, including Forest Ramp guide samples 1663–1664. At zero fraction in Classic, the destination supplies the tree and flip while the current record supplies the leg adjustments and position. This is a display rule, not an offset to the saved recording. The model preview and discrete inspection still use the named record.

The [recorded rider](poses.md#recorded-clip-blends) resolves the six Bip01 thigh, calf and foot names. G `1007e090` limits reach to at least 25 skeleton units and leaves 10 units of extension margin, even for a zero offset. The native solver applies the right then left adjustment after composing the hierarchy. G `1007e430` rotates both foot frames using the arcsine of the ankle-span cross magnitude. The native version uses double-precision math, not original inverse-square-root approximations. It rejects partially bound legs and degenerate bend planes. This is not a terrain raycast. Original key optimization, sequence preparation and full pose agreement with Windows remain unverified.

### Ground contact and shadows

A new playback rider starts with a neutral pose and no recorded board placement. Original tracks and powder read the previous board before the next one is placed. The board moves at every update but the underlying foot and hand points normally refresh only once every four visible updates. The Guide and live comparison riders pause that refresh while outside the observer’s view. Returning to view does not skip ahead in the cycle.

The projected shadow uses the uncorrected points restored after drawing the rider, not the bent legs used for the visible deck. First person can still project a shadow with the body hidden. The recording viewer reconstructs the marker cycle from the requested tick rather than requiring the entire camera history.

### On-course placement

The course view reflects the rider when the stance changes. HMG_3DE `1001a652–1001a662` also reverses the triangle winding. `sr.dll` `10048ed4–10048eea` exchanges the first two corners of each triangle. Both corners retain their UVs, and the outward face stays on the outside after reflection.

The following addresses are from Zword instruction traces, not a claim of pixel parity. G `1008c329–1008c353` pushes the negative half-turn fraction first, then the positive one. The `M3x3_S_S_Rot_ZY` import resolves to `HMG_HTL_2.dll` `100063f0–10006446`: Rz(+π/2) Ry(−π/2) takes `(x,y,z)` to `(-y,-z,x)`. The viewer maps the evaluated skeleton into this basis for on-course use only.

BNI `10003340–100033b7` flips output component 2, including the translation. G `1008df03–1008df29` passes the position, orientation and flip flag into the board helper at `1008e240`. It conditionally reverses the foot axis at `1008e341–1008e397` before the cross products at `1008e3aa`, `1008e40f` and `1008e423`. Reflecting the rider alone would leave the board facing the wrong way. The board location and rotation calls at `1008df6e` and `1008dfb2` are separate from the body calls at `1008e028` and `1008e04c`.

Classic interpolates position and uses the selected destination orientation for **both** rider and board (G `1008df13` and `1008e038`), including when the pair has weight zero. `--smooth-rider` keeps the named pose and orientation at an exact sample. Between samples it blends orientations using the separate calculation at G `1009f0b5–1009f129`. `HMG_HTL_2.dll` `10007430` applies Gram–Schmidt to consecutive triples at byte offsets 0, 12 and 24. The native viewer uses this ordering with ordinary normalization rather than the original inverse-square-root helper. This presentation option does not change live simulation, the recorded poses or the camera.

## Checks against the supplied recordings

An independent little-endian scan counted only declared records, not the extra slot. The two directories each contain 61 replays; 57 files match byte-for-byte. Alpine Easy slots 2–4 and Forest Easy slot 4 differ. Counts below are **per installation**, not independent runs of the game. An active leaf is a `Get_Frame` input after the two exact endpoint branches within one record, before temporal interpolation.

| Data set | Records | 1 active leaf | 2 | 3 | 4 | Flip set | Flip transitions within files |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| Boarder Zone | 667,539 | 408,314 | 153,558 | 14,535 | 91,132 | 37,574 | 33 |
| Imported disc | 672,196 | 406,206 | 157,176 | 14,581 | 94,233 | 37,407 | 33 |

All four phases and three weights were finite and in `[0,1]`, all leg inputs finite, and all flip bytes 0 or 1. Both sets use 40 distinct IDs. IDs 37, 38, 39 and 41 are in the DLL and both configurations but absent from these recordings.

Reproducible zero-based examples, common to both installations:

- `Data/Levels/Alpine/Tracks/Easy/replays/Replay_0.dat`, **450**: A = `(0,2)`, B = `(1,3)`, all phases `0.5`, inner weights about `0.39` and outer weight about `0.48`. Both adjustments are about `0.003081498`. The four bytes at 100 are `00 70 3a 53`; flip is false.
- Same file, **800**: A selects `canting_squat` at phase `0.70000005`, B selects `on_air` at phase zero. Weight toward B is about `0.845`. Byte 108 is 1, but byte 100 is 0.
- `Data/Levels/Alpine/HALFPIPE/Easy/replays/guide.dat`, **1126 → 1127**: `stance_simple` at phase 1 gives way to the canting pairs, and the flip changes from 0 to 1. At **1396**, the only active ID is 35 (`trick7`), phase `0.5549997091`, flip set. The configured `indy.skl` durations are `1.0` and `0.7200000286` seconds in families 1 and 2. The same phase therefore requests `0.5549997091` and `0.3995998204` seconds, respectively. The file alone cannot choose between those times.
