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
for backend in opengl vulkan; do
    prefix=$work/$backend
    "$program" "${with_rider[@]}" --renderer="$backend" --sample 1800.5 --dump-frame "$prefix.png" >"$prefix.json"
    "$program" "${with_rider[@]}" --renderer="$backend" --sample 1798.5 --benchmark 3 --dump-frame "$prefix-sequential.png" >"$prefix-sequential.json"
    cmp "$prefix.png" "$prefix-sequential.png"
    jq -e '.frames == 3 and (.frame_ms | length) == .frames and (.gpu_ms | length) == .frames and
        (.gpu_ms | map(select(. != null)) | length) == .gpu_timing_samples and
        (.frame_ms | sort | .[1]) == .submit_and_present_ms.p50 and
        (.frame_ms | max) == .submit_and_present_ms.max and
        ((.mean_cpu_ms | del(.prepare) | add) - .mean_submit_and_present_ms | fabs) < 0.00001 and
        (.last_frame_draws | add) == .draw_calls and .last_frame_draws.sprites > 0 and
        .uploads.mesh_bytes > 0 and .uploads.texture_bytes > 0 and
        .builds.pipelines > 0 and .builds.shader_stages > 0 and
        (if .renderer == "vulkan" then .builds.pipeline_cache_hits > 0 else
         (.builds | has("pipeline_cache_hits") | not) end)' "$prefix-sequential.json" >/dev/null
    jq -e --arg backend "$backend" '.renderer == $backend and .sample == 1800.5 and .visible_objects > 0 and
        .visible_terrain > 0 and .sky_draws > 0 and .active_lamps > 0 and .snowflakes > 0 and
        .powder_particles > 0 and .smooth_camera and .visible_trace_segments > 300 and
        .riders_submitted == 2 and .hud.elapsed_ticks == 1393.5 and .hud.centiseconds == 1393 and
        .hud.speed_kmh > 0' "$prefix.json" >/dev/null
    # A constant framebuffer would otherwise compare perfectly.
    magick identify -format '%[fx:standard_deviation]\n' "$prefix.png" | awk '$1 > 0.02 {valid=1} END {exit !valid}'
    # Require a visible rider, not just two successful mesh submissions.
    "$program" "${common[@]}" --renderer="$backend" --sample 1800.5 --dump-frame "$prefix-empty.png" >"$prefix-empty.json"
    magick "$prefix.png" "$prefix-empty.png" -compose difference -composite \
        -colorspace gray -threshold 3% -format '%[fx:mean]\n' info: | awk '$1 > .001 {visible=1} END {exit !visible}'
    printf '%s: seek and successive frames agree\n' "$backend"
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
    elif [[ ${BOARDERZONE_TEST_RAY_QUERIES:-0} = 1 ]]; then
        "$program" "${with_rider[@]}" --renderer=vulkan --sample 1800.5 --ray-shadows \
            --dump-frame "$prefix-ray.png" >"$prefix-ray.json"
        jq -e '.ray_shadows and .ray_triangles > 0 and (.dynamic_shadows | not)' "$prefix-ray.json" >/dev/null
        # Static occluders can remove light but must not brighten the frame.
        magick "$prefix.png" "$prefix-ray.png" -compose MinusSrc -composite \
            -colorspace gray -threshold 3% -format '%[fx:mean]\n' info: | awk '$1 > .0001 {darker=1} END {exit !darker}'
        printf '%s: static ray shadows visible\n' "$backend"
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
for suffix in '' -shadow; do
    jq -se 'map({width, height, sample, near_clip, far_clip, requested_msaa, requested_anisotropy,
                 dynamic_shadows, draw_calls, triangles}) | .[0] == .[1]' \
        "$work/opengl$suffix.json" "$work/vulkan$suffix.json" >/dev/null
    status=0
    error=$(magick compare -metric RMSE "$work/opengl$suffix.png" "$work/vulkan$suffix.png" null: 2>&1) || status=$?
    printf 'OpenGL/Vulkan %s RMSE: %s\n' "${suffix:1}" "$error"
    (( status < 2 ))
    awk -F'[()]' 'NF == 3 && $2 ~ /^[0-9.eE+-]+$/ && $2 + 0 < 0.01 {valid=1} END {exit !valid}' <<< "$error"
done
