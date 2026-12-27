#!/usr/bin/env python3
"""Join private Zword results with human-reviewed source links, never by address alone."""
import argparse
from collections import Counter
from concurrent.futures import ThreadPoolExecutor
import csv
import json
from pathlib import Path
import re
import subprocess


TOOLS = Path(__file__).resolve().parent


def rows(name):
    with (TOOLS / name).open(encoding='utf-8', newline='') as f:
        yield from csv.DictReader(f, delimiter='\t', quoting=csv.QUOTE_NONE)


def images():
    result = {}
    for row in rows('native_modules.tsv'):
        for edition in ('US', 'EU'):
            digest = row[edition]
            if digest == '-':
                continue
            key = edition, row['module']
            if key in result or not re.fullmatch('[0-9a-f]{64}', digest):
                raise ValueError(f'Invalid or duplicate module: {key}')
            result[key] = digest
    return result


def links(index):
    result = {}
    for row in rows('native_functions.tsv'):
        edition, module, address = row['edition'], row['module'], row['address']
        if (None in row or not all(row.values()) or row['status'] not in ('partial', 'rewritten') or
                not re.fullmatch('0x[0-9a-f]{8}', address)):
            raise ValueError(f'Invalid function mapping: {row}')
        for column, folder in [('source', 'src'), ('test', 'tests')]:
            if column == 'test' and row[column] == '-':
                continue
            path = (TOOLS.parent / row[column]).resolve()
            if not path.is_relative_to(TOOLS.parent / folder) or not path.is_file():
                raise ValueError(f'Invalid {column}: {row[column]}')
        if edition == 'BOTH':
            digest = index['US', module]
            if digest != index['EU', module]:
                raise ValueError(f'Different binaries cannot share an entry: {module}')
        else:
            digest = index[edition, module]
        key = digest, int(address, 16)
        if key in result:
            raise ValueError(f'Duplicate mapping: {module} {address}')
        result[key] = row
    return result


def verify_artifact(store, digest, address, artifact):
    doc = json.loads(subprocess.check_output(['zword', 'read-decompilation', '--store', store, digest,
                                              hex(address), artifact, '--limit', '1']))
    if (doc['binary_id'], doc['address'], doc['artifact_id']) != (digest, address, artifact):
        raise ValueError(f'Wrong decompilation artifact: {digest} {address:#x}')


def report(directory, index, reviewed, output, verify):
    inputs = json.loads((directory / 'images.json').read_text())
    if (len(inputs) != len(index) or
            {(r['edition'], r['module']): r['sha256'] for r in inputs} != index):
        raise ValueError('Analysis is not for the reviewed US and EU images')
    fields = ['module', 'edition', 'address', 'discovery', 'decompilation', 'native', 'behavior', 'source',
              'test', 'artifact', 'sha256']
    writer = csv.writer(output, delimiter='\t', lineterminator='\n')
    writer.writerow(fields)
    total = Counter()
    for digest in dict.fromkeys(index.values()):
        names = [(e, m) for (e, m), h in index.items() if h == digest]
        edition = '+'.join(e for e, _ in names)
        module = names[0][1]
        data = json.loads((directory / f'{digest}.json').read_text())
        sweep = data['sweep']
        functions = {int(a, 16): f for a, f in data['functions'].items()}
        summary = Counter()
        for address, info in functions.items():
            origin, status = info['origin'], info['status']
            if origin not in ('sweep', 'additional', 'table', 'alignment', 'manual') or status not in (
                    'complete', 'partial', 'failed', 'unsupported'):
                raise ValueError(f'Unrecognized analysis: {module} {address:#x} {info}')
            if status in ('complete', 'partial') and not info['artifact']:
                raise ValueError(f'Missing artifact ID: {module} {address:#x}')
            summary[origin] += 1
            summary[status] += 1
            summary[origin + '_' + status] += 1
        if (sweep['binary_id'] != digest or sweep['candidate_count'] != summary['sweep'] or
                any(sweep[k] != summary['sweep_' + k] for k in ('complete', 'partial', 'failed', 'unsupported')) or
                summary['additional'] > data['independent_candidates'] or sweep['pending']):
            raise ValueError(f'Inconsistent sweep: {module} {edition}')
        summary['zero_assumptions'] = sweep['complete_zero_assumptions']
        summary['partial_discovery'] = int(sweep['discovery_status'] != 'complete')
        if verify:
            with ThreadPoolExecutor(max_workers=verify) as pool:
                for _ in pool.map(lambda a: verify_artifact(directory / 'store', digest, a, functions[a]['artifact']),
                                  (a for a, info in functions.items() if info['artifact'])):
                    pass
        for h, a in reviewed:
            if h == digest and a not in functions:
                raise ValueError(f'Missing reviewed address {module} {a:#x}; rerun decompile_game.py')
        for address, info in sorted(functions.items()):
            row = reviewed.get((digest, address), {})
            native = row.get('status', 'unmapped')
            summary['partial_native' if native == 'partial' else native] += 1
            writer.writerow([module, edition, f'0x{address:08x}', info['origin'],
                             info['status'], native, row.get('behavior'), row.get('source'),
                             row.get('test'), info.get('artifact'), digest])
        total.update(summary)
        print(module, edition, *(summary[k] for k in ('sweep', 'additional', 'table', 'alignment', 'manual', 'complete',
                                                      'partial', 'failed', 'unsupported', 'rewritten', 'partial_native')))
    return total


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('directory', type=Path, nargs='?', help='Private decompile_game.py results; omit to lint only')
    parser.add_argument('--verify', type=int, choices=range(1, 7), metavar='WORKERS',
                        help='Read back every pinned Zword artifact with this many parallel workers')
    args = parser.parse_args()
    if args.verify and not args.directory:
        parser.error('--verify requires a private results directory')
    index = images()
    reviewed = links(index)
    print(len(index), 'images,', len(set(index.values())), 'distinct,', len(reviewed), 'reviewed entries')
    if args.directory:
        print('Module editions sweep additional table alignment manual complete partial failed unsupported rewritten partial_native')
        target = args.directory / 'coverage.tsv'
        pending = target.with_suffix('.tmp')
        with pending.open('w', newline='') as f:
            counts = report(args.directory, index, reviewed, f, args.verify)
        pending.replace(target)
        print(json.dumps(counts, sort_keys=True))


if __name__ == '__main__':
    main()
