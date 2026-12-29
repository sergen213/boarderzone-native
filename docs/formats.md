# File formats

See [disc/MFS3](compatibility.md), [textures, audio and character data](media.md), [terrain](terrain.md), [heightfields](heightfields.md), [replay timing](physics.md) and [mesh viewing](rendering.md). These observations are scoped to the supplied media, not generic SurRender specifications. `--inspect FILE` operates on one original file without installing it.

## SurRender HX

All offsets are byte offsets, integers little-endian 32-bit. The observed header has `SurRender database file` followed by `1a 00`; bytes 64–75 are `de ad ba be c0 01 be ef 00 01 00 00`. Do not interpret residual header bytes as reliable pointers or expose embedded author workstation paths as local files.

Fields at 92/96 give chunk offset (428) and count. Fields at 100/104 give payload-directory offset and count. Each 28-byte chunk has kind, zero-based payload index (`ffffffff` for none), an unconsumed word, sibling and first-child absolute byte offsets (zero for absent), then two unconsumed words. Observed links are aligned, forward and singly owned. The directory is an array of `(absolute offset, length)` pairs. Payloads can contain gaps between them and appear in a different order from the directory. The reader rejects payloads that overlap the directory, each other or the end of the file, and rejects trailing data. Several chunks may reference one entry. A zero-length entry can point to the end of the file; three entries have zero length in the RIP. Never follow an embedded texture path directly on disk.

A kind 0 mesh contains child arrays: kind 1 triangles of three unsigned position indices, 2 XYZ binary32 triplets, 4 terminated label, optional 5 six UV floats per face, 6 sixteen transform floats. Kind 15 carries texture references. Optional kind 21 stores one unsigned 32-bit smoothing mask per face in triangle order. Zero means a hard edge; an absent stream allows all mask bits. Position/index counts are validated independently. Raw UVs and transforms are preserved, not baked. Other fields remain uninterpreted. The RIP includes an explicitly empty mesh. Neither the reader nor the preview imports a complete scene.

## Text records

The structural inspector preserves repeated named blocks and assignment order, including nested brace values, quoted strings, semicolons inside quotes and `//` between records. It does not run scripts or interpret every dialect. Inspect `matlist.txt`, `Object_Data.txt`, `Level_Data.txt`, board and player lists individually. `board_types.txt` references ten configurations, not all thirteen board directories. `player_types.txt` includes guide, ghost and bulk actors; listing them is not a claim that all are selectable. The known `Saved_Data/*_high_times.txt` tables are handled separately as ordered seven-field rows; raw times and final flag are preserved without assigning progression semantics.

## Saved players

If the Windows player index is unreadable, the chooser warns and still lists native profiles. A refresh keeps the selected profile by path, not just by name. Numbered saves accept an explicit `+` on numbers and a DOS end-of-file marker after complete records. An incomplete record is still an error.

`--inspect` reads the original `Saved_Data` player index (`Saved_Players.txt`), numbered `Savegame_<N>.sav` files, `Arcade_Player.txt`, `Control_Config.txt` and board/level availability tables. Availability tables outside `Saved_Data` are different settings files. The inspector never follows paths from a profile, rewrites a save or changes progression.

In the US program, the index contains `005` and a list of quoted decimal slot/name pairs (read at `0x44c850`, written at `0x44e0ba`). Numbered saves use the same version, a human record and a list of CPU records (`0x44e2fa`–`0x44e62e`, `0x44e7c0`). Each has rider, character, board and three points/club pairs. The human counters are Downhill races, an additional unsigned field, Big Air events and Halfpipe events. Both hosts preserve the second field across normal season changes and clear it on a full Downhill reset. It is not the encore count. No other gameplay use is confirmed. CPU records end with a rating. The reader maps non-ASCII name bytes to Latin-1 because no code page is recorded.

Native Championship uses independent numbered snapshots. Each `round-N/Saved_Data` contains a one-slot index and `Savegame_0.sav` in the `005` text format; `session.json` beside that folder holds the native random state, highest club, tie order and any qualifying grid. Resume the profile folder, not a numbered subfolder. Older profiles without a tie order rebuild standings from the roster and points. Snapshot version 4 escapes quotes and backslashes in names. Versions 1–3 still load backslashes literally. Older builds cannot open version 4 snapshots.

To import Windows progress, keep `Savegame_N.sav` in `Saved_Data` with `Saved_Players.txt`, `Available_Boards.txt`, `Available_Levels.txt` and `Defaults.txt`. A matching slot in the index supplies the player’s name, even if the name inside the save differs. An unlisted or loose slot uses its embedded name. Import reads the board order, level flags and track mask from the companions, falling back to installed settings for missing files. Neither restores a native qualifying grid. No original installation files are replaced.

**Export .sav** or `--export-career PROFILE NEW_DIR` writes `NEW_DIR/Saved_Data` with those three companions, `Saved_Players.txt` and `Savegame_0.sav`. Choose a new folder outside the game and source profile. This is a single-player export, not a merge. It includes the profile’s saved unlocks plus promotions earned by any player on this installation. Export does not update the native profile. The installation’s menu defaults for new players are separate from the exported rider’s equipment. Export preserves all four human counters. Opponent ratings use the Windows game's six significant digits; close ratings can become equal. Native snapshots keep the original float values.

Use **Resume folder** to keep the qualifying grid, lighting, random state, standings tie order and earlier rounds. The Windows slot does not store them. Reimporting it starts unqualified at Day, with a new seed unless you give `--career-seed`. The `default_daytime` in `Defaults.txt` is a menu preference, not the lighting of a pending Championship race.

The US writer streams raw names (`0x44e13e`, `0x44e371`), but the save reader calls `HMG_Grandma`’s `Get_Literal` (`0x44ec67`), which interprets backslashes as escapes (`0x100018c0`). Windows import decodes escaped quotes, backslashes and numeric escapes. Windows export rejects names containing quotes or backslashes rather than silently changing them. Use only a separate copy of the game to test these files.

**US round trip.** The original Championship chooser loaded a native slot after one race. At `0x447bfe` the active record held Akiko, Board_1, four points and one race, with 35 CPU records. The club screen showed Club One and Frozen Stream. Saving through **Load / Save / Quit → Save → Yes** reached `0x44e2fa`. The original rewrote 33 of the 35 full-precision ratings, changing each by at most 0.000000477. After that conversion a slot named `René` (Latin-1 `E9`) survived another load and save byte for byte, including the index. A separate save distinguished Windows rounding from ties-to-even: `0.1953125` became `0.195313`, `0.2109375` became `0.210938`, and `0.000012345678` became `1.23457e-005`. The European writer uses the same float output operation but has not been tested in the running original.

The US frontend initializes English before attempting to read `Saved_Data/Language.txt` (`0x457d3a`–`0x457dc6`). The disc supplies separate English, Finnish, French and German files.

### Progression and records

On a fresh installation Easy and Medium are open in all three environments. The racing menus use the saved board order, difficulty mask and course defaults. Downhill promotions earned here also unlock equipment and tracks for other profiles, Arcade, Time trial and network hosting on that installation. Joining uses the host's course. Previews and diagnostic commands can still inspect all the assets.

A saved `Available_Boards.txt` supplies the ordered list. Without one, the first four boards are selectable. Downhill promotion to club 2 enables the first seven and club 3 the first ten. Demotion does not remove them. The three `Available_Levels.txt` entries are positional. Their initial flags (Easy only) are separate from the track button mask (`available_tracks`, initially 3). Windows writes this 32-bit mask as a signed number, so `-1` sets every bit. Native snapshots keep the mask separately as `track-mask.txt`; that file is not a companion for loose Windows saves.
+
+In the original-style menus, new opponent rosters cycle through the ordered boards, including locked ones. A second new roster in the same session continues where the first left off. Loading a complete saved roster does not advance this selection. The saved equipment is distinct from the board used for CPU motion on the slope.

`--records CONFIG` displays the installed table; add `--record-book DIR` to use your own results. Supply that same directory to `--play-course CONFIG --time-attack`, `--arcade`, a trick run, or a scored `--career-run`. Add `--keep-ghost` for a Time trial to promote a qualifying replay. Within each edition and course the latest complete snapshot supplies the table. Slot changes refer to the original numbered recordings or to a saved `Player.dat`. No installed recording is renamed or deleted.

B `45e213` writes a name, three cumulative clocks, lighting, local date and replay flag. Equal times retain their previous order. On load only the fastest 100 rows with increasing splits are used. B `43da5a` writes trick scores in amplitude, rotation, non-rotation and technical order without a replay flag. Big Air and Halfpipe rank repeat submissions against the saved precision of older results. Older ties stay first. Replay highlights the submitted row only if it is in the top 100; lower ranks remain in the book. Its local month is zero-based, unlike the one-based month in time records.

Saved split times and individual grades use the same six-significant-digit Windows format as opponent ratings. This does not round a running clock or change the live judging calculation.

Installed tables use the original escape rules for quotes, backslashes and numeric character codes. Local records preserve names from older snapshots with literal backslashes and write escaped names on the next save. The name in a ghost DAT is plain text, not an escaped string. The original Windows writer can lose special characters if it rewrites a table.

## Font resources

`--inspect` distinguishes the Chil, Frnk and Inci font DAT files from binary trajectories. `SR_UIT` `0x1000c3f0` loads the font and character tables; `0x1000b580` registers the defaults. These DAT files contain metrics and references. The CHS tables use decimal positions within 256 slots; widths can be zero, and not every slot is present. The inspector does not follow the referenced filenames. A valid table does not prove the glyph images are installed. Material `.mat` files and the banner's `morph.cnf` use settings syntax, as do `matlist.txt` files.

## Editor options and scene animation

`Editor_Data/height_map.opt` and `material_map.opt` have five 32-bit fields in common: two selection indices, two binary32 brush parameters and a three-way selector. Supreme_Game `0x100ecde0` writes them; `0x100ece50` restores them. Material mode adds a 32-bit material index (`0x100ed320`, `0x100ed350`). `--inspect` reports stored values, not the clamped values used after loading.

VUE 202 text contains frame numbers, named transforms with twelve numbers, named lights with six, and cameras with eight. The scene inspector counts records, accepts consecutive frames starting at a nonzero index and recognizes the separate headerless camera record. The menu viewer still requires translation-only transforms and a timeline beginning at frame zero. Counting a scene does not imply native 3D playback.

## DAT trajectories

`--verify-replay FILE` checks every declared sample for playable positions, rotation, animation, cant and contact values. It rejects AI paths. `--inspect FILE` can still summarize the route without validating the pose. Neither command checks whether the rider passed the gates of a specific course.

The measured v5 structure starts with six words (5, sample count, rider name byte count including NUL, 1, marker count, 4), name, marker words, then 109 bytes per sample. An unnamed rider has a one-byte name containing just the NUL. The writer appends an unused 109-byte slot. Playback also accepts a file ending immediately after the last declared sample, but not a truncated sample. Position is the binary32 triple at sample offset 44. The tail can be nonzero; do not draw it as a final move to the origin. Reported path length sums consecutive 3D sample distances in world units, not an independently timed race. The browser scrubs by sample number.

A short or incomplete run can still have three gate slots. A zero can mark a gate the rider never crossed. The viewer accepts these gaps without treating them as completed splits. The original recorder updates each slot on crossing, so a late checkpoint can appear after the finish in time but before it in the marker list. The final slot is shared by the last checkpoint and the finish. Numbered playback accepts these writes within the recording; it measures actual crossings for timing. A direct local comparison still requires ordered markers matching a complete lap.

A secondary ghost's map marker holds the last segment when it reaches the final record or an earlier position with all three coordinates zero. Near an early end marker, the map and visibility checks can disagree with the drawn rider position: they round the two interpolation weights separately, while animation rounds the fraction first. This does not shorten the saved data or prevent inspection of later samples.

AI path files consist of 16-byte records with integer tag 1, 2 or 3, two binary32 X/Z values and a tag-dependent word. Only X/Z contribute to route length. The [championship controller](physics.md#championship-races) uses the fourth word for speed and jump control. Type 3 prevents simplified collision handling.

`--inspect` on `AI_Paths/Summary.lst` checks the adjacent numbered DATs. The inspector rejects gaps, inconsistent numbers and missing or ambiguous files. Racing follows the original instead: enumerate consecutive paths from zero (`0x101261ca`–`0x10126520`), then read whitespace-separated triples of path number, seconds and teleport count in order (`0x101269d3`). The first triple belongs to path zero regardless of the written number. Racing stops reading once every path has a triple. Missing rows keep the original defaults of 600 seconds and zero teleports and appear as `recorded: false`. Seven supplied lists have no rows. Replay folders instead contain guides and numbered ghost recordings; the two collections are independent.

## Boundaries

The resource index normalizes ASCII case and Windows separators while retaining on-disk names. Absolute paths, embedded NULs, traversal and ambiguous aliases are errors. Missing packaged texture variants, absent authoring images and unresolved shadow references must be investigated separately from the required catalog. No generated substitute is supplied.
