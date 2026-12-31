"""Write private JSON for placed stock scenery, excluding the existing banner pack."""
import argparse
from collections import Counter, defaultdict
import filecmp
import json
from pathlib import Path
import re
from runpy import run_path
from struct import iter_unpack, unpack_from
import sys


# Use the same stock HTL reader and spline reach bound as the banner catalog.
banner = run_path(str(Path(__file__).with_name('banner-inventory.py')))
key, fields, records = banner['key'], banner['fields'], banner['records']


# Class names, not directory names: some models borrow another model's paint.
CLASSES = {
    'buildings': '''barn bench bridge_small bridge_stone fountain hotel hotel_2 house_1
                    maja research_station sawmill skyscraper workshop''',
    'vegetation': '''kaatunut_puu log log_pile tree tree_alpine02 tree_fir_1 tree_fir_2
                     tree_fir_cross tree_fir_cross_2 tree_old tree_stump_1 tree_stump_2''',
    'rocks': '''arch_rock arch_rock_2 arch_snow boulder_1 rock_1 rock_2 rock_3 rock_4
                rock_wall_1 rock_wall_2''',
    'vehicles': '''airplane excavator helicopter kontti landcruiser snowcat snowcat_2
                   train train_car train_car_log truck truck_2 van zeppelin''',
    'signs': '''avalanche_barrier barrel_metal lamp light_stand ramp_snowy ramp_wooden
                ristikkotolppa sign_avalanche sign_halfpipe sign_park slab slab_2
                slope_arrow_left slope_arrow_right slope_easy slope_hard slope_medium
                streetlight_3 valo_tolppa valo_tolppa_big varoitus_aita''',
}


# Source-pixel rectangles for small lettering and narrow decals. Larger signs
# like Avalanche and Halfpipe have enough pixels to redraw the lettering.
PROTECT = {
    'fence_wire_2/sign_snowy.tga': [(5, 57, 106, 112)],
    'helicopter/side_med.tga': [(109, 138, 224, 201)],
    'helicopter/side_med_2.tga': [(116, 146, 201, 172)],
    'landcruiser/landcru.jpg': [(71, 29, 84, 126), (172, 27, 186, 128)],
    'snowcat/back.tga': [(12, 26, 54, 38)],
    'snowcat/front.tga': [(11, 23, 56, 36), (173, 152, 228, 175)],
    'snowcat/side.tga': [(26, 110, 104, 131), (166, 133, 210, 150)],
    'snowcat_2/snowcat.tga': [(346, 431, 435, 459)],
    'truck/tr1bck.tga': [(18, 80, 109, 99)],
    'truck/truck.tga': [(42, 85, 57, 233), (162, 71, 216, 255)],
    'truck2/truck2.tga': [(45, 90, 93, 221), (177, 74, 210, 254)],
    'van/vani.tga': [(59, 32, 81, 180), (178, 28, 198, 179)],
}

# Continuous stock spline strips. Individual triangles need not span a whole
# repeat: the next panel starts at the opposite edge. Omit standalone posts.
STRIPS = {0, 2, 3, 5, 8, 9, 10, 11, 12, 13, 17, 18, 21, 23, 28, 31, 32, 33, 34, 37, 38, 41}


def panel_category(index):
    if index in (50, 51, 52):  # the village street fronts are spline panels
        return 'buildings'
    if index in (8, 13, 14, 15, 17, 18, 19, 20, 21, 37, 38):
        return 'rocks'
    if index in (10, 11, 12):
        return 'vegetation'
    return 'signs'  # includes barriers, lifts, utilities and banner supports


def hx_visuals(path):
    """Resolve face IDs and UV wrap, not just material names in the HX directory."""
    data = memoryview(path.read_bytes())
    first, _, table = unpack_from('<III', data, 92)

    def child(parent, kind):
        offset, = unpack_from('<I', data, parent + 16)
        while offset:
            tag, _, _, sibling = unpack_from('<4I', data, offset)
            if tag == kind:
                return offset
            if sibling and sibling <= offset:
                raise ValueError(f'Invalid HX sibling in {path}')
            offset = sibling

    def payload(parent, kind):
        chunk = child(parent, kind)
        if not chunk:
            return b''
        index, = unpack_from('<I', data, chunk + 4)
        offset, size = unpack_from('<II', data, table + index * 8)
        return data[offset:offset + size]

    def name(parent, kind):
        return key(bytes(payload(parent, kind)[:-1]).decode('latin1'))

    labels = {}
    meshes = {}
    for offset in range(first, table, 28):
        tag, = unpack_from('<I', data, offset)
        if tag == 11:
            index, = unpack_from('<I', payload(offset, 12))
            slot = child(offset, 13)
            labels[index] = name(slot, 15).split('/')[-1] if slot else 'not_defined'
        elif tag == 17:
            mesh = child(offset, 0)
            if mesh and payload(mesh, 1):
                meshes[name(offset, 3)] = mesh

    # docs/hx-materials.md: a missing ID is distinct from a material without a
    # texture. Keep IDs separate until the one-entry mixed-mesh rule is applied.
    visuals = {}
    for label, mesh in meshes.items():
        ids, uvs = payload(mesh, 10), payload(mesh, 5)
        if not ids or not uvs:  # space meshes are not painted
            continue
        wrapped = defaultdict(bool)
        for (index,), uv in zip(iter_unpack('<I', ids), iter_unpack('<6f', uvs), strict=True):
            # UVs sometimes straddle zero on an atlas. Require more than a
            # full repeat, allowing for the small overscan on signs and trees.
            if not wrapped[index]:
                wrapped[index] = any(max(axis) - min(axis) > 1.05 for axis in (uv[::2], uv[1::2]))
        a, b, c = unpack_from('<3f', payload(mesh, 6))
        xs = [a*x + b*y + c*z for x, y, z in iter_unpack('<3f', payload(mesh, 2))]
        visuals[label] = max(xs) - min(xs), [(labels.get(i), tile) for i, tile in wrapped.items()]
    return visuals


def inventory(root, excluded):
    files = {key(p.relative_to(root).as_posix()): p for p in root.rglob('*') if p.is_file()}
    assets = {}
    databases = {}

    def text(path):
        return files[key(path)].read_text(encoding='latin1')

    def original(logical):
        folder, leaf = logical.rsplit('/', 1)
        for detail in ('hires/24bit/', '', 'medres/24bit/', 'lores/24bit/', 'vlores/24bit/'):
            path = files.get(f'{folder}/{detail}{leaf}')
            if path:
                return path.relative_to(root).as_posix()
        raise FileNotFoundError(logical)

    def visuals(config):
        hx = key(config['hx_file'])
        if hx not in databases:
            databases[hx] = hx_visuals(files[hx])
        for i in range(8):
            name = config.get(f'hx_mesh_name_lod{i}', '').lower()
            if name and name != 'not_defined':
                yield databases[hx][name]

    def add(material, bindings, category, strip=False):
        # Material blocks are flat. End each at its own closing brace:
        # the skyscraper's anonymous block must not overwrite entrance_high.
        paints = [fields(block) for block in re.findall(r'\bmaterial\s*\{([^}]*)\}', text(material))]
        if len(paints) == 1 and len(bindings) > 1:
            return  # renderer uses its untextured default for all faces
        names = {}
        for paint in paints:
            names.setdefault(paint.get('material_name', 'not_defined').lower(), paint)
        for label, tile in bindings:
            if label is None:
                continue
            paint = names.get(label, paints[-1])
            if paint.get('material_type', '').lower() == 'additive':
                continue  # fire and reflection effects
            logical = key(paint['texture'])
            if logical in excluded or '/objects/' not in logical:
                continue  # includes shared terrain snow on tunnel and arch faces
            if logical not in assets:
                assets[logical] = dict(category=category, source=original(logical))
                decal = logical.rsplit('/objects/', 1)[1]
                if decal in PROTECT:
                    assets[logical]['protect'] = PROTECT[decal]
            if tile or strip:
                assets[logical]['tile'] = True

    shared = defaultdict(list)
    panels = {}
    panel_art = {}
    for name, spec in records(text('data/general/object_classes.txt')):
        if name != 'fence_mesh':
            shared[name].append(spec)
            continue
        index = int(spec['idx'])
        if key(spec['trimesh_file']) not in files:
            continue
        config = fields(text(spec['trimesh_file']))
        extent, bindings = next(visuals(config))  # splines always use first visual LOD
        scale = float(config.get('scale', '{0.01}').strip('{}').split(',')[0])
        panels[index] = extent * scale, float(spec.get('spline_length_offset', 0))
        panel_art[index] = spec['material_file'], bindings

    placed = set()
    witnessed = set()
    for path in files:
        if not re.fullmatch(r'data/levels/(?!special/)[^/]+/(?:tracks/[^/]+|halfpipe|ramp)/resource_config.txt', path):
            continue
        course = path.rsplit('/', 1)[0]
        if course.endswith(('/halfpipe', '/ramp')):
            course += '/easy'
        for name, obj in records(text(course + '/object_data.txt')):
            if name != 'fence':
                # Neither edition changes the inclusion mask on the stock courses.
                if int(obj.get('level_inclusion_mask', -1)):
                    placed.add(name)
                continue
            if int(obj.get('safety_spline', 0)):
                continue
            points = [tuple(map(float, p.split(',')))[::2]
                      for p in re.findall(r'\{([^{}]+)\}', obj.get('control_points', ''))]
            if len(points) < 2:
                continue
            ids = [int(i) & 255 for i in re.findall(r'[+-]?\d+', obj.get('trimesh_idx_list', ''))] or [0]
            missing = set(ids) - witnessed
            if missing:
                witnessed.update(banner['panel_witnesses'](obj, points, ids, panels, missing))

    parts = set()
    for weather in ('cloudy', 'day', 'night', 'sunset'):
        definitions = defaultdict(list)
        for name, spec in records(text(f'data/general/{weather}/object_classes.txt')):
            definitions[name].append(spec)
        for category, names in CLASSES.items():
            for name in names.split():
                if name not in placed:
                    continue
                for suffix in ('_class', '_mesh', '_2d_mesh'):
                    block = name + suffix
                    for spec in definitions.get(block, shared.get(block, ())):
                        for second in ('', '_2'):
                            triangle = spec.get('trimesh_file' + second)
                            if triangle:
                                parts.add((category, triangle, spec['material_file' + second]))
    for category, triangle, material in sorted(parts):
        for _, bindings in visuals(fields(text(triangle))):
            add(material, bindings, category)
    for index in sorted(witnessed - {99}):  # transparent spacer
        add(*panel_art[index], panel_category(index), index in STRIPS)
    return assets


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('us', type=Path)
    parser.add_argument('eu', type=Path)
    parser.add_argument('banners', type=Path)
    args = parser.parse_args()
    excluded = set(json.loads(args.banners.read_text())['assets'])
    assets = inventory(args.eu, excluded)
    for logical, entry in inventory(args.us, excluded).items():
        if logical not in assets:
            assets[logical] = dict(entry, edition='US')
        elif not filecmp.cmp(args.us / entry['source'], args.eu / assets[logical]['source'], shallow=False):
            raise ValueError(f'Conflicting editions for {logical}')
    print(Counter(a['category'] for a in assets.values()), file=sys.stderr)
    json.dump(assets, sys.stdout, indent=2, sort_keys=True)
    print()


if __name__ == '__main__':
    main()
