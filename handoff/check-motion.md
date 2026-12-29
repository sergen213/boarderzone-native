# Compare archived motion without starting a race

Start with the variables and isolation rules in [workspace setup](01-workspace.md). Run these commands from the repository root.

These are archived **US-only** inputs. Do not substitute EU media. `--verify-ride` reads observation files; it does not use a live keyboard or camera. If a trace is absent, record that gap. Do not start Wine to replace it without permission.

```bash
for name in drift missed runout goofy downhill; do
  config="$RAMP/resource_config.txt"
  trace=".local/observation/bigair-fQiisV/$name.jsonl"
  extra=()
  case $name in
    goofy) config="$COURSE/resource_config.txt"; trace=.local/observation/goofy-hHvYWc/motion.jsonl; extra=(--goofy);;
    downhill) config="$COURSE/resource_config.txt"; trace=.local/observation/finish-bcdPW0/home/motion.jsonl;;
  esac
  private cpu-slot timeout 90 "$APP" --game-dir "$US" --verify-ride "$config" \
    data/characters/akiko/plrcnf.txt data/boards/board_1/boardcnf.txt night "$trace" \
    "${extra[@]}" > "$OUT/$name.json" || break
  jq -ce --arg name "$name" 'select(.status=="PASS" and .keyboard_only.exact_motion_prefix==.ticks) |
      [$name,.ticks,.keyboard_only.exact_motion_prefix]' "$OUT/$name.json" || break
done
```

Expected prefixes: drift 2700, missed 2390, runout 2194, goofy 420, downhill 18652. All five matched at handoff (26,356 ticks). If a prefix shrinks, isolate the **first** mismatching state and compare stores, operation order and branching in Zword. Do not retune later outputs. Such matches do not prove original AI, animation, image, audio or scoring parity.

## Collision at the snowline

The US and EU `Supreme_Game.dll` images (`aa8ad500f5eb…`, `3ad6128dcf8f…`) both call `V3_M3x3_Mul_V3_Add` at `10003212` and `10003312` when selecting a separation face. In the shared HTL image (`d47bdbedcc6d…`), `10005b90` sums Z, Y, then X before adding the object origin and storing each world component. This probe does not apply mesh scale. Both game images require at least one vertex strictly above the terrain (`10003238–1000324b` and `10003338–1000334b`); a flush face does not qualify.

The `ride_objects` regression distinguishes a grazing face that pushes the rider left from a flush or buried face that cannot push along its normal. This is a focused static reconstruction, not an EU motion capture.

[Handoff index](README.md)
