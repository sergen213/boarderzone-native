# Inspect recorded images without live gameplay

Start with the variables and isolation rules in [workspace setup](01-workspace.md). Run these commands from the repository root.

The latest [strict comparison](../docs/progress.md#release-gate-audit) has 77,362 differing pixels across 136 pairs. All 136 pairs still fail exact comparison. Keep both the exact masks and the color deltas; do not increase the threshold to get a pass.

Use only the private software path. If its software driver or Xvfb is unavailable, stop this check and report it; do not silently switch to a physical GPU or desktop. `tests/mesa-display.sh` sets up private X11. Recreate `OUT` before repeating: captures refuse to overwrite files.

```bash
mesa() {
  cpu-slot -n 2 timeout -k 4 120 env PATH="$PWD/.local/software/usr/bin:$PATH" \
    LD_LIBRARY_PATH="$PWD/.local/software/usr/lib" LVP_ICD="$PWD/.local/private-lvp.json" \
    bash tests/mesa-display.sh env LP_NUM_THREADS=2 HOME="$OUT" "$@"
}
mesa bash tests/compare-renderers.sh "$APP" "$US"
for backend in opengl vulkan; do
  root=$US; if [[ $backend == vulkan ]]; then root=$EU; fi
  mesa "$APP" --game-dir "$root" --view-course "$COURSE/resource_config.txt" --weather night \
    --headless --renderer="$backend" --width 1024 --height 768 --hud --sample 1800.5 \
    --compare "$COURSE/replays/replay_1.dat" --dump-frame "$OUT/$backend.png" > "$OUT/$backend.json" || break
  jq '.hud' "$OUT/$backend.json"
done
```

1. Inspect images, not only JSON. The recorded primary clock was 1392 hundredths and speed about 106.609 km/h (displayed 106). The comparison has its own clock. The renderer comparison script passed including same-backend direct seek vs sequential and movie checks; cross-backend normalized RMSE was about 0.000874, or 0.000889 with shadows. Not Windows parity.
2. For override checks, repeat with a **new** capture path and `--overlay DIR`. Private fixtures in `.local/hud-dsc4JKtm/` are `saved`, `hide`, `change`, `broken`. `saved` is the archived US HUD config and should give byte-identical images to defaults on each respective backend. `hide` disables backgrounds, `change` moves speed and flips right-bar UVs; both must alter pixels, not timing. `broken` must report the missing panel. Keep all other arguments constant.
3. Private handoff evidence: `.local/hud-dsc4JKtm/{build.tests,build-sanitize.tests,install.log,framepairs.log,cli.jpg,panels.jpg}`, individual frames under `cli-us`, `cli-eu`, `us4x3`, `eu4x3`, `us5x4`, `eu32x9`. US original comparisons: `.local/observation/truck-M5ZSGH/downhill.png`, `motion-u0X03r/realride.png`, `retry-q0FIkB/slope.png`, `finish-BuTN3P/lastpractice.png` relative to `.local/observation/` for the last three. Saved layout: `.local/observation/finish-bcdPW0/home/Game/Data/GENERAL/HUD_Config.txt`. Account for viewport origins, crops and differing moments. These are private visual references, not redistributable fixtures.

[Handoff index](README.md)
