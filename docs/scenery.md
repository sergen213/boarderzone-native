# Course scenery

The course viewer uses the selected installation’s `Object_Data.txt`, not a list of hand-placed landmarks. It reads `Data/General/Object_Classes.txt` and the chosen weather’s `Object_Classes.txt`. A weather block replaces shared blocks of the same name. Repeated blocks in the selected file are parts, not alternatives: for example, `Valo_Tolppa_Big` has three night meshes. Neither race markers nor editor crosses, cameras or safety splines are scenery.

Ordinary scenery appears only when the level and placement inclusion masks share at least one set bit. An omitted mask allows every bit; a zero mask selects none. An excluded placement contributes no model, lights or collision body. This filter does not move the starting grid or change checkpoint numbering.

## Evidence from Village Easy

The supplied Boarder Zone data contains 402 `Tree_Fir_2`, 192 `Tree_Fir_1`, 14 `Tree_Fir_Cross_2`, 15 `House_1`, 119 `Streetlight_3` and 60 `Fence` records. Fourteen fences are marked `safety_spline`. These are source counts, **not** counts of visible draws or evidence of Windows picture parity.

- The class or its `_Mesh` blocks name a `trimesh_file` and `material_file`. The viewer also uses the `_2` pair: the two fir classes store their trunks separately from their branches. `tricnf.txt` selects the named HX detail meshes, not the first mesh or the space model. Match the slot names exactly. The last assignment wins; `not_defined` leaves that slot empty.
- Apply the HX affine transform by rows before converting model axes `(x, y, z)` to game axes `(x, -z, y)` and applying the configured scale. In the supplied LOD meshes the house extends roughly 10.5 units along model +Z. The streetlight extends about 5.77 units up and 1.69 units toward model −Y; this agrees with its night `light_offset` of `(0, -5.2, -1.45)` in game coordinates. World coordinates remain **+Y down**. Ground height comes from the terrain spline at `loc.x, loc.z`, not the saved editor Y. Placement adds `offset`, with the model rotated by `quat` and scaled by `uniform_scale`.
- [HX face materials](hx-materials.md) select configured game textures. `Streetlight_3` uses its single `lamp.jpg` entry despite the authored `lamp_temp.tga` key. Warnings distinguish untextured defaults from missing images. Transparent cutouts discard only zero alpha, blend fractional edges and write depth. Ordinary transparency does not write depth.
- Night and sunset provide enabled `_Light` records; day and cloudy do not supply these point lights. Each placement scales every enabled local offset by `uniform_scale` before rotation and translation. The scale does not change light color, intensity or range (G `100d68d0`, `1000e057`). [Ground lighting](ground.md#baked-shadows) tests the radius per sample. Mesh lighting tests the model bounds.
- Optional lamp halos have their own `dazzle_offset`, independent of the light position. The course sets the halo and streak textures and the number of lamps. The angle changes sprite size; only the central streak fades with squared distance (G `1003c56e–1003c83a`). Activation follows the parent mesh. A foreground obstruction can hide the central streak while leaving part of the glow visible.
- Sun flares use the course's `sun_flare_direction`, not the ground light direction. Nine samples control the filtered secondary images; the primary is depth tested separately. `sun_flare_sprites` counts submitted images, not visible pixels. The filter advances per view, so a direct seek starts with less exposure than sustained playback (G `1003c8f0–1003da93`).
- Both effects test the submitted ground, scenery and riders along the eye-to-marker segment instead of locking the framebuffer and reading a colored pixel. Cutouts use base-level alpha, not filtered mipmaps or multisample coverage. Bright background pixels and partial coverage can therefore differ from Windows.

The loader conventions are cross-checked against the [level placement notes, §7](https://github.com/wdcossey/absolute-supreme/blob/1d37b05d0996ffbb43c306a6d7ced4fba7bc88b6/docs/research/formats-levels.md) and [HX and material research, §§1.6 and 3](https://github.com/wdcossey/absolute-supreme/blob/1d37b05d0996ffbb43c306a6d7ced4fba7bc88b6/docs/research/formats-models.md). The model-axis conversion above is inferred from the local assets, not from the identity import matrix discussed in those notes.

## Visibility and mesh detail

**Display and effects → Scenery visibility width** or `--visibility-width original|N` sets the full width of the scenery cube, not a sightline radius. `Original` follows the [game detail level](rendering.md#graphics-presets), initially `default_gfx_quality` in `Saved_Data/Defaults.txt`. The shipped Low, Standard, High and Very High files set widths of 200, 225, 250 and 300. Standard is the fresh default. Custom uses `Data/Detail_Config.txt`. Set 100–1200 for an independent override, after any preset. This does not change collision, the terrain, fog or the recorded camera.

The installed `Data/Detail_Config.txt`, if present, supplies the initial values. Each named quality file overrides just the keys it contains. This includes the visibility width, ground detail, [course fog and snowfall](rendering.md). Custom keeps those initial values unless you override them. The four named presets request 16-bit textures at the first, second, third and third resolutions respectively. A level or effect can specify its own texture format.

The cube follows the camera in 30-unit steps. An object and the cube must share a spatial cell. The near edge of a large building can remain visible outside the nominal range. The original tests cells separately for each model, so branches and trunks can disappear at different distances (`Supreme_Game.dll` `10004c85`, `10005350`, `10139314`, `10139420`).

- Baked objects use squared distance to their combined bounds. Each detail threshold uses its own mesh radius, independent of placement scale. The largest radius controls the final disappearance distance. `Supreme_Game.dll` `100d33c0`, `1013a28c`, `1013ac60`; `sr.dll` `10048478`.
- Live meshes, including fire, use the projected diameter of the scaled LOD0 box along the camera’s vertical axis. The minimum size check uses the unrounded diameter. Detail switches use the diameter rounded to single precision; equality keeps the finer mesh. `HMG_3DE.dll` `10010ef0–100113b5`. Both paths preserve vertical pixel scale on wider windows.
- Spectator planes and fire sprites use the camera’s right, down and forward axes with the world Y row replaced by `(0,1,0)`. Pitch and roll still affect X and Z. They turn about their own anchors without rotating the adjoining pole or stand (`Supreme_Game.dll` `100d7140–100d71f5`).

Capture reports give the effective `visibility_width`, `visible_mesh_lods` (model counts, finest first), `visible_billboards`, `outside_visibility_cells` and `below_minimum_size`. `visible_objects` counts visible material batches, including fences and cloth.

## Fence panels

Walls, roadside rails, forests and road surfaces repeat `Fence_Mesh` entries along a cubic X/Z spline. Safety splines are recovery paths instead. A one-point fence, present in Village Medium, Village Hard and Practice, has no panels. The visual mesh's X extent sets the panel span even when its separate collision mesh is narrower. The game advances by the span and then `spline_length_offset`; negative spacing can overlap panels. A missing index (for example, 26 in Village Hard) produces a warning and selects the lowest numbered model already loaded, if any. Index 99 is an invisible spacer.

Both rendering and collision bend the panel along the curve. Vertices follow the snow individually unless `disable_melt` requests the height at the panel center. The game applies `location_offset` last. A zero span leaves the original vertices in place. Only panels with collision geometry can stop the rider. A group ends before the next panel when it already exceeds 256 visual triangles or its collision box has a radius greater than 10 units. Equality does not split a group. Invisible spacers count toward its size (`Supreme_Game.dll` `1001d8cd`, `1001fb50`).

## Moving scenery

The wide and slow banners use the placement’s `animated_mesh_texture_id`, the weighted frames in `morph.txt` and the installed `testdata/Envi2.tga` highlight. Each key uses its own mesh to map the moving cloth. Put `settings` first inside the sequence and match the sequence name exactly, including case. A frame without a weight lasts one unit. Repeated weight assignments use the last value; the final frame adds no interval. The visible cloth loops twice a second. During live rides, banners outside the camera observer’s cone stop advancing; a wide window can still show them. Animated fire textures keep advancing off camera. At night and sunset, the Forest light stands cycle through nine fire images. Replay seeking and video export sample these effects directly from recording time, independent of how many frames were displayed.

Original evidence: `Supreme_Game.dll` `10009e0c–10009eb5` advances visible banners, `1000a11f–1000a219` maps the highlight from normals, and `1004ca20–1004cb6e` selects texture frames. `HMG_3DE.dll` `100196d0–100197f2` uses all but the last key’s weight. The original OpenGL `10002686` and DirectX 7 `10009516` drivers test source alpha against zero on these cutouts.

## Approximate and missing features

The fir definitions contain random angle and scale settings, but the US and European placement paths examined do not apply them. The US `Tree_Fir_1` constructor requests two parts at `10063d27`. Both attach directly to the parent (`100e56e6`, European `100e5646`), as do regular baked models (`100d5a43`). A live mesh or facing plane instead uses an unscaled child offset (`100d576b`, `100d6487`); changing the placement scale enlarges the model without moving that pivot.

Fire and fences consume the same sequence in placement order: one draw per animated texture list and three per panel, even for fixed dimensions. This affects later panel spacing on Forest courses. Both rendering and collision use a repeatable seed; the original time-based seed and earlier draws are not matched (`1004ca53`, `1001f73d`, `10125d49`). Exact Windows phases, panel overlap order and pixel-for-pixel transition timing remain unverified. Missing resources are reported rather than replaced with invented geometry or textures.

## Vertex lighting

`tricnf.txt` can set `lod_N_ambient_coeff`, `lod_N_sun_coeff`, `lod_N_base_color` and `lod_N_face_to_sun` independently per visual mesh. For example, the distant Forest fir branches get 75% of the sun color even on their back faces. This changes the light, not the tree’s orientation. The defaults are full ambient and sun, no base tint, and directional lighting (`HMG_3DE.dll` `1000dae0`, `10013f20`, `100120b4`).

The HX smoothing masks control which face corners can share a vertex. Live props can share normals across UV splits (`sr.dll` `10042020`, `10048610`). Static scenery recomputes normals from the converted triangle indices after fitting (`Supreme_Game.dll` `10132030`, `101320b0`). Near a fitted model’s base the light blends into the terrain lighting over `melt_height` (`10048ce7`).

Light is applied before texture sampling. A point lamp that reaches a model contributes according to the surface direction and inverse squared distance. The rider and board use a common lamp direction from their origin; scenery uses the direction at each vertex (`1000c830`, `10048710`, `10048fb0`). Placement order and camera distance do not select the brightest eight lights. Rigid instances can share geometry when their colors agree.

Ground, meshes, falling snow and board dust share a grid of 10-unit cells. The original (`10049e30`, `1004a680`) inserts lamp bounds on a common X/Z grid, then trims empty columns at the ends of each row. The lookup starts X at that row’s leftmost lamp edge, not at the original grid line. A cell’s candidates stay in placement order. `--no-lamps` skips grid construction.

Native mesh bounds are calculated per material batch. Volumetric shadow casting, custom spot lights, exact seam matching on every model and Windows pixel parity remain unverified.
