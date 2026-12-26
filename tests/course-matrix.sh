#!/usr/bin/env bash
# Private media test. Run under tests/mesa-display.sh; keep captures and reports local.
set -euo pipefail
umask 077
if (( $# < 4 || $# > 5 )) || [[ $3 != opengl && $3 != vulkan ]] ||
   [[ ${5-classic} != classic && ${5-classic} != enhanced ]]; then
    echo 'Usage: tests/course-matrix.sh EXECUTABLE GAME_DIR opengl|vulkan NEW_OUTPUT_DIR [classic|enhanced]' >&2
    exit 2
fi
: "${DISPLAY:?Supply a private X11 display with tests/mesa-display.sh}"
program=$1
game=$2
backend=$3
out=$4
mode=${5-classic}
mkdir -- "$out"
work=$(mktemp -d -- "$out/.matrix.XXXXXXXX")
trap 'rm -rf -- "$work"' EXIT
common=(--game-dir "$game" --no-mods)

# The inventory uses the viewer's case-folded asset keys. Join lighting by
# location, not ground_resource_file: some Alpine variants reference Easy's
# ground even though they belong to Hard or Medium. Trick courses store the
# config above Easy, while the level data and recordings are inside Easy.
if ! "$program" "${common[@]}" --inventory 2>"$work/error" | jq -er '
    map(select(.path | startswith("data/levels/"))) as $assets |
    [$assets[] | .path | select(endswith("/resource_config.txt"))] as $courses |
    [$assets[] | select(.path | endswith("/level_data.txt"))] as $lights |
    [$courses[] as $course |
        ($course | rtrimstr("resource_config.txt")) as $base |
        (if $base | test("/(ramp|halfpipe)/$") then $base + "easy/" else $base end) as $dir |
        [$lights[] | select(.path | startswith($dir)) |
            (.path | ltrimstr($dir) | split("/")) as $parts |
            select($parts | length == 2) |
            {course:$course, weather:$parts[0], lighting:.path, lighting_sha256:.sha256,
             skip:(if $parts[0] | test("^(day|night|cloudy|sunset)$") then "" else "Unsupported lighting variant" end)}
        ] | if length == 0 then {course:$course, skip:"No authored weather variants"} else .[] end
    ] | sort_by(.course, .weather) | .[] |
    (.course | ltrimstr("data/levels/") | rtrimstr("/resource_config.txt") | gsub("/"; "-") | @uri) as $name |
    . + {name:($name + "-" + ((.weather // "none") | @uri))} | tojson
' >"$work/plan" 2>>"$work/error"; then
    jq -n --arg renderer "$backend" --arg mode "$mode" --rawfile error "$work/error" '
        {renderer:$renderer, mode:$mode, status:"FAIL", reason:"Inventory failed or no courses found",
         error:$error, cases:[]}' >"$out/report.json"
    cat "$out/report.json" >&2
    exit 1
fi

# Sample zero also works for a static Player_Start_Location with no recording.
view=(--renderer="$backend" --"$mode" --headless --sample 0 --camera 1 --width 480 --height 270)
stop=
while IFS= read -r entry; do
    fields=$(jq -r '[.name, .course, .weather // "-", .skip] | @tsv' <<<"$entry")
    IFS=$'\t' read -r name course weather reason <<<"$fields"
    if [[ $reason || $stop ]]; then
        jq -c --arg reason "${reason:-$stop}" '. + {status:"SKIP",reason:$reason} | del(.skip,.name)' <<<"$entry"
        continue
    fi
    png=$out/$name.png
    printf '%s: %s %s\n' "$backend" "$course" "$weather" >&2
    result=0
    "$program" "${common[@]}" --view-course "$course" --weather "$weather" "${view[@]}" \
        --dump-frame "$png" </dev/null >"$work/frame" 2>"$work/error" || result=$?
    if (( result )); then
        reason="Viewer exited with status $result"
        if grep -Eqi 'lost the graphics device|device[_ ]lost|gpu timeout' "$work/error"; then
            stop='Stopped after graphics device failure'
        fi
    elif [[ ! -s $png ]]; then
        reason='Missing capture'
    else
        # Check PNG signature and IHDR dimensions independently of viewer JSON.
        header=$(od -An -tx1 -N24 -- "$png")
        if [[ ${header//[[:space:]]/} != 89504e470d0a1a0a0000000d49484452000001e00000010e ]]; then
            reason='Invalid PNG header or unexpected dimensions'
        fi
    fi
    jq -cn --argjson entry "$entry" --arg renderer "$backend" --arg file "$name.png" \
        --arg reason "$reason" --rawfile raw "$work/frame" --rawfile stderr "$work/error" '
        (try ($raw | fromjson | select(type == "object")) catch null) // {} |
        (if $reason != "" then $reason
         elif .course != $entry.course or .weather != $entry.weather or .renderer != $renderer or
              .sample != 0 or .camera != 1 or .width != 480 or .height != 270 or .frames != 1
         then "Missing or mismatched frame report"
         elif .terrain_parts <= 0 or .draw_calls <= 0 or .triangles <= 0 or
              (.lamps | type) != "number" or (.active_lamps | type) != "number"
         then "Missing scene or lighting statistics"
         else "" end) as $failure |
        ($entry | del(.skip,.name)) + {file:$file, frame:., stderr:$stderr} +
        (if $failure == "" then {status:"PASS"} else {status:"FAIL", reason:$failure} end)'
done <"$work/plan" >"$work/results"

jq -s --arg renderer "$backend" --arg mode "$mode" '
    def count($status): map(select(.status == $status)) | length;
    {renderer:$renderer, mode:$mode, courses:(map(.course) | unique | length),
     passed:count("PASS"), failed:count("FAIL"), skipped:count("SKIP"), cases:.} |
    .status = (if .failed > 0 or .passed == 0 then "FAIL" elif .skipped > 0 then "PARTIAL" else "PASS" end)
' <"$work/results" >"$out/report.json"
jq 'del(.cases)' <"$out/report.json"
jq -e '.status != "FAIL"' <"$out/report.json" >/dev/null
