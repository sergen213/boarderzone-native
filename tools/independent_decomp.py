#!/usr/bin/env python3
"""Collect a second, independent function inventory from the pinned original media."""
import argparse
import json
from concurrent.futures import ThreadPoolExecutor
import os
from pathlib import Path
import subprocess
import tempfile

from decompile_game import modules
from native_coverage import TOOLS, body_owners, images, independent


def missing_starts(directory, digest):
    # Ranges can be disjoint. Even an aligned Zword start can be a label in
    # another routine. Exclude every covered address, not just exact matches.
    ranges = []
    discovered = independent(directory, digest, ranges)
    if not discovered:
        raise ValueError('Run independent discovery before the seeded pass')
    data = json.loads((directory / (digest + '.json')).read_text())
    if data['sweep']['binary_id'] != digest:
        raise ValueError(f'Wrong Zword inventory for {digest}')
    remaining = {int(a, 16) for a in data['functions']} - discovered.keys()
    for address in sorted(remaining - body_owners(ranges, remaining).keys()):
        yield f'0x{address:08x}\n'


def collect(root, launcher, batch, seeded):
    if not batch:
        return
    # Ghidra rejects project locations with a dot-prefixed component (e.g. .local).
    with tempfile.TemporaryDirectory(dir=root) as home, tempfile.TemporaryDirectory(dir='/tmp') as project:
        with (root / (batch[0][0] + '.log')).open('w') as log:
            # Never load user scripts, settings or prior analysis projects.
            env = dict(os.environ, HOME=home, GHIDRA_HEADLESS_JAVA_OPTIONS=f'-Duser.home={home} -XX:ActiveProcessorCount=1')
            env.pop('DISPLAY', None)
            env.pop('WAYLAND_DISPLAY', None)
            options = ['-noanalysis'] if seeded else []
            args = ['seeded'] if seeded else []
            subprocess.run([launcher, project, 'reference', '-readOnly', '-max-cpu', '1', *options,
                            '-scriptPath', TOOLS, '-postScript', 'RecoverFunctions.java', root, *args,
                            '-import', *(path for _, path in batch)], env=env, stdin=subprocess.DEVNULL,
                           stdout=log, stderr=subprocess.STDOUT, check=True)
        for digest, path in batch:
            if not (root / (digest + '.tsv')).is_file():
                raise ValueError(f'No independent results for {path.name}; check {log.name}')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('us', type=Path)
    parser.add_argument('eu', type=Path)
    parser.add_argument('host', type=Path)
    parser.add_argument('out', type=Path, help='Private analysis directory used by decompile_game.py')
    parser.add_argument('--launcher', default='ghidra-analyzeHeadless')
    parser.add_argument('--seeded', action='store_true',
                        help='Decompile additional Zword starts outside the independent function bodies')
    parser.add_argument('--workers', type=int, default=1, choices=range(1, 7))
    args = parser.parse_args()
    os.umask(0o077)
    root = args.out.resolve() / ('seeded' if args.seeded else 'independent')
    if any(root.is_relative_to(p.resolve()) for p in (args.us, args.eu, args.host.parent)):
        parser.error('Do not write analysis inside original media')
    inputs = list(modules(args.us, args.eu, args.host))
    if {(ed, path.name): digest for ed, path, digest in inputs} != images():
        parser.error('Expected the pinned US and EU media')
    root.mkdir(parents=True, exist_ok=True)
    paths = {digest: path.resolve() for _, path, digest in inputs}
    pending = []
    for digest, path in paths.items():
        cached = (root / (digest + '.tsv')).exists()
        if args.seeded:
            seeds = root / (digest + '.starts')
            starts = ''.join(missing_starts(root.parent, digest))
            if cached and seeds.read_text() != starts:
                raise ValueError('Zword inventory changed; move the seeded directory aside before rerunning')
            if not cached:
                seeds.write_text(starts)
            if not starts:
                continue
        if not cached:
            pending.append((digest, path))
    # Put the two large gameplay images in different processes.
    pending.sort(key=lambda item: item[1].stat().st_size, reverse=True)
    with ThreadPoolExecutor(max_workers=args.workers) as pool:
        jobs = [pool.submit(collect, root, args.launcher, pending[i::args.workers], args.seeded)
                for i in range(args.workers)]
        for job in jobs:
            job.result()
    print(f'{len(paths)} distinct images; {len(pending)} newly processed')


if __name__ == '__main__':
    main()
