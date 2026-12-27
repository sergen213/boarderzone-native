#!/usr/bin/env python3
"""Private developer analysis. Never used to build or run the native game."""
import argparse
from concurrent.futures import ThreadPoolExecutor
import hashlib
import json
import os
from pathlib import Path
import re
import struct
import subprocess

from native_coverage import images, independent, links, reviewed_rows


# These are supplied system redistributables and an uninstaller, not game logic.
EXCLUDED = {'mfc42.dll', 'msvcp60.dll', 'msvcrt.dll', 'ws2help.dll', 'ws2_32.dll', 'uninstall.exe'}


def modules(us, eu, host):
    for edition, root in [('US', us), ('EU', eu)]:
        files = [p for p in root.iterdir() if p.is_file() and p.suffix.lower() in ('.exe', '.dll')
                 and p.name.lower() not in EXCLUDED]
        if edition == 'EU':
            files.append(host)
        names = {p.name.lower() for p in files}
        if len(names) != len(files) or not {'supreme_game.dll', 'supreme_server.dll', 'main_menu.dll',
                                             'boarderz.exe' if edition == 'US' else 'supreme.exe'} <= names:
            raise ValueError(f'{edition}: missing core game modules or duplicate module names')
        for path in sorted(files, key=lambda p: p.name.lower()):
            with path.open('rb') as f:
                yield edition, path, hashlib.file_digest(f, 'sha256').hexdigest()


def command(*args):
    return json.loads(subprocess.check_output(args))


def pages(store, digest, sweep, operation):
    offset = 0
    while offset is not None:
        page = command('zword', operation, '--store', store, digest, sweep, '--offset', str(offset), '--limit', '128')
        if (page['binary_id'], page['sweep_id'], page['offset']) != (digest, sweep, offset):
            raise ValueError(f'{digest}: inconsistent {operation} page')
        yield from page['entries']
        next_offset = page['next_offset']
        if next_offset is not None and (not page['entries'] or next_offset != offset + len(page['entries'])):
            raise ValueError(f'{digest}: discontinuous {operation}')
        offset = next_offset


def sweep_image(store, digest, path, workers):
    plan = command('zword', 'sweep-prepare', '--store', store, path)
    if plan['binary_id'] != digest:
        raise ValueError(f'Image changed during import: {path.name}')
    sweep = plan['sweep_id']
    if plan['pending']:
        subprocess.run(['zword', 'sweep-run', '--store', store, digest, sweep, '--all', '--workers', str(workers)],
                       stdout=subprocess.DEVNULL, check=True)
        plan = command('zword', 'sweep-progress', '--store', store, digest, sweep)
    entries = pages(store, digest, sweep, 'sweep-page')
    checks = pages(store, digest, sweep, 'sweep-integrity')
    records = {}
    for index, (entry, check) in enumerate(zip(entries, checks, strict=True)):
        address = entry['candidate']['address']
        result = entry['result']
        if (address in records or not result or result['address'] != address or check['index'] != index or
                check['integrity'] != 'verified' or check['recorded_status'] != result['status']):
            raise ValueError(f'{path.name} {address:#x}: unverified result {check}')
        records[address] = dict(origin='sweep', status=result['status'], artifact=result['decompilation_artifact_id'])
    if len(records) != plan['candidate_count'] or plan['pending']:
        raise ValueError(f'{path.name}: incomplete sweep')
    return plan, records


def additional_entries(path):
    # A second, independent entry-point finder recovers indirect methods missed by
    # the PE index. Use addresses only, not inferred sizes or translated text.
    functions = command('r2', '-N', '-q', '-A', '-c', 'aflj', path.resolve())
    return {row['addr'] for row in functions if row['type'] == 'fcn' and row['ninstrs'] > 0}


def import_slots(path, base):
    # GNU objdump prints PE32 import slots as RVAs. An ordinal identifies a
    # slot in one DLL, not a symbol name. Do not guess names from other images.
    headers = subprocess.check_output(['objdump', '-p', path.resolve()], env=dict(os.environ, LC_ALL='C'))
    imports = {}
    library = None
    for line in headers.decode('ascii', errors='replace').splitlines():
        fields = line.split()
        if fields[:2] == ['DLL', 'Name:'] and len(fields) == 3:
            library = fields[2]
        elif library and len(fields) == 4 and re.fullmatch('[0-9a-f]{8}', fields[0]):
            rva, ordinal, hint, symbol = fields
            if ordinal == '<none>' and symbol != '<none>':
                imports[base + int(rva, 16)] = (library, symbol)
            elif ordinal.isdecimal() and hint == symbol == '<none>':
                imports[base + int(rva, 16)] = (library, '#' + ordinal)
    return imports


def stream_initializers(imports, blocks):
    """Recognize complete MSVC narrow/wide stream lifetime groups, not arbitrary thunks."""
    groups = {}
    # call constructor; tail-jump to registration. Both object methods load
    # the same this pointer and jump through complementary named imports.
    pattern = re.compile(rb'\xe8\x0b\0\0\0\xe9\x16\0\0\0.{6}'
                         rb'\xb9(.{4})\xff\x25(.{4}).{5}'
                         rb'\x68(.{4})\xe8(.{4})\x59\xc3.{4}'
                         rb'\xb9\1\xff\x25(.{4})', re.S)
    for start, block in blocks:
        for match in pattern.finditer(block):
            entry = start + match.start()
            obj, ctor, callback, distance, dtor = struct.unpack('<IIIiI', b''.join(match.groups()))
            if callback != entry + 48:
                continue
            library, kind = imports.get(ctor, ('', ''))
            if kind not in ('??0Init@ios_base@std@@QAE@XZ', '??0_Winit@std@@QAE@XZ'):
                continue
            if imports.get(dtor) != (library, '??1' + kind[3:]):
                continue
            # Require the CRT registration wrapper and its _onexit import.
            target = match.start() + 42 + distance
            if target < 44 or target + 9 > len(block) or block[target:target+5] != b'\xff\x74\x24\x04\xe8':
                continue
            if struct.unpack_from('<i', block, target + 5)[0] != -53 or block[target-31:target-29] != b'\xff\x15':
                continue
            slot, = struct.unpack_from('<I', block, target - 29)
            if imports.get(slot, ('', ''))[1] != '_onexit':
                continue
            stream = 'wide' if '_Winit' in kind else 'narrow'
            for i, role in enumerate(('initialize', 'construct', 'register destruction', 'destroy')):
                groups[entry + i * 16] = f'{role} {stream} stream guard {obj:#010x}'
    return groups


def _scene_methods(start, block, data, tables, factory, targets):
    """Trace only the compact factory forms where the primary table is explicit."""
    placement, resource, delete = targets
    pos = factory - start
    # (relative base call, primary table store). Both act on the allocation in ESI.
    for call, store, base in ((0x40, 0x45, placement), (0x33, 0x49, resource),
                              (0x35, 0x4a, resource), (0x35, 0x51, resource), (0x33, 0x38, resource)):
        if (block[pos + call - 2:pos + call + 1] != b'\x8b\xce\xe8' or
                block[pos + store:pos + store + 2] != b'\xc7\x06'):
            continue
        distance, = struct.unpack_from('<i', block, pos + call + 1)
        if factory + call + 5 + distance != base:
            continue
        address, = struct.unpack_from('<I', block, pos + store + 2)
        for low, section in data:
            if low <= address <= low + len(section) - 12:
                slots = struct.unpack_from('<III', section, address - low)
                break
        else:
            raise ValueError(f'Invalid scene table {address:#x}')
        if not all(s in tables for s in slots):
            raise ValueError(f'Non-method in scene table {address:#x}')
        # Slot zero destroys unconditionally and frees only for flag bit 0.
        offset = slots[0] - start
        if (block[offset:offset + 4] != b'\x56\x8b\xf1\xe8' or
                block[offset + 8:offset + 17] != b'\xf6\x44\x24\x08\x01\x74\x09\x56\xe8' or
                block[offset + 21:offset + 30] != b'\x83\xc4\x04\x8b\xc6\x5e\xc2\x04\x00'):
            raise ValueError(f'Unexpected deleting destructor at {slots[0]:#x}')
        destroy_call, delete_call = struct.unpack_from('<i9xi', block, offset + 4)
        if slots[0] + 21 + delete_call != delete:
            raise ValueError(f'Unexpected deallocator for {address:#x}')
        yield slots[0], f'destroy and conditionally free (table {address:#010x})'
        yield slots[0] + 8 + destroy_call, 'destructor'
        for i in (1, 2):
            yield slots[i], f'table {address:#010x} slot +{4 * i:02x}'
        return


def scene_initializers(blocks, data, tables):
    """Recover complete named Initialiser groups in the two pinned game DLLs."""
    # Constructor, destructor and CRT exit registrar, independently traced per image.
    targets = {0x100d9da0: (0x100d9e90, 0x1014404c, (0x100d33f0, 0x100d9f80, 0x10143d4a)),
               0x100d9d00: (0x100d9df0, 0x10143fac, (0x100d3350, 0x100d9ee0, 0x10143caa))}
    identifier = re.compile(rb'\w+\0')
    # The CRT startup table calls a binder then jumps to exit registration.
    setup = re.compile(rb'\xe8\x0b\0\0\0\xe9(.{4}).{6}'
                       rb'\x68(.{4})\x68(.{4})\xb9(.{4})\xe8(.{4})\xc3', re.S)
    # Register the callback. It tests and sets the same bit in the same byte
    # before tail-jumping to the destructor with the bound object as this.
    cleanup = re.compile(rb'\x68(.{4})\xe8(.{4})\x59\xc3.{4}'
                         rb'\x8a\x0d(.{4})\xb0(.)\x84\xc8\x75\x12\x0a\xc8\x88\x0d\3'
                         rb'\xb9(.{4})\xe9(.{4})\xc3', re.S)
    roles = {}
    factories = {}
    methods = {}
    guards = set()
    for start, block in blocks:
        for match in setup.finditer(block):
            entry = start + match.start()
            if entry not in tables:
                continue
            jump, factory, label, obj, call = struct.unpack('<iIIIi', b''.join(match.groups()))
            ctor = entry + 36 + call
            if ctor not in targets:
                continue
            destroy, registrar, bases = targets[ctor]
            registration = entry + 10 + jump
            tail = cleanup.match(block, registration - start) if start <= registration else None
            if not tail:
                raise ValueError(f'Missing initializer cleanup at {registration:#x}')
            callback, call, flag, mask, owner, jump = struct.unpack('<IiIBIi', b''.join(tail.groups()))
            if (callback != registration + 16 or registration + 10 + call != registrar or
                    callback + 30 + jump != destroy or owner != obj or mask.bit_count() != 1 or
                    (flag, mask) in guards or not start <= factory < start + len(block)):
                raise ValueError(f'Inconsistent initializer at {entry:#x}')
            guards.add((flag, mask))
            name = next((identifier.match(section, label - base)
                         for base, section in data if base <= label < base + len(section)), None)
            if not name:
                raise ValueError(f'Invalid initializer name at {label:#x}')
            key = name[0][:-1].decode('ascii')
            roles[entry] = f'initialize {key} then register cleanup at {registration:#010x}'
            roles[entry + 16] = f'bind {key} to factory {factory:#010x} on {obj:#010x}'
            roles[registration] = f'register {key} exit callback {callback:#010x}'
            roles[callback] = f'unlink {key} on first exit only: {flag:#010x} mask {mask:#04x}'
            if factory not in factories:
                for address, role in _scene_methods(start, block, data, tables, factory, bases):
                    methods.setdefault(address, []).append((factory, role))
            factories.setdefault(factory, []).append(key)
    if len(roles) != 4 * len(guards) or roles.keys() & factories.keys():
        raise ValueError('Overlapping initializer groups')
    for factory, names in factories.items():
        roles[factory] = 'factory for ' + ', '.join(names)
    if roles.keys() & methods.keys():
        raise ValueError('Scene method overlaps an initializer or factory')
    for address, owners in methods.items():
        roles[address] = 'method: ' + '; '.join(f'{role} of {", ".join(factories[f])}' for f, role in owners)
    return roles


def dispatch_and_padding(path):
    # Only called for the pinned PE32 originals. A run of code pointers picks
    # up indirect calls (notably the speech vtable) and CRT initializers.
    # Alignment after a return is weaker evidence; keep it in its own bucket.
    image = memoryview(path.read_bytes())
    pe, = struct.unpack_from('<I', image, 60)
    count, = struct.unpack_from('<H', image, pe + 6)
    optional, = struct.unpack_from('<H', image, pe + 20)
    base, = struct.unpack_from('<I', image, pe + 24 + 28)
    sections = pe + 24 + optional
    code = []
    blocks = []
    data = []
    aligned = set()
    for i in range(count):
        name, size, rva, length, offset, flags = struct.unpack_from('<8sIIII12xI', image, sections + 40 * i)
        block = image[offset:offset + min(size, length)]
        if flags & 0x20000000:
            start = base + rva
            code.append((start, start + len(block)))
            blocks.append((start, block))
            for match in re.finditer(rb'(?:\xc3|\xc2.\x00)(?:\x90{2,}|\xcc{2,})(?=[^\x90\xcc\x00])', block, re.S):
                address = start + match.end()
                if address % 16 == 0:
                    aligned.add(address)
        elif name.rstrip(b'\0') in (b'.data', b'.rdata'):
            data.append((base + rva, block))
    tables = set()
    for _, block in data:
        previous = None
        for pointer, in struct.iter_unpack('<I', block[:len(block) // 4 * 4]):
            if not any(lo <= pointer < hi for lo, hi in code):
                previous = None
                continue
            if previous is not None:
                tables.update((previous, pointer))
            previous = pointer
    imports = import_slots(path, base)
    forwarders = {}
    for start, block in blocks:
        # Only classify an existing candidate whose very first instruction
        # transfers to an actual import. Never discover starts by opcode alone.
        for match in re.finditer(rb'\xff\x25(.{4})', block, re.S):
            slot = int.from_bytes(match[1], 'little')
            if slot in imports:
                library, symbol = imports[slot]
                forwarders[start + match.start()] = f'forward to {library}!{symbol} via {slot:#010x}'
    scene = scene_initializers(blocks, data, tables) if path.name == 'Supreme_Game.dll' else {}
    return tables, aligned, stream_initializers(imports, blocks), forwarders, scene


def decompile_entry(store, digest, address):
    # Zword saves the whole artifact. Do not export its text into this report.
    data = command('zword', 'decompile-at', '--store', store, digest, hex(address), '--limit', '1')
    if data.get('binary_id') != digest or data.get('address') != address or not data.get('decompilation'):
        raise ValueError(f'{digest} {address:#x}: {data.get("error", "no pinned result")}')
    result = data['decompilation']
    status = result['status']
    if status == 'complete' and data['graph']['status'] != 'complete':
        status = 'partial'
    return address, dict(status=status, artifact=result['artifact_id'])


def analyze(out, digest, path, workers, reviewed, refresh):
    store = out / 'store'
    target = out / f'{digest}.json'
    if target.exists() and not refresh:
        saved = json.loads(target.read_text())
        plan = saved['sweep']
        if plan['binary_id'] != digest or not store.is_dir():
            raise ValueError(f'{path.name}: invalid cached analysis; refresh required')
        records = {int(a, 16): row for a, row in saved['functions'].items()}
        r2_count = saved['independent_candidates']
        other = set()
    else:
        plan, records = sweep_image(store, digest, path, workers)
        other = additional_entries(path)
        r2_count = len(other)
    tables, aligned, guards, forwarders, scene = dispatch_and_padding(path)
    recovered = {a for a, (_, handler) in independent(out, digest).items() if not handler}
    origins = {}
    for kind, addresses in [('additional', other), ('table', tables), ('alignment', aligned),
                            ('manual', reviewed), ('ghidra', recovered), ('runtime', guards.keys()),
                            ('initializer', scene.keys())]:
        for address in addresses - records.keys():
            origins.setdefault(address, kind)
    roles = guards | {a: role for a, role in forwarders.items() if a in records or a in origins}
    if not origins and target.exists() and not refresh:
        if (roles == {a: row['runtime'] for a, row in records.items() if 'runtime' in row} and
                scene == {a: row['scene'] for a, row in records.items() if 'scene' in row}):
            return
    print(f'{path.name}: {len(records)} indexed, {len(origins)} new starts', flush=True)
    with ThreadPoolExecutor(max_workers=workers) as pool:
        for address, entry in pool.map(lambda a: decompile_entry(store, digest, a), sorted(origins)):
            records[address] = dict(origin=origins[address], **entry)
    for address, row in records.items():
        if address in roles:
            row['runtime'] = roles[address]
        else:
            row.pop('runtime', None)
        if address in scene:
            row['scene'] = scene[address]
        else:
            row.pop('scene', None)
    pending = target.with_suffix('.tmp')
    with pending.open('w') as f:
        json.dump(dict(sweep=plan, independent_candidates=r2_count,
                       functions={hex(k): v for k, v in sorted(records.items())}), f)
    pending.replace(target)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('us', type=Path, help='US original game directory')
    parser.add_argument('eu', type=Path, help='European extracted game DLL directory')
    parser.add_argument('host', type=Path, help='European disc data/Supreme.exe')
    parser.add_argument('out', type=Path, help='private directory outside all game trees')
    parser.add_argument('--workers', type=int, default=1, choices=range(1, 7))
    parser.add_argument('--refresh', action='store_true', help='Rebuild reports from original media and the Zword store')
    args = parser.parse_args()
    os.umask(0o077)
    out = args.out.resolve()
    for root in [args.us, args.eu, args.host.parent]:
        if out.is_relative_to(root.resolve()):
            parser.error('Do not write analysis inside original media')
    out.mkdir(parents=True, exist_ok=True)
    inputs = list(modules(args.us, args.eu, args.host))
    pinned = images()
    if {(ed, p.name): h for ed, p, h in inputs} != pinned:
        parser.error('Missing, extra or changed game module: expected the pinned US and EU media')
    reviewed = links(pinned).keys() | reviewed_rows(pinned, 'original_rules.tsv').keys()
    index = [{'edition': ed, 'module': p.name, 'sha256': h} for ed, p, h in inputs]
    manifest = out / 'images.json'
    if manifest.exists() and json.loads(manifest.read_text()) != index:
        parser.error('Image set changed: choose a separate analysis directory')
    manifest.write_text(json.dumps(index, indent=2) + '\n')
    for digest, path in {h: p for _, p, h in inputs}.items():
        analyze(out, digest, path, args.workers, {a for h, a in reviewed if h == digest}, args.refresh)


if __name__ == '__main__':
    main()
