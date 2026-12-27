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

The build does not use this analysis. `python3 tools/native_coverage.py` checks the tracked module identities, [original rules](../tools/original_rules.tsv) and [native links](../tools/native_functions.tsv) without any game data. To reproduce both views, use the exact [pinned originals](../tools/native_modules.tsv), Python 3.11+, the Zword CLI with `sweep-*` and `decompile-at`, radare2, GNU objdump and Ghidra (tested with 12.2). The EU `setup` tree contains the DLLs, **not** the host on the disc. Keep all outputs under `.local/`, outside the installations. Omit all `independent_decomp.py` commands for a Zword-only workspace. Use `--launcher /path/to/analyzeHeadless` if the launcher is not named `ghidra-analyzeHeadless`.

```bash
analysis="$PWD/.local/native-decomp"
reference="$PWD/.local/DiscEvidence"
systemd-run --user --scope -q -p MemoryMax=12G -p MemorySwapMax=0 cpu-slot -n 3 timeout 2400 \
  env PYTHONDONTWRITEBYTECODE=1 python3 tools/independent_decomp.py "$US" "$reference/setup" \
    "$reference/disc/data/Supreme.exe" "$analysis" --workers 3
systemd-run --user --scope -q -p MemoryMax=12G -p MemorySwapMax=0 cpu-slot -n 3 timeout 2400 \
  env PYTHONDONTWRITEBYTECODE=1 python3 tools/decompile_game.py "$US" "$reference/setup" \
    "$reference/disc/data/Supreme.exe" "$analysis" --workers 3
systemd-run --user --scope -q -p MemoryMax=12G -p MemorySwapMax=0 cpu-slot -n 3 timeout 2400 \
  env PYTHONDONTWRITEBYTECODE=1 python3 tools/independent_decomp.py "$US" "$reference/setup" \
    "$reference/disc/data/Supreme.exe" "$analysis" --workers 3 --seeded
systemd-run --user --scope -q -p MemoryMax=12G -p MemorySwapMax=0 cpu-slot -n 3 timeout 2400 \
  env PYTHONDONTWRITEBYTECODE=1 python3 tools/independent_decomp.py "$US" "$reference/setup" \
    "$reference/disc/data/Supreme.exe" "$analysis" --workers 3 --interior
systemd-run --user --scope -q -p MemoryMax=12G -p MemorySwapMax=0 cpu-slot -n 3 timeout 1800 \
  python3 tools/native_coverage.py "$analysis" --verify 3
```

Each pass resumes by image hash. Run independent discovery first, then Zword, then the seeded and interior passes in order. `decompile_game.py --refresh` rechecks the sweep and rebuilds reports using saved artifacts. When the set of starts changes, move the affected image’s `.starts`, `.tsv` and `.txt` files from `seeded/` and `interior/` to a private backup before regenerating them. Omit `--verify 3` for a quick count without reading back every Zword artifact.

`independent/` holds Ghidra's own entries, including exception handlers. `seeded/` uses a fresh import without auto-analysis for Zword starts outside those bodies. `interior/` uses a separate import for starts inside bodies from either pass. It never splits the earlier results. `coverage.tsv` preserves the original `containing_body` even when there is a separate `interior` rendering. The latter can begin at a shared branch, so it does not establish a second callable function.

Each per-image `.tsv` indexes a private `.txt` by byte offset and size. `rendered` means the decompiler produced text without a reported warning, not that its inferred types, targets or control flow are correct. `warning` retains the diagnostic, `failed` is not a decompilation and `not_created` means Ghidra did not establish a body at that address. A named import jump or stream lifetime helper in `runtime_role` is not a Linux rewrite.

`startup_role` identifies the CRT startup slot and the exit-registration path. Where both ends use the same string buffer or circular list sentinel, it also identifies the initializer and exit callback. An unnamed static object gets only the dispatch and registration roles. A string label comes from the private image; it does not establish how the rest of the game uses that string.

For `Supreme_Game.dll`, `scene_role` links the startup table, name binding, exit registration and guarded destructor to the same object. The shared destructor (US `100d9e90`, EU `100d9df0`) calls itself to destroy a removed list head. The alternate decompiler can misread that call as a position-independent branch in each exit callback. The private index preserves the warning. A factory may have several registered names; a method may have several owning tables. Only the compact constructors with verified base calls, table stores and deleting destructors supply method identities. Use `original_rule` to distinguish a reviewed behavior from a recovered name or slot.

`function_name` gives the most specific available description, preferring reviewed original behavior, then the native rule, a validated class teardown or forwarding path, a Ghidra name or a recognizable import, stream or registration role. `name_source` records the evidence. Blank means the method's purpose is still unknown. `runtime_role` preserves full import names even where the display name omits the signature.

`container_role` identifies exact copies of reviewed operations such as counting entries, advancing an iterator or copying a range. It supplies a name only when no stronger name exists. An identical body establishes the operation, not the type of object stored in a particular list. These matches neither discover new starts nor count as native rewrites.

`forwarded_from` identifies an indexed entry that jumps across eleven padding bytes to the next aligned function. The link is recorded even when both starts were already known. Only a pointer-table source can supply a missing destination under the `forward` origin. Review the destination separately: it may return immediately, initialize data or forward again.

`surrender_role` identifies renderer class operations and heap helpers. A class name alone is insufficient: check the method body, table offsets, imports and registration operands together. Heap calls identify allocation sizes or release behavior, not the stored element type. These labels do not change the original or native status.

`class_slot` lists primary and secondary virtual tables and offsets, including shared methods. `lifetime_role` distinguishes destruction from optional storage release. `receiver_role` identifies a call through a base interface when the code adjusts the object pointer by exactly the offset in the class hierarchy. Its target is in the same image. `scene_role` gives scene registrations independently. `scene_hook` identifies the load and cleanup callbacks of scene initializers, including callbacks that return immediately. A slot alone does not name a method. Names are not unique; never match editions by name alone.

**Before assigning work**, check the edition, module and start in both tracked ledgers and the current `coverage.tsv`. Read the existing implementation, callers and tests, including local changes. An `unmapped` row can still have working C++ under another entry. A partial decompiler result does not by itself justify revisiting a rewritten rule. Assign only a missing behavior, a specific open question or a demonstrated discrepancy. Keep existing evidence and distinguish corrections from newly discovered starts.

`coverage.tsv` retains the original Zword status and native status separately. Reuse the stored result before asking for new analysis. Use its last two fields with the preferred address to inspect a pinned result:

```bash
zword read-decompilation --store "$analysis/store" "$image_hash" "$address" "$artifact_id" --limit 64
```

Prioritize `unmapped` gameplay functions and partial links. Check boundaries, callers and dispatch slots; an aligned address can be a branch target. Record original semantics separately in `original_rules.tsv`, with `-` in `remaining` only when the named rule has no known open question. Add a native link only for behavior present in the source. Use one row per distinct image and start in each ledger, `BOTH` only for byte-identical modules. A slice or deliberate difference is `partial`. A test path identifies where to exercise native behavior, not an original-versus-native comparison.

[Next: race HUD](02-race-hud.md) · [Handoff index](README.md)
