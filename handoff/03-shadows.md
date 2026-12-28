# 03 · Explain remaining shadow-map differences

1. **Find the original generation branch.** Use the [private workspace and Zword setup](01-workspace.md). G `1004ab60`, `1004b049`, `1004b200`, `1004b8a0`; native `src/shadow_rays.cpp`, `src/shadow_edges.cpp`, `src/ground_shadows.cpp`, `src/scenery.cpp`. Distinguish absent, incompatible and malformed inputs. Read [ground rendering](../docs/ground.md) and [current evidence](../docs/progress.md#presentation-checks).

2. **Reproduce a baseline.** Deliberately omit an input map in a private copy or in-memory fixture only, generate it, and compare payloads **excluding the 12-byte header**. Store raw native grids in separate private US and EU directories. Easy night mismatches: Village 331/688128, Forest 863/622592, Alpine 761/901120, Practice 3808/245760. Keep the edition, course, weather and source file recorded with each output. See [the per-caster findings](../docs/progress.md#presentation-checks): the first Alpine fence and the last Practice fence explain their native-only samples, not nearby trees. Investigate the original authoring inputs before changing placement or seeds.

3. **Attribute the mismatches.** Compare per-object, per-triangle and terrain contributions separately. Inspect class eligibility, clipping, rounding, placement transforms and missing vs incompatible maps. G `100518b0`/`100534a0`: the embedded two-sided gate collision plane is not evidence of a renderable caster. Adding it in an experiment changed Village to 227 but worsened Forest to 1366; rejected. Never special-case stock bytes. Review Practice separately.

4. **Prove the correction.** Add a failing geometric edge case only after identifying the original rule. Run the affected shadow tests and their callers in both configurations, regenerate the grids, and compare the same [recorded views](check-images.md). Check the missing-map and wrong-dimension paths independently. A lower total on one course is not evidence of a general fix. Record extra and missing samples separately and keep unexplained differences open.

[Next: movement and game modes](04-gameplay.md) · [Handoff index](README.md)
