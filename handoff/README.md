# Boarder Zone / Supreme Snowboarding — resume here

The HUD and shadow changes are included in a private local package check. Start with the [offline comparison scope](../docs/progress.md#offline-comparison-scope) and [release gates](../docs/progress.md#release-gate-audit). The numbered guides remain independent recipes. **This is not a stable release.** No background job or saved shell session is needed to resume.

Start with the private workspace, then open the guide for the next unresolved task. The original requirements remain in the local `goal.md`, intentionally excluded from Git. Keep game data, screenshots, reference binaries and observations private.

For the whole-game rewrite, start from [the function ledger](../docs/progress.md#whole-game-reconstruction) and [private analysis commands](01-workspace.md#whole-image-inventory). Keep original addresses, native behavior and differential tests separate.

## Remaining work, in order

1. [Set up the workspace, isolation and Zword](01-workspace.md)
2. [Check race HUD modes, clocks and geometry](02-race-hud.md)
3. [Explain remaining shadow-map differences](03-shadows.md)
4. [Validate movement, opponents, progression and game modes](04-gameplay.md)
5. [Compare Classic and Enhanced rendering](05-rendering.md)
6. [Verify sound and music timing](06-audio.md)
7. [Test multiplayer synchronization and recovery](07-multiplayer.md)
8. [Validate Studio, user tracks and mods](08-studio-mods.md)
9. [Build clean packages and verify the importer](09-packaging.md)
10. [Track hardware, CI, licensing and release gates](10-external-gates.md)

## Verification recipes

- [Focused Release and sanitizer builds](check-build.md)
- [Five archived motion comparisons](check-motion.md)
- [Private software-rendered image comparisons](check-images.md)

Consult [progress](../docs/progress.md) and [known issues](../docs/known-issues.md) before changing a subsystem. Do not start live gameplay, use the shared desktop or GPU, or publish anything without authorization.
