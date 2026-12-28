# Course ground in the native viewer

The viewer reads the selected course's original resources without modifying them. See [Course terrain](terrain.md) for the height spline, tile records and findings from the supplied installation. The additional UV and shadow conventions below draw on [Absolute Supreme's level research, sections 5–6](https://github.com/wdcossey/absolute-supreme/blob/1d37b05d0996ffbb43c306a6d7ced4fba7bc88b6/docs/research/formats-levels.md#5-baked-shadow-map-shadowquabin-c). This is a static reconstruction, not a measured match to the Windows renderer.

## Geometry and light

- X runs across the course, Z runs downhill, and Y increases downwards. The mesh reaches `columns × spacing` and `rows × spacing`. The viewer samples [visible terrain rows](terrain.md#visible-terrain-rows), not the raw controls or the board-contact surface.
- On the supplied courses the near mesh samples every two world units. Middle and far meshes reuse those samples at four and eight units. Lighting uses the row normals, including the neighboring snow used for bounce. A flat surface faces `(0, −1, 0)`.
- The original graphics preset's `ground_detail` selects near/middle and middle/far splits. The defaults are 20/60 for 1, 40/90 for 2, 60/110 for 3 and near only for 4. `Ground_Mesh_Resource` overrides use `_distance_1__` through `_distance_5__`, **including** the leading underscore. The differently spelled Village night entries don't override these. The split planes pass through the camera's forward ray at the specified distances, with horizontal normals (G `100b41b3`, `100b56f5`, `100b7c40`).
- The viewer projects the normalized camera corners and near offsets onto the ground, splits their hull at the detail distances and scans the snapped eight-unit rows (G `100d3056`, `100b5123`, `100b7040`, `100b78d0`, `100b7c40`). Each region of up to 16 × 16 near cells takes the finest overlapping band. Coarser meshes retain the same edge vertices. A radial margin at the outermost detail level prevents gaps at wide angles. Ground reach uses the saved preset, not the native scenery width override. Whole-region selection, the analytic split and the use of the current camera on every seek can produce different silhouettes from the original.
- The renderer lights the surface with the scene ambient, sun and point lights. The level's `sun_direction` points **towards** the light, so the renderer's light travel direction is its normalized negative.

## Textures and blending

The level-zero `.bin` still controls board contact, snow tracks and drift. The supplied graphics grids read `.bin1`, `.bin2` and `.bin3`, respectively (G `100afdd0`, `100c5620`, `100c5790`). The outermost sample repeats; tile padding doesn't extend the course. For example, Village Easy at (448,1536) has snow/powder weights 162/93 for contact but 157/98, 152/103 and 140/115 for drawing. A missing display map or one from a different overlay warns and uses the base map, so painting a course doesn't leave the old installation's graphics on top of the edit.

Each ID selects a `Material_Entry` in file order. Its `Config_Entry.material_file` supplies the [texture](textures.md), scale, offset and offset change per second. UVs repeat in positive X and Z with default scale 0.1 and zero offsets. Forest's river advances V by −0.1 per second of simulation. The original counter wraps every 65,536 world ticks; native playback uses the course tick, not wall time (G `100af3a2`, `100b0df0`, `100b5db0`). The initial phase across successive original races remains unverified.

On mixed ground the current row selects two materials. The first pass writes depth; the second adds its contribution without adding fog color twice. Each vertex's lit color is multiplied by the selected byte weight and shifted right eight **before** interpolation. Solid strips retain their full color. The diagonal joins the low-X, low-Z and high-X, high-Z corners. Pure `Void material` strips are omitted without changing collision (G `100aefd5`, `100b15b0`, `100b225d`, `100b31bd`). Native batching operates per cell, not by the original runs of equal palette pairs.

**Special is a preview only.** Both editions lack the four material files and three authoring masks. The original loader requires the files even without a binary map (G `100bd64c`, `100c3eec`). The preview warns and uses `testdata/snow00.tga` with the old pass-zero scale divided by tiling. Those keys are not a fallback in the original Ground_2 renderer. Importing non-binary authoring masks is still unsupported.

## Baked shadows

`Light_Class.shadow_map_file` plus `.bin` supplies version 1, width, height and one depth byte per pixel. Dimensions are about half the world extents. For custom terrain, round `1 / spacing` to a float first, divide half the control count by that value and truncate (G `100cb610`, `10047b4c`). With spacing 3, four controls give five shadow samples, not six.

For terrain with fractional spacing, the half-cell offset is subtracted **before** rounding the control coordinate to a float (G `100cb6d8–100cb6fd`). Rounding the product first can select the neighboring control point.

An existing wrong-version or wrong-size map warns and behaves like a zero-filled map, including the edge test below (G `10047d38`). For example, Village Easy night uses 448 × 1536; its day and cloudy files are only 320 × 1088. The native viewer rejects incomplete headers and incorrect payload lengths for compatible maps rather than treating corrupt input as missing.

If the map cannot be opened, the viewer builds shadows in memory at course load. It leaves the installation and overlays unchanged. Reports distinguish this case with `generated_ground_shadows`. The original checks whether it can open an output file first (`1004b8a0`, `1004b70c`). Both editions cast from the terrain and sample triangle edges rather than filling the faces (`1004ab60`, `1004ab30`). The rays advance away from the sun for up to 250 steps, marking shadowed samples with 255 (`1004a8c0`). Generated maps are a reconstruction, not replacements for shipped maps.

The polygon path casts the space model, not every visible triangle (`1004b049`). The separate live mesh path selects visual LOD 0 and rejects additive shaders (`1004b200`). The edge walk uses the difference in Z before rounding for one factor of its squared length and the stored float for the other (`1004aa4e`). [Measured differences](progress.md#presentation-checks) remain even with the same terrain and scenery files.

At a vertex, the nearest integers to `(x / 2, z / 2)` locate the start of a 2 × 2 neighborhood. Its depth sum divided by 1024 gives shadow coverage, with zero meaning lit; an out-of-range neighborhood is in shadow. This attenuates only the sun term. G `10047d51` and `100482bd–10048440` use ambient times its intensity, plus the **unscaled** sun color times the positive normal dot product and visibility. Multiplying by `sun_intensity` again triples the Village night sun. `sun_shadow_color` is not a tint for all ground lighting.

Point lights contribute through the radius boundary, independent of camera position. Incidence uses the normalized direction to the lamp; only the attenuation divisor has a floor of 0.001 squared units (G `1000c600`). Light is clamped per vertex and color channels are truncated after scaling by 255 (Generic `100050c0`, KNI `10015010`). The original inverse-root approximation, vertex density, filtering and treatment of Void remain unverified.

## Optional terrain shading

**Original** board tracks take their width from `board_trail_config.txt`, not from the material. The length key is spelled `snow_trail_lenght`. Each strip uses `snow_trail_polycount` sections with `snow_trail_tile` texture repeats. `snow_trail_lifetime` limits the number of completed strips, not seconds. A move of exactly two section lengths keeps the current strip. A longer move, even slightly diagonal, discards that strip without erasing completed marks.

When riding straight, the two edges of the mark start near the middle of the board. A sideways skid shifts them toward opposite corners. The board’s centre samples filtered `snow_depth`; both edges and the centre sample `snow_solidity` independently. The mark fades as the board moves away from the surface. A centre gap greater than `snow_trail_depth` ends the strip.
**Persistent** tracks also use the local `snow_trail_width`. Powder00 specifies 1.7, compared with 1.0 on Snow00. This enhanced strip uses the loaded tile's weights and can widen on a skid or landing. Scales are limited to 0–4 for drawing. Neither style changes board contact.

Snow bounce adds one reflection of direct light from nearby snow, weighted by ground slope, texture brightness, material and terrain visibility. It does not account for buildings blocking the bounced light. It is separate from the original baked ground shadows.

`--terrain-occlusion` estimates how much of the sky the terrain hides in eight directions. A slope open to the sky keeps its full ambient light; hollows retain at least half. All chunks sample a single field so shared edges receive the same light. This enhancement does not account for buildings or trees and does not modify the original shadow map.

## Resource limits

Ground geometry is uploaded once. `visible_ground_lods` counts visible regions by stride; `visible_terrain` counts their submitted material passes. The viewer limits ground to 1,048,576 near cells, 3,400,000 vertices, 19,000,000 indices, 4,194,304 samples per material map and 4,194,304 shadow bytes. Oversize inputs are rejected rather than truncated.
