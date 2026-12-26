# 05 · Compare Classic and Enhanced presentation

1. Use [the recorded image recipe](check-images.md) first. Match the exact camera, simulation tick, edition, weather, renderer, resolution and quality settings. Compare a single change per pair. See [rendering](../docs/rendering.md), [terrain](../docs/terrain.md) and [scenery](../docs/scenery.md).

2. **Presentation and sound.** Compare same-state camera, terrain borders, alpha/cutouts, fog, lamps, sun, board and body shadows, HUD and menus with originals. Check Classic independently of optional effects on both APIs. Include 4:3, 5:4, 16:9, 16:10, 21:9 and 32:9. Check edges, HUD and mouse mapping separately.

3. For lighting, keep Village Easy night as a control. Previous private evidence is in `.local/markers-aDwyUJ7C/`. Compare lamp halos enabled and disabled at samples 0 and 4198.5; at 720×405 the earlier counts were 11 and 18. At 7000 and 10700 no halos were submitted. Do not confuse that with failure to load lights. Check flare history on a static camera separately.

4. Record visible differences and each backend’s own direct-seek result. Cross-backend consistency does not demonstrate original pixel equivalence or hardware performance.

[Next: audio](06-audio.md) · [Handoff index](README.md)
