# HX object names and face materials

This supplements the [HX directory layout](formats.md). The observations below come from a separate byte-level walk of the supplied databases and comparisons with their text configurations, not a rendering comparison or a general SurRender SDK specification.

## Following a face

1. The mesh (kind 0) belongs to an object (17). Read the object's direct kind 3 string, preserving case, to identify the mesh named by `hx_mesh_name_lod0`, other LOD fields or `hx_mesh_name_space_model`. The mesh's own kind 4 string is the class tag `mesh`. A standalone root mesh without an object retains its kind 4 label.
2. For triangle `i` in kind 1, kind 5 supplies six raw UV floats and kind 10 supplies one little-endian unsigned 32-bit material ID, each independently optional. Present arrays must cover every triangle. Missing assignments are not ID zero. Kind 19 is **not** the lookup key: it contains 2 on six `lamp_lod1` faces and 18 `lamp_lod0` faces, but only material 0 exists.
3. Within the same HX, each material (11) has a kind 12 child whose first word is the ID. Observed records are 56 or 60 bytes. Do not use the chunk offset, payload index, or the material's kind 3 authoring label as the key.
4. Each texture (13) under that material pairs a kind 14 slot record with a kind 15 string. The **first texture in file sibling order** supplies the lookup key, even if it is not slot 0. Take the last component after either slash, lowercase ASCII and retain the extension. A declared material without a texture has the key `not_defined`. Never open the embedded authoring path.
5. Match the key to `material_name` without regard to ASCII case. The first matching block wins. If the ID exists but no name matches, use the **last** block in the file. Only the configured texture paths supply images. An undeclared ID instead selects the renderer's untextured default. A mesh with mixed IDs and only one configured block also uses the default.

Zword: HMG_3DE `10001911` prepends siblings and `10005c0d–10005c87` overwrites the same key for either slot. `1001322d–10013258` prepends material blocks. `1000485e–100048e3` scans the reversed list completely and keeps the last match or the head. `100046ca`, `100047ba` and `10004bcc` distinguish uniform and mixed face IDs. A null material reaches `srVertexPipe::setMaterial` (`sr.dll` `10034708`).

## Independent matches

- Village `OBJECTS/lamp/lamp.HX` has `lamp_lod1`, `lamp_space_object`, `lamp_lod0` in that order, matching `tricnf.txt` by name. The 15 and 30 visible faces respectively use ID 0; the space mesh has no IDs. The material label is `Material #2`, the basename and `matlist.txt` key are `lamp2.tga`, and the configured image is **lamp2.jpg**.
- Village `OBJECTS/hotel/hotel.HX`: `hotel_lod0` has 161 faces. IDs 0 through 6 correspond to `light.jpg`, `newfence.jpg`, `redwall.jpg`, `roofsnow.jpg`, `lightwindow.jpg`, `redwindow.jpg`, `rockbottom.jpg` (10, 62, 31, 27, 2, 5, 24 faces). All seven occur in the object's material list.
- Village `BGR/cube.HX`: `Cube_lod0` has 22 faces. IDs 0–8 map to `front1.tga` through `front4.tga`, `back.tga`, `left.tga`, `righ.tga`, `top.tga`, `bott.tga`. Night's `cube_matlist.txt` starts with `top.tga`, not ID 0. The original spelling `righ.tga` matters.
- `Boards/Board_1/rossignol_stylus162.hx`: all 76 faces use ID 0. The key is `envi.tga` in slot 1, before `rossignol_stylus162.tga` in slot 0. The single block in `board_mat.txt` supplies both the board image and the separate `Envi_soft.tga` reflection.

## Coverage and limits

The imported disc includes all 326 RIP databases byte-for-byte. Counts are per edition, not additive. Every observed mesh had one named object owner. Every material ID was unique within its database. The counts below measure HX references, **not** available images or drawable faces.

| Observation | RIP | Imported disc |
|---|---:|---:|
| HX files | 326 | 350 |
| Meshes / meshes with kind 10 | 798 / 674 | 953 / 823 |
| Materials / with slot 0 | 1,031 / 944 | 1,074 / 985 |
| Materials with an extra slot | 49 | 51 |
| Triangles | 72,530 | 98,267 |
| Faces with kind 10 | 68,678 | 91,335 |
| IDs resolving to a base texture, counted per face | 64,819 | 87,438 |
| Faces assigned a material without a texture | 3,807 | 3,845 |
| Faces referencing an undeclared ID | 52 | 52 |

The only undeclared ID observed was `0xfdfdfdfd`: 32 faces across the three `tree_stump_1` LODs, 14 in `aud_lod1`, and two each in `slope_arrow_left_lod0`, `slope_arrow_right_lod0` and `slope_hard_lod0`. There is no verified replacement ID. Some meshes have UVs without assignments and others assignments without UVs.

Under Village `OBJECTS`, 130 quoted `hx_mesh_name*` references in same-directory text files pointing at the local HX matched object names ignoring ASCII case. Of 140 distinct used (file, material ID) pairs, 131 had a matching same-directory `material_name`, two lacked textures, and seven had no such exact key: `Audience`, `Fence_concrete`, `Ski_Lift`, `skilift_cable`, `skilift_chair`, `streetlight_3` and `tulitolppa/tuli.hx`. For example the audience list spells one key `aterial_name`, and `streetlight_3` names `lamp.jpg` where HX says `lamp_temp.tga`. This comparison does not resolve overrides, animation or shared lists. Outside Village, `hmg_banner.hx` has numbered object names rather than the literal `hmg_banner_lod0` referred to in text. The HX reader does not invent aliases, assign missing textures or select animation frames.
