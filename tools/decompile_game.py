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

from native_coverage import images, links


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
    data = []
    aligned = set()
    for i in range(count):
        name, size, rva, length, offset, flags = struct.unpack_from('<8sIIII12xI', image, sections + 40 * i)
        block = image[offset:offset + min(size, length)]
        if flags & 0x20000000:
            start = base + rva
            code.append((start, start + len(block)))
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
    return tables, aligned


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
        independent = saved['independent_candidates']
        other = set()
    else:
        plan, records = sweep_image(store, digest, path, workers)
        other = additional_entries(path)
        independent = len(other)
    tables, aligned = dispatch_and_padding(path)
    origins = {}
    for kind, addresses in [('additional', other), ('table', tables), ('alignment', aligned), ('manual', reviewed)]:
        for address in addresses - records.keys():
            origins.setdefault(address, kind)
    if not origins and target.exists() and not refresh:
        return
    print(f'{path.name}: {len(records)} indexed, {len(origins)} new starts', flush=True)
    with ThreadPoolExecutor(max_workers=workers) as pool:
        for address, entry in pool.map(lambda a: decompile_entry(store, digest, a), sorted(origins)):
            records[address] = dict(origin=origins[address], **entry)
    pending = target.with_suffix('.tmp')
    with pending.open('w') as f:
        json.dump(dict(sweep=plan, independent_candidates=independent,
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
    reviewed = links(pinned)
    index = [{'edition': ed, 'module': p.name, 'sha256': h} for ed, p, h in inputs]
    manifest = out / 'images.json'
    if manifest.exists() and json.loads(manifest.read_text()) != index:
        parser.error('Image set changed: choose a separate analysis directory')
    manifest.write_text(json.dumps(index, indent=2) + '\n')
    for digest, path in {h: p for _, p, h in inputs}.items():
        analyze(out, digest, path, args.workers, {a for h, a in reviewed if h == digest}, args.refresh)


if __name__ == '__main__':
    main()
