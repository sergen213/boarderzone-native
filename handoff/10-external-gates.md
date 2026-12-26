# 10 · Track external validation and release decisions

Work through the local `goal.md` against the [current audit](../docs/progress.md#release-gate-audit). Use the following order after the source tasks. Mark each check PASS, FAIL, PARTIAL, BLOCKED or NOT TESTED with its exact scope.

1. **External gates.** Hardware Wayland/X11, physical controller, actual high-Hz and 4K frame pacing, Radeon ray tracing, other vendors, Steam Deck, real sound and LAN, separate-distribution ABI checks, remote CI and licensing review remain distinct. Do not infer them from llvmpipe, a dummy audio sink or software timings. Do not use the shared GPU/desktop or initiate publication without permission. If blocked, record the gap and work on independent allowed tasks when the user resumes.

2. When authorized, record actual OS, driver, device, API, resolution, preset and frame-time distribution. Distinguish simulated presentation schedules from a high-refresh display. Compare measurements with the targets in §22, not with software-renderer timings.

3. Reconcile the clean-system and production evidence in [packaging](09-packaging.md) against the original requirements. Keep licensing, platform support, CI outcomes and hardware measurements distinct. A local commit is not approval to push, tag or publish.

4. **Close only on evidence.** Keep [progress](../docs/progress.md) and [known issues](../docs/known-issues.md) accurate. Before any stable claim, audit actual files and fresh check outputs for every goal, not the number of checked-off tasks. Do not include commercial files in commits, handoffs, packages or public reports.

[Handoff index](README.md)
