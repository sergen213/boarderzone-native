#!/usr/bin/env python3
"""Collect a second, independent function inventory from the pinned original media."""
import argparse
import json
from concurrent.futures import ThreadPoolExecutor
import os
from pathlib import Path
import subprocess
import tempfile

from decompile_game import original_modules
from native_coverage import TOOLS, body_owners, independent_results, pinned_images, targeted_results


def targeted_starts(directory, digest, pass_name):
    # A covered start can be an alternate entry, but can also be an internal
    # branch. Never change the earlier function boundaries to force it.
    body_ranges = []
    discovered = independent_results(directory, digest, body_ranges)
    if not discovered:
        raise ValueError('Run independent discovery before a targeted pass')
    inventory = json.loads((directory / (digest + '.json')).read_text())
    if inventory['sweep']['binary_id'] != digest:
        raise ValueError(f'Wrong Zword inventory for {digest}')
    unmatched = {int(address, 16) for address in inventory['functions']} - discovered.keys()
    independent_owners = body_owners(body_ranges, unmatched)
    starts = unmatched - independent_owners.keys()
    if pass_name == 'interior':
        if not (directory / 'seeded').is_dir():
            raise ValueError('Run the seeded pass before inspecting overlapping entries')
        _, seeded_owners = targeted_results(directory / 'seeded', digest, starts)
        starts = independent_owners.keys() | seeded_owners.keys()
    return ''.join(f'0x{address:08x}\n' for address in sorted(starts))


def run_ghidra_batch(pass_directory, launcher, batch, targeted):
    if not batch:
        return
    # Ghidra rejects project locations with a dot-prefixed component (e.g. .local).
    with tempfile.TemporaryDirectory(dir=pass_directory) as home, tempfile.TemporaryDirectory(dir='/tmp') as project:
        with (pass_directory / (batch[0][0] + '.log')).open('w') as log:
            # Never load user scripts, settings or prior analysis projects.
            env = dict(os.environ, HOME=home, GHIDRA_HEADLESS_JAVA_OPTIONS=f'-Duser.home={home} -XX:ActiveProcessorCount=1')
            env.pop('DISPLAY', None)
            env.pop('WAYLAND_DISPLAY', None)
            analysis_options = ['-noanalysis'] if targeted else []
            script_args = [pass_directory.name] if targeted else []
            subprocess.run([launcher, project, 'reference', '-readOnly', '-max-cpu', '1', *analysis_options,
                            '-scriptPath', TOOLS, '-postScript', 'RecoverFunctions.java', pass_directory, *script_args,
                            '-import', *(path for _, path in batch)], env=env, stdin=subprocess.DEVNULL,
                           stdout=log, stderr=subprocess.STDOUT, check=True)
        for digest, path in batch:
            if not (pass_directory / (digest + '.tsv')).is_file():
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
    parser.add_argument('--interior', action='store_true',
                        help='Inspect overlapping entries separately without splitting the original bodies')
    parser.add_argument('--workers', type=int, default=1, choices=range(1, 7))
    args = parser.parse_args()
    if args.seeded and args.interior:
        parser.error('Choose only one of --seeded and --interior')
    os.umask(0o077)
    pass_name = 'interior' if args.interior else 'seeded' if args.seeded else 'independent'
    pass_directory = args.out.resolve() / pass_name
    targeted = args.seeded or args.interior
    if any(pass_directory.is_relative_to(root.resolve()) for root in (args.us, args.eu, args.host.parent)):
        parser.error('Do not write analysis inside original media')
    modules = list(original_modules(args.us, args.eu, args.host))
    if {(edition, path.name): digest for edition, path, digest in modules} != pinned_images():
        parser.error('Expected the pinned US and EU media')
    pass_directory.mkdir(parents=True, exist_ok=True)
    paths_by_hash = {digest: path.resolve() for _, path, digest in modules}
    pending_images = []
    for digest, path in paths_by_hash.items():
        cached = (pass_directory / (digest + '.tsv')).exists()
        if targeted:
            seed_path = pass_directory / (digest + '.starts')
            starts = targeted_starts(pass_directory.parent, digest, pass_name)
            if cached and seed_path.read_text() != starts:
                raise ValueError(f'Changed {pass_name} targets for {digest}; back up that image before rerunning')
            if not cached:
                seed_path.write_text(starts)
            if not starts:
                continue
        if not cached:
            pending_images.append((digest, path))
    # Put the two large gameplay images in different processes.
    pending_images.sort(key=lambda image: image[1].stat().st_size, reverse=True)
    with ThreadPoolExecutor(max_workers=args.workers) as pool:
        jobs = [pool.submit(run_ghidra_batch, pass_directory, args.launcher,
                            pending_images[worker::args.workers], targeted)
                for worker in range(args.workers)]
        for job in jobs:
            job.result()
    print(f'{len(paths_by_hash)} distinct images; {len(pending_images)} newly processed')


if __name__ == '__main__':
    main()
