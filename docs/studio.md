# Boarder Zone Studio

Studio edits tracks in a **separate asset overlay**. Start with an imported game and a new folder outside it, or reopen an existing raw overlay. Use `--list-tracks` to choose the game-relative course config.

```sh
GAME="$HOME/.local/share/boarderzone-native/game"
COURSE=data/levels/village/tracks/easy/resource_config.txt
PROJECT="$HOME/BoarderProjects/village-evening"
build/boarderzone-native --game-dir "$GAME" --studio "$COURSE" "$PROJECT"
```

From the launcher, select a track, then **Tools → Edit selected course**. Choose an existing, separate folder for your project. Save pending scene changes before opening **[Landscape](landscape.md)**, **Materials** or **[AI routes](route-editor.md)**. Each map has its own save and undo history.
 
## Create a course

### Start from scratch

Open any course in a separate project, save pending edits and close the preview. Choose **From scratch…** and enter an unused level ID (1–32 letters, digits, underscores or hyphens). Pick an event and select **Create**. Studio opens the new course without copying the one you were editing.

**Downhill** lets you choose a horizontal run of 384, 640 or 1,024 world units and a grade of 25–45%. A 35% grade drops 35 units per 100 horizontal units; it is not a 35° angle. For example, `iris` opens `data/levels/iris/tracks/easy/resource_config.txt`.

The starter run is straight, with raised banks, two fences, a recovery path, eight grid positions, a start, two checkpoints and a finish. It includes eight AI routes.

**Big Air** and **Halfpipe** start with a 384-unit run at a 30% grade, one rider, a start and finish, and their own judging settings. They have no race checkpoints or AI routes. Choose **Play course** (F5) to ride and see your score at the finish. Playtesting does not enter a score in the original Hall of Fame.

- **Big Air**: build speed down the middle, hold Jump on the approach and release just before the lip. The course key ends in `ramp/resource_config.txt`.
- **Halfpipe**: steer across the slope and release Jump as you reach a wall. If you reshape the pipe in **Landscape**, keep the two pairs of `Fixplane_Point` markers aligned with the lips. The course key ends in `halfpipe/resource_config.txt`.

Every new course has its own base terrain, editable height and material maps, minimap and four weather settings. Choose **Landscape** to sculpt the slope or **Materials** to paint it. If you move a gate or change the run, adjust any routes and check the minimap separately; Studio does not redraw them. Use **Check track** and **Play course** before sharing.

The renderer generates ground shadows and reads the editable material map at each detail level. Messages about absent baked shadows or `.bin1`–`.bin3` paint levels are expected for a new course. Riders still need their own installed game for skies, textures, object classes, sounds and other shared assets. Share only the new level folder under `data/levels/` in a clean mod folder, not the game installation or recovery files.

### Start from a template

Open a downhill course as your template and save any pending changes. Choose **New track**, then enter a new level ID such as `ridge_north`. Studio switches to `data/levels/ridge_north/tracks/easy/resource_config.txt` in your project. **Open track** switches between installed and project courses. To reopen this track directly, supply its new path and the same project to `--studio`.

The new track starts with the template's placements, weather, AI routes, map and editable height and material grids. It still uses installed base terrain, models, textures, shared material definitions and other resources. It does not copy the template's replays. Start with **Check track**, edit placements and terrain, then **Play course**. For a race with opponents:

```sh
build/boarderzone-native --game-dir "$GAME" --overlay "$PROJECT" \
    --play-course data/levels/ridge_north/tracks/easy/resource_config.txt --arcade
```

A raw project is a [mod folder](mods.md), not a distributable patch. Keep template copies private. Only distribute original material you have the right to share. Test on a separate installation and document any required resources.

## Make and view an edit

1. Search for `Tree_Fir_2`, expand the class and select a numbered placement. The numbers follow file order. **Place a copy** asks for a new `loc`, for example `{338,-205,1115}`. The new record inherits the selected object's other properties. Scenery that omits `quat` keeps its default rotation. Studio does not snap to snow or check clearance.
2. Select a property and choose **Edit value**. Enter original syntax: `1.25` for a scale, `{x,y,z}` for a position or offset, `{w,{x,y,z}}` for a quaternion. The original Y coordinate increases downhill. Authored `Player_Start_Location` slots, start/finish and checkpoint markers can be moved independently; they are not ordinary scenery to duplicate.
3. Search for `Fence`. Edit its quoted name, dimensions, signed variation multipliers for height, width and depth, `location_offset`, flags or individual `control_points`. Select a point to insert another after it or remove one while retaining at least two. A safety spline is not rendered as a row of panels. Mesh patterns and asset references are read-only.
4. Clear the search and choose **night**. In **Level_Data**, edit `Light_Class` (for example `ambient_intensity`, `sun_direction` or fog range) or `Global_Snowing_Class` (flake count, size, box or speed). Zero `flake_scale` hides the flakes without removing them; negative values reverse both axes. Switching weather retains pending edits. Object placements are shared by all variants. To change a camera’s `camera_type`, select the camera under **Camera** and edit the number. Studio preserves signed and fractional values without rounding them to a camera preset.
5. **Undo** and **Redo** cover the last 256 changes across documents, including placement and edits made before saving. **Validate** checks known field values, array and quaternion syntax, fog ordering and changes on disk. It does not certify gameplay, collision, asset completeness or Windows compatibility. **Save** writes only changed documents for all variants. **Reload** reads the saved overlay over the game again and clears history; it asks before discarding unsaved work.
6. **View 3D** opens the [native viewer](rendering.md) on the saved project and selected weather. Press **F** to fly and **Esc** to close. Reopen to see subsequent edits. Markers and safety splines are not visible geometry. A changed start does not move a recorded route. Equivalent command after saving:

```sh
build/boarderzone-native --game-dir "$GAME" --overlay "$PROJECT" --view-course "$COURSE" --weather night
```

**Transform** opens the gizmo for a selected position, offset, quaternion or scale. Drag a colored arrow, ring or square, or enter the numbers directly. **Reset** discards the preview, **Apply** makes a single undoable edit. For regular fences, **Place a copy** replaces the copy's `location_offset`, not the first knot. It keeps the authored control points. The offset is applied after sampling the terrain. You cannot duplicate a recovery spline this way.

**Assets & collisions** shows fitted collision wireframes or unplaced HX models. Filter by name, number or path. Drag to orbit, right-drag to pan, wheel to zoom, **Fit** to reset. **Select in scene** jumps to a placed object. **Check track** reports saved terrain bounds, gates, grid and recovery positions, collision bodies and route issues. It distinguishes missing optional ghosts from errors. This does not prove that a rider can clear a gate or that every route finishes.

For Big Air and Halfpipe, **Check track** and **Play course** also check the judging file and weather settings. Halfpipe needs wall assistance in each weather and two pairs of wall markers. Set `halfpipe = 1` in each `Variable` block and place each marker pair along one lip. A marker pair facing away from the pipe triggers a warning; reverse its endpoints. A fifth marker is ignored. No AI route or guide is required.

Omit `--overlay` to view the unmodified game. Keep a backup before sharing or manually editing a project. Overlays contain whole game-derived resource files, not just your changes; do not redistribute copyrighted data.

**Play course** (F5) opens a solo ride on the saved project using the selected weather. Press Esc to open the ride menu and quit the ride to return to Studio. This uses the same overlay and weather as View 3D, replacing `--view-course` with `--play-course`. Preview-only courses cannot be ridden. Save before launching; changes made during a preview require reopening it.

## Paint snow and other materials

The solid brush edits binary maps only. If a course is using [source masks](terrain.md#authoring-masks-and-cache-choice) instead, Studio refuses to open or save an outdated binary map. Edit the masks in your project overlay instead.

In **Materials**, choose a surface from the course palette. Hover to see the sample and its blend. Wheel to zoom, middle-drag to pan, and left-drag to paint a solid swath. A radius of 1 paints one sample. Each stroke is one undo step. **Save to project** writes the existing binary material map, not new textures or material definitions. Changing the surface can change friction and handling in the playtest. Check which other courses share the map before saving.

Editing preserves untouched tiles. Some original tiles store two independent weights that cannot be represented after a partial repaint. If saving reports this conflict, undo the stroke or repaint the entire affected 16×16 tile. Shared maps need compatible dimensions and palettes.

## Change surface sounds

Choose **Surface sounds**, then a material. Pick an installed AU for riding, canting, jumping or landing. Volume and frequency are multipliers, not percentages. A grey multiplier defaults to 1. **Save to project** affects every course using that material while this overlay is enabled, including the template if it shares that material. Cancel to keep editing. Reload to see changes made outside Studio. A missing material or an unavailable AU must be resolved before that material can be saved.

**Undo** (Ctrl+Z) and **Redo** (Ctrl+Shift+Z or Ctrl+Y) cover sample choices and multiplier edits across all four rows of the current material. Restoring an interrupted draft counts as one edit: undo it to see the saved sounds, then redo it to bring the draft back. Saving, reloading or switching materials starts a new history.

Use `--game-dir "$GAME" --overlay "$PROJECT" --ride-audio "$COURSE"` to check the active cues or `--ride-surface "$COURSE" 734 226` to inspect a spot on the map. Add `--safe-mode` to compare with the original. Use the new course key when checking a downhill variant.

The US `Supreme_Game.dll` references the four sound names at `0x100c3373`, `0x100c351f`, `0x100c36bf` and `0x100c387a`. Zword shows separate riding volume and frequency reads at `0x100c3400` and `0x100c3439`, both defaulting to 1. These settings change material sound cues, not the location of a separate ambient emitter.

## Recover interrupted edits

Studio keeps recovery files inside the project, separate from playable assets. Reopen the same project with the same course and installation. For object and weather edits, the prompt appears when you open Studio or switch to a track with a draft. Cancelling the switch or failing to restore leaves the current track open. For **Landscape**, **Materials**, **AI routes** or **Surface sounds**, reopen the tool you were using. **Restore** brings back unsaved changes for review. **Save** publishes them to the project. **Discard** removes the recovery copy, and **Cancel** leaves it for later.

- Objects and weather have a separate `.boarder-studio-recovery.scene.*` draft for each course. Studio still recognizes a matching older `.boarder-studio-recovery` file. Opening another track leaves that file alone.
- Each tool has a separate `.boarder-studio-recovery.*` file per course. Completed brush strokes and route edits are restored as one undoable change. A drag still in progress is not included. Correct any recovered invalid AI parameters before saving.
- Surface sounds retain the selected material, AU choices and multiplier text, even an unfinished number. Saving still checks sample availability and valid playback rates.

Studio refuses to apply stale or damaged changes. Landscape also checks the underlying height grid and spacing. Older Landscape drafts without that information cannot be restored automatically. If the source changed or an AU was removed, back up the project before resolving the conflict. Use separate project directories for concurrent work.

## File boundaries

The selected `Resource_Config.txt` is never edited. Studio targets `Object_Data.txt` beside it and the available `day`, `cloudy`, `sunset` and `night` `Level_Data.txt` files. Ramp and halfpipe courses use the `Easy` subfolder. Unedited text, comments, unknown fields, numeric spelling and line endings survive. Grey fields and nested blocks are preserved rather than interpreted. Documents are limited to 2 MiB, 8,192 top-level records, 256 direct fields per record and 512 points per fence. Editable values and source blocks for copying are limited to 32 KiB. Some extreme community values may fall outside Studio's validation ranges.

Avoid symlinks, parent traversal, case aliases and directories nested inside one another. Studio refuses conflicting changes on disk instead of silently replacing another editor's work. If that happens, record your unsaved values before reloading. Each changed file is published by rename; a set of files is not a single crash-proof transaction.

Studio does not replace every [original editor command](https://sites.google.com/site/supremesnowboarding/tracks/tutorials/text-tutorial). It cannot edit class definitions or add a new event to a Championship schedule. See the [original-editor research](research.md#the-original-in-game-editor) and [scenery limits](scenery.md).

## Original format evidence

In the supplied Boarder Zone `Supreme_Game.dll` identified in [terrain research](terrain.md), Zword located references to `Level_Data.txt` at `0x1013f044`, `Object_Data.txt` at `0x1013f675`, `quat` at `0x100d37b1`, `Player_Start_Location_Class` at `0x100e0fd5`, `Light_Class` at `0x100dd555`, `ambient_intensity` at `0x100dd5c0`, `sun_direction` at `0x100dd69f` and `safety_spline` at `0x100e2670`. The `control_points` name is referenced at `0x100e26a6` and the literal `control_points = {` followed by a newline at `0x10104236`. These are static string references, not a complete reconstruction of the Windows save path. The supplied Village Easy records show repeated named blocks and the value shapes used above.
