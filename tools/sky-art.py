#!/usr/bin/env python3
"""Prepare padded sky sheets for 4x SR, then finalize the lossless pack from PNG masters.

Run prepare, process queue/sky_*.png into masters/*_localsr_4x.png, and run
finalize. To reuse four existing Alpine day preview sheets, pass --preview
to both steps.
"""

import argparse
import json
import re
from pathlib import Path

import numpy as np
from PIL import Image


# Measured on all 12 cubes. Read horizontal edges left to right, vertical
# edges top to bottom. A negative step reverses the second edge.
EDGES = (
    ('frontL', 'leftR', 1), ('frontR', 'righL', 1),
    ('backL', 'righR', 1), ('backR', 'leftL', 1),
    ('frontT', 'topB', 1), ('frontB', 'bottT', 1),
    ('leftT', 'topL', 1), ('leftB', 'bottL', -1),
    ('backT', 'topT', -1), ('backB', 'bottB', -1),
    ('righT', 'topR', -1), ('righB', 'bottR', 1),
)
PANELS = ('front1', 'front2', 'front3', 'front4')
PREVIEW = 'alpine_day'


def border(cube, edge):
    """A view indexed by distance inward, then position along the edge."""
    image = cube[edge[:-1]]
    if edge[-1] in 'LR':
        image = image.swapaxes(0, 1)
    return image[::-1] if edge[-1] in 'BR' else image


def inputs(root):
    for material in sorted(root.glob('Data/Levels/*/[bB][gG][rR]/*/cube_matlist.txt')):
        names = re.findall(r'texture\s*=\s*"([^"]+)"', material.read_text())
        paths = {Path(name).stem.lower(): material.parent / Path(name).name.lower() for name in names}
        if {p.relative_to(root).as_posix().lower() for p in paths.values()} != {n.lower() for n in names}:
            raise ValueError(f'Unexpected sky material paths in {material}')
        yield f'{material.parts[-4]}_{material.parts[-2]}'.lower(), paths


def source_cube(paths):
    cube = {name: np.asarray(Image.open(path).convert('RGB')) for name, path in paths.items()}
    return join_panels(cube)


def join_panels(cube):
    n = len(cube[PANELS[0]])
    cube['front'] = np.empty((2 * n, 2 * n, 3), dtype=np.uint8)
    for key, view in front_panels(cube['front']):
        view[:] = cube.pop(key)
    return cube


# 1/16 face bleed; some skies have a 256 zenith rather than 128.
LAYOUT = {'front': ('front', 0, 0), 'left': ('sides', 0, 0),
          'righ': ('sides', 288, 0), 'back': ('sides', 0, 288),
          'bott': ('sides', 144, 288), 'top': ('sides', 288, 288)}


def sheets(cube):
    # Let the model see the continuation of the mountain instead of a
    # reflected or solid gutter. Only the four outside corners are padded.
    padded = {}
    for face, pixels in cube.items():
        pad = len(pixels) // 16
        padded[face] = np.pad(pixels, ((pad, pad), (pad, pad), (0, 0)), mode='edge')
    for a, b, step in EDGES:
        for dest, src in ((a, b), (b, a)):
            n = len(cube[dest[:-1]])
            pad = n // 16
            other = border(cube, src)
            bleed = Image.fromarray(other[:len(other) // 16, ::step]).resize((n, pad), Image.Resampling.BILINEAR)
            border(padded, dest)[:pad, pad:-pad] = np.asarray(bleed)[::-1]
    sides = Image.new('RGB', (576, 288 + len(padded['top'])))
    for face, (sheet, x, y) in LAYOUT.items():
        if sheet == 'sides':
            sides.paste(Image.fromarray(padded[face]), (x, y))
    return {'front': Image.fromarray(padded['front']), 'sides': sides}


def inventory(args):
    us = dict(inputs(args.us))
    for name, paths in inputs(args.eu):
        for face, path in paths.items():
            if path.read_bytes() != us[name][face].read_bytes():
                raise ValueError(f'Regional variant: {path}')
        yield name, paths


def prepare(args):
    queue = args.work / 'queue'
    queue.mkdir(parents=True, exist_ok=True)
    catalog = {}
    jobs = 0
    for name, paths in inventory(args):
        for path in paths.values():
            relative = path.relative_to(args.eu).as_posix()
            catalog[relative.lower()] = {'source': relative, 'category': 'sky'}
        if args.preview and name == PREVIEW:
            continue
        for kind, sheet in sheets(source_cube(paths)).items():
            target = queue / f'sky_{name}_{kind}.png'
            temp = target.with_suffix('.tmp')
            sheet.save(temp, format='PNG')
            temp.replace(target)
            jobs += 1
    listing = args.work / 'lists' / 'sky.json'
    listing.parent.mkdir(parents=True, exist_ok=True)
    listing.write_text(json.dumps(catalog, sort_keys=True, indent=2) + '\n')
    reused = ' + 4 Alpine day preview sheets' if args.preview else ''
    print(f'{len(catalog)} textures, {jobs} new sheets{reused}')


def masters(args, name, source):
    if args.preview and name == PREVIEW:
        def preview(face):
            return Image.open(args.preview / f'{face}_localsr_4x.png').convert('RGB')

        cube = {key: np.array(preview(key)) for key in ('front', 'left', 'righ')}
        other = preview('other')
        for i, key in enumerate(('back', 'top', 'bott')):
            y = 32 + i * 576
            cube[key] = np.array(other.crop((64, y, 576, y + 512)))
    else:
        images = {kind: Image.open(args.work / 'masters' / f'sky_{name}_{kind}_localsr_4x.png')
                  for kind in ('front', 'sides')}
        cube = {}
        for key, (kind, x, y) in LAYOUT.items():
            pixels = len(source[key])
            pad = pixels // 16
            x, y, size = 4 * (x + pad), 4 * (y + pad), 4 * pixels
            sheet = images[kind]
            if x + size > sheet.width or y + size > sheet.height:
                raise ValueError(f'Incomplete 4x sky master: {sheet.filename}')
            cube[key] = np.array(sheet.crop((x, y, x + size, y + size)).convert('RGB'))
    for face, image in cube.items():
        if image.shape[:2] != (4 * len(source[face]),) * 2:
            raise ValueError(f'Wrong master size: {name}/{face}')
    return cube


def front_panels(front):
    n = len(front) // 2
    for i, key in enumerate(PANELS):
        y, x = divmod(i, 2)
        yield key, front[y*n:(y+1)*n, x*n:(x+1)*n]


def panels(cube):
    result = {key: value for key, value in cube.items() if key != 'front'}
    result.update(front_panels(cube['front']))
    return result


def match_corners(cube):
    # Three faces meet at each corner. Compute all values before changing
    # any of them so the result is independent of traversal order.
    partners = {}
    for a, b, step in EDGES:
        partners[a] = border(cube, b)[0, ::step]
        partners[b] = border(cube, a)[0, ::step]
    colors = []
    for face, image in cube.items():
        for y, row in ((0, 'T'), (-1, 'B')):
            for x, col in ((0, 'L'), (-1, 'R')):
                colors.append((image, y, x, np.mean([image[y, x], partners[face + row][x],
                                                     partners[face + col][y]], axis=0)))
    for image, y, x, color in colors:
        image[y, x] = np.rint(color)


def interpolate(line, coords):
    low = coords.astype(int)
    high = np.minimum(low + 1, len(line) - 1)
    weight = (coords - low)[:, None]
    return line[low] * (1 - weight) + line[high] * weight


def edge_positions(face, size):
    # In an active strip the first and last texel centers are just inside
    # the UV limits. The four front panels each have their own limits.
    n = size // 2 if face == 'front' else size
    gap = inset(face, n)
    pad = int(np.ceil(gap))
    t = (np.arange(pad, n - pad) - gap) / (n - 1 - 2 * gap)
    t[0], t[-1] = 0, 1
    return np.concatenate((t * .5, .5 + t * .5)) if face == 'front' else t


def diffuse(strip, target):
    # Harmonic extension of the color residual. A broad change in sky hue
    # fades over a wider strip than a discrepancy in the fine rock texture;
    # copying a fixed profile inward would leave straight horizontal streaks.
    n = len(strip)
    depth = n // 16
    delta = target - strip[0]
    # Even reflection at the two poles avoids wrapping top into bottom.
    spectrum = np.fft.rfft(np.vstack((delta, delta[-2:0:-1])), axis=0)
    d = np.arange(depth)[:, None]
    decay = np.exp(-np.pi * d * np.arange(n) / (n - 1))
    correction = np.fft.irfft(decay[..., None] * spectrum, axis=1)[:, :n]
    along = np.minimum(np.arange(n), np.arange(n)[::-1])
    # Share the corner overlap with the perpendicular strip.
    weight = along / np.maximum(along + d, 1) * np.cos(d * np.pi / (2 * depth))**2
    strip[:depth] = np.rint(strip[:depth] + weight[..., None] * correction).clip(0, 255)


def reconcile(cube, positions):
    # Forest and Village at dusk have pale guard pixels between front panels.
    # Bridge the model's residual fringe from the nearest clean samples before
    # matching the outer edges. Both panels share the same midpoint.
    front = cube['front']
    mid = len(front) // 2
    radius = 4  # one source pixel at 4x
    for view in (front, front.swapaxes(0, 1)):
        first = view[mid - radius - 1].astype(float)
        last = view[mid + radius].astype(float)
        for i in range(radius):
            t = (i + 1) / (2 * radius)
            view[mid - radius + i] = np.rint(first * (1 - t) + last * t)
            view[mid + radius - 1 - i] = np.rint(last * (1 - t) + first * t)

    match_corners(cube)
    for a, b, step in EDGES:
        first = border(cube, a)
        second = border(cube, b)[:, ::step]
        if len(first) > len(second):
            a, b = b, a
            first, second = second, first
        # Fuse at the coarser resolution, then evaluate that same line
        # on the other face's texel grid, including the front midpoint.
        fine = Image.fromarray(second[:1]).resize((len(first), 1), Image.Resampling.BILINEAR)
        shared = (first[0].astype(float) + np.asarray(fine)[0]) / 2
        shared[[0, -1]] = first[0, [0, -1]]
        diffuse(first, shared)
        u = np.interp(positions[b[:-1]], positions[a[:-1]], np.arange(len(first)))
        diffuse(second, interpolate(shared, u))

    # Diffusion from a perpendicular edge can separate the shared midpoint
    # again near the ends of a cut. Quantize that sample only once.
    for view in (front, front.swapaxes(0, 1)):
        pair = view[mid-1:mid+1]
        pair[:] = np.rint(pair.mean(axis=0))


def inset(key, size):
    # cube.HX in all three courses: front UVs 0.003968..0.996032;
    # other panels 0.0049505..0.9950495. At 4x these skip 2-5 pixels.
    return size * (1 / 252 if key.startswith('front') else 1 / 202) - 0.5


def fit_uv(key, image):
    # Keep the authored UV inset. Never stretch painted gutters into the
    # visible area. The output guard texels repeat the corrected edge instead.
    gap = int(np.ceil(inset(key, len(image))))
    return image[gap:-gap, gap:-gap]


FRONT_EDGES = {'frontL': ('front1L', 'front3L'), 'frontR': ('front2R', 'front4R'),
               'frontT': ('front1T', 'front2T'), 'frontB': ('front3B', 'front4B')}
CUTS = (('front1R', 'front2L', 1), ('front3R', 'front4L', 1),
        ('front1B', 'front3T', 1), ('front2B', 'front4T', 1))


def sample(images, edge):
    # Emulate bilinear sampling at mesh UVs, including both endpoints.
    lines = []
    for part in FRONT_EDGES.get(edge, (edge,)):
        strip = border(images, part)
        gap = inset(part[:-1], len(strip))
        row = int(gap)
        line = strip[row] * (1 - gap + row) + strip[row + 1] * (gap - row)
        lines.append(interpolate(line, np.linspace(gap, len(strip) - 1 - gap,
                                                   1025 if edge in FRONT_EDGES else 2049)))
    return lines[0] if len(lines) == 1 else np.vstack((lines[0][:-1], lines[1]))


def metrics(images):
    result = {}
    for a, b, step in EDGES + CUTS:
        delta = np.abs(sample(images, a) - sample(images, b)[::step])
        result[f'{a}-{b}'] = {'mean': float(delta.mean()), 'p95': float(np.percentile(delta, 95)),
                              'max': float(delta.max()), 'corner': float(delta[[0, -1]].max())}
    return result


def finish(args):
    reports = {}
    for name, paths in inventory(args):
        if args.only and name != args.only:
            continue
        source = source_cube(paths)
        cube = masters(args, name, source)
        report = {'stock': metrics(panels(source)), 'master': metrics(panels(cube))}
        positions = {face: edge_positions(face, len(image)) for face, image in cube.items()}
        original = panels(cube)
        active = join_panels({key: fit_uv(key, image) for key, image in original.items()})
        reconcile(active, positions)
        decoded = {}
        for key, image in panels(active).items():
            pad = (len(original[key]) - len(image)) // 2
            image = np.pad(image, ((pad, pad), (pad, pad), (0, 0)), mode='edge')
            logical = paths[key].relative_to(args.eu).as_posix().lower()
            path = args.work / 'pack' / (logical + '.png')
            path.parent.mkdir(parents=True, exist_ok=True)
            Image.fromarray(image).save(path)
            decoded[key] = np.asarray(Image.open(path))
        report['packed'] = metrics(decoded)
        reports[name] = report
        print(name, 'worst mean RGB jump (0-255):',
              ' '.join(f'{stage}={max(edge["mean"] for edge in edges.values()):.3f}'
                       for stage, edges in report.items()))
    if not reports:
        raise ValueError('No matching sky cubes')
    folder = args.work / 'sky'
    folder.mkdir(parents=True, exist_ok=True)
    (folder / f'{args.only or "all"}-seams.json').write_text(json.dumps(reports, indent=2) + '\n')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('action', choices=['prepare', 'finalize'])
    parser.add_argument('--preview', type=Path, help='reuse Alpine day preview masters from this directory')
    parser.add_argument('--only', help='finish one cube, e.g. alpine_day')
    parser.add_argument('--eu', type=Path, required=True, help='European game root')
    parser.add_argument('--us', type=Path, required=True, help='US game root')
    parser.add_argument('--work', type=Path, required=True, help='art production workspace')
    args = parser.parse_args()
    if args.action == 'prepare':
        prepare(args)
    else:
        finish(args)


if __name__ == '__main__':
    main()
