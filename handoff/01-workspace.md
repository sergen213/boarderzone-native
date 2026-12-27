# 01 · Set up the private workspace

1. Open the existing `BoarderZone-SupremeSnowboarding` checkout. Read [AGENTS.md](../AGENTS.md), the private `goal.md` (intentionally ignored by Git), [known issues](../docs/known-issues.md), the [release gate audit](../docs/progress.md#release-gate-audit) and [architecture](../docs/architecture.md). Check which files have changed since this handoff. Do not reset, clean, delete untracked files or assume every change belongs to this task.
2. Read the current user's instructions. The latest working method is **read code first, use Zword, give independent implementation and test modules to parallel agents, keep names human-readable**. Five owners worked on this pass. Use the current concurrency rules and machine capacity; extra RAM does not increase the six CPU slots available to the project. One integrator owns CMake, shared interfaces, orchestration, and the final checks. Retrieve Hindsight (`recall`) before each work area, including each agent; only one writer at a time (`retain`). Search terms: `Boarder Zone HUD recovery`, `gate terrain optics`, `keyboard_only`, `shadow casters`, `SR_UIT`.
3. Do not launch the original game, a new live race, Wine or a desktop session. Use private source analysis, archived inputs, numerical tests and isolated recorded views. No host GPU, speakers, LAN broadcasts or user profile. Use `cpu-slot -n N timeout … COMMAND` for heavy steps, with the timeout **inside** the slot. Put environment changes on each command, not in the persistent shell. Never benchmark under breakpoints.
4. Keep everything private under `.local/` except the clean native sources, tests and documentation. No proprietary assets, reference images, traces, Windows code, translated machine code, or comparison helpers in the release. Do not modify originals, change access controls, publish, tag, or push. Keep US and EU evidence separate.
5. From the repository root in Bash, set up fresh variables. Do not depend on shell functions or Zword handles from the previous session.

```bash
US="$PWD/.local/Boarder Zone"
EU="$PWD/.local/imported disc"
OUT=$(mktemp -d "$PWD/.local/resume-XXXXXXXX")
APP="$PWD/build/boarderzone-native"
COURSE=data/levels/village/tracks/easy
RAMP=data/levels/village/ramp
private() {
  env -u DISPLAY -u WAYLAND_DISPLAY HOME="$OUT" XDG_CONFIG_HOME="$OUT/config" \
    XDG_DATA_HOME="$OUT/data" XDG_CACHE_HOME="$OUT/cache" SDL_AUDIO_DRIVER=dummy \
    QT_QPA_PLATFORM=offscreen LIBGL_ALWAYS_SOFTWARE=1 "$@"
}
```

These are machine-local paths. If a root is missing, locate the private data or use the [importer](../docs/import.md) with the owner's media. Never substitute another release's DLL or traces. The EU installed **data** directory is not the EU Windows reference binary directory.

## Resolve the original code in Zword

**Locate original code.** Read `help://eval/zword`. Resolve the exact artifacts by `sha256sum "$US/Supreme_Game.dll" '.local/DiscEvidence/setup/Supreme_Game.dll'`. The analyzed game DLLs were US `aa8ad500f5eb12f3b1eeca33a6c103ddfe16cacf7ad4a64bba190312ec278c9e`, EU `3ad6128dcf8f258d0ebc1ba4e1579b8cb5c1cf4a217715756517cf986c44a6f3`. Use installed hashes as `binary_id` for already imported artifacts, not project-relative paths as IDs. Use `find_string`, `xrefs`, `function_at`, `instructions_at`, `decompile` and `read_native_bytes` as needed. Page through partial results. Do not assume one address delta across images. B below means US host executable; G means `Supreme_Game.dll`, not host. Never ship the originals.

## Whole-image inventory

The build does not use this analysis. `python3 tools/native_coverage.py` checks the tracked module identities and source/test links without any game data. To reproduce the private report, use the exact [pinned originals](../tools/native_modules.tsv), Python 3.11+, the Zword CLI with `sweep-*` and `decompile-at`, and radare2. The EU `setup` tree contains the DLLs, **not** the host on the disc. Keep the private store under `.local/`, not inside an installation.

```bash
analysis="$PWD/.local/native-decomp"
reference="$PWD/.local/DiscEvidence"
systemd-run --user --scope -q -p MemoryMax=12G -p MemorySwapMax=0 cpu-slot -n 3 timeout 2400 \
  env PYTHONDONTWRITEBYTECODE=1 python3 tools/decompile_game.py "$US" "$reference/setup" \
    "$reference/disc/data/Supreme.exe" "$analysis" --workers 3
systemd-run --user --scope -q -p MemoryMax=12G -p MemorySwapMax=0 cpu-slot -n 3 timeout 1800 \
  python3 tools/native_coverage.py "$analysis" --verify 3
```

Rerun the first command to resume interrupted modules. `--refresh` rechecks the sweep and rebuilds module reports, reusing the private Zword artifacts. Omit `--verify 3` on the second command for a quick count without reading every saved artifact. `coverage.tsv` in the private directory lists the module, edition, preferred address, discovery source, decompiler status, native status, source/test paths, artifact ID and image hash. Use the last two with the address to inspect a saved result:

```bash
zword read-decompilation --store "$analysis/store" "$image_hash" "$address" "$artifact_id" --limit 64
```

Prioritize `unmapped` gameplay functions and partial links in the relevant subsystem. Check actual boundaries, callers and dispatch slots; an aligned address can be a branch target rather than a function. Record each reviewed function once per distinct image in [native_functions.tsv](../tools/native_functions.tsv). Use `BOTH` only for a byte-identical module. Keep limitations in the evidence column; mark a slice of a larger routine `partial`. A test path is a place to exercise native behavior, not an assertion that the entire original function has been compared.

[Next: race HUD](02-race-hud.md) · [Handoff index](README.md)
