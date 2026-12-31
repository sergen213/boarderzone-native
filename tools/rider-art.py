#!/usr/bin/env python3
"""Inventory stock race clothing, equipment and boards. Write private JSON to stdout."""
import argparse
from collections import Counter
from functools import cache
import json
from pathlib import Path
import re
import runpy
import sys


# Share the stock HTL and HX readers with the banner catalog.
readers = runpy.run_path(str(Path(__file__).with_name('banner-inventory.py')))
key = readers['key']
fields = readers['fields']
records = readers['records']
hx_meshes = cache(readers['hx_meshes'])


def textures(config, labels):
    # MeshMaterials takes the first matching block or the last configured
    # block for an unmatched label. The Guide uses Vincent's HX, so g_pants
    # is not actually bound; the unmatched v_* labels use g_jacket.
    bindings = {}
    for block in re.findall(r'\bmaterial\s*\{([^}]*)\}', config):
        material = fields(block)
        last = key(material['texture'])
        bindings.setdefault(key(material['material_name']), last)
    return {bindings.get(label, last) for label in labels}


def inventory(root):
    files = {key(p.relative_to(root).as_posix()): p
             for group in ('Boards', 'Characters')
             for p in (root / 'Data' / group).rglob('*') if p.is_file()}

    def text(path):
        return files[key(path)].read_text(encoding='latin1')

    def labels(path, name):
        return hx_meshes(files[key(path)])[key(name)][1]

    assets = {}

    def add(texture, category):
        folder, name = texture.rsplit('/', 1)
        source = files[f'{folder}/hires/24bit/{name}']
        assets[texture] = dict(source=source.relative_to(root).as_posix(), category=category)

    # board_types.txt lists only ten of the thirteen stock board configs.
    for path in files:
        if not path.endswith('/boardcnf.txt'):
            continue
        board = fields(text(path))
        triangle = fields(text(board['tri_file']))
        deck = labels(triangle['hx_file'], triangle['hx_mesh_name_lod0'])
        texture, = textures(text(board['mat_file']), deck)
        add(texture, 'board')

    for kind, player in records(text('data/characters/player_types.txt')):
        if kind != 'player':
            continue
        config = text(player['mesh_config_file'])
        skin = fields(config)
        # Both editions retain an obsolete Ghost_1 entry without p_bear.hx
        # or its skin. Live ghosts use a rider model, not this placeholder.
        if key(skin['mesh_file']) == 'data/characters/ghost_1/p_bear.hx':
            continue
        used = set()
        for slot in range(5):
            suffix = f'_lod{slot}'
            name = skin.get('skin_mesh_name' + suffix)
            if name and 'skin_name' + suffix in skin:
                override = 'mesh_file' + suffix in skin and 'skin_file' + suffix in skin
                mesh = skin['mesh_file' + suffix] if override else skin['mesh_file']
                used.update(labels(mesh, name))
        for texture in textures(config, used):
            # Faces are separate in all stock outfits. Both shared body
            # sheets contain equipment only (boots, bindings and gloves).
            if '_face' in texture:
                continue
            if texture.endswith('_body.tga'):
                add(texture, 'equipment')
            elif '/bulk_' in texture:
                add(texture, 'race outfit')
            else:
                add(texture, 'rider clothing')
    return assets


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('us', type=Path)
    parser.add_argument('eu', type=Path)
    args = parser.parse_args()
    us = inventory(args.us)
    assets = inventory(args.eu)
    for texture, item in us.items():
        if texture not in assets:
            assets[texture] = dict(item, edition='US')
        elif (args.us / item['source']).read_bytes() != (args.eu / assets[texture]['source']).read_bytes():
            raise ValueError(f'Edition-specific artwork for {texture}')
    print(dict(Counter(item['category'] for item in assets.values())), file=sys.stderr)
    json.dump(assets, sys.stdout, sort_keys=True, indent=2)
    print()


if __name__ == '__main__':
    main()
