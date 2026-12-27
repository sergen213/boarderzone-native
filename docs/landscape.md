# Sculpt a course in Boarder Zone Studio

Open a [Studio project](studio.md), save pending placement or weather edits, then choose **Landscape**. The path at the top is the course's existing height delta. Landscape reads saved project files over your installed game; it never writes into the installation.

## Read the map

Each shaded pixel represents one terrain control. Columns increase to the right (X) and rows increase down the map (Z), starting at zero. Move the pointer to see the control's column, row and original-coordinate Y. Smaller Y is higher. The shading shows local slope under a fixed light, not a photograph or the game's weather. The game blends several controls into a [smooth surface](terrain.md), so a single point does not give the exact height of the snow under a rider.

Use the wheel to zoom around the pointer, drag with the middle button to pan, and choose **Fit map** to see the entire grid. Zoom in for small edits. The circle follows the selected control and scales with the map.

## Make an edit

1. Choose **Raise**, **Lower** or **Smooth**. Set **Radius** in grid cells and **Strength** in vertical world units. Radius 1 edits only the centre. Larger brushes fade towards the edge. Strength is the maximum change per stroke, not a rate per second.
2. Click or drag with the left button. A drag fills the gaps between pointer positions. Passing over the same spot in a single stroke uses the strongest coverage rather than stacking changes. Release and paint again to build up more height. Leaving the map ends the stroke.
3. **Smooth** samples an 11×11 square on the surface as it was at the start of the stroke. It gives nearby controls more weight and repeats the edge controls where the square crosses a boundary. Strength limits each neighbour's influence, so extreme values cannot pull the whole area towards them.
4. **Undo** and **Redo** operate on whole strokes, including across saves while Landscape stays open. Older strokes drop out after 128 strokes or about a million edited controls. Closing asks before discarding unsaved changes.
5. Choose **Save to project**, close Landscape and use **View 3D** in Studio to check the result. Reopen Landscape to start from the saved terrain. Objects, routes, materials and start positions are not moved or repainted automatically.

## Shared terrain and safe saves

If several courses use the same delta, Landscape shows a warning and lists the other courses before saving. For example, the original Alpine Easy, Medium and Hard race courses share a delta. Activating the project affects all three. Cancel the save if that is not what you intend. Sharing a base map alone does not imply sharing edits.

Only the existing `height_map_delta_file` is saved as a whole `.bin` in the project. The grid dimensions and untouched sample bytes are preserved, including unusual finite values. Landscape does not clamp the file to `height_map_delta_range`, create missing grids, resample, rewrite the course configuration or change the base height map. Missing, malformed or incompatible terrain cannot be sculpted. If the delta changes on disk while you are editing, saving refuses to overwrite it. Note your edits before closing and reopening. Keep backups and do not redistribute original game resources.
