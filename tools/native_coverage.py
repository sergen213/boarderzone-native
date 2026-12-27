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


def ghidra_results(root, digest, spans=None):
    """Validate the per-image index and contiguous offsets into its private text."""
    result = {}
    offset = 0
    with (root / f'{digest}.tsv').open(encoding='utf-8', newline='') as f:
        for row in csv.DictReader(f, delimiter='\t', quoting=csv.QUOTE_NONE):
            address = int(row['address'], 16)
            size = int(row['size'])
            if (row['sha256'] != digest or address in result or int(row['offset']) != offset or
                    row['status'] not in ('rendered', 'warning', 'failed') or
                    size < 0 or (not size and row['status'] != 'failed')):
                raise ValueError(f'Invalid independent result for {digest} at {address:#x}')
            # Compiler exception continuations can live inside another routine.
            # Keep the independent output but do not promote these to function starts.
            handler = row['name'].startswith(('Unwind@', 'Catch@'))
            result[address] = (row['status'], handler)
            if spans is not None:
                for pair in row['ranges'].split(','):
                    lo, hi = pair.split('-')
                    spans.append((int(lo, 16), int(hi, 16), address))
            offset += size
    if (root / f'{digest}.txt').stat().st_size != offset:
        raise ValueError(f'Incomplete independent analysis for {digest}')
    return result


def body_owners(spans, addresses):
    """An entry inside a disjoint tail range is not a second decompilation."""
    if not addresses:
        return {}
    owners = {}
    pending = iter(sorted(addresses))
    address = next(pending)
    for lo, hi, entry in sorted(spans):
        while address <= hi:
            if address >= lo:
                owners[address] = entry
            address = next(pending, None)
            if address is None:
                return owners
    return owners


def independent(directory, digest, spans=None):
    root = directory / 'independent'
    if not root.exists():
        return {}
    result = ghidra_results(root, digest, spans)
    if not result:
        raise ValueError(f'Empty independent inventory for {digest}')
    return result


def seeded_results(directory, digest, expected):
    root = directory / 'seeded'
    if not root.exists():
        return {}, {}
    starts = {int(line, 16) for line in (root / f'{digest}.starts').read_text().splitlines()}
    if starts != expected:
        raise ValueError(f'Stale targeted analysis for {digest}; rerun the seeded pass')
    if not starts:
        return {}, {}
    spans = []
    results = ghidra_results(root, digest, spans)
    if results.keys() - starts:
        raise ValueError(f'Inconsistent targeted analysis for {digest}')
    owners = body_owners(spans, starts - results.keys())
    statuses = {a: results[a][0] if a in results else 'not_created' for a in starts}
    return statuses, owners


def reviewed_rows(index, filename):
    result = {}
    for row in rows(filename):
        edition, module, address = row['edition'], row['module'], row['address']
        if (None in row or not all(row.values()) or not re.fullmatch('0x[0-9a-f]{8}', address)):
            raise ValueError(f'Invalid {filename} entry: {row}')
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


def links(index):
    result = reviewed_rows(index, 'native_functions.tsv')
    for row in result.values():
        if row['status'] not in ('partial', 'rewritten'):
            raise ValueError(f'Invalid native status: {row}')
        for column, folder in [('source', 'src'), ('test', 'tests')]:
            if column == 'test' and row[column] == '-':
                continue
            path = (TOOLS.parent / row[column]).resolve()
            if not path.is_relative_to(TOOLS.parent / folder) or not path.is_file():
                raise ValueError(f'Invalid {column}: {row[column]}')
    return result


def verify_artifact(store, digest, address, artifact):
    doc = json.loads(subprocess.check_output(['zword', 'read-decompilation', '--store', store, digest,
                                              hex(address), artifact, '--limit', '1']))
    if (doc['binary_id'], doc['address'], doc['artifact_id']) != (digest, address, artifact):
        raise ValueError(f'Wrong decompilation artifact: {digest} {address:#x}')


def report(directory, index, reviewed, rules, output, verify):
    inputs = json.loads((directory / 'images.json').read_text())
    if (len(inputs) != len(index) or
            {(r['edition'], r['module']): r['sha256'] for r in inputs} != index):
        raise ValueError('Analysis is not for the reviewed US and EU images')
    fields = ['module', 'edition', 'address', 'discovery', 'decompilation', 'native', 'behavior', 'source',
              'test', 'independent', 'seeded', 'containing_body', 'original_rule', 'runtime_role', 'scene_role',
              'artifact', 'sha256']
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
        spans = []
        second = independent(directory, digest, spans)
        remaining = functions.keys() - second.keys()
        owners = body_owners(spans, remaining)
        seeded, other_owners = seeded_results(directory, digest, remaining - owners.keys())
        summary['inside_independent'] += len(owners)
        summary['inside_seeded'] += len(other_owners)
        summary['outside_bodies'] += len(remaining - owners.keys() - seeded.keys()) + sum(
            status == 'not_created' and a not in other_owners for a, status in seeded.items())
        for address, status in seeded.items():
            summary['seeded_' + status] += 1
            if functions[address]['status'] == 'partial':
                summary['zword_partial_seeded_' + status] += 1
        for address, (status, handler) in second.items():
            if handler:
                summary['exception_' + status] += 1
            elif address not in functions:
                raise ValueError(f'Missing independent address {module} {address:#x}; rerun decompile_game.py')
            else:
                summary['independent_' + status] += 1
                if functions[address]['status'] == 'partial':
                    summary['zword_partial_' + status] += 1
        for address, info in functions.items():
            origin, status = info['origin'], info['status']
            if (origin not in ('sweep', 'additional', 'table', 'alignment', 'manual', 'ghidra', 'runtime', 'initializer')
                    or status not in ('complete', 'partial', 'failed', 'unsupported')):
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
        for ledger in (reviewed, rules):
            for h, a in ledger:
                if h == digest and a not in functions:
                    raise ValueError(f'Missing reviewed address {module} {a:#x}; rerun decompile_game.py')
        for address, info in sorted(functions.items()):
            row = reviewed.get((digest, address), {})
            native = row.get('status', 'unmapped')
            summary['partial_native' if native == 'partial' else native] += 1
            other, handler = second.get(address, ('', False))
            rule = rules.get((digest, address))
            if rule:
                summary['rule_open' if rule['remaining'] != '-' else 'rule_resolved'] += 1
            if info.get('runtime'):
                kind = 'import_jump' if info['runtime'].startswith('forward to ') else 'stream_runtime'
                summary[kind] += 1
                if info['status'] == 'partial':
                    summary[kind + '_partial'] += 1
            if info.get('scene'):
                if info['scene'].startswith('factory for '):
                    kind = 'scene_factory'
                elif info['scene'].startswith('method: '):
                    kind = 'scene_method'
                else:
                    kind = 'scene_lifetime'
                summary[kind] += 1
                if info['status'] == 'partial':
                    summary[kind + '_partial'] += 1
            if native == 'unmapped' and not rule and not info.get('runtime') and not info.get('scene'):
                summary['unclassified'] += 1
            owner = ''
            if address in owners:
                owner = f'independent:0x{owners[address]:08x}'
            elif address in other_owners:
                owner = f'seeded:0x{other_owners[address]:08x}'
            writer.writerow([module, edition, f'0x{address:08x}', info['origin'],
                             info['status'], native, row.get('behavior'), row.get('source'),
                             row.get('test'), 'exception_' + other if handler else other,
                             seeded.get(address), owner, rule['behavior'] if rule else '', info.get('runtime'),
                             info.get('scene'), info.get('artifact'), digest])
        total.update(summary)
        print(module, edition, *(summary[k] for k in ('sweep', 'additional', 'table', 'alignment', 'manual', 'ghidra', 'runtime', 'initializer', 'complete',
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
    rules = reviewed_rows(index, 'original_rules.tsv')
    print(len(index), 'images,', len(set(index.values())), 'distinct,', len(reviewed), 'native links,',
          len(rules), 'original rules')
    if args.directory:
        print('Module editions sweep additional table alignment manual ghidra runtime complete partial failed unsupported rewritten partial_native')
        target = args.directory / 'coverage.tsv'
        pending = target.with_suffix('.tmp')
        with pending.open('w', newline='') as f:
            counts = report(args.directory, index, reviewed, rules, f, args.verify)
        pending.replace(target)
        print(json.dumps(counts, sort_keys=True))


if __name__ == '__main__':
    main()
