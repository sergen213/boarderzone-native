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


SUMMARY_COLUMNS = ('sweep', 'additional', 'table', 'alignment', 'manual', 'ghidra', 'runtime', 'initializer', 'lifetime',
                   'forward', 'complete', 'partial', 'failed', 'unsupported', 'rewritten', 'partial_native')


def ledger_rows(filename):
    with (TOOLS / filename).open(encoding='utf-8', newline='') as ledger:
        yield from csv.DictReader(ledger, delimiter='\t', quoting=csv.QUOTE_NONE)


def pinned_images():
    image_hashes = {}
    for row in ledger_rows('native_modules.tsv'):
        for edition in ('US', 'EU'):
            digest = row[edition]
            if digest == '-':
                continue
            module_key = edition, row['module']
            if module_key in image_hashes or not re.fullmatch('[0-9a-f]{64}', digest):
                raise ValueError(f'Invalid or duplicate module: {module_key}')
            image_hashes[module_key] = digest
    return image_hashes


def ghidra_results(pass_directory, digest, body_ranges=None, symbols=None):
    """Validate the per-image index and contiguous offsets into its private text."""
    results = {}
    text_offset = 0
    with (pass_directory / f'{digest}.tsv').open(encoding='utf-8', newline='') as index_file:
        for row in csv.DictReader(index_file, delimiter='\t', quoting=csv.QUOTE_NONE):
            address = int(row['address'], 16)
            byte_count = int(row['size'])
            if (row['sha256'] != digest or address in results or int(row['offset']) != text_offset or
                    row['status'] not in ('rendered', 'warning', 'failed') or
                    byte_count < 0 or (not byte_count and row['status'] != 'failed')):
                raise ValueError(f'Invalid independent result for {digest} at {address:#x}')
            # Compiler exception continuations can live inside another routine.
            # Keep the independent output but do not promote these to function starts.
            is_handler = row['name'].startswith(('Unwind@', 'Catch@'))
            results[address] = (row['status'], is_handler)
            if symbols is not None and not is_handler:
                name = row['name']
                if name and not name.startswith(('FUN_', 'thunk_FUN_', 'FID_conflict:', 'Ordinal_', 'switchD_')):
                    symbols[address] = name
            if body_ranges is not None:
                for body_range in row['ranges'].split(','):
                    start, end = body_range.split('-')
                    body_ranges.append((int(start, 16), int(end, 16), address))
            text_offset += byte_count
    if (pass_directory / f'{digest}.txt').stat().st_size != text_offset:
        raise ValueError(f'Incomplete independent analysis for {digest}')
    return results


def body_owners(body_ranges, addresses):
    """An entry inside a disjoint tail range is not a second decompilation."""
    if not addresses:
        return {}
    owners = {}
    pending = iter(sorted(addresses))
    address = next(pending)
    for start, end, entry in sorted(body_ranges):
        while address <= end:
            if address >= start:
                owners[address] = entry
            address = next(pending, None)
            if address is None:
                return owners
    return owners


def independent_results(directory, digest, body_ranges=None, symbols=None):
    pass_directory = directory / 'independent'
    if not pass_directory.exists():
        return {}
    results = ghidra_results(pass_directory, digest, body_ranges, symbols)
    if not results:
        raise ValueError(f'Empty independent inventory for {digest}')
    return results


def targeted_results(pass_directory, digest, expected_starts, symbols=None):
    if not pass_directory.exists():
        return {}, {}
    starts = {int(line, 16) for line in (pass_directory / f'{digest}.starts').read_text().splitlines()}
    if starts != expected_starts:
        raise ValueError(f'Stale targeted analysis for {digest}; rerun the {pass_directory.name} pass')
    if not starts:
        return {}, {}
    body_ranges = []
    results = ghidra_results(pass_directory, digest, body_ranges, symbols)
    if results.keys() - starts:
        raise ValueError(f'Inconsistent targeted analysis for {digest}')
    owners = body_owners(body_ranges, starts - results.keys())
    statuses = {address: results[address][0] if address in results else 'not_created' for address in starts}
    return statuses, owners


def reviewed_rows(image_hashes, filename):
    reviewed = {}
    for row in ledger_rows(filename):
        edition, module, address = row['edition'], row['module'], row['address']
        if (None in row or not all(row.values()) or not re.fullmatch('0x[0-9a-f]{8}', address)):
            raise ValueError(f'Invalid {filename} entry: {row}')
        if edition == 'BOTH':
            digest = image_hashes['US', module]
            if digest != image_hashes['EU', module]:
                raise ValueError(f'Different binaries cannot share an entry: {module}')
        else:
            digest = image_hashes[edition, module]
        function_key = digest, int(address, 16)
        if function_key in reviewed:
            raise ValueError(f'Duplicate mapping: {module} {address}')
        reviewed[function_key] = row
    return reviewed


def native_links(image_hashes):
    links = reviewed_rows(image_hashes, 'native_functions.tsv')
    for row in links.values():
        if row['status'] not in ('partial', 'rewritten'):
            raise ValueError(f'Invalid native status: {row}')
        for column, folders in [('source', ('src', 'libs')), ('test', ('tests',))]:
            if column == 'test' and row[column] == '-':
                continue
            path = (TOOLS.parent / row[column]).resolve()
            if not any(path.is_relative_to(TOOLS.parent / folder) for folder in folders) or not path.is_file():
                raise ValueError(f'Invalid {column}: {row[column]}')
    return links


def verify_artifact(store, digest, address, artifact_id):
    response = json.loads(subprocess.check_output(['zword', 'read-decompilation', '--store', store, digest,
                                                   hex(address), artifact_id, '--limit', '1']))
    if (response['binary_id'], response['address'], response['artifact_id']) != (digest, address, artifact_id):
        raise ValueError(f'Wrong decompilation artifact: {digest} {address:#x}')


# Only the WSOCK32 ordinals imported by srEXT_HTTP. The i386 Wine export
# table and radare2's wsock32 database agree; these are not WS2_32 lookups.
_WSOCK32_IMPORTS = {
    '#3': 'closesocket', '#4': 'connect', '#9': 'htons', '#10': 'inet_addr',
    '#16': 'recv', '#19': 'send', '#21': 'setsockopt', '#23': 'socket',
    '#52': 'gethostbyname', '#55': 'getservbyname', '#115': 'WSAStartup', '#116': 'WSACleanup',
}


def _msvc_import_name(decorated):
    """Decode only recognized scopes; keep the signature in runtime_role."""
    method = re.match(r'\?(\?[01])?([A-Za-z_]\w*(?:@[A-Za-z_]\w*)*)@@', decorated)
    if method:
        parts = method[2].split('@')
        name = '::'.join(reversed(parts))
        if method[1]:
            name += ('::~' if method[1] == '?1' else '::') + parts[0]
        return name

    # VC6 encodes unsigned short as G, not as a distinct wchar_t. Require
    # matching character types on the stream buffer and its traits.
    facet = re.match(r'\?([A-Za-z_]\w*)@\?\$ctype@([DG])@std@@', decorated)
    if facet:
        char = 'char' if facet[2] == 'D' else 'unsigned short'
        return f'std::ctype<{char}>::{facet[1]}'
    stream = re.match(r'\?([A-Za-z_]\w*)@\?\$basic_streambuf@([DG])U\?\$char_traits@\2@std@@@std@@', decorated)
    if stream:
        char = 'char' if stream[2] == 'D' else 'unsigned short'
        return f'std::basic_streambuf<{char}, std::char_traits<{char}>>::{stream[1]}'
    return ''


def _function_name(rule, link, record, symbol, seeded_symbol=None):
    """Prefer reviewed behavior. A symbol or a structural role is not a rewrite."""
    if rule:
        return rule['behavior'], 'original_rule'
    if link:
        return link['behavior'], 'native_rule'
    if role := record.get('lifetime'):
        return role.split(' via body ', 1)[0], 'lifetime'
    if role := record.get('receiver'):
        return role.split(' via target ', 1)[0], 'receiver'
    if symbol:
        return symbol, 'ghidra'
    if role := record.get('scene_hook'):
        return role, 'scene_hook'
    if role := record.get('runtime'):
        if role.startswith('forward to '):
            library, _, imported = role.split(' via ', 1)[0].partition('!')
            if imported.startswith('?'):
                imported = _msvc_import_name(imported)
            elif imported.startswith('#'):
                # The seeded Ghidra pass resolves MFC42 exports at these exact
                # thunk addresses. Do not transfer names between images or DLLs.
                if library.lower() == 'forward to mfc42.dll' and seeded_symbol:
                    if name := _msvc_import_name(seeded_symbol):
                        return name, 'ghidra'
                imported = _WSOCK32_IMPORTS.get(imported) if library.lower() == 'forward to wsock32.dll' else None
            if imported:
                return f'{library}!{imported}', 'import'
        else:
            return role.rsplit(' 0x', 1)[0], 'stream'
    if role := record.get('startup'):
        return role.rsplit(' via startup slot ', 1)[0], 'startup'
    if role := record.get('course_context'):
        return role.rsplit(' at ', 1)[0], 'course_context'
    if role := record.get('scene'):
        # A dispatch slot alone is not evidence for a method name.
        if not role.startswith('method: '):
            return role.split(' 0x', 1)[0].removesuffix(' at').removesuffix(':'), 'scene'
    if role := record.get('container'):
        return role, 'container'
    if role := record.get('surrender'):
        return role, 'surrender'
    return '', ''


def write_coverage_report(directory, image_hashes, links, original_rules, output, verify_workers):
    manifest = json.loads((directory / 'images.json').read_text())
    if (len(manifest) != len(image_hashes) or
            {(image['edition'], image['module']): image['sha256'] for image in manifest} != image_hashes):
        raise ValueError('Analysis is not for the reviewed US and EU images')
    fields = ['module', 'edition', 'address', 'discovery', 'decompilation', 'native', 'behavior', 'source',
              'test', 'independent', 'seeded', 'containing_body', 'interior', 'original_rule', 'runtime_role', 'scene_role',
              'class_slot', 'lifetime_role', 'receiver_role', 'scene_hook', 'startup_role', 'course_context_role',
              'container_role', 'forwarded_from', 'surrender_role', 'function_name', 'name_source',
              'artifact', 'sha256']
    writer = csv.writer(output, delimiter='\t', lineterminator='\n')
    writer.writerow(fields)
    total = Counter()
    for digest in dict.fromkeys(image_hashes.values()):
        image_keys = [key for key, image_hash in image_hashes.items() if image_hash == digest]
        editions = '+'.join(edition for edition, _ in image_keys)
        module = image_keys[0][1]
        inventory = json.loads((directory / f'{digest}.json').read_text())
        sweep = inventory['sweep']
        functions = {int(address, 16): record for address, record in inventory['functions'].items()}
        summary = Counter()
        body_ranges = []
        symbols = {}
        discovered = independent_results(directory, digest, body_ranges, symbols)
        unmatched = functions.keys() - discovered.keys()
        independent_owners = body_owners(body_ranges, unmatched)
        seeded_symbols = {}
        seeded, seeded_owners = targeted_results(directory / 'seeded', digest, unmatched - independent_owners.keys(),
                                                 seeded_symbols)
        interior, _ = targeted_results(directory / 'interior', digest, independent_owners.keys() | seeded_owners.keys())
        summary['inside_independent'] += len(independent_owners)
        summary['inside_seeded'] += len(seeded_owners)
        summary['outside_bodies'] += len(unmatched - independent_owners.keys() - seeded.keys()) + sum(
            status == 'not_created' and address not in seeded_owners for address, status in seeded.items())
        for pass_name, results in (('seeded', seeded), ('interior', interior)):
            for address, status in results.items():
                summary[pass_name + '_' + status] += 1
                if functions[address]['status'] == 'partial':
                    summary['zword_partial_' + pass_name + '_' + status] += 1
        for address, (status, is_handler) in discovered.items():
            if is_handler:
                summary['exception_' + status] += 1
            elif address not in functions:
                raise ValueError(f'Missing independent address {module} {address:#x}; rerun decompile_game.py')
            else:
                summary['independent_' + status] += 1
                if functions[address]['status'] == 'partial':
                    summary['zword_partial_' + status] += 1
        for address, record in functions.items():
            origin, zword_status = record['origin'], record['status']
            if (origin not in ('sweep', 'additional', 'table', 'alignment', 'manual', 'ghidra', 'runtime', 'initializer', 'lifetime', 'forward')
                    or zword_status not in ('complete', 'partial', 'failed', 'unsupported')):
                raise ValueError(f'Unrecognized analysis: {module} {address:#x} {record}')
            if zword_status in ('complete', 'partial') and not record['artifact']:
                raise ValueError(f'Missing artifact ID: {module} {address:#x}')
            summary[origin] += 1
            summary[zword_status] += 1
            summary[origin + '_' + zword_status] += 1
        if (sweep['binary_id'] != digest or sweep['candidate_count'] != summary['sweep'] or
                any(sweep[status] != summary['sweep_' + status]
                    for status in ('complete', 'partial', 'failed', 'unsupported')) or
                summary['additional'] > inventory['independent_candidates'] or sweep['pending']):
            raise ValueError(f'Inconsistent sweep: {module} {editions}')
        summary['zero_assumptions'] = sweep['complete_zero_assumptions']
        summary['partial_discovery'] = int(sweep['discovery_status'] != 'complete')
        if verify_workers:
            with ThreadPoolExecutor(max_workers=verify_workers) as pool:
                for _ in pool.map(lambda address: verify_artifact(directory / 'store', digest, address,
                                                                 functions[address]['artifact']),
                                  (address for address, record in functions.items() if record['artifact'])):
                    pass
        for ledger in (links, original_rules):
            for image_hash, address in ledger:
                if image_hash == digest and address not in functions:
                    raise ValueError(f'Missing reviewed address {module} {address:#x}; rerun decompile_game.py')
        for address, record in sorted(functions.items()):
            link = links.get((digest, address), {})
            native_status = link.get('status', 'unmapped')
            summary['partial_native' if native_status == 'partial' else native_status] += 1
            independent_status, is_handler = discovered.get(address, ('', False))
            rule = original_rules.get((digest, address))
            if rule:
                summary['rule_open' if rule['remaining'] != '-' else 'rule_resolved'] += 1
            if record.get('runtime'):
                runtime_kind = 'import_jump' if record['runtime'].startswith('forward to ') else 'stream_runtime'
                summary[runtime_kind] += 1
                if record['status'] == 'partial':
                    summary[runtime_kind + '_partial'] += 1
            if record.get('scene'):
                if record['scene'].startswith('factory for '):
                    scene_kind = 'scene_factory'
                elif record['scene'].startswith('method: '):
                    scene_kind = 'scene_method'
                else:
                    scene_kind = 'scene_lifetime'
                summary[scene_kind] += 1
                if record['status'] == 'partial':
                    summary[scene_kind + '_partial'] += 1
            if record.get('startup'):
                summary['startup'] += 1
                if record['status'] == 'partial':
                    summary['startup_partial'] += 1
            if record.get('class_slot'):
                summary['class_method'] += 1
            if record.get('lifetime'):
                summary['class_lifetime'] += 1
                if record['lifetime'].endswith('and optionally free storage'):
                    summary['inline_destruction'] += 1
                if record['status'] == 'partial':
                    summary['class_lifetime_partial'] += 1
            if record.get('scene_hook'):
                summary['scene_hook'] += 1
                if record['scene_hook'].startswith('Return immediately'):
                    summary['empty_scene_hook'] += 1
            if record.get('receiver'):
                summary['receiver'] += 1
                if record['status'] == 'partial':
                    summary['receiver_partial'] += 1
            if native_status == 'unmapped' and not rule and not record.get('runtime') and not record.get('scene'):
                if record.get('lifetime'):
                    summary['class_lifetime_only'] += 1
                elif record.get('receiver'):
                    summary['receiver_only'] += 1
                elif record.get('scene_hook'):
                    summary['scene_hook_only'] += 1
                elif record.get('startup'):
                    summary['startup_only'] += 1
                elif record.get('course_context'):
                    summary['course_context_only'] += 1
                elif record.get('container'):
                    summary['container_only'] += 1
                elif record.get('surrender'):
                    summary['surrender_only'] += 1
                else:
                    summary['unclassified'] += 1
            containing_body = ''
            if address in independent_owners:
                containing_body = f'independent:0x{independent_owners[address]:08x}'
            elif address in seeded_owners:
                containing_body = f'seeded:0x{seeded_owners[address]:08x}'
            function_name, name_source = _function_name(rule, link, record, symbols.get(address),
                                                        seeded_symbols.get(address) if record.get('runtime') else None)
            if name_source:
                summary['named_' + name_source] += 1
            writer.writerow([module, editions, f'0x{address:08x}', record['origin'],
                             record['status'], native_status, link.get('behavior'), link.get('source'),
                             link.get('test'), 'exception_' + independent_status if is_handler else independent_status,
                             seeded.get(address), containing_body, interior.get(address),
                             rule['behavior'] if rule else '', record.get('runtime'),
                             record.get('scene'), record.get('class_slot'), record.get('lifetime'),
                             record.get('receiver'), record.get('scene_hook'), record.get('startup'),
                             record.get('course_context'), record.get('container'), record.get('forwarded_from'),
                             record.get('surrender'), function_name, name_source,
                             record.get('artifact'), digest])
        total.update(summary)
        print(module, editions, *(summary[column] for column in SUMMARY_COLUMNS))
    return total


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('directory', type=Path, nargs='?', help='Private decompile_game.py results; omit to lint only')
    parser.add_argument('--verify', type=int, choices=range(1, 7), metavar='WORKERS',
                        help='Read back every pinned Zword artifact with this many parallel workers')
    args = parser.parse_args()
    if args.verify and not args.directory:
        parser.error('--verify requires a private results directory')
    image_hashes = pinned_images()
    links = native_links(image_hashes)
    original_rules = reviewed_rows(image_hashes, 'original_rules.tsv')
    print(len(image_hashes), 'images,', len(set(image_hashes.values())), 'distinct,', len(links), 'native links,',
          len(original_rules), 'original rules')
    if args.directory:
        print('Module editions', *SUMMARY_COLUMNS)
        report_path = args.directory / 'coverage.tsv'
        pending = report_path.with_suffix('.tmp')
        with pending.open('w', newline='') as output:
            counts = write_coverage_report(args.directory, image_hashes, links, original_rules, output, args.verify)
        pending.replace(report_path)
        print(json.dumps(counts, sort_keys=True))


if __name__ == '__main__':
    main()
