"""Inventory stock menu artwork and prepare or finish the multi-texture designs."""
import argparse
import json
from pathlib import Path

from PIL import Image, ImageDraw, ImageFilter


# Mainmenu_Black, Choose_Character/Board and the ceremony templates all bind
# these two halves of logo_lod0. Their alp127 plane is replaced by a movie.
CHILLER = ('Data/Main_Menu/chiller_upper.tga', 'Data/Main_Menu/chiller_lower.tga')
LOADING = 'Data/GENERAL/LOADING'
# The renderer samples [1,255) in each 256px tile. Keep one outer guard pixel
# around the whole page. Neighbouring tiles get their bleed from that page.
STEP = 254
PAGE = (4 * STEP + 2, 3 * STEP + 2)
BLOCK = (640, 448)
SCALE = 4


def loading_key(edition, slot):
    variant = 'us/' if edition == 'US' else ''
    return f'{LOADING.lower()}/{variant}load{slot}.tga'


def catalog(us, eu):
    assets = {}

    def shared(path, category, **options):
        if (us / path).read_bytes() != (eu / path).read_bytes():
            raise ValueError(f'Menu artwork differs between editions: {path}')
        assets[path.lower()] = dict(source=path, category=category, **options)

    for path in CHILLER:
        shared(path, 'menu backdrop', composite=True)
    shared('Data/Main_Menu/inksplash.tga', 'menu backdrop')
    # The launcher also displays the normal track plates, but uses separate
    # weather illustrations rather than the menu's monochrome radio buttons.
    for name in ('day2', 'sunset2', 'cloudy2', 'night2', 'hmg_logo_selected'):
        shared(f'Data/Main_Menu/{name}.tga', 'launcher')
    for name in ('keyboard', 'joystick'):
        for state in ('', '_selected', '_focus'):
            shared(f'Data/Main_Menu/{name}{state}.tga', 'menu controls')

    # Logo_Plate's visible surface is supplied by menu_board_cnf, not its HX.
    for name, text in {
        'arbo': [25, 49, 105, 79], 'asno': [13, 109, 113, 128],
        'nide': [0, 81, 128, 106], 'orig': [0, 50, 128, 101],
        'ross': [0, 106, 128, 126], 'salo': [0, 80, 128, 106],
    }.items():
        shared(f'Data/Main_Menu/{name}.tga', 'board logo', protect=[text])

    # MenuSelectionControl::track_texture uses the same two replacements
    # across all weathers. The extra competition course has no such plates.
    plates = {p.relative_to(eu).as_posix().lower(): p.relative_to(eu).as_posix()
              for p in (eu / 'Data/Levels').glob('*/*/*/Menu_Texture_*.tga')}
    signs = {
        ('village', 'halfpipe/easy'): [[15, 84, 166, 163], [168, 89, 256, 183]],
        ('village', 'ramp/easy'): [[158, 106, 256, 133]],
        ('village', 'tracks/medium'): [[19, 87, 57, 109], [162, 127, 201, 147]],
        ('alpine', 'tracks/hard'): [[11, 164, 51, 211]],
    }
    for venue in ('village', 'forest', 'alpine'):
        for track in ('tracks/easy', 'tracks/medium', 'tracks/hard', 'ramp/easy', 'halfpipe/easy'):
            for state in ('normal', 'down'):
                key = f'data/levels/{venue}/{track}/menu_texture_{state}.tga'
                options = {}
                if (venue, track) in signs:
                    options['protect'] = signs[venue, track]
                shared(plates[key], 'course preview', **options)

    for edition in ('EU', 'US'):
        for slot in range(12):
            entry = dict(source=f'{LOADING}/load{slot}.tga', category='loading', composite=True)
            if edition == 'US':
                entry['edition'] = edition
            assets[loading_key(edition, slot)] = entry
    return assets


def page(root):
    result = Image.new('RGB', PAGE)
    for slot in range(12):
        col, row = slot % 4, slot // 4
        with Image.open(root / LOADING / f'load{slot}.tga') as tile:
            # Tiles are independently paletted. Drop internal duplicate edges
            # before converting their local colour indices to a common image.
            box = (int(col > 0), int(row > 0), 256 - int(col < 3), 256 - int(row < 2))
            result.paste(tile.crop(box).convert('RGB'), (STEP * col + box[0], STEP * row + box[1]))
    return result


def save(image, path, **options):
    path.parent.mkdir(parents=True, exist_ok=True)
    temporary = path.with_suffix('.tmp')
    image.save(temporary, format='PNG' if path.suffix == '.png' else 'JPEG', **options)
    temporary.replace(path)


def queue(work, name, image):
    path = work / 'queue' / f'menu_{name}.png'
    if not path.exists() and not master_path(work, name).exists():
        save(image, path)


def master_path(work, name):
    return work / 'masters' / f'menu_{name}_localsr_4x.png'


def master(work, name, size):
    with Image.open(master_path(work, name)) as image:
        if image.size != tuple(n * SCALE for n in size):
            raise ValueError(f'Unexpected 4x master size for {name}: {image.size}')
        return image.convert('RGB')


def block_name(edition, col, row):
    return f'loading_{edition.lower()}_{row}_{col}'


def original_strip(eu):
    strip = Image.new('RGBA', (256, 512))
    for row, path in enumerate(CHILLER):
        with Image.open(eu / path) as image:
            strip.paste(image, (0, 256 * row))
    return strip


def prepare(work, us, eu):
    assets = catalog(us, eu)
    lists = work / 'lists'
    lists.mkdir(parents=True, exist_ok=True)
    temporary = lists / 'menu.tmp'
    temporary.write_text(json.dumps(assets, indent=2, sort_keys=True) + '\n')
    temporary.replace(lists / 'menu.json')
    queue(work, 'chiller', original_strip(eu).convert('RGB'))
    for edition, root in (('EU', eu), ('US', us)):
        original = page(root)
        for row, y in enumerate((0, PAGE[1] - BLOCK[1])):
            for col, x in enumerate((0, PAGE[0] - BLOCK[0])):
                queue(work, block_name(edition, col, row), original.crop((x, y, x + BLOCK[0], y + BLOCK[1])))


def join(first, second, axis):
    """Discard model edges and crossfade 64 source pixels in the overlap."""
    size = list(first.size)
    size[axis] = PAGE[axis] * SCALE
    out = Image.new('RGB', size)
    out.paste(first)
    start = size[axis] // 2 - 128
    offset = [0, 0]
    offset[axis] = start - (size[axis] - second.size[axis])
    tail = second.crop((*offset, *second.size))
    fade = Image.linear_gradient('L')
    if axis == 0:
        fade = fade.transpose(Image.Transpose.TRANSPOSE)
    ramp = list(tail.size)
    ramp[axis] = 256
    mask = Image.new('L', tail.size, 255)
    mask.paste(fade.resize(ramp))
    out.paste(tail, (start, 0) if axis == 0 else (0, start), mask)
    return out


def loading_mask(edition):
    # Protect the actual release number, credits, vertical lettering, publisher
    # emblem and edition-specific title, not a guessed replacement inscription.
    mask = Image.new('L', PAGE)
    draw = ImageDraw.Draw(mask)
    draw.rectangle((934, 0, 1017, 46), 255)
    draw.rectangle((313, 718, 1001, 754), 255)
    draw.polygon([(0, 0), (122, 0), (212, 763), (0, 763)], 255)
    draw.ellipse((705, 49, 977, 319), 255)
    if edition == 'US':
        draw.polygon([(310, 289), (950, 328), (963, 614), (470, 733),
                      (481, 565), (252, 569)], 255)
    else:
        draw.polygon([(116, 54), (614, 153), (1017, 366), (1017, 686), (179, 634)], 255)
    return mask.filter(ImageFilter.GaussianBlur(2)).resize(tuple(n * SCALE for n in PAGE), Image.Resampling.BILINEAR)


def finish(work, us, eu):
    pack = work / 'pack'
    original = original_strip(eu)
    strip = master(work, 'chiller', original.size)
    # Filter across the cut in the hand lettering, not at two clamped edges.
    ink = original.getchannel('R').point(lambda value: 255 if value > 160 else 0)
    ink = ink.filter(ImageFilter.MaxFilter(11)).filter(ImageFilter.GaussianBlur(1))
    strip.paste(original.convert('RGB').resize(strip.size, Image.Resampling.LANCZOS),
                (0, 0), ink.resize(strip.size, Image.Resampling.BILINEAR))
    strip.putalpha(original.getchannel('A').resize(strip.size, Image.Resampling.BILINEAR))
    for row, path in enumerate(CHILLER):
        half = strip.crop((0, row * 1024, 1024, (row + 1) * 1024))
        save(half, pack / (path.lower() + '.png'))
    for edition, root in (('EU', eu), ('US', us)):
        def row_image(row):
            return join(master(work, block_name(edition, 0, row), BLOCK),
                        master(work, block_name(edition, 1, row), BLOCK), 0)

        result = join(row_image(0), row_image(1), 1)
        result.paste(page(root).resize(result.size, Image.Resampling.LANCZOS), (0, 0), loading_mask(edition))
        for slot in range(12):
            x, y = STEP * SCALE * (slot % 4), STEP * SCALE * (slot // 4)
            tile = result.crop((x, y, x + 1024, y + 1024))
            save(tile, pack / (loading_key(edition, slot) + '.jpg'), quality=100, subsampling=0)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('stage', choices=('prepare', 'finish'))
    parser.add_argument('us', type=Path)
    parser.add_argument('eu', type=Path)
    parser.add_argument('work', type=Path)
    args = parser.parse_args()
    if args.stage == 'prepare':
        prepare(args.work, args.us, args.eu)
    else:
        finish(args.work, args.us, args.eu)


if __name__ == '__main__':
    main()
