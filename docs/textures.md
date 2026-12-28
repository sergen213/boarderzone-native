# Course textures and sky

The viewer reads installed assets, not paths from the artist's computer. It ignores ASCII case and accepts Windows separators. The selected [game detail](rendering.md#graphics-presets) variant takes precedence over a loose file at the requested path. A palette request can resolve a JPEG name to the corresponding TGA under `256`. After mode-specific alternatives the shared fallback checks `24bit`, then `256`, each in `medres`, `lores`, `hires`, `vlores` order. It does not substitute a similarly named file from another object.

An inventory of distinct `texture = "…"` values in the supplied text files, counting exact matches first and otherwise the highest available resolution, found:

| Installation | Exact | High 24-bit | Medium 24-bit | Medium 256 | Unresolved |
| --- | ---: | ---: | ---: | ---: | ---: |
| Boarder Zone RIP | 258 | 166 | 169 | 0 | 7 |
| Imported disc | 295 | 166 | 168 | 1 | 9 |

These are file lookups across the installation, **not** counts of visible objects or successful draws. Unresolved names include `skilft_chair_tex1.tga` in Village and four Forest railroad references. The installed chair file has a different spelling. Missing files are reported rather than painted with substitute art.

The [TGA reader](media.md) supplies top-down RGBA pixels. Empty map records are not drawable. JPEG decoding requires Qt's JPEG image support. With 16-bit detail, opaque RGB sources use RGB565 and RGBA sources use RGBA4444, including alpha. Palette entries retain their colors. Full-color fallbacks for 8-bit requests use the same reduction. An explicit effect format such as `565` or `4444` takes priority. A mesh's `tex_format` and separate `envmap_tex_format` apply to the base and reflection images respectively. An omitted format or `not_defined` follows the selected depth. The viewer caches by resolved name and precision, and never infers transparency from an RGB color.

With anisotropic filtering off, file textures sample the nearest mip level and interpolate texels within that level. Enabling anisotropy blends between levels as well. A mesh material can request `material_mipmap = 0` to use the full-size image, even when another material uses the same image with mips. `Resource_Handler.enable_mipmaps = 0` disables mip generation for file textures. The original game takes the first handler in `System_Classes.txt` or, if absent, in the weather's `Level_Data.txt`. It defaults to enabled. These choices do not change generated lighting or shadow maps.

## Weather and orientation

`Environment_Cube` in the selected `Level_Data.txt` names the cube definition and weather-specific material list. Village, Forest and Alpine each supply day, cloudy, sunset and night lists. Each list names nine installed TGA files: four front panels and one each for the back, left, right, top and bottom. All 108 entries resolve directly on both installations. All disable mipmaps and specify full emission with no diffuse or ambient contribution.

Each supplied `Cube_lod0` has 13 positions and 22 triangles. The viewer uses the face material IDs, texture basenames and authored UVs, not the order of the material list. The front panels lie on mesh +Y and the top on +Z, so the viewer maps mesh `(x, y, z)` to course `(x, −z, y)` and uses `1 − v` for top-down image rows. The Village night images show the split horizon at the bottom of `front1`/`front2` and the top of `front3`/`front4`. The cube follows the camera without depth writes. The supplied courses use `persp_scale = 0`, keeping the sky centered on the eye. A nonzero value in a course overlay offsets the sky as the rider moves. It receives [course fog](rendering.md) when enabled, but not the extra haze or mountain mist.

These observations establish resource layout and panel orientation. They do not establish pixel equivalence with the Windows renderer, original filtering, or atmospheric effects.
