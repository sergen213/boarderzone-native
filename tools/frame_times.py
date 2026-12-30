"""Read one course or all-track benchmark JSON on stdin and write an SVG on stdout."""
import json
import sys


def label(value):
    return str(value).replace('&', '&amp;').replace('<', '&lt;').replace('>', '&gt;')


def plot(run, top):
    cpu, gpu = run['frame_ms'], run['gpu_ms']
    count = run['frames']
    if not cpu or count != len(cpu) or count != len(gpu):
        raise ValueError('Expected one CPU time and one GPU reading or null per frame')
    gpu_label = 'GPU (asynchronous)'
    if 'gpu_source_frame' in run:
        aligned = [None] * count
        for readout, (source, ms) in enumerate(zip(run['gpu_source_frame'], gpu, strict=True), 1):
            if ms is None and source is None:
                continue
            if (ms is None or type(source) is not int or not 1 <= source <= readout
                    or aligned[source - 1] is not None):
                raise ValueError('Invalid or repeated GPU source frame')
            aligned[source - 1] = ms
        gpu = aligned
        gpu_label = 'GPU (by submission)'
    peak = max(max(cpu), max((ms for ms in gpu if ms is not None), default=0), 0.01)
    print(f'<g transform="translate(0,{top})">')
    title = f"{run['course']} · {run['weather']} · {run['renderer']} · {run['width']}×{run['height']}"
    print(f'<text x="16" y="24" font-weight="bold">{label(title)}</text>')
    print(f'<text x="16" y="47">ms · {count} frames · first frame included</text>')
    for index in range(5):
        y = 225 - index * 40
        print(f'<path stroke="#ccd4db" d="M90 {y}H940"/>')
        print(f'<text x="80" y="{y + 5}" text-anchor="end">{peak * index / 4:.3g}</text>')
    for readings, stroke, x, name in ((cpu, '#126391', 380, 'CPU submit + present'),
                                      (gpu, '#b04a12', 625, gpu_label)):
        available = sum(ms is not None for ms in readings)
        print(f'<text x="{x}" y="47" fill="{stroke}">{name} · {available}/{count}</text>')
        # A null reading breaks the line. A tiny segment with round caps keeps
        # isolated readings and one-frame benchmarks visible.
        path = []
        connected = False
        for i, ms in enumerate(readings):
            if ms is None:
                connected = False
                continue
            if not (0 <= ms < float('inf')):
                raise ValueError('Invalid benchmark time')
            x = 90 + 850 * i / max(1, count - 1)
            y = 225 - 160 * ms / peak
            path.append(f'{"L" if connected else "M"}{x:.2f},{y:.2f}')
            if not connected:
                path.append('h0.01')
            connected = True
        if path:
            print(f'<path fill="none" stroke="{stroke}" stroke-width="2" stroke-linecap="round" d="{"".join(path)}"/>')
    for i in sorted({0, (count - 1) // 2, count - 1}):
        x = 90 + 850 * i / max(1, count - 1)
        print(f'<text x="{x}" y="247" text-anchor="middle">{i + 1}</text>')
    print('</g>')


if __name__ == '__main__':
    runs = json.load(sys.stdin)
    if isinstance(runs, dict):
        runs = [runs]
    if not runs:
        raise SystemExit('No benchmark frames')
    print(f'<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 980 {260 * len(runs)}" '
          'font-family="sans-serif" font-size="14" fill="#172637">')
    print('<rect width="100%" height="100%" fill="white"/>')
    for row, benchmark in enumerate(runs):
        plot(benchmark, 260 * row)
    print('</svg>')
