# Track heightfields

`read_terrain` reads a track's `Resource_Config.txt` and returns the control grid, **not** a collision query or a triangulated surface. Rows run along Z, columns along X. `heights[row * columns + column]` is in the game's Y convention (positive downhill), with `spacing` taken from `height_map_pixel_size`. No conversion to metres or assumption about the position of a vertex at the world origin is made. A continuous query between controls is a separate operation.

## Choosing the resources

The loader reads `key = value;` assignments, quoted filenames, three-component ranges and `//` comments between assignments. All paths resolve from the installation root, with case and slash normalization. A shared file is not necessarily in the selected track's own directory.

If you omit numeric settings, `height_map_pixel_size` defaults to `4`, `binary_map_scale` to `1`, `profile_map_range` to `{0,-500,0}` and `height_map_range` to `{0,-50,0}`. Material maps default to two samples per control on both axes (`material_map_scale = {2,2,0}`). A supplied range or scale vector still needs all three numbers.

- The inspected Boarder Zone Alpine configurations all name the Easy binary map and Easy delta. Village difficulties have separate binary maps. Practice also uses a binary map.
- Forest difficulties share the Easy profile and detail images but specify their own deltas. Easy has a different profile range from Medium and Hard. Special also uses the image pair. The detail images are 256 × 608; the profiles are 32 × 76 (Forest) and 15 × 60 (Special).

## Sample values

Binary maps and deltas have two little-endian unsigned 32-bit counts (columns, rows) and exactly `columns * rows` little-endian IEEE binary32 samples in row-major order. When `binary_map_file` is nonempty, the base value is `sample * binary_map_scale`.

An empty `binary_map_file` selects `profile_map_file` and `height_map_file`. The loader reads non-paletted, left-origin 24-bit TGA images, either uncompressed (type 2) or run-length encoded (type 10). A packet can cross a row boundary. The loader takes the first byte of each BGR triplet, using top-down row order after reversing bottom-origin rows. The stock inputs inspected are monochrome and bottom-origin. A TGA footer is not part of the pixels.

At detail pixel `(i, j)`, sample the profile bilinearly at `(i * profile_width / detail_width, j * profile_height / detail_height)`, clamping neighbours to the last column and row. Interpolate the bytes before applying the range. For each image's range `{black, white, third}`, use `black + (white - black) * intensity / 255`. Add the mapped profile and mapped detail. The third component does not enter this calculation.

For either base, the final Y value is `(base - delta) * height_map_pixel_size`. The binary delta has the same dimensions as the base and is not rescaled by `height_map_delta_range`. The inspected Alpine delta includes a finite value of about `1.94e31` at zero-based column 318, row 703. The loader preserves finite values rather than clipping them to an invented elevation range; the extrema of the entire grid are not reliable course bounds.

## Evidence and limits

Source: the supplied Boarder Zone track configurations and map headers, plus static analysis of `Supreme_Game.dll` (SHA-256 `aa8ad500f5eb12f3b1eeca33a6c103ddfe16cacf7ad4a64bba190312ec278c9e`). Relevant image addresses: `0x100b98b4` (binary scale), `0x100bab24` (delta subtraction), `0x100bfa00` and `0x10121130` (image sampling), `0x10120716` (row reversal). These are format findings, not a claim of bit-exact runtime or physics parity.

An empty `height_map_delta_file` means no displacement. A named delta must be readable and match the grid. Positive spacing is required. The reader rejects malformed dimensions, non-finite results and unsupported TGA layouts. Resource limits are 1 MiB per configuration and 16,777,216 samples per grid, not original engine limits. Material maps, illegal-area masks, object geometry, shading, and the game's surface interpolation are not part of this reader. Synthetic fixtures in `tests/terrain.cpp` exercise both loading paths without game data.
