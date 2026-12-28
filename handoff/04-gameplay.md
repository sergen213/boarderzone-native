# 04 · Validate motion, opponents and game modes

1. Run [the archived comparisons](check-motion.md). For the Village Ramp stance change use `drift.jsonl`, frame 2573 (zero-based poll 2572, movement 2272). Jump was held on polls 556–630. The separate `missed.jsonl` holds Jump on 566–650. See [board clearance](../docs/poses.md#board-clearance) for the measured difference between physical probes, deck geometry and near terrain. A matching original view and LOD remain necessary before changing the pose.

2. **Original behavior.** Resolve remaining motion/pose discrepancies, notably the low-speed Village Ramp board contact appearance at tick 2573. Independently validate AI draw order, lane choices, recoveries, ranking, gate and finish times, trick judging, saved rows, qualification/club progression, restart and post-finish menu transitions. Check all nine downhill tracks plus supported event sites and weather; Special is a preview, not another fully playable course. Validate controller input and saved Windows interchange only with authorized appropriate evidence. See [poses](../docs/poses.md), [physics](../docs/physics.md), [formats](../docs/formats.md).

3. For each edition, capture a mode-by-mode record of selection, countdown, run, completion, score, save/reload and return to menu. Separate native-only solver checks from reference evidence. Do not start new gameplay under the current restriction; mark transitions without archives NOT TESTED. Preserve accepted results before restart and reject incompatible input versions.

4. For AI, compare the same grid, equipment, course, draw order and clock before comparing times. Separate finish classification from on-course rank. Record stalled or disqualified riders instead of treating them as finishes. Keep irregular frame schedule checks separate from actual monitor tests.

[Next: rendering](05-rendering.md) · [Handoff index](README.md)
