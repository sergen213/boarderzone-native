# Course terrain: Village Easy and the other supplied maps

**Scope.** Static inspection of the supplied Boarder Zone RIP. Addresses below are preferred x86 virtual addresses in its `Supreme_Game.dll`, SHA-256 `aa8ad500f5eb12f3b1eeca33a6c103ddfe16cacf7ad4a64bba190312ec278c9e`. The formulas come from instruction and constant inspection with zword, cross-checked against local files. No game execution, rendered comparison, disc-version equivalence or bit-exact physics is implied. See [Track heightfields](heightfields.md) for the scope of the native control-grid reader.

## From a course to control points

Start at `Data/Levels/Village/Tracks/Easy/night/Level_Data.txt`. Follow `Ground_Mesh_Resource.ground_resource_file` to `Resource_Config.txt`, resolving paths **from the installation root**, case-insensitively. Keep object placement (`Object_Data.txt` in the course directory), lighting (`Level_Data.txt` in the variant directory) and terrain dependencies distinct. All 68 level files inspected (17 locations × day, cloudy, sunset, night) reference existing ground configurations. Ramp and halfpipe variants sit under `Easy/` but their ground resources are one directory higher. This inventory is not evidence of menu availability.

| Course | W × H controls | Spacing s | Nominal X × Z extent | Source |
|---|---:|---:|---:|---|
| Village Easy | 224 × 768 | 4 | 896 × 3072 | `village_easy.bin` |
| Village Medium | 352 × 704 | 4 | 1408 × 2816 | `village_medium.bin` |
| Village Hard | 160 × 544 | 4 | 640 × 2176 | `village_hard.bin` |
| Alpine Easy, Medium, Hard | 320 × 704 | 4 | 1280 × 2816 | Easy's `alpine_easy.bin`, delta and material map for all three |
| Forest Easy, Medium, Hard | 256 × 608 | 4 | 1024 × 2432 | Easy's `Forest_M.TGA` + `Forest_D.tga`; separate deltas and material maps |
| Alpine halfpipe | 256 × 192 | 1 | 256 × 192 | `halfpipe.bin` |
| Forest and Village halfpipes | 416 × 1056 | 0.5 | 208 × 528 | each area's `halfpipe.bin` |
| Alpine ramp | 256 × 352 | 2 | 512 × 704 | `alpine_kicker.bin` |
| Forest and Village ramps | 256 × 384 | 2 | 512 × 768 | each area's `Profile.bin` |
| Practice Easy | 320 × 768 | 2 | 640 × 1536 | `practice_easy.bin` |
| Special Easy | 256 × 608 | 4 | 1024 × 2432 | `Track00m.tga` + `Track00d.tga`; no `material_binary_map` |

`0x100b96b0` forms extents `W*s, H*s`, where `s = height_map_pixel_size`. These are not race boundaries. Both `binary_map_file` and `height_map_delta_file` have `u32le W, u32le H`, followed by exactly `W*H` IEEE-754 little-endian floats, X fastest. For column i and row j, read offset `8 + 4*(j*W+i)`. The binary base is multiplied by `binary_map_scale` (`0x100b986f–0x100b98c3`), then the raw delta is **subtracted** (`0x100bab1f–0x100bab2e`). World Y is `s*(base - delta)`. For Village Easy this simplifies to `raw - 4*delta`. Do not clamp delta to `height_map_delta_range`. Alpine's delta at (318,703), file offset 901120, is bytes `74 74 74 73` (about `1.94e31`); using whole-grid Y extrema for a camera or a bounding volume can fail badly.

If the binary base filename is empty, use two **different** samplers:

- Supplied images are monochrome triples in uncompressed 24-bit type-2 TGA, lower-left origin. Reverse rows to top-down and read the first byte of BGR (`0x101207ce`, `0x10120716`, `0x100bfbc1`). Ignore the footer.
- Profile: bilinear byte sample at `(i*profileW/W, j*profileH/H)`; at the last source pixel use the last pair with fraction 1, not wraparound (`0x100bfa00`, `0x10121130`). No half-texel shift. Forest profile 32 × 76; Special 15 × 60. Detail: direct byte at `(i,j)` from 256 × 608 (`0x100bfb30`).
- Map each intensity to `range.x + intensity*(range.y-range.x)/255` then add profile and detail. `0x10163e00` stores float `1/255`. Profile ranges start at 0 and end at −450 (Forest Easy), −500 (Forest Medium/Hard) or −250 (Special); detail ends at −25. Subtract delta and scale as above. Sharing the images does **not** give the same Forest surfaces.

## The controls are not mesh vertices

X is across the map; Z increases down the Village run. Y increases **downward**. `0x100cb640` constructs the surface normal with a −1 Y component before normalization and calls `0x100ca690` for derivatives. Keep original coordinates for object transforms and simulation. A Y-up renderer must transform normals, winding and cameras consistently, not just negate terrain heights.

`0x100c8e30–0x100c9067` evaluates a separable uniform cubic B-spline. `0x100cb819` calls it with coordinates converted by the reciprocal spacing and `0x100cb81e` multiplies the result by spacing. For a grid already stored in world Y, **do not multiply again**. Per axis, with `q = world/s`:

1. Use four control indices `floor(q)-2` through `floor(q)+1`. At integer ties, subtracting 2 and rounding after subtracting 0.5 can change the endpoint representation. For collision, placement and shadow generation the upper bound comparison is **unsigned**: both negative indices and indices past the grid select the last control. This holds for height, normal and combined queries in both releases (`100c8ea3`, `100ca706`, `100caa67`). Double-precision route analysis extends the nearest edge instead; tile indices clamp separately.
2. For `t = q-floor(q)` use weights `[(1-t)^3/6, 2/3-t²+t³/2, 1/6+(t+t²-t³)/2, t³/6]` in index order. Constants at `0x10163cdc`, `0x10163a68`, `0x1016b380`, `0x1016b384` are 2, 1/2, 2/3, 1/6.
3. Weight four X samples per row, then weight the four row results along Z. At integer q the effective center is control **q−1**, not q. `0x100cb6d0` is a separate, clamped single-control lookup; it does not describe the continuous surface.

The initial board probe and its normal-only reprojection can give slightly different slopes at the same position. The combined height and gradient query (`100ca9f0`) rounds the squared fraction before halving it for both axes. The gradient-only query (`100ca690`) halves the unrounded square. Averaging these normals or using one query for both steps changes board contact.

### Visible terrain rows

In isolated tests at x87 control word `027f`, the visible row sampler matched both original `Supreme_Game.dll` builds on all 3,918 written samples per edition, bit for bit for height and all three normal components. The cases include the two-unit rendering step on grids with spacing 2, 4 and 8. Another 14 requested slots per edition were untouched for unsupported strides. The original left-edge loop wrote 57 extra samples across the fixtures; the native sampler stops at the end of the destination. These are row comparisons, not a comparison of entire course images.

The visible surface and the contact surface use the same controls, but not always the same interpolation. In both editions `100c9070` separates edge queries from integer, half-cell and quarter-cell runs. The integer kernel uses three controls on each axis. At half phase the height weights are `(1, 23, 24, 0) / 48`, while the slope still uses the fourth control. A partial quarter-cell group starts at the quarter phase. These differences change the drawn slope without changing rider physics.

The native viewer shares samples across adjoining chunks and the borders used for snow lighting. Each span of at most 256 samples has its own world origin. The original cache can extend a row in a different order, so equal samples in isolation do not establish an identical mesh. Custom grids outside the supported row layout use the continuous surface query.

### Village Easy reference observations

Both height files are 688,136 bytes. SHA-256: `village_easy.bin` `fe55b3963423331081dc393248e4fd88d8689df23c6792edfec1b2ff1020b37d`; `height_delta.bin` `41219f9e42cd68d4a33367ad012cd3f278148986cfca2ef9c347376d69006ab6`.

- Control (182,55): raw −453.469879, delta 1.908020, world Y −461.101959. Control (112,384): world Y 124.729744. Continuous surface at world (448,1536): **120.00297**.
- `Object_Data.txt` has eight `Player_Start_Location` blocks. The first `loc` is (734.325, −460.014, 225.825); spline Y there is about −461.034. `Start_Point` is distinct at (729.527, −460.087, 231.772). `Finish_Point` is (430.776, 738.915, 2657.77), with spline Y 738.915. A `Streetlight_3` at (598.902, −54.1724, 1264) gives −54.17274.
- In an independent calculation, 271 of 1,090 simple `loc` records (name and opening brace followed by `loc` before any closing brace) matched the spline within 0.005 world units, versus 44 using bilinear sampling centered at `q−1`. Some placements differ by many units: never treat all stored Y values as grounded. Preserve `offset`, `quat`, `uniform_scale`, `melt_height` and inclusion masks separately. No automatic snapping rule is established here.

## Surface materials

`material_binary_map` is a **tile stream**, not a bitmap or another heightfield. `Material_Map.bin`, `.bin1`, `.bin2`, `.bin3` contain independent resolution levels. Start with `u32le tileColumns, u32le tileRows`, then that many tiles in X-fastest order. A tile covers 16 × 16 material samples. At level zero the sample dimensions are `W*material_map_scale.x` by `H*material_map_scale.y` (896 × 3072 in Village Easy). Each subsequent level halves the tile counts rounding **up**; e.g. Forest halfpipe goes 13 × 33 → 7 × 17 → 4 × 9 → 2 × 5. Use the header rather than assuming even division.

Each tile starts with a `u32le` tag. For local sample `k = 16*(row & 15) + (column & 15)`:

| Tag | Bytes after tag | Payload and interpretation |
|---:|---:|---|
| 0 | 0 | Material 0, weight 255. |
| 1 | 4 | Four bytes `weightA, weightB, idA, idB` constant for the tile. |
| 2 | 258 | `idA, idB`, then 256 bytes `w`. Weights `w[k]` and `255-w[k]`; at zero the packed accessor swaps IDs and emits weights 255,0. |
| 3 | 512 | 256 bytes `w` then 256 bytes `p`; IDs `p[k]&15`, `p[k]>>4`, weights `w[k]`, `255-w[k]`. |

Evidence: `0x100c5e47–0x100c5eb4` header/loop, `0x100c1ca0` tag dispatch, `0x100bfd50`, `0x100c2d50`, `0x100c2e00` payload reads. The rider lookup at `0x1009bd30` calls the packed-word slot at `+0x1c`: `0x100c0240`, `0x100c0430`, `0x100c28c0`, `0x100c2a90` for tags 0–3. The first two differ from the single-weight accessors at `0x100c01d0` and `0x100c03c0`. A coordinate outside the course normally clamps to the nearest edge. If the scaled sample index overflows a signed 32-bit integer it selects the first sample on that axis.

All 56 supplied streams consumed exactly to EOF: 64,186 / 6,718 / 36,878 / 4,249 tiles of tags 0 / 1 / 2 / 3. No nonzero-weight ID exceeded the associated material list. Reject unknown tags and truncated payloads.

Village Easy `Material_Map.bin` SHA-256 `bd58293b10e0ba90fc1233fcfb6eaae316b9cd0de91ebc031209c0b530da0a8e`: 1,174,374 bytes, 56 × 192 tiles, counts 5852 / 892 / 3639 / 369. At **material sample** (448,1536) the tag at file offset 558248 is 2, IDs 0 and 3 with weights 162 and 93. At (384,192), offset 11596 is tag 3, IDs 1 and 0 with weights 135 and 120. These are stream samples, not proof of the runtime world-to-texture filter.

IDs index `materials_file` entries in order: here Snow00, Rock00, Ice00, Powder00, Asphalt00, Void. Follow each `material_file` into `Data/Levels/MATERIAL_CONFIGS/` for surface coefficients and texture keys. The named authoring blend TGAs are absent. Packaged textures live under `Data/GENERAL/GROUND_TEXTURES/<tier>/<mode>/`; `medres/24bit` has JPEGs for the first five and `medres/256` has TGAs. `hires` has only Asphalt00 of those five. Twelve supplied `Illegal_Map.tga` files are just 26 bytes with zero width and height; they cannot provide real pixel masks. Do not infer boundary or void behavior from the filenames alone.

### Authoring masks and cache choice

A course can supply `blend_map` images in its material entries. The order is significant. An empty path resets the surface to material zero. A nonempty path paints the entry's material using the first stored TGA channel (blue in BGR), not alpha or brightness. Use true-color type 2 or 10. Rows are reversed regardless of the origin flag. Matching dimensions copy directly, two smaller axes use bilinear interpolation, and other sizes use rectangle averages.

If all four binaries are available, an equal or older image timestamp leaves them in use. Only the base binary and named masks participate in that comparison. An unreadable mask favors the cache, even after a newer image. If the cache is incomplete and import needs that image, loading reports its path. An already loaded base can survive a missing coarse level until a reset. Studio's explicit base-only overlays keep their own paint rather than borrowing a different layer's levels. No source file is rewritten.

The importer packs each 16×16 tile after each layer, keeping the strongest pair. It builds three display levels in sequence from the preceding packed result; this is not the editor's smoothing operation. A malformed binary stream is an error, not permission to replace the data.

In US Village Easy Time Attack, the original returned success at G `100bd49b` with 56×192, 28×96, 14×48 and 7×24 tiles. On a disposable copy with five newer 32×32 masks (blue values 64, 120, 0, 0, 0; green 23; red 231), it reached `100bd839` instead. At `100bd83e` all four first tiles were uniform with bytes `87 78 00 02` in hex: Snow00 135, Ice00 120. This is one controlled comparison, not proof of every edge or interpolation rule.

## Night lighting and unresolved dependencies

Village Easy night `Ground_Mesh_Resource` sets distances 20/40/60/90/120/220 and tiling 8/8. `Light_Class` gives ambient `(0.05,0.1,0.3)` × 1.5, sun direction `(−0.5,−0.55,0)`, sun color `(0.2,0.4,0.6)` × 3, black fog from 700 to 1400. The sky material list is `Data/Levels/Village/BGR/night/cube_matlist.txt` modulo case.

`shadow_map_file` names `shadow.qua`; the supplied binary sibling ends in `.qua.bin`. Observed layout of all 57 US files: three little-endian u32s `1, width, height`, then exactly `width*height` bytes. Village Easy night is 448 × 1536, 631,142 zeros and 56,986 bytes of 255; sunset has the same dimensions but day and cloudy are 320 × 1088. Only 56 of 68 US configured names resolve after appending `.bin`: Alpine Hard all four, Alpine Medium except day, Forest Medium day and Special all four do not. The disc also lacks Alpine Medium day. Some Village Medium/Hard variants explicitly point at Easy. See [baked shadows](ground.md#baked-shadows) for map dimensions, generation and filtering.

## Hot Rod comparison

At [hotrod-native `1900dc56`](https://github.com/sergen213/hotrod-native/blob/1900dc56a494867e5af72ccd9b7a46e5697fe968/src/formats/level.h#L1-L65), LVL/PKG files contain Cine chunks, hierarchy nodes and Ipion compact triangle surfaces with per-triangle materials. Its [coordinate notes](https://github.com/sergen213/hotrod-native/blob/1900dc56a494867e5af72ccd9b7a46e5697fe968/docs/re/levels.md#L189-L198) use +Y up and infer a game-specific unit scale. Neither that scale, axis convention, `cpLevelEntity` reader nor `CompactSurface` layout decodes these Housemarque resources. Share bounds-checked I/O and comparison techniques, not the level parser or coordinate transform.
