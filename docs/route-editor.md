# Editing AI routes

## Record a downhill run

Save your course edits, then choose **Record AI route** next to **Play course**. Ride through the finish and return to Studio. The status line shows the saved filename and sample count. Open **AI routes** to inspect the line and adjust its controls. Ordinary **Play course** does not record.

To ride the same saved project from the command line:

```sh
build/boarderzone-native --game-dir "$GAME" \
  --play-course data/levels/village/tracks/easy/resource_config.txt \
  --record-ai-path "$PROJECT"
```

Use an existing project folder outside the game. The recorder loads that folder as the overlay, even for a new course, so omit `--overlay`. Use a solo downhill run or Time Attack, not Arcade, Championship or a network race. A successful report includes `ai_route.key` and `ai_route.points`.

- The recorder adds a point every 50 simulation ticks, starting during the countdown. Repeated starting points are intentional. A jump can add an extra point on the same tick. Extended contact with large scenery can mark the preceding point for full collisions.
- Crossing the finish with at least ten points saves once, **even with a missed checkpoint**. The crossing tick is not sampled. Quitting early writes nothing. Restart before the finish to discard an attempt. Watching a replay never records another line.
- The new file takes the first missing `AI_Path_N.dat` number starting at zero, counting both installed and project files. Filling a gap can also bring higher-numbered routes into use. Nothing replaces an existing route or rewrites `Summary.lst`. A new route is available to the pool, not guaranteed to be selected for the next race.

## Edit individual samples

Open a course in [Boarder Zone Studio](studio.md), save any pending course edits, then choose **AI routes**. The editor looks for `.dat` files directly in that course's `AI_Paths` folder, beside `Object_Data.txt`. Halfpipe and ramp use the `Easy` subfolder. A course without routes gets a message, not a path borrowed from another track. An existing project version takes precedence over the game file.

- Numbered routes appear first in the order rivals load them, starting at zero and stopping at the first missing or unreadable file. Studio lists other files, including routes after a gap, separately at the end.
- Pick a route by filename. The cyan polyline connects samples in file order over a shaded map of the terrain grid. X increases right, Z down, in game units. Green squares mark start, checkpoint and finish placements when present. They indicate centers, not crossing tests.
- The selected sample has a yellow ring. Click a dot or enter its zero-based **Sample** index; the index also lets you select overlapping dots. The center color shows the current tag.
- Zoom with the wheel, pan with the right button and use **Fit** to show the course and entire route. Left-drag a sample, or edit **X** or **Z** and press Enter. Coordinates use the game's single-precision format. Studio accepts positions from −100,000 to 100,000 per axis, including points outside the terrain.
- Choose **Edit control…**, select a **Tag** and enter a **Parameter**. Use a decimal point or scientific notation. **OK** applies both fields as one edit. Changing the tag does not convert the number. Sample 0 accepts all three tags. A rival starts at this sample, so it cannot charge a jump before reaching a jump marker placed there.
- **Undo** and **Redo** cover the last 256 edits on this route. A drag is one edit. **Save** writes just this route into the project, not the installation. You can undo across a save. If a new route cannot open, the current route, its Undo history and its unsaved recovery copy remain available. Switching routes successfully or closing ends that history and asks before discarding unsaved edits. If the file changed on disk, reopen the editor before editing the new version.

## How rivals use controls

The [native championship controller](physics.md#championship-races) reads the last word of each 16-byte record as a single-precision number. These are raw controller inputs, not times or speedometer readings.

- **1 · Speed control** (white): when not charging a jump, a rival can brake if its speed exceeds both 5 and this value. If the *next* parameter is below 10 and the next tag is not 2, it instead learns temporary speed values during the ride. Learning does not rewrite your file.
- **2 · Jump marker** (orange): the rival uses the parameter, its speed and the configured jump setting to decide when to start charging as it approaches the marker. The parameter is not a jump height.
- **3 · Full collisions** (pink): this tag at the current or either of the next two samples blocks a request for simplified collisions. Recovery skips these points when looking for a respawn position. Tag 3 is not a finish marker.

On approach to **any** tag, the next parameter also enters the squat decision: the speed check passes if the value is below 10 or at least the rider's speed. Steering and path bend still matter.

New control values must be finite. You can open a route containing a non-finite parameter and replace it. Moving the point does not repair it: native rivals require at least three samples and finite parameters throughout. Saving preserves sample count, file size, order and every untouched word, including unusual parameter bits. Studio does not rewrite `Summary.lst` or replays. Use [course path validation](path-validation.md) on the saved overlay to inspect geometry and tag counts; that report does not predict opponent behavior. The overlay contains complete game-derived files, not a distributable patch.

## Original format evidence

In the supplied Boarder Zone `Supreme_Game.dll`, Zword shows fourth-word reads for learning and braking at `0x1012ba9b` and `0x1012bb00`, and for jump charging at `0x1012bb9c`. The recovery loop compares the tag against 3 at `0x1012c42a` and `0x1012c43d`. The behavior above describes the native controller, not a guarantee of identical Windows race results.

The supplied Boarder Zone `Supreme_Game.dll` contains the strings `AI_Path_` at `0x101cc0e8` and `/AI_Paths/` at `0x101cd668`. Zword shows a reference to the latter in `Supreme::Enter` at `0x1013f15d`. Studio keeps the existing file names and uses the [AI record format](formats.md#dat-trajectories); it does not infer a new file numbering scheme.
