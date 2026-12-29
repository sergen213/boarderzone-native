#!/usr/bin/env python3
"""Compare a sparse original race field capture against the native runner."""
import argparse
import csv
import hashlib
import json
from pathlib import Path
import re
import subprocess
import sys


FIELDS = ('position', 'posted_velocity', 'working_velocity')
WORDS = tuple(f'{field}_{axis}_hex' for field in FIELDS for axis in 'xyz')
LANES = range(6)
CRT_COMPLETED = 'completed'
CRT_BEFORE_NEXT_MOVEMENT = 'before_next_movement'


def tsv_rows(path, required):
    with path.open(encoding='utf-8', newline='') as stream:
        reader = csv.reader(stream, delimiter='\t', strict=True)
        try:
            header = next(reader, [])
            if (not set(required).issubset(header) or len(set(header)) != len(header)
                    or any(not re.fullmatch(r'[a-z][a-z0-9_]*', name) for name in header)):
                raise ValueError(f'{path}: invalid TSV header (requires {", ".join(required)})')
            for values in reader:
                at = f'{path}:{reader.line_num}'
                if len(values) != len(header):
                    raise ValueError(f'{at}: incomplete or overlong TSV row')
                yield at, dict(zip(header, values))
        except csv.Error as exc:
            raise ValueError(f'{path}:{reader.line_num}: invalid TSV: {exc}') from exc


def decimal(row, name, at):
    value = row[name]
    if not re.fullmatch(r'[0-9]+', value):
        raise ValueError(f'{at}: {name} must be a decimal integer')
    return int(value)


def hex_word(row, name, at):
    value = row[name]
    if not re.fullmatch(r'[0-9a-fA-F]{8}', value):
        raise ValueError(f'{at}: {name} must be an eight-digit hex word')
    return int(value, 16)


def parse_sound_indices(value):
    if not re.fullmatch(r'[0-3]{6}', value):
        raise argparse.ArgumentTypeError('expected six digits from 0 to 3')
    return value


def parse_sound_phase(value):
    if not re.fullmatch(r'0*[0-5]', value):
        raise argparse.ArgumentTypeError('expected an integer from 0 to 5')
    return int(value[-1])


def check_capture(capture, seed, sound_phase, sound_indices):
    if not re.fullmatch(r'[0-9a-fA-F]{1,8}', seed):
        raise ValueError('expected the 32-bit pre-draw seed in hex')
    path = capture / 'reference-manifest.json'
    if not path.exists():
        return None, sound_phase, sound_indices, CRT_COMPLETED
    manifest = json.loads(path.read_text(encoding='utf-8'))
    if not isinstance(manifest, dict) or not isinstance(manifest.get('sha256'), dict):
        raise ValueError(f'{path}: missing capture checksums')
    if str(manifest.get('seed_hex')).upper() != seed.upper().zfill(8):
        raise ValueError(f'{path}: seed does not match the captured draw')
    crt_stage = manifest.get('crt_stage', CRT_COMPLETED)
    if crt_stage not in (CRT_COMPLETED, CRT_BEFORE_NEXT_MOVEMENT):
        raise ValueError(f'{path}: crt_stage must be {CRT_COMPLETED!r} or {CRT_BEFORE_NEXT_MOVEMENT!r}')
    if 'sound_phase' in manifest:
        captured_phase = manifest['sound_phase']
        if type(captured_phase) is not int or not 0 <= captured_phase <= 5:
            raise ValueError(f'{path}: sound_phase must be an integer from 0 to 5')
        if sound_phase is not None and sound_phase != captured_phase:
            raise ValueError(f'{path}: captured sound phase does not match --sound-phase')
        sound_phase = captured_phase
    if 'sound_indices' in manifest:
        captured_indices = manifest['sound_indices']
        if (not isinstance(captured_indices, list) or len(captured_indices) != len(LANES)
                or any(type(phase) is not int or not 0 <= phase <= 3 for phase in captured_indices)):
            raise ValueError(f'{path}: sound_indices must be a list of six integers from 0 to 3')
        digits = ''.join(map(str, captured_indices))
        if sound_indices is not None and sound_indices != digits:
            raise ValueError(f'{path}: captured sound indices do not match --sound-indices')
        sound_indices = digits
    files = ['paint.tsv', 'lanes.tsv']
    if (crt_stage == CRT_BEFORE_NEXT_MOVEMENT or 'crt.tsv' in manifest['sha256']
            or (capture / 'crt.tsv').exists()):
        files.append('crt.tsv')
    for name in files:
        digest = hashlib.sha256()
        with (capture / name).open('rb') as stream:
            for block in iter(lambda: stream.read(65536), b''):
                digest.update(block)
        if digest.hexdigest() != manifest['sha256'].get(name):
            raise ValueError(f'{path}: {name} does not match its capture checksum')
    return manifest.get('last_field_tick'), sound_phase, sound_indices, crt_stage


def paint_schedule(path):
    ticks = []
    previous = 0
    for at, row in tsv_rows(path, ('completed_tick', 'cycles')):
        tick = decimal(row, 'completed_tick', at)
        cycles = decimal(row, 'cycles', at)
        if (not 1 <= cycles <= 20 or tick - previous != cycles
                or ('previous_paint_tick' in row
                    and decimal(row, 'previous_paint_tick', at) != previous)):
            raise ValueError(f'{at}: unsupported cadence at tick {tick} after {previous} (cycles={cycles})')
        if 'signed_rate_hex' in row and hex_word(row, 'signed_rate_hex', at) != 0x3F800000:
            raise ValueError(f'{at}: unsupported signed rate, expected 3F800000')
        ticks.append(tick)
        previous = tick
    if not ticks:
        raise ValueError(f'{path}: no paint samples')
    return ticks


def reference_samples(path, last_tick):
    samples = {}
    for at, row in tsv_rows(path, ('completed_tick', 'lane', *WORDS)):
        tick = decimal(row, 'completed_tick', at)
        lane = decimal(row, 'lane', at)
        if not 1 <= tick <= last_tick or lane not in LANES:
            raise ValueError(f'{at}: tick {tick} or lane {lane} is outside the comparison range')
        if tick not in samples:
            samples[tick] = {}
        field = samples[tick]
        if lane in field:
            raise ValueError(f'{at}: duplicate sample at tick {tick}, lane {lane}')
        field[lane] = [hex_word(row, name, at) for name in WORDS]
    if not samples:
        raise ValueError(f'{path}: no field samples')
    for tick, field in samples.items():
        if len(field) != len(LANES):
            missing = ', '.join(str(lane) for lane in LANES if lane not in field)
            raise ValueError(f'{path}: incomplete field at tick {tick}, missing lanes {missing}')
    return samples


def reference_crt(path, samples, *, required=False):
    if not required and not path.exists():
        return None
    words = {}
    for at, row in tsv_rows(path, ('completed_tick', 'crt_hex')):
        tick = decimal(row, 'completed_tick', at)
        if tick in words or tick not in samples:
            raise ValueError(f'{at}: duplicate or unsampled CRT tick {tick}')
        words[tick] = hex_word(row, 'crt_hex', at)
    if len(words) != len(samples):
        raise ValueError(f'{path}: expected one CRT word per field sample')
    return words


def native_field(line, tick):
    try:
        field = json.loads(line)
    except ValueError as exc:
        raise ValueError(f'runner stdout tick {tick}: invalid JSON: {exc}') from exc
    if (not isinstance(field, list) or len(field) != len(LANES)
            or any(not isinstance(lane, list) or len(lane) != len(WORDS)
                   or any(type(word) is not int or not 0 <= word <= 0xFFFFFFFF for word in lane)
                   for lane in field)):
        raise ValueError(f'runner stdout tick {tick}: expected six lanes of nine uint32 words')
    return field


def compare(stdout, sample_ticks, samples, crt):
    lines = stdout.splitlines()
    if len(lines) != len(sample_ticks):
        raise ValueError(f'runner stdout: expected {len(sample_ticks)} sample rows, got {len(lines)}')
    lanes = [{name: {'matches': 0, 'mismatches': 0, 'first_difference': None} for name in FIELDS}
             for _ in LANES]
    stream = {'matches': 0, 'mismatches': 0, 'first_difference': None}
    exact = True
    for tick, line in zip(sample_ticks, lines):
        if crt is not None:
            word, sep, line = line.partition('\t')
            if not sep or not re.fullmatch(r'[0-9]{1,10}', word) or (value := int(word)) > 0xFFFFFFFF:
                raise ValueError(f'runner stdout tick {tick}: expected a uint32 CRT word')
            if value == crt[tick]:
                stream['matches'] += 1
            else:
                exact = False
                stream['mismatches'] += 1
                if stream['first_difference'] is None:
                    stream['first_difference'] = {
                        'completed_tick': tick,
                        'expected': f'{crt[tick]:08X}',
                        'actual': f'{value:08X}',
                    }
        actual = native_field(line, tick)
        for lane, expected in samples[tick].items():
            observed = actual[lane]
            for n, name in enumerate(FIELDS):
                stats = lanes[lane][name]
                start = n * 3
                end = start + 3
                if any(expected[i] != observed[i] for i in range(start, end)):
                    exact = False
                    stats['mismatches'] += 1
                    if stats['first_difference'] is None:
                        stats['first_difference'] = {
                            'completed_tick': tick,
                            'expected': expected[start:end],
                            'actual': observed[start:end],
                        }
                else:
                    stats['matches'] += 1
    return exact, lanes, stream if crt is not None else None


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('runner', metavar='RUNNER')
    parser.add_argument('game', metavar='GAME')
    parser.add_argument('capture', metavar='CAPTURE', type=Path)
    parser.add_argument('seed_hex', metavar='SEED_HEX')
    parser.add_argument('--fixed', action='store_true', help='paint every completed tick')
    parser.add_argument('--championship', metavar='PROFILE',
                        help='use a qualified native profile instead of the Village Easy Arcade grid')
    parser.add_argument('--ride-script', metavar='FILE',
                        help='apply Championship controls instead of neutral input')
    parser.add_argument('--sound-indices', metavar='DIGITS', type=parse_sound_indices,
                        help='initial sound index phases in grid-lane order (six digits from 0 to 3)')
    parser.add_argument('--sound-phase', metavar='N', type=parse_sound_phase,
                        help='initial sound observer phase (0 to 5)')
    args = parser.parse_args()
    try:
        if args.ride_script is not None and args.championship is None:
            raise ValueError('--ride-script requires --championship')
        last_tick, sound_phase, sound_indices, crt_stage = check_capture(
            args.capture, args.seed_hex, args.sound_phase, args.sound_indices)
        paint = paint_schedule(args.capture / 'paint.tsv')
        if last_tick is None:
            last_tick = paint[-1]
        elif type(last_tick) is not int or not 0 <= last_tick - paint[-1] <= 20:
            raise ValueError('invalid field boundary after the last Paint')
        before_next_movement = crt_stage == CRT_BEFORE_NEXT_MOVEMENT
        sample_limit = last_tick - 1 if before_next_movement else last_tick
        samples = reference_samples(args.capture / 'lanes.tsv', sample_limit)
        crt = reference_crt(args.capture / 'crt.tsv', samples, required=before_next_movement)
        sample_ticks = sorted(samples)
        schedule = range(1, last_tick + 1) if args.fixed else paint
        runner_input = ' '.join(map(str, sample_ticks)) + '\n' + ''.join(f'{tick}\n' for tick in schedule)
        command = [args.runner, args.game, args.seed_hex, str(last_tick)]
        if args.championship is not None:
            command.extend(('--championship', args.championship))
            if args.ride_script is not None:
                command.extend(('--ride-script', args.ride_script))
        if sound_indices is not None:
            command.extend(('--sound-indices', sound_indices))
        if sound_phase is not None:
            command.extend(('--sound-phase', str(sound_phase)))
        if crt is not None:
            command.append('--trace-before-movement' if before_next_movement else '--trace-crt')
        result = subprocess.run(command, input=runner_input, stdout=subprocess.PIPE,
                                encoding='utf-8', check=True)
        exact, lanes, stream = compare(result.stdout, sample_ticks, samples, crt)
    except subprocess.CalledProcessError as exc:
        print(json.dumps({'status': 'error', 'error': f'runner failed (return code {exc.returncode})'}))
        return 2
    except (OSError, ValueError) as exc:
        print(json.dumps({'status': 'error', 'error': str(exc)}))
        return 2

    report = {
        'status': 'exact' if exact else 'mismatch',
        'mode': 'fixed' if args.fixed else 'recorded',
        'last_tick': last_tick,
        'paint_ticks': len(schedule),
        'sampled_ticks': len(sample_ticks),
        'first_sample_tick': sample_ticks[0],
        'last_sample_tick': sample_ticks[-1],
        'lanes': lanes,
        'crt': stream,
    }
    if before_next_movement:
        report['crt_stage'] = crt_stage
    print(json.dumps(report))
    return 0 if exact else 1


if __name__ == '__main__':
    sys.exit(main())
