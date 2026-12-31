#!/usr/bin/env python3
"""Package prepared Enhanced textures and pin the art release in a C++ header."""
import argparse
import hashlib
from pathlib import Path
import re
import stat
import tarfile
from tempfile import TemporaryDirectory


# The first extension belongs to the logical game key, not the encoded image.
TEXTURE = re.compile(
    r'data/(?:levels/(?:alpine|forest|village)/(?:objects|bgr|tracks|ramp|halfpipe)'
    r'|boards/board_[0-9]+|characters|objects|main_menu|general/loading)'
    r'/(?:[a-z0-9_][a-z0-9_ .()+-]*/)*[a-z0-9_][a-z0-9_ .()+-]*\.(?:jpg|tga)'
)
QUALITY_DIRS = {'vlores', 'lores', 'medres', 'hires', '24bit', '256', 'compressed'}
SIGNATURE = {'.jpg': b'\xff\xd8\xff', '.png': b'\x89PNG\r\n\x1a\n'}


def textures(folder):
    for path in folder.iterdir():
        mode = path.lstat().st_mode
        if stat.S_ISDIR(mode):
            yield from textures(path)
        elif stat.S_ISREG(mode):
            yield path
        else:
            raise ValueError(f'not a regular file or directory: {path}')


def package(source, output, header, version):
    archive = output / f'BoarderZone-Native-Art-{version}.tar'
    for path in (source, archive, header):
        if any(part.is_symlink() for part in (path, *path.parents)):
            raise ValueError(f'symlinks are not allowed: {path}')
    root = source.resolve(strict=True)
    if archive.resolve() == header.resolve() or any(
            path.resolve().is_relative_to(root) for path in (archive, header)):
        raise ValueError('archive and header must be distinct and outside the input tree')

    names = sorted(path.relative_to(source).as_posix() for path in textures(source))
    if not names:
        raise ValueError('no art textures found')
    keys = set()
    output.mkdir(parents=True, exist_ok=True)
    header.parent.mkdir(parents=True, exist_ok=True)
    with TemporaryDirectory(dir=output) as staging:
        packed = Path(staging) / archive.name
        with tarfile.open(packed, 'w', format=tarfile.USTAR_FORMAT) as tar:
            for name in names:
                key, suffix = name[:-4], name[-4:]
                if (not TEXTURE.fullmatch(key) or suffix not in SIGNATURE or
                        QUALITY_DIRS.intersection(key.split('/')[:-1])):
                    raise ValueError(f'invalid art texture name: {name}')
                if key in keys:
                    raise ValueError(f'duplicate art texture: {key}')
                keys.add(key)
                path = source / name
                info = tarfile.TarInfo(name)  # Regular file, zero timestamp and IDs, no owner names.
                info.mode = 0o644
                info.size = path.stat().st_size
                with path.open('rb') as image:
                    if not image.read(8).startswith(SIGNATURE[suffix]):
                        raise ValueError(f'wrong image signature: {name}')
                    image.seek(0)
                    tar.addfile(info, image)
        size = packed.stat().st_size
        with packed.open('rb') as stream:
            digest = hashlib.file_digest(stream, 'sha256').hexdigest()
        with TemporaryDirectory(dir=header.parent) as generated:
            pin = Path(generated) / header.name
            pin.write_text(f'''#pragma once

#include <cstdint>

namespace boarder {{
inline constexpr char art_filename[] = "{archive.name}";
inline constexpr std::uint64_t art_bytes = {size};
inline constexpr char art_sha256[] = "{digest}";
}} // namespace boarder
''', encoding='ascii')
            packed.replace(archive)
            pin.replace(header)
    print(f'{archive}: {len(names)} textures, {size} bytes, SHA-256 {digest}')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('source', type=Path, help='prepared directory containing data/')
    parser.add_argument('output', type=Path, help='archive output directory')
    parser.add_argument('header', type=Path, help='generated art_release.hpp path')
    parser.add_argument('--version', type=int, required=True, help='independent art pack version')
    args = parser.parse_args()
    if args.version < 1:
        parser.error('art version must be positive')
    try:
        package(args.source, args.output, args.header, args.version)
    except (OSError, ValueError, tarfile.TarError) as error:
        parser.error(str(error))


if __name__ == '__main__':
    main()
