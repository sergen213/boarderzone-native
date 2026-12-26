# Build and run focused tests

Start with the variables and isolation rules in [workspace setup](01-workspace.md). Run these commands from the repository root.

Existing build folders were `build` (Release) and `build-sanitize` (Debug ASan+UBSan). If absent, configure them once per [README](../README.md) and [packaging](../docs/packaging.md); if shared, use your own directories and adjust `APP`. Run commands from the root. Use the project's current compiler and dependencies.

```bash
cpu-slot timeout 120 cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cpu-slot timeout 120 cmake -S . -B build-sanitize -G Ninja -DCMAKE_BUILD_TYPE=Debug \
  -DCMAKE_CXX_FLAGS='-fsanitize=address,undefined -fno-omit-frame-pointer'
suites=(hud_layout hud_times hud_prompts hud_tricks ride_meters ride_map race_timing live_ride \
        ride_replay replay_metrics record_book time_attack replay_director trick_tracker arcade network_field)
pattern=$(IFS='|'; printf '^(%s)$' "${suites[*]}")
for builddir in build build-sanitize; do
  targets=("${suites[@]/#/test_}")
  if [[ $builddir == build ]]; then targets+=(boarderzone-native); fi
  cpu-slot -n 4 timeout 420 ninja -C "$builddir" -j4 "${targets[@]}" || break
  private env ASAN_OPTIONS=detect_leaks=0 cpu-slot -n 2 timeout 90 \
    ctest --test-dir "$builddir" --output-on-failure -j2 -R "$pattern" || break
done
private cpu-slot timeout 90 build/test_race_timing "$US" "$EU"
private cpu-slot timeout 90 build/test_live_ride "$US" "$EU"
```

Expected at handoff: **16/16 Release and 16/16 sanitizer**. Both installed-data checks passed. This is not the full suite or a sanitized full game build. Run only the additional affected tests when changing other modules. A skipped private test is not proof.

[Handoff index](README.md)
