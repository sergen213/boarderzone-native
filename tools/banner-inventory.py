"""Inventory banner artwork in two original game trees. Write private JSON to stdout.

Courses count placed animated objects or distinct fence splines with a witnessed
panel, not repetitions of a panel on the same spline or per-weather draws.
"""
import argparse
from collections import Counter, defaultdict
import hashlib
import json
import math
from pathlib import Path
import re
from struct import iter_unpack, unpack_from
import sys


def key(name):
    return name.replace('\\', '/').lower()


def fields(body):
    return {name: value.strip().strip('"') for name, value in
            re.findall(r'(\w+)\s*=\s*("[^"]*"|[^;]*);', body)}


def records(text):
    # The original HTL writers put record names at column zero. A closing
    # brace alone is ambiguous: control_points also ends with a line of `};`.
    parts = re.split(r'^(\w+)\s*\{', text, flags=re.MULTILINE)
    for i in range(1, len(parts), 2):
        yield parts[i].lower(), fields(parts[i + 1])


def hx_meshes(path):
    """Named HX objects and their visible face bindings (docs/hx-materials.md)."""
    data = memoryview(path.read_bytes())
    first, _, table = unpack_from('<III', data, 92)

    def children(parent, kind):
        offset, = unpack_from('<I', data, parent + 16)
        while offset:
            tag, _, _, sibling = unpack_from('<4I', data, offset)
            if tag == kind:
                yield offset
            if sibling and sibling <= offset:
                raise ValueError(f'Invalid HX sibling in {path}')
            offset = sibling

    def payload(parent, kind):
        chunk = next(children(parent, kind), None)
        if chunk is None:
            return b''
        index, = unpack_from('<I', data, chunk + 4)
        offset, size = unpack_from('<II', data, table + index * 8)
        return data[offset:offset + size]

    def name(parent, kind):
        return key(bytes(payload(parent, kind)[:-1]).decode('latin1'))

    materials = {}
    objects = {}
    for offset in range(first, table, 28):
        tag, = unpack_from('<I', data, offset)
        if tag == 11:
            texture = next(children(offset, 13), None)
            if texture:
                index, = unpack_from('<I', payload(offset, 12))
                materials[index] = name(texture, 15).split('/')[-1]
        elif tag == 17:
            for mesh in children(offset, 0):
                if payload(mesh, 1):
                    objects[name(offset, 3)] = mesh
    meshes = {}
    for label, mesh in objects.items():
        ids = {i for i, in iter_unpack('<I', payload(mesh, 10))}
        # The original resource handler rotates around X. Translation cancels
        # in the longitudinal extent; use the HX transform's first row.
        a, b, c = unpack_from('<3f', payload(mesh, 6))
        xs = [a*x + b*y + c*z for x, y, z in iter_unpack('<3f', payload(mesh, 2))]
        meshes[label] = max(xs) - min(xs), {materials[i] for i in ids if i in materials}
    return meshes


def panel_witnesses(placement, points, sequence, panels, banners):
    # Don't claim a panel just because its ID occurs late in a list. Bound
    # the first cycle using the straight chord from GroundSpline::sample(0)
    # to the last point. Each .005 spline step can overshoot by at most .005
    # times the longest knot chord (the derivative is a convex combination).
    start = [(a + 4*b + c) / 6 for a, b, c in zip(points[0], points[1], points[min(2, len(points)-1)])]
    remaining = math.dist(start, points[-1])
    step = .005 * max(math.dist(a, b) for a, b in zip(points, points[1:]))
    width = float(placement.get('width', 4)) + .5 * abs(float(placement.get('width_random_multiplier', 0)))
    seen = set()
    for index in sequence:
        if index not in panels or remaining <= 0:
            break
        if index in banners:
            seen.add(index)
            if seen == banners:
                break
        extent, spacing = panels[index]
        remaining -= width * (extent + max(0, spacing)) + 2 * step
    return seen


def inventory(root):
    files = {key(str(p.relative_to(root))): p for p in root.rglob('*') if p.is_file()}
    db = {}

    def text(path):
        return files[key(path)].read_text(encoding='latin1')

    def meshes(path):
        path = key(path)
        if path not in db:
            db[path] = hx_meshes(files[path]) if path in files else {}
        return db[path]

    def original(logical):
        folder, leaf = logical.rsplit('/', 1)
        for detail in ('hires/24bit/', '', 'medres/24bit/', 'lores/24bit/', 'vlores/24bit/'):
            path = files.get(f'{folder}/{detail}{leaf}')
            if path:
                return path
        raise FileNotFoundError(logical)

    def mask(settings, active):
        if 'object_data_file' in settings:
            return int(settings['object_data_file'].get('object_inclusion_mask', -1))
        return active

    shared = list(records(text('data/general/object_classes.txt')))
    base_mask = mask(dict(shared), -1)
    animations = set()
    panels = {}
    resources = {}
    missing = []
    for name, spec in shared:
        index = int(spec.get('idx', 0))
        if name == 'animated_mesh_texture':
            if spec.get('filename'):
                resources['animated', index] = key(spec['filename'])
        elif name.endswith('_animated_mesh'):
            morph = key(spec['morph_data_file'])
            if morph not in files:
                missing.append(morph)
                continue
            data = text(morph)
            # Shipped banners have a default model and one looping sequence.
            base, frames = re.findall(r'\bhx_name\s*=\s*"([^"]+)"', data)
            default = fields(data)['default_mesh_name'].lower()
            names = re.findall(r'\bmesh_name\s*=\s*"([^"]+)"', data)
            if default in meshes(base) and names and all(n.lower() in meshes(frames) for n in names):
                animations.add(name.removesuffix('_animated_mesh'))
            else:
                missing.append(morph)
        elif name == 'fence_mesh' or name.endswith(('_class', '_mesh')):
            material = key(spec.get('material_file', ''))
            triangle = key(spec.get('trimesh_file', ''))
            if name == 'fence_mesh':
                if index == 99 or not material or not triangle or 'not_defined' in (material, triangle):
                    continue  # non-drawing spacer or placeholder
                if material not in files or triangle not in files:
                    missing.append(triangle or material)
                    continue
                config = fields(text(triangle))
                visual = next((config[f'hx_mesh_name_lod{i}'].lower() for i in range(8)
                               if config.get(f'hx_mesh_name_lod{i}', '') not in ('', 'not_defined')), None)
                models = meshes(config['hx_file'])
                if visual not in models:
                    missing.append(triangle)
                    continue
                extent, bindings = models[visual]
                scale = float(config.get('scale', '{0.01}').strip('{}').split(',')[0])
                panels[index] = extent * scale, float(spec.get('spline_length_offset', 0))
            if material not in files:
                continue
            for block, paint in records(text(material)):
                label = key(paint.get('material_name', ''))
                if block != 'material' or 'banner' not in label:
                    continue  # in particular, don't include the panel's mounting hardware
                logical = key(paint['texture'])
                if name == 'fence_mesh':
                    if label in bindings:
                        resources['fence', index] = logical
                else:
                    resources[name.rsplit('_', 1)[0], logical] = logical

    banner_ids = {i for kind, i in resources if kind == 'fence'}
    static = defaultdict(list)
    for resource in resources:
        if resource[0] not in ('animated', 'fence'):
            static[resource[0]].append(resource)
    courses = []
    evidence = defaultdict(Counter)
    skipped = Counter()
    uncertain = set()
    for config in sorted(files):
        if not re.fullmatch(r'data/levels/(?!special/)[^/]+/(?:tracks/[^/]+|halfpipe|ramp)/resource_config.txt', config):
            continue
        course = config.rsplit('/', 1)[0]
        if course.endswith(('/halfpipe', '/ramp')):
            course += '/easy'
        courses.append(course)
        active = set()
        for weather in ('cloudy', 'day', 'night', 'sunset'):
            general = dict(records(text(f'data/general/{weather}/object_classes.txt')))
            level = dict(records(text(f'{course}/{weather}/level_data.txt')))
            active.add(mask(level, mask(general, base_mask)))
        for name, obj in records(text(f'{course}/object_data.txt')):
            if name == 'object_data_file':
                active = {int(obj.get('object_inclusion_mask', -1))}
            elif name == 'fence':
                if int(obj.get('safety_spline', 0)):
                    skipped['safety_splines'] += 1
                    continue
                knots = re.findall(r'\{([^{}]+)\}', obj.get('control_points', ''))
                if len(knots) < 2:
                    skipped['short_splines'] += 1
                    continue
                ids = [int(i) & 255 for i in re.findall(r'[+-]?\d+', obj.get('trimesh_idx_list', ''))] or [0]
                candidates = banner_ids.intersection(ids)
                if candidates:
                    points = [tuple(map(float, knot.split(',')))[::2] for knot in knots]
                    found = panel_witnesses(obj, points, ids, panels, candidates)
                    for i in found:
                        evidence['fence', i][course] += 1
                    uncertain.update((i, course) for i in candidates - found)
            elif not any(m & int(obj.get('level_inclusion_mask', -1)) for m in active):
                skipped['masked'] += 1
            elif name in animations:
                slot = int(obj.get('animated_mesh_texture_id', 0))
                if ('animated', slot) in resources:
                    evidence['animated', slot][course] += 1
                else:
                    skipped['empty_slot'] += 1
            else:
                for resource in static.get(name, ()):
                    evidence[resource][course] += 1

    for i, course in sorted(uncertain):
        if not evidence['fence', i][course]:
            raise ValueError(f'Cannot establish that panel {i} is reached on {course}')
    assets = {}
    unused = []
    for (kind, index), logical in resources.items():
        uses = evidence[kind, index]
        if not uses:
            unused.append(logical)
            continue
        path = original(logical)
        assets[logical] = dict(kind=kind, id=index, courses=uses, source=path.relative_to(root).as_posix(),
                               sha256=hashlib.sha256(path.read_bytes()).hexdigest())
    return assets, dict(courses=courses, unused=sorted(unused), missing=sorted(missing), skipped=skipped)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('us', type=Path)
    parser.add_argument('eu', type=Path)
    args = parser.parse_args()
    assets = defaultdict(dict)
    editions = {}
    for edition, root in [('US', args.us), ('EU', args.eu)]:
        art, editions[edition] = inventory(root)
        for logical, entry in art.items():
            assets[logical][edition] = entry
    variants = sorted(k for k, versions in assets.items()
                      if len(versions) != 2 or versions['US']['sha256'] != versions['EU']['sha256'])
    json.dump(dict(assets=assets, editions=editions, variants=variants), sys.stdout, indent=2, sort_keys=True)
    print()


if __name__ == '__main__':
    main()
