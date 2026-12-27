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
            data.append(block)
    tables = set()
    for block in data:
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
    return tables, aligned, stream_initializers(imports, blocks), forwarders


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
    tables, aligned, guards, forwarders = dispatch_and_padding(path)
    recovered = {a for a, (_, handler) in independent(out, digest).items() if not handler}
    origins = {}
    for kind, addresses in [('additional', other), ('table', tables), ('alignment', aligned),
                            ('manual', reviewed), ('ghidra', recovered), ('runtime', guards.keys())]:
        for address in addresses - records.keys():
            origins.setdefault(address, kind)
    roles = guards | {a: role for a, role in forwarders.items() if a in records or a in origins}
    if not origins and target.exists() and not refresh:
        if roles == {a: row['runtime'] for a, row in records.items() if 'runtime' in row}:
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
