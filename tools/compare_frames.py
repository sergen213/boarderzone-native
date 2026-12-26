#!/usr/bin/env python3
"""Compare two private PNG capture trees offline using ImageMagick 7."""
import argparse
from contextlib import contextmanager
from html import escape
import json
import os
from pathlib import Path
import stat
import struct
import subprocess
import sys


@contextmanager
def directory(path, parent=None):
    # Open every component without following links, including CLI path prefixes.
    flags = os.O_RDONLY | os.O_DIRECTORY | os.O_NOFOLLOW
    fd = os.open('.', flags, dir_fd=parent)
    try:
        for part in path.parts:
            previous, fd = fd, os.open(part, flags, dir_fd=fd)
            os.close(previous)
        yield fd
    finally:
        os.close(fd)


def captures(root, report_parent, prefix=Path()):
    with directory(prefix, root) as folder:
        if os.path.samestat(os.fstat(folder), report_parent):
            raise ValueError('report must be outside both capture trees')
        for name in os.listdir(folder):
            path = prefix / name
            mode = os.stat(name, dir_fd=folder, follow_symlinks=False).st_mode
            if stat.S_ISDIR(mode):
                yield from captures(root, report_parent, path)
            elif not stat.S_ISREG(mode):
                raise ValueError(f'not a regular file or directory: {path!r}')
            elif name.lower().endswith('.png'):
                yield path


def magick(*options, **streams):
    subprocess.run(['magick', '-regard-warnings', *options], check=True, **streams)


def snapshot(root, path, filename):
    # Only generated names ever reach ImageMagick or become link targets.
    with directory(path.parent, root) as folder:
        fd = os.open(path.name, os.O_RDONLY | os.O_NOFOLLOW | os.O_NONBLOCK, dir_fd=folder)
    # The child inherits the kernel file offset, not a Python read-ahead buffer.
    with os.fdopen(fd, 'rb', buffering=0) as source:
        if not stat.S_ISREG(os.fstat(fd).st_mode):
            raise ValueError(f'not a regular file: {path!r}')
        header = source.read(25)
        if len(header) != 25 or header[:16] != b'\x89PNG\r\n\x1a\n\x00\x00\x00\rIHDR':
            raise ValueError(f'not a PNG: {path!r}')
        width, height = struct.unpack('>II', header[16:24])
        source.seek(0)
        with open(filename, 'xb') as output:
            magick('png:-', '-strip', 'png64:-' if header[24] == 16 else 'png32:-',
                   stdin=source, stdout=output)
    return {'image': filename, 'size': [width, height]}


def pixels(image):
    # Each 64-bit word contains all four 16-bit channels, even under zero alpha.
    raw = subprocess.check_output(['magick', '-regard-warnings', 'png:' + image['image'],
                                   '-alpha', 'on', '-depth', '16', 'rgba:-'])
    width, height = image['size']
    if len(raw) != width * height * 8:
        raise ValueError(f"unexpected decoded size for {image['image']}")
    return raw


def compare(index, path, reference, candidate, limit):
    row = {'path': str(path), 'reference': reference, 'candidate': candidate}
    if not reference:
        row['status'] = 'extra'
    elif not candidate:
        row['status'] = 'missing'
    elif reference['size'] != candidate['size']:
        row['status'] = 'dimension mismatch'
    else:
        width, height = reference['size']
        left, right = pixels(reference), pixels(candidate)
        if left == right:
            mask, count = bytes(width * height), 0
        else:
            pairs = zip(memoryview(left).cast('Q'), memoryview(right).cast('Q'))
            mask = bytes(255 if a != b else 0 for a, b in pairs)
            count = mask.count(255)
        difference = f'{index}-difference.png'
        with open(difference, 'xb') as output:
            magick('-size', f'{width}x{height}', '-depth', '8', 'gray:-', '-strip', 'png:-',
                   input=mask, stdout=output)
        row.update(difference=difference, changed_pixels=count, total_pixels=width * height,
                   status='different' if count > limit else 'within threshold' if count else 'exact')
    return row


def thumbnail(filename, caption=''):
    return (f'<td><a href="{filename}"><img loading="lazy" src="{filename}" alt="{filename}">'
            f'</a>{caption}</td>')


def preview(image):
    if not image:
        return '<td>—</td>'
    width, height = image['size']
    return thumbnail(image['image'], f'<br>{width} × {height}')


def report(rows, limit):
    failures = sum(row['status'] not in ('exact', 'within threshold') for row in rows)
    summary = f'{failures} failed out of {len(rows)} frames; allowed changed pixels per frame: {limit}'
    with open('metrics.json', 'x') as output:
        json.dump({'max_changed_pixels': limit, 'failures': failures, 'frames': rows}, output, indent=2)
        print(file=output)
    with open('index.html', 'x', encoding='utf-8', errors='backslashreplace') as output:
        print('''<!doctype html><meta charset="utf-8"><title>Frame comparison</title>
<style>body{font:16px system-ui;background:#17191d;color:#eee}a{color:#8df}
table{width:100%;table-layout:fixed}td,th{padding:.5em;text-align:left;overflow-wrap:anywhere;
vertical-align:top;border-bottom:1px solid #555}img{width:100%}</style>
<h1>Frame comparison</h1><a href="metrics.json">JSON metrics</a>''', file=output)
        print(f'<p>{summary}</p><table><tr><th>Frame<th>Reference<th>Candidate'
              '<th>Difference (white = changed)</tr>', file=output)
        for row in rows:
            print(f"<tr><td><bdi>{escape(row['path'])}</bdi><br>{row['status']}", file=output)
            if 'difference' in row:
                print(f"<br>{row['changed_pixels']} / {row['total_pixels']} pixels", file=output)
            print('</td>', preview(row['reference']), preview(row['candidate']),
                  thumbnail(row['difference']) if 'difference' in row else '<td>—</td>',
                  '</tr>', file=output)
        print('</table>', file=output)
    print(summary)
    return int(bool(failures))


def main():
    parser = argparse.ArgumentParser(description=__doc__, epilog=(
        'Match .png files recursively by relative path. Exit 0 for success, 1 for regressions '
        '(including missing, extra or differently sized frames), 2 for input or tool errors.'))
    parser.add_argument('reference', type=Path)
    parser.add_argument('candidate', type=Path)
    parser.add_argument('report', type=Path, help='new directory outside both trees, parent must exist')
    parser.add_argument('--max-changed-pixels', type=int, default=0, metavar='N',
                        help='allow up to N differing RGBA pixels per frame (default: 0)')
    args = parser.parse_args()
    if args.max_changed_pixels < 0:
        parser.error('--max-changed-pixels must be nonnegative')
    try:
        with directory(args.reference) as ref, directory(args.candidate) as cand, \
                directory(args.report.parent) as parent:
            parent_stat = os.fstat(parent)
            left, right = set(captures(ref, parent_stat)), set(captures(cand, parent_stat))
            if not left and not right:
                raise ValueError('no PNG captures found')
            os.mkdir(args.report.name, 0o700, dir_fd=parent)
            with directory(Path(args.report.name), parent) as destination:
                os.fchdir(destination)
            rows = []
            for index, path in enumerate(sorted(left | right), 1):
                a = snapshot(ref, path, f'{index}-reference.png') if path in left else None
                b = snapshot(cand, path, f'{index}-candidate.png') if path in right else None
                rows.append(compare(index, path, a, b, args.max_changed_pixels))
            return report(rows, args.max_changed_pixels)
    except (OSError, ValueError, subprocess.CalledProcessError) as error:
        print(f'{parser.prog}: {error}', file=sys.stderr)
        return 2


if __name__ == '__main__':
    sys.exit(main())
