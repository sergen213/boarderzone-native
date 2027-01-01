#!/usr/bin/env bash
# Private, opt-in original media test. All captures are temporary.
set -euo pipefail
if (( $# != 2 )); then echo 'Usage: tests/compare-renderers.sh EXECUTABLE GAME_DIR' >&2; exit 2; fi
work=$(mktemp -d)
trap 'rm -rf -- "$work"' EXIT
program=$1
game=$2
course=data/levels/village/tracks/easy
common=(--game-dir "$game" --view-course "$course/resource_config.txt" --weather night
        --headless --width 512 --height 288 --tracks --wind -2 --enhanced
        --powder --smooth-camera --snow-density 150 --haze 30 --hud
        --compare "$course/replays/replay_1.dat")
with_rider=("${common[@]}" --rider data/characters/akiko/plrcnf.txt data/boards/board_1/boardcnf.txt)
# Two is a valid MSAA count but not a ray budget.
status=0
"$program" "${with_rider[@]}" --renderer=opengl --sample 1800.5 --ray-samples 2 \
    >/dev/null 2>"$work/invalid-budget" || status=$?
(( status == 1 ))
grep -q -- '--ray-samples' "$work/invalid-budget"
window=(--game-dir "$game" --view-course "$course/resource_config.txt" --weather night
        --width 160 --height 90 --recording "$course/replays/replay_1.dat" --sample 1796.5
        --benchmark 5 --benchmark-window --profile-frames)
status=0
"$program" "${window[@]}" --renderer=opengl --headless >/dev/null 2>"$work/invalid-window" || status=$?
(( status == 1 ))
grep -q -- '--benchmark-window' "$work/invalid-window"
status=0
"$program" "${window[@]}" --frame-limit 29 >/dev/null 2>"$work/invalid-cap" || status=$?
(( status == 1 ))
grep -q -- '--frame-limit' "$work/invalid-cap"
for backend in opengl vulkan; do
    prefix=$work/$backend
    # The private Xvfb display tests present-to-present timing, not monitor scanout.
    "$program" "${window[@]}" --renderer="$backend" --frame-limit 40 >"$prefix-window.json"
    jq -e --arg backend "$backend" '.renderer == $backend and .benchmark_window == true and .frame_limit_fps == 40 and
        .video_driver == "x11" and has("display_refresh_hz") and .frames == 5 and
        (.presentation_interval_ms | type == "array" and length == 5 and .[0] == null and
            all(.[1:][]; type == "number" and . > 0)) and
        (.frame_profile | map(.sample)) == [1796.5, 1797.5, 1798.5, 1799.5, 1800.5]' \
        "$prefix-window.json" >/dev/null
    "$program" "${with_rider[@]}" --renderer="$backend" --sample 1800.5 --dump-frame "$prefix.png" >"$prefix.json"
    "$program" "${with_rider[@]}" --renderer="$backend" --sample 1798.5 --benchmark 3 --profile-frames \
        --dump-frame "$prefix-sequential.png" >"$prefix-sequential.json"
    cmp "$prefix.png" "$prefix-sequential.png"
    jq -e '.frames == 3 and (.frame_ms | length) == .frames and (.gpu_ms | length) == .frames and
        (has("benchmark_window") or has("video_driver") or has("display_refresh_hz") or
            has("presentation_interval_ms") | not) and
        (.gpu_ms | map(select(. != null)) | length) == .gpu_timing_samples and
        (.gpu_source_frame | type == "array") and (.gpu_source_frame | length) == .frames and
        (.gpu_source_frame | map(select(. != null)) | unique | length) == .gpu_timing_samples and
        (.gpu_pass_ms | type == "array") and (.gpu_pass_ms | length) == .frames and
        (. as $report | all(range(.frames); . as $i |
            $report.gpu_ms[$i] as $total | $report.gpu_pass_ms[$i] as $passes |
            $report.gpu_source_frame[$i] as $source |
            if $total == null then $passes == null and $source == null
            else ($source | type == "number" and . == floor and . >= 1 and . <= $i) and
                ($passes | type == "object") and
                all($total, $passes.shadow, $passes.scene, $passes.sprites, $passes.compute; type == "number" and . >= 0)
            end)) and
        (.frame_ms | sort | .[1]) == .submit_and_present_ms.p50 and
        (.frame_ms | max) == .submit_and_present_ms.max and
        ((.mean_cpu_ms | del(.prepare) | add) - .mean_submit_and_present_ms | fabs) < 0.00001 and
        (.last_frame_draws | add) == .draw_calls and .last_frame_draws.sprites > 0 and
        .uploads.mesh_bytes > 0 and .uploads.texture_bytes > 0 and
        .builds.pipelines > 0 and .builds.shader_stages > 0 and
        (if .renderer == "vulkan" then .builds.pipeline_cache_hits > 0 else
         (.builds | has("pipeline_cache_hits") | not) end)' "$prefix-sequential.json" >/dev/null
    jq -e '
        def nonnegative: type == "number" and . >= 0;
        def count: nonnegative and . == floor;
        def draws: {draw_calls, triangles, visible_objects, visible_terrain};
        def cumulative($final):
            .[-1] == $final and all(.[]; keys == ($final | keys)) and
            (. as $rows | all($final | keys[]; . as $key |
                [$rows[][$key]] | all(.[]; nonnegative) and . == sort));
        . as $report | .frame_profile as $frames |
        ($frames | type == "array") and ($frames | map(.sample)) == [1798.5, 1799.5, 1800.5] and
        (has("device_heap_usage_bytes") == has("device_heap_budget_bytes")) and
        (if has("device_heap_budget_bytes") then
            .renderer == "vulkan" and (.device_heap_budget_bytes | count and . > 0)
         else true end) and
        all(range(.frames); . as $i | $frames[$i] |
            (.cpu_ms | keys) == ($report.mean_cpu_ms | keys) and all(.cpu_ms[]; nonnegative) and
            (((.cpu_ms | del(.prepare) | add) - $report.frame_ms[$i]) | fabs) < 0.00001 and
            all(draws[]; count) and
            (. as $frame | all("process_rss_kib", "device_heap_usage_bytes", "device_heap_budget_bytes"; . as $key |
                if $report | has($key) then $frame[$key] | count else $frame | has($key) | not end))) and
        all(.mean_cpu_ms | keys[]; . as $stage |
            (([$frames[].cpu_ms[$stage]] | add) / $report.frames - $report.mean_cpu_ms[$stage] | fabs) < 0.00001) and
        ($frames[-1] | draws) == draws and
        ($frames | map(.uploads) | cumulative($report.uploads)) and
        ($frames | map(.builds) | cumulative($report.builds))' "$prefix-sequential.json" >/dev/null
    jq -e --arg backend "$backend" '.renderer == $backend and .sample == 1800.5 and .visible_objects > 0 and
        .visible_terrain > 0 and .sky_draws > 0 and .active_lamps > 0 and .snowflakes > 0 and
        .powder_particles > 0 and (.powder_shadows | not) and .smooth_camera and .visible_trace_segments > 300 and
        .riders_submitted == 2 and .contact_boards == 1 and .hud.elapsed_ticks == 1393.5 and .hud.centiseconds == 1393 and
        .hud.speed_kmh > 0' "$prefix.json" >/dev/null
    # A constant framebuffer would otherwise compare perfectly.
    magick identify -format '%[fx:standard_deviation]\n' "$prefix.png" | awk '$1 > 0.02 {valid=1} END {exit !valid}'
    # Require a visible rider, not just two successful mesh submissions.
    "$program" "${common[@]}" --renderer="$backend" --sample 1800.5 --dump-frame "$prefix-empty.png" >"$prefix-empty.json"
    magick "$prefix.png" "$prefix-empty.png" -compose difference -composite \
        -colorspace gray -threshold 3% -format '%[fx:mean]\n' info: | awk '$1 > .001 {visible=1} END {exit !visible}'
    printf '%s: seek and successive frames agree\n' "$backend"
    # Course shots follow the same recording and HUD, not the chase filter.
    # A cut or a partial rail tick must not depend on the last painted frame.
    shots=("${with_rider[@]}" --renderer="$backend" --course-cameras)
    "$program" "${shots[@]}" --sample 1800.5 --dump-frame "$prefix-rail.png" >"$prefix-rail.json"
    "$program" "${shots[@]}" --sample 1798.5 --benchmark 3 \
        --dump-frame "$prefix-rail-step.png" >"$prefix-rail-step.json"
    cmp "$prefix-rail.png" "$prefix-rail-step.png"
    jq -se '.[0].camera_eye != .[1].camera_eye and .[0].hud == .[1].hud and
        all(.[]; has("frame_profile") | not) and (.[2].gpu_source_frame | length) == 3 and
        (.[1:] | all(.[]; .course_cameras and (.chase_camera or .smooth_camera or .first_person | not)
            and .riders_submitted == 2) and
            (map({sample, camera_eye, camera_forward, roll_radians, hud}) | .[0] == .[1]))' \
        "$prefix.json" "$prefix-rail.json" "$prefix-rail-step.json" >/dev/null
    printf '%s: course cameras agree on direct and sequential playback\n' "$backend"
    # Replay_3 moves 31 metres in a single step. The first-person eye
    # must not travel through the mountain or report the warp as speed.
    recovery=("${with_rider[@]}" --renderer="$backend" --recording "$course/replays/replay_3.dat" --camera 4)
    for tick in 8308 8308.5 8309.5; do
        "$program" "${recovery[@]}" --sample "$tick" --dump-frame "$prefix-cut-$tick.png" >"$prefix-cut-$tick.json"
    done
    jq -se 'all(.[]; .first_person) and (.[0].camera_eye == .[1].camera_eye) and
        (.[0].camera_forward == .[1].camera_forward) and .[2].camera_eye != .[1].camera_eye and
        (.[1].hud.elapsed_ticks - .[0].hud.elapsed_ticks == 0.5) and
        (.[0].hud | has("speed_kmh") | not) and (.[1].hud | has("speed_kmh") | not) and
        .[2].hud.speed_kmh > 0 and .[2].hud.speed_kmh < 100' \
        "$prefix-cut-8308.json" "$prefix-cut-8308.5.json" "$prefix-cut-8309.5.json" >/dev/null
    printf '%s: recovery holds the eye without stopping the clock\n' "$backend"
    # Meter the world before the HUD, including when the final image must
    # resolve multisampling. A cut must not inherit the old frame's light.
    # 4198.5 looks into the lamp pool. The dark turn at 1800.5 has
    # no qualifying highlights and cannot be a positive bloom control.
    for effect in no-bloom bloom auto-exposure; do
        "$program" "${with_rider[@]}" --renderer="$backend" --sample 4198.5 "--$effect" \
            --dump-frame "$prefix-$effect.png" >"$prefix-$effect.json"
        if [[ $effect == no-bloom ]]; then continue; fi
        magick "$prefix-no-bloom.png" "$prefix-$effect.png" -compose difference -composite \
            -colorspace gray -threshold 1% -format '%[fx:mean]\n' info: |
            awk '$1 > .0001 {visible=1} END {exit !visible}'
    done
    jq -se '(map({bloom, auto_exposure}) ==
            [{bloom:false,auto_exposure:false},{bloom:true,auto_exposure:false},{bloom:false,auto_exposure:true}]) and
        (map({sample,camera_eye,camera_forward,hud}) | .[0] == .[1] and .[1] == .[2])' \
        "$prefix-no-bloom.json" "$prefix-bloom.json" "$prefix-auto-exposure.json" >/dev/null
    "$program" "${recovery[@]}" --sample 8309.5 --bloom --auto-exposure --no-bloom --no-auto-exposure \
        --dump-frame "$prefix-light-off.png" >"$prefix-light-off.json"
    cmp "$prefix-cut-8309.5.png" "$prefix-light-off.png"
    post=("${recovery[@]}" --width 513 --height 289 --msaa 4 --bloom --auto-exposure)
    "$program" "${post[@]}" --sample 8309.5 --dump-frame "$prefix-post.png" >"$prefix-post.json"
    "$program" "${post[@]}" --sample 8308.5 --benchmark 2 \
        --dump-frame "$prefix-post-step.png" >"$prefix-post-step.json"
    cmp "$prefix-post.png" "$prefix-post-step.png"
    jq -se 'all(.[]; .bloom and .auto_exposure) and .[1].frames == 2 and
        (map({sample,camera_eye,camera_forward,hud}) | .[0] == .[1])' \
        "$prefix-post.json" "$prefix-post-step.json" >/dev/null
    printf '%s: independent world lighting controls and post-cut MSAA agree\n' "$backend"
    # The deck is diagonal here. Below the tail (outside the rider and
    # its shadow), x=500..539 is cut snow; x=630..659 is outside the bed.
    # A darkened strip following just the rider's centre reverses the two.
    tilted=(--game-dir "$game" --view-course "$course/resource_config.txt" --renderer="$backend"
            --recording "$course/replays/replay_0.dat" --sample 4149.5 --camera 1 --weather day
            --rider data/characters/akiko/plrcnf.txt data/boards/board_1/boardcnf.txt
            --headless --width 1280 --height 720 --enhanced --no-powder)
    for track in tracks no-tracks; do
        "$program" "${tilted[@]}" "--$track" --dump-frame "$prefix-tail-$track.png" >"$prefix-tail-$track.json"
    done
    magick "$prefix-tail-no-tracks.png" "$prefix-tail-tracks.png" -alpha off -compose MinusSrc -composite \
        -crop 160x40+500+676 +repage -colorspace Gray -depth 8 gray:- | od -An -v -tu1 |
        awk '{
            for (i=1; i<=NF; ++i) {
                x=n++ % 160
                if (x < 40) tail += $i
                if (x >= 130) centre += $i
            }
        } END { exit !(n == 6400 && tail / 1600 > 20 && centre / 1200 < 10) }'
    printf '%s: off-axis cut follows the tail, not the body centre\n' "$backend"
    # Replay_0 returns to ground at 8738. Exercise both the held-in-place
    # cut and the moving cloud, independently of each other and of snowfall.
    landing=(--game-dir "$game" --view-course "$course/resource_config.txt" --renderer="$backend"
             --headless --weather day --width 768 --height 432 --camera 3 --distance 2.4 --fov 62
             --rider data/characters/akiko/plrcnf.txt data/boards/board_1/boardcnf.txt --enhanced --no-snow)
    for mode in both pressed clean; do
        switches=()
        if [[ $mode != both ]]; then switches+=(--no-powder); fi
        if [[ $mode == clean ]]; then switches+=(--no-tracks); fi
        "$program" "${landing[@]}" --sample 8746.5 "${switches[@]}" \
            --dump-frame "$prefix-$mode.png" >"$prefix-$mode.json"
    done
    # Keep the spray itself identical. Only snow under the sunward path
    # through its density field should grow darker.
    "$program" "${landing[@]}" --sample 8746.5 --no-powder-shadows \
        --dump-frame "$prefix-unshaded.png" >"$prefix-unshaded.json"
    jq -se '.[0].powder_shadows and (.[1].powder_shadows | not) and
        (.[2].powder_shadows | not) and .[1].powder_volume and
        (map({powder_clumps, board_snow_mean, snow_trench_mm, snow_rim_mm}) | .[0] == .[1])' \
        "$prefix-both.json" "$prefix-unshaded.json" "$prefix-pressed.json" >/dev/null
    magick "$prefix-unshaded.png" "$prefix-both.png" -compose MinusSrc -composite \
        -colorspace gray -threshold 1% -format '%[fx:mean]\n' info: | awk '$1 > .00001 && $1 < .05 {local=1} END {exit !local}'
    # Hold the cut still. Skylight should change locally below the deck,
    # not across the course or below the translucent comparison rider.
    "$program" "${landing[@]}" --sample 8746.5 --no-powder --no-contact-shadows \
        --dump-frame "$prefix-open.png" >"$prefix-open.json"
    jq -se '.[0].contact_boards == 1 and .[1].contact_boards == 0 and
        (map({snow_trench_mm, snow_rim_mm, board_settle_mm}) | .[0] == .[1])' \
        "$prefix-pressed.json" "$prefix-open.json" >/dev/null
    magick "$prefix-pressed.png" "$prefix-open.png" -compose difference -composite \
        -colorspace gray -threshold 1% -format '%[fx:mean]\n' info: | awk '$1 > .00001 && $1 < .05 {local=1} END {exit !local}'
    # Exercise a sustained burst of grain instances, not just clumps near the board.
    jq -e '.powder_mist > 16383' "$prefix-both.json" >/dev/null
    # The base picks up more powder than the exposed face on this landing.
    # A uniform coat or swapped deck axes must not pass on clump counts alone.
    jq -e '.powder_clumps > 0 and .powder_volume and .snow_contact_cells > 0 and
        .board_snow_mean.top >= 0 and .board_snow_mean.sole > .board_snow_mean.top and
        .board_snow_coat > .board_snow_mean.sole' "$prefix-both.json" >/dev/null
    jq -e '(.powder_volume | not) and .powder_clumps == 0 and .board_snow_coat == 0 and
        .snow_trench_mm > 0 and .snow_rim_mm > 0' \
        "$prefix-pressed.json" >/dev/null
    jq -e '.snow_contact_cells == 0 and .powder_particles == 0' "$prefix-clean.json" >/dev/null
    for mode in both clean; do
        magick "$prefix-$mode.png" "$prefix-pressed.png" -compose difference -composite \
            -colorspace gray -threshold 2% -format '%[fx:mean]\n' info: | awk '$1 > .0001 {visible=1} END {exit !visible}'
    done
    "$program" "${landing[@]}" --sample 8736.5 --benchmark 11 --dump-frame "$prefix-touchdown.png" >"$prefix-touchdown.json"
    if [[ $backend = opengl ]]; then
        # Only the tail of the four-slot timer ring may still be outstanding.
        jq -e '
            def measured: type == "number" and . >= 0;
            . as $report | .frames == 11 and .gpu_timing_samples >= .frames - 4 and
            all(.gpu_ms, .gpu_pass_ms, .gpu_source_frame; type == "array" and length == $report.frames) and
            (.gpu_source_frame | map(select(. != null))) == [range(1; .gpu_timing_samples + 1)] and
            all(range(.frames); . as $i |
                $report.gpu_source_frame[$i] as $source |
                $report.gpu_ms[$i] as $total | $report.gpu_pass_ms[$i] as $passes |
                if $source == null then $total == null and $passes == null
                else ($i + 1 - $source) as $age | $age >= 1 and $age <= 4 and
                    all($total, $passes.shadow, $passes.scene, $passes.sprites, $passes.compute; measured)
                end)' "$prefix-touchdown.json" >/dev/null
    fi
    jq -se 'map({board_snow_mean, board_snow_coat, powder_mist, powder_clumps}) | .[0] == .[1]' \
        "$prefix-both.json" "$prefix-touchdown.json" >/dev/null
    cmp "$prefix-both.png" "$prefix-touchdown.png"
    printf '%s: carved surface, touchdown cloud and direct seek agree\n' "$backend"
    # This live board crosses mixed snow and rock. Old or rival tracks
    # alone must not pass: measure the local deck and compare the actual cut.
    arcade=(--game-dir "$game" --play-course "$course/resource_config.txt" --renderer="$backend"
            --rider data/characters/akiko/plrcnf.txt data/boards/board_1/boardcnf.txt --name Player
            --headless --width 704 --arcade --arcade-seed 17 --enhanced)
    ride=("${arcade[@]}" --weather night --height 440 --sample 795)
    "$program" "${ride[@]}" --dump-frame "$prefix-ride.png" >"$prefix-ride.json"
    "$program" "${ride[@]}" --no-tracks --dump-frame "$prefix-firm.png" >"$prefix-firm.json"
    jq -se '.[0].airborne == false and .[0].falling == false and .[0].board_settle_mm > 0 and
        .[0].board_snow_mean.sole > 0 and .[0].powder_particles > 0 and
        .[1].board_settle_mm == 0 and .[1].snow_contact_cells == 0 and
        (map({position,velocity,board_origin}) | .[0] == .[1])' "$prefix-ride.json" "$prefix-firm.json" >/dev/null
    magick "$prefix-ride.png" "$prefix-firm.png" -compose difference -composite \
        -colorspace gray -threshold 1% -format '%[fx:mean]\n' info: | awk '$1 > .0001 {cut=1} END {exit !cut}'
    printf '%s: live board presses mixed snow without changing ride physics\n' "$backend"
    if [[ $backend = vulkan ]]; then
        # A budget alone must not enable either effect, even on a ray device.
        "$program" "${ride[@]}" --ray-samples 8 --dump-frame "$prefix-budget.png" >"$prefix-budget.json"
        cmp "$prefix-ride.png" "$prefix-budget.png"
        jq -se '.[0].requested_ray_samples == 1 and .[1].requested_ray_samples == 8 and
            all(.[]; .requested_ray_shadows == false and .requested_ray_occlusion == false and
                .ray_shadows == false and .ray_occlusion == false and .ray_samples == 0 and .ray_triangles == 0) and
            (map({position, velocity, board_origin, field}) | .[0] == .[1])' \
            "$prefix-ride.json" "$prefix-budget.json" >/dev/null
    fi
    # In the 16:9 chase view the tail ends at y=318. Compare only the snow
    # below it, away from the HUD, with no spray to stand in for the wake.
    wake=("${arcade[@]}" --weather day --height 396 --sample 650 --no-powder)
    "$program" "${wake[@]}" --tracks --dump-frame "$prefix-wake.png" >"$prefix-wake.json"
    "$program" "${wake[@]}" --no-tracks --dump-frame "$prefix-untouched.png" >"$prefix-untouched.json"
    jq -se 'all(.[]; .airborne == false and .falling == false and .powder_particles == 0) and
        .[0].board_settle_mm > 0 and .[1].snow_contact_cells == 0 and
        (map({position, velocity, board_origin, field}) | .[0] == .[1])' \
        "$prefix-wake.json" "$prefix-untouched.json" >/dev/null
    # Pair the two grayscale scanlines. Require a continuous dark cut (>5%)
    # and a brighter lateral rim (>2%) together on at least half the rows.
    magick "$prefix-untouched.png" "$prefix-wake.png" -crop 128x60+304+330 +repage +append \
        -colorspace gray -depth 8 gray:- | od -An -v -tu1 -w256 | awk -v backend="$backend" '
        {
            dark = bright = cut = rim = 0
            for (x = 1; x <= 128; ++x) {
                loss = $x - $(x + 128)
                center = x >= 40 && x <= 88
                dark = center && loss >= 13 ? dark + 1 : 0
                bright = !center && loss <= -6 ? bright + 1 : 0
                if (dark >= 6) cut = 1
                if (bright >= 3) rim = 1
            }
            cuts += cut
            rims += rim
            paired += cut && rim
        }
        END {
            printf "%s: daylight wake: %d cut, %d rim, %d paired of %d rows\n", backend, cuts, rims, paired, NR
            exit !(NR == 60 && paired >= 30)
        }'
    # Facets stay fixed on the snow instead of drawing new random points
    # every frame. The same patch in daylight must actually reflect light.
    sun=(--game-dir "$game" --view-course "$course/resource_config.txt" --renderer="$backend"
         --headless --weather day --width 768 --height 432 --camera 3 --distance 1.45 --fov 60
         --enhanced --no-snow --tracks)
    "$program" "${sun[@]}" --sample 8770.5 --dump-frame "$prefix-sun.png" >"$prefix-sun.json"
    "$program" "${sun[@]}" --sample 8768.5 --benchmark 3 --dump-frame "$prefix-sun-seek.png" >/dev/null
    cmp "$prefix-sun.png" "$prefix-sun-seek.png"
    "$program" "${sun[@]}" --sample 8770.5 --no-snow-glints --dump-frame "$prefix-matte.png" >/dev/null
    jq -e '.wobble_snow and .submitted_glints > 0 and .contact_boards == 0' "$prefix-sun.json" >/dev/null
    # Hold glints and tracks fixed. The surface itself must change, not
    # just a few sparkles or the line behind the rider.
    "$program" "${sun[@]}" --sample 8770.5 --no-wobble-snow --dump-frame "$prefix-flat.png" >"$prefix-flat.json"
    jq -e '.wobble_snow == false and .submitted_glints > 0' "$prefix-flat.json" >/dev/null
    magick "$prefix-sun.png" "$prefix-flat.png" -compose difference -composite \
        -colorspace gray -threshold 2% -format '%[fx:mean]\n' info: | awk '$1 > .05 {visible=1} END {exit !visible}'
    magick "$prefix-sun.png" "$prefix-matte.png" -compose difference -composite \
        -colorspace gray -format '%[fx:maxima]\n' info: | awk '$1 > .02 {visible=1} END {exit !visible}'
    # No snowfall: wind can move loose snow, but calm air must leave the
    # same picture as disabling ground drift altogether.
    dry=(--game-dir "$game" --view-course "$course/resource_config.txt" --weather night
         --renderer="$backend" --headless --width 480 --height 270 --sample 1800.5 --fov 88 --no-snow)
    "$program" "${dry[@]}" --wind -30 --dump-frame "$prefix-dry.png" >"$prefix-dry.json"
    "$program" "${dry[@]}" --drifting-snow --wind 0 --dump-frame "$prefix-calm.png" >"$prefix-calm.json"
    cmp "$prefix-dry.png" "$prefix-calm.png"
    "$program" "${dry[@]}" --drifting-snow --wind -30 --dump-frame "$prefix-wind.png" >"$prefix-wind.json"
    jq -e '.visible_drifts > 0 and .snowflakes == 0' "$prefix-wind.json" >/dev/null
    magick "$prefix-dry.png" "$prefix-wind.png" -compose difference -composite \
        -colorspace gray -format '%[fx:maxima]\n' info: | awk '$1 > .02 {visible=1} END {exit !visible}'
    # The rider shadow falls on a bright patch next to a streetlight. A pose
    # upload between ground and rider draws loses this shadow on OpenGL.
    "$program" --game-dir "$game" --view-course "$course/resource_config.txt" --weather night \
        --headless --width 512 --height 288 --renderer="$backend" --preset high --sample 4198.5 \
        --rider data/characters/akiko/plrcnf.txt data/boards/board_1/boardcnf.txt \
        --dump-frame "$prefix-shadow.png" >"$prefix-shadow.json"
    # Unsupported ray queries must preserve the selected backend and use
    # the same shadow map as High, including the moving rider.
    if [[ $backend = opengl ]]; then
        "$program" --game-dir "$game" --view-course "$course/resource_config.txt" --weather night \
            --headless --width 512 --height 288 --renderer=opengl --preset high --sample 4198.5 \
            --rider data/characters/akiko/plrcnf.txt data/boards/board_1/boardcnf.txt \
            --no-shadows --ray-shadows --dump-frame "$prefix-fallback.png" >"$prefix-fallback.json"
        jq -e '.renderer == "opengl" and .requested_ray_shadows and (.ray_shadows | not) and
               .dynamic_shadows and .ray_triangles == 0' "$prefix-fallback.json" >/dev/null
        cmp "$prefix-shadow.png" "$prefix-fallback.png"
        # Force the baked horizon off before requesting rays. Falling back
        # must restore exactly the Enhanced terrain lighting, not a shadow map.
        "$program" "${with_rider[@]}" --renderer=opengl --sample 1800.5 \
            --no-terrain-occlusion --ray-occlusion --ray-samples 4 \
            --dump-frame "$prefix-sky.png" >"$prefix-sky.json"
        jq -e '.renderer == "opengl" and .requested_ray_occlusion and .requested_ray_samples == 4 and
            .terrain_occlusion and .ray_occlusion == false and .ray_samples == 0 and .ray_triangles == 0 and
            .dynamic_shadows == false and .ray_shadows == false' "$prefix-sky.json" >/dev/null
        cmp "$prefix.png" "$prefix-sky.png"
        "$program" "${with_rider[@]}" --renderer=opengl --sample 1800.5 --no-snow-bounce \
            --ray-bounce --ray-reflections --ray-denoise --dump-frame "$prefix-indirect.png" >"$prefix-indirect.json"
        jq -e '.renderer == "opengl" and .requested_ray_bounce and .requested_ray_reflections and
            .requested_ray_denoise and .snow_bounce and .ray_bounce == false and .ray_reflections == false and
            .ray_denoise == false and .ray_samples == 0 and .ray_triangles == 0' "$prefix-indirect.json" >/dev/null
        cmp "$prefix.png" "$prefix-indirect.png"
    elif [[ ${BOARDERZONE_TEST_RAY_QUERIES:-0} = 1 ]]; then
        rays=("${with_rider[@]}" --renderer=vulkan --sample 1800.5)
        "$program" "${rays[@]}" --ray-shadows --dump-frame "$prefix-ray.png" >"$prefix-ray.json"
        "$program" "${rays[@]}" --ray-shadows --ray-samples 4 \
            --dump-frame "$prefix-soft.png" >"$prefix-soft.json"
        jq -se '.[0].ray_samples == 1 and .[1].ray_samples == 4 and
            all(.[]; .ray_shadows and .ray_triangles > 0 and .dynamic_shadows == false and
                .terrain_occlusion and .ray_occlusion == false and .ray_samples == .requested_ray_samples)' \
            "$prefix-ray.json" "$prefix-soft.json" >/dev/null
        # Static occluders can remove light but must not brighten the frame.
        magick "$prefix.png" "$prefix-ray.png" -compose MinusSrc -composite \
            -colorspace gray -threshold 3% -format '%[fx:mean]\n' info: | awk '$1 > .0001 {darker=1} END {exit !darker}'
        # Vary one effect at a time so the other cannot hide an ignored budget.
        for count in 4 8; do
            "$program" "${rays[@]}" --ray-occlusion --ray-samples "$count" \
                --dump-frame "$prefix-sky-$count.png" >"$prefix-sky-$count.json"
        done
        jq -se '.[0].ray_samples == 4 and .[1].ray_samples == 8 and
            all(.[]; .requested_ray_occlusion and .ray_occlusion and .ray_triangles > 0 and
                .terrain_occlusion == false and .ray_shadows == false and .dynamic_shadows == false and
                .ray_samples == .requested_ray_samples)' "$prefix-sky-4.json" "$prefix-sky-8.json" >/dev/null
        magick "$prefix-ray.png" "$prefix-soft.png" -compose difference -composite \
            -colorspace gray -threshold 0.3% -format '%[fx:mean]\n' info: | awk '$1 > .00001 {visible=1} END {exit !visible}'
        magick "$prefix-sky-4.png" "$prefix-sky-8.png" -compose difference -composite \
            -colorspace gray -threshold 0.3% -format '%[fx:mean]\n' info: | awk '$1 > .00001 {visible=1} END {exit !visible}'
        # Each indirect effect must change the world on its own.
        for effect in bounce reflections; do
            "$program" "${rays[@]}" "--ray-$effect" --ray-samples 4 \
                --dump-frame "$prefix-$effect.png" >"$prefix-$effect.json"
            jq -e --arg effect "$effect" '.["ray_" + $effect] and .ray_samples == 4 and
                .ray_triangles > 0 and .ray_denoise == false and (.ray_bounce != .ray_reflections) and
                (.snow_bounce != .ray_bounce)' "$prefix-$effect.json" >/dev/null
            magick "$prefix.png" "$prefix-$effect.png" -compose difference -composite \
                -colorspace gray -format '%[fx:maxima]\n' info: | awk '$1 > .01 {visible=1} END {exit !visible}'
        done
        # Cross the same recovery cut with all four effects. No pre-cut image
        # may survive into the frame that a direct seek would have produced.
        cut=("${recovery[@]}" --ray-shadows --ray-occlusion --ray-bounce --ray-reflections --ray-denoise --ray-samples 4)
        "$program" "${cut[@]}" --sample 8309.5 --dump-frame "$prefix-cut-ray.png" >"$prefix-cut-ray.json"
        "$program" "${cut[@]}" --sample 8308.5 --benchmark 2 \
            --dump-frame "$prefix-cut-step.png" >"$prefix-cut-step.json"
        jq -se '.[2].frames == 2 and (.[1:] | all(.[]; .ray_shadows and .ray_occlusion and
            .ray_bounce and .ray_reflections and .ray_denoise and .ray_samples == 4)) and
            (map({sample, camera_eye, camera_forward, hud}) | .[0] == .[1] and .[1] == .[2])' \
            "$prefix-cut-8309.5.json" "$prefix-cut-ray.json" "$prefix-cut-step.json" >/dev/null
        cmp "$prefix-cut-ray.png" "$prefix-cut-step.png"
        printf '%s: ray shadow and sky budgets differ; recovery matches direct seek\n' "$backend"
    fi
    if command -v ffmpeg >/dev/null; then
        # 30 fps at 3/4 speed advances 2.5 samples per frame, independent of encode time.
        "$program" "${with_rider[@]}" --renderer="$backend" --sample 1795.5 --speed 0.75 \
            --export-video "$prefix.mkv" --video-fps 30 --video-frames 3 >"$prefix-video.json"
        jq -e '.frames == 3 and .sample == 1800.5 and .video.fps == 30' "$prefix-video.json" >/dev/null
        ffmpeg -nostdin -loglevel error -threads 2 -filter_threads 2 -i "$prefix.mkv" \
            -pix_fmt rgba -threads 2 "$prefix-%d.png"
        [[ ! -e $prefix-4.png ]]
        magick compare -metric AE "$prefix.png" "$prefix-3.png" null:
        printf ' %s: movie and direct seek agree\n' "$backend"
    fi
done
# The submitted world-space view must agree across both seek modes and both backends.
# Right × up points opposite forward in a right-handed camera frame.
jq -se '
    def vec3: type == "array" and length == 3 and all(.[]; type == "number");
    def dot($a; $b): $a[0]*$b[0] + $a[1]*$b[1] + $a[2]*$b[2];
    def cross($a; $b): [$a[1]*$b[2] - $a[2]*$b[1],
                        $a[2]*$b[0] - $a[0]*$b[2],
                        $a[0]*$b[1] - $a[1]*$b[0]];
    length == 4 and
    (map({sample, camera_eye, camera_forward, camera_right, camera_up}) |
     .[0] as $pose | all(.[]; . == $pose) and
     ($pose | .camera_forward as $forward | .camera_right as $right | .camera_up as $up |
      ([.camera_eye, $forward, $right, $up] | all(.[]; vec3)) and
      ([dot($forward; $forward) - 1, dot($right; $right) - 1, dot($up; $up) - 1,
        dot($forward; $right), dot($forward; $up), dot($right; $up),
        dot(cross($right; $up); $forward) + 1] | all(.[]; fabs < 0.00001))))' \
    "$work/opengl.json" "$work/opengl-sequential.json" \
    "$work/vulkan.json" "$work/vulkan-sequential.json" >/dev/null
# A similar final image can hide a dropped draw or a different texture or clip setup.
jq -se 'map({last_frame_draws, uploads, triangles}) | .[0] == .[1]' \
    "$work/opengl-sequential.json" "$work/vulkan-sequential.json" >/dev/null
# Catch divergent camera, texture or lighting paths. This does not assert Windows parity.
for suffix in '' -rail -shadow -sun -both -unshaded -pressed; do
    jq -se 'map({width, height, sample, near_clip, far_clip, requested_msaa, requested_anisotropy,
                 dynamic_shadows, draw_calls, triangles}) | .[0] == .[1]' \
        "$work/opengl$suffix.json" "$work/vulkan$suffix.json" >/dev/null
    status=0
    error=$(magick compare -metric RMSE "$work/opengl$suffix.png" "$work/vulkan$suffix.png" null: 2>&1) || status=$?
    printf 'OpenGL/Vulkan %s RMSE: %s\n' "${suffix:1}" "$error"
    (( status < 2 ))
    awk -F'[()]' 'NF == 3 && $2 ~ /^[0-9.eE+-]+$/ && $2 + 0 < 0.01 {valid=1} END {exit !valid}' <<< "$error"
done
