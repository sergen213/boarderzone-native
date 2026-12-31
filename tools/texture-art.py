"""Prepare and finish independent texture sheets. Keep all outputs outside source control."""
import argparse
from collections import Counter
from hashlib import sha256
import json
from pathlib import Path

import numpy as np
from PIL import Image, ImageDraw, ImageFilter


def load(root, entry, mode='RGB'):
    source = root[entry.get('edition', 'EU')] / entry['source']
    with Image.open(source) as raw:
        return raw.convert(mode)


def publish(image, path):
    if not path.exists():
        # The local upscaler can pick up a new sheet immediately.
        tmp = path.with_suffix('.part')
        image.save(tmp, 'PNG')
        tmp.replace(path)


def prepare(work, category, entries, roots):
    queue = work / 'queue'
    queue.mkdir(parents=True, exist_ok=True)
    sheets = {}
    small = {}
    for key, entry in sorted(entries.items()):
        if entry.get('composite'):
            continue
        image = load(roots, entry)
        w, h = image.size
        if max(w, h) > 640:
            raise ValueError(f'large texture needs an explicit layout: {key} ({w}x{h})')
        fingerprint = sha256(image.tobytes()).hexdigest()[:20]
        if max(w, h) <= 128:
            small.setdefault((w, h, fingerprint), []).append(key)
        else:
            name = 'art_' + fingerprint
            publish(image, queue / (name + '.png'))
            sheets[key] = [name, 0, 0]

    # Pack small signs and menu illustrations into a single model tile with
    # reflected padding so separate images cannot touch or bleed into one another.
    pending = sorted(small, key=lambda p: (-p[1], -p[0], p[2]))
    while pending:
        canvas = Image.new('RGB', (256, 256))
        placed = []
        x = y = row = 0
        for spec in pending[:]:
            w, h, _ = spec
            if x + w + 8 > 256:
                x, y, row = 0, y + row, 0
            if y + h + 8 > 256:
                continue
            keys = small[spec]
            image = load(roots, entries[keys[0]])
            padded = np.pad(np.asarray(image), ((4, 4), (4, 4), (0, 0)), 'symmetric')
            canvas.paste(Image.fromarray(padded), (x, y))
            placed.extend((key, x + 4, y + 4) for key in keys)
            x += w + 8
            row = max(row, h + 8)
            pending.remove(spec)
        name = 'sheet_' + sha256(canvas.tobytes()).hexdigest()[:20]
        publish(canvas, queue / (name + '.png'))
        for key, x, y in placed:
            sheets[key] = [name, x, y]
    (work / f'{category}-sheets.json').write_text(json.dumps(sheets, indent=2) + '\n')
    print(category, len(sheets), 'textures in', len(set(v[0] for v in sheets.values())), 'sheets')


def restore(image, original, entry, size):
    # Keep the source's large gradients, colour and painted lighting. Only take
    # high-frequency detail from the model where it agrees with the source.
    rgb = original.convert('RGB')
    if image.size != size:
        image = image.resize(size, Image.Resampling.LANCZOS)
    low = image.resize(rgb.size, Image.Resampling.BOX)
    correction = np.asarray(rgb, dtype=np.int16) - np.asarray(low, dtype=np.int16)
    # Neutral 128 represents no change. A very large correction signals invented
    # detail: fall back to the original in that neighbourhood instead.
    residual = Image.fromarray(np.uint8(np.clip(correction + 128, 0, 255))).resize(size, Image.Resampling.BILINEAR)
    corrected = np.asarray(image, dtype=np.int16) + np.asarray(residual, dtype=np.int16) - 128
    image = Image.fromarray(np.uint8(np.clip(corrected, 0, 255)))
    strength = np.max(np.abs(correction), axis=2)
    mask = Image.fromarray(np.uint8(np.clip((strength - 26) * 6, 0, 255)))
    if entry.get('protect'):
        draw = ImageDraw.Draw(mask)
        for x0, y0, x1, y1 in entry['protect']:
            draw.rectangle((x0, y0, x1 - 1, y1 - 1), fill=255)
    if entry.get('tile'):
        # Fade to the original repeat at both sides, never create new joins.
        ImageDraw.Draw(mask).rectangle((0, 0, rgb.width - 1, rgb.height - 1), outline=255, width=3)
    if mask.getbbox():
        mask = mask.filter(ImageFilter.GaussianBlur(0.8)).resize(size, Image.Resampling.BILINEAR)
        image = Image.composite(rgb.resize(size, Image.Resampling.BICUBIC), image, mask)
    alpha = original.getchannel('A')
    if alpha.getextrema() != (255, 255):
        # Match the original texture sampler at cutout boundaries. Never let
        # generative detail put holes in a tree or move a silhouette.
        image.putalpha(alpha.resize(size, Image.Resampling.BILINEAR))
    return image


def finish(work, category, entries, roots):
    layout = json.loads((work / f'{category}-sheets.json').read_text())
    counts = Counter()
    for key, (name, x, y) in layout.items():
        entry = entries[key]
        source = load(roots, entry, 'RGBA')
        master = work / 'masters' / (name + '_localsr_4x.png')
        with Image.open(master) as result:
            box = (4*x, 4*y, 4*(x + source.width), 4*(y + source.height))
            if box[2] > result.width or box[3] > result.height:
                raise ValueError(f'truncated artwork: {master}')
            image = result.crop(box).convert('RGB')
        # Bound simultaneous resident textures for six riders and the course.
        limit = 1536 if key.startswith('data/boards/') else 1024
        scale = min(4, limit / max(source.size))
        size = tuple(round(axis * scale) for axis in source.size)
        image = restore(image, source, entry, size)
        png = image.mode == 'RGBA' or bool(entry.get('protect'))
        target = work / 'pack' / (key + ('.png' if png else '.jpg'))
        target.parent.mkdir(parents=True, exist_ok=True)
        if png:
            image.save(target, compress_level=6)
        else:
            image.save(target, quality=95, subsampling=0)
        counts[entry['category']] += 1
    print(category, counts)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('stage', choices=('prepare', 'finish'))
    parser.add_argument('work', type=Path)
    parser.add_argument('us', type=Path)
    parser.add_argument('eu', type=Path)
    parser.add_argument('lists', nargs='+', choices=('rider', 'world', 'menu'))
    args = parser.parse_args()
    for category in args.lists:
        entries = json.loads((args.work / 'lists' / (category + '.json')).read_text())
        action = prepare if args.stage == 'prepare' else finish
        action(args.work, category, entries, {'US': args.us, 'EU': args.eu})


if __name__ == '__main__':
    main()
