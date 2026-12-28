# Engine identification

**Confirmed on both supplied builds:** identical `sr.dll`, SHA-256 `7eb24cee148a9cc04e97d7d39027c46ad595f33d542e660560241721a04a15df`. PE version resources say Hybrid Holding Ltd, SurRender3D 1.4x, FileVersion and ProductVersion 1.42.2.5. The runtime includes an Oct 23 1999 18:45:22 string. This version is **not** the game's patch number.

Zword's references to `%d.%d.%d.%d` identify `srCore::srCore`. The 32-bit x86 instructions at preferred VAs `0x1001e38a`–`0x1001e39d` push 5, 2, 0x2a and 1 before the format at `0x100a4c80` and destination, giving **1.42.2.5**. The other reference, near `srStatisticsManager::dump`, is not the constructor. The shipped modules include DirectX6/7, Glide3x, OpenGL and Software2 display drivers, vertex processor DLLs, importers and inspector extensions. Presence is not proof a driver was selected.

`BoarderZ.exe` imports Housemarque and menu/game/server DLLs. The engine family does not identify the terrain format. HMG_3DE contains the HX database signature; Supreme_Game owns course data and movement. See [module and media evidence](compatibility.md), [terrain](terrain.md) and [timing](physics.md).

## What crosses the Hot Rod boundary?

[Hot Rod 1900dc56](https://github.com/sergen213/hotrod-native/tree/1900dc56a494867e5af72ccd9b7a46e5697fe968) uses Cine chunks, a `0xBABEBABE` footer, a `0x648D9409` parameter block and class-specific fields. None of the 326 RIP or 350 imported European disc HX files ends in the required footer magic. All start with `SurRender database file` followed by byte `1A`. The RIP files have a linked chunk table at 428. Sharing an engine name does not make scene readers interchangeable.

| Boundary | Decision |
|---|---|
| Standard image and audio primitives | Reusable in principle; test palette, origin, RLE, alpha, AU framing against original files first. No byte-identical Hot Rod decoding claimed. |
| Case-insensitive VFS, import staging, inspection and tests | Adapt concepts. Separate source and destination; avoid loading a game-specific resource archive. |
| HX database | Dedicated reader under `libs/surrender`, constrained to the measured signature and table layout. Another version requires independent evidence. |
| CMX, LVL, PKG, materials, hierarchy, animation | Not directly compatible. Do not reinterpret a matching numeric ID as a Cine class. UV orientation and transform application need rendered references. |
| Terrain, camera, visibility, lighting, particles, movement, opponent logic | Housemarque-specific until proven otherwise. Y increases down. No transfer of Hot Rod vehicle physics, unit scale or culling assumptions. |
| Vulkan/OpenGL and editor | Reuse the native backends and shared shaders. The editor remains a design reference only. Compare equivalent course captures on both backends and separately against Windows. |

See the [repository audit](repository-audit.md), [reuse matrix](reuse-matrix.md) and [independent model research](https://github.com/wdcossey/absolute-supreme/blob/1d37b05d0996ffbb43c306a6d7ced4fba7bc88b6/docs/research/formats-models.md). No upstream game implementation was copied.
