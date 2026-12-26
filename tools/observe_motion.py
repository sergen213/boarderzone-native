"""Source in GDB from a private, paused Boarder Zone session (see docs/physics.md)."""
import hashlib
import json
from pathlib import Path
import struct

import gdb


GAME_HASH = 'aa8ad500f5eb12f3b1eeca33a6c103ddfe16cacf7ad4a64bba190312ec278c9e'
HOST_HASH = 'b1e4fff8a9095b921c8e41ea3976026ca6e2cb4137868b3464a6fbd1b730fc7d'


def module_base(process, filename, expected):
    path = Path(filename).resolve(strict=True)
    if hashlib.sha256(path.read_bytes()).hexdigest() != expected:
        raise RuntimeError('Unsupported reference build: ' + filename)
    for line in Path(f'/proc/{process.pid}/maps').read_text().splitlines():
        fields = line.split(maxsplit=5)
        if len(fields) == 6 and fields[5] == str(path) and int(fields[2], 16) == 0:
            return int(fields[0].split('-')[0], 16)
    raise RuntimeError('Not loaded in the selected process: ' + filename)


class MotionTrace:
    def __init__(self):
        self.process = gdb.selected_inferior()
        host = module_base(self.process, 'BoarderZ.exe', HOST_HASH)
        game = module_base(self.process, 'Supreme_Game.dll', GAME_HASH)
        self.game = game
        self.force_input = None
        self.path = Path('../motion.jsonl')
        self.stream = self.path.open('x', buffering=1)
        self.pending = None
        self.turn = None
        self.dispatch = None
        self.steps = 0
        self.log({'version': 2, 'game': GAME_HASH, 'host': HOST_HASH})
        self.probes = [
            Probe(self, host + 0xe249, self.read_direction),
            Probe(self, host + 0xe422, self.read_controls),
            Probe(self, game + 0x95f40, self.read_dispatch),
            Probe(self, game + 0x983aa, self.read_surface),
            Probe(self, game + 0x98b58, self.read_forces),
            Probe(self, game + 0x994e6, self.before_step),
            Probe(self, game + 0x994eb, self.after_step),
            Probe(self, game + 0x998b7, self.read_sweep),
            Probe(self, game + 0x99b82, self.read_impact),
            Probe(self, game + 0x99f7f, self.read_contact),
            Probe(self, game + 0x9b0e4, self.read_balance),
            Probe(self, game + 0x9b265, self.read_response),
            Probe(self, game + 0x9b28d, self.read_overlap),
            Probe(self, game + 0x9b3da, self.read_retry),
            Probe(self, game + 0x9b44e, self.read_jump),
            Probe(self, game + 0x9b8ad, self.before_normalize),
            Probe(self, game + 0x9baee, self.read_finish),
        ]

    def log(self, event):
        self.stream.write(json.dumps(event, allow_nan=False, separators=(',', ':')) + '\n')

    def fields(self, address, layout):
        fmt = struct.Struct('<' + layout)
        return fmt.unpack(self.process.read_memory(address, fmt.size))

    def read_direction(self):
        self.turn, = self.fields(register('esp') + 4, 'f')

    def read_controls(self):
        if self.turn is None:
            return
        controls = register('esi')
        self.log({'keys': self.fields(controls + 4, '5B'), 'turn': self.turn,
                  'raw': self.fields(controls + 0x1c, '2f'), 'steering': self.fields(controls + 12, 'f')[0]})
        self.turn = None

    def read_dispatch(self):
        controls = register('ecx')
        animation, = self.fields(register('esp') + 16, 'I')
        self.dispatch = {'seconds': self.fields(controls + 0x10, 'f')[0],
                         'states': self.fields(controls + 0x14, '2i'),
                         'animation': self.fields(animation + 0x1b0, 'i')[0]}

    def read_surface(self):
        physics = register('ebx')
        controls, = self.fields(register('ebp') + 8, 'I')
        event = {'point': self.fields(physics + 0x288, '3f'), 'tile': register('eax'),
                 'dispatch': self.dispatch,
                 'momentum': self.fields(physics + 0x2b8, '6f'),
                 'velocity': self.fields(physics + 0x208, '6f'),
                 'targets': self.fields(physics + 0x438, '6f'),
                 'pitch': self.fields(controls + 0x2c, 'f')[0],
                 'pending': self.fields(controls + 0x14, '2i'),
                 'reversed': self.fields(controls + 0x39, 'B')[0],
                 'air_control': self.fields(controls + 0x97, '2B'),
                 'air_curve': self.fields(controls + 0x9c, '4f')}
        self.log(event)
        self.dispatch = None

    def read_forces(self):
        physics, controls = register('ebx'), register('esi')
        board, = self.fields(physics + 0x1f4, 'I')
        race, = self.fields(self.game + 0x1d5460, 'I')
        self.force_input = {
            'targets': self.fields(physics + 0x438, '6f'),
            'next_states': self.fields(controls + 0x14, '4i'),
            'tips': self.fields(physics + self.fields(physics + 0x10, 'I')[0] * 48 + 0x20, '6f'),
            'velocity': self.fields(physics + 0x208, '3f'),
            'rotation': self.fields(physics + 0x294, '9f'),
            'speed': self.fields(physics + 0x394, 'f')[0],
            'no_contact': self.fields(physics + 0x370, 'B')[0],
            'board_friction': self.fields(board + 0x34, '2f'),
            'direction_scale': self.fields(physics + 0x428, 'f')[0],
            'falling': self.fields(controls + 0x98, 'B')[0],
            'squatting': self.fields(controls + 0x38, 'B')[0],
            'state': self.fields(controls + 0x18, 'i')[0],
            'offsets': self.fields(controls + 0x64, '2f'),
            'turn_cant': self.fields(controls + 0x24, '2f'),
            'halfpipe': self.fields(race + 0x174, 'B')[0],
        }

    def before_step(self):
        body = register('ecx')
        forces, count, dt = self.fields(register('esp'), 'IIf')
        if self.pending is not None or count > 64 or body != register('ebx') + 0x208:
            raise RuntimeError('Unexpected integration call')
        if self.force_input is None:
            raise RuntimeError('Missing force input')
        self.pending = {'force_input': self.force_input, 'position': self.fields(body + 0x80, '3f'),
                        'rotation': self.fields(body + 0x8c, '9f'),
                        'inverse_inertia': self.fields(body + 0x5c, '9f'),
                        'angular_momentum': self.fields(body + 0xbc, '3f'),
                        'momentum': self.fields(body + 0xb0, '3f'),
                        'inverse_mass': self.fields(body + 0x34, 'f')[0],
                        'forces': [self.fields(forces + i * 12, '3f') for i in range(count)],
                        'dt': dt, 'fpu': register('fctrl')}
        self.force_input = None

    def after_step(self):
        if self.pending is None:
            raise RuntimeError('Unpaired integration return')
        body = register('ebx') + 0x208
        self.pending.update(velocity=self.fields(body, '3f'),
                            angular_velocity=self.fields(body + 0x0c, '3f'),
                            next_rotation=self.fields(body + 0x8c, '9f'),
                            next_position=self.fields(body + 0x80, '3f'),
                            next_momentum=self.fields(body + 0xb0, '3f'))
    def read_sweep(self):
        frame = register('ebp')
        self.pending['sweep'] = {'fraction': self.fields(frame - 0x134, 'f')[0],
                                 'normal': self.fields(frame - 0x12c, '3f'),
                                 'offset': self.fields(frame - 0x180, '3f')}

    def read_impact(self):
        frame = register('ebp')
        self.pending['sweep'].update(impulse=self.fields(frame - 0x1f0, '3f'),
                                     lever=self.fields(frame - 0x1e4, '3f'),
                                     falling=self.fields(register('edi') + 0x98, 'B')[0])

    def read_contact(self):
        if self.pending is None or 'next_position' not in self.pending:
            raise RuntimeError('Unpaired contact result')
        physics, frame = register('ebx'), register('ebp')
        slot, = self.fields(physics + 0x10, 'I')
        if slot not in (0, 1):
            raise RuntimeError('Unexpected probe slot')
        heights = [self.fields(physics + slot * 48 + 0x18 + i * 12, 'f')[0] for i in range(3)]
        depths = self.fields(physics + 0xa4, '4f')
        scenery = [None if depth > 1.7014117331926443e38 else
                   [depth, *self.fields(physics + 0x74 + i * 12, '3f')] for i, depth in enumerate(depths)]
        self.pending['contact'] = {
            'position': self.fields(physics + 0x288, '3f'),
            'rotation': self.fields(physics + 0x294, '9f'),
            'velocity': self.fields(physics + 0x208, '3f'),
            'heights': heights, 'scenery': scenery,
            'corrected': [self.fields(frame - offset, '3f') for offset in (0x60, 0xb8, 0xc4, 0x78)],
            'no_contact': self.fields(physics + 0x370, 'B')[0],
            'scenery_contact': self.fields(physics + 0x371, 'B')[0],
            'maximum_clearance': self.fields(physics + 0x374, 'f')[0],
        }
        controls, = self.fields(frame + 8, 'I')
        self.pending['response_input'] = {
            'previous_position': self.fields(physics + 0x328, '3f'),
            'previous_rotation': self.fields(physics + 0x334, '9f'),
            'seconds': self.fields(physics + 0x2d4, 'f')[0],
            'falling': self.fields(controls + 0x98, 'B')[0],
            'state': self.fields(controls + 0x18, 'i')[0],
            'offsets': self.fields(controls + 0x64, '2f'),
            'inertia': self.fields(physics + 0x240, '9f'),
            'suppress_drag': self.fields(physics + 0x204, 'B')[0],
            'target': self.fields(controls + 0x88, '3f'),
            'momentum': self.fields(physics + 0x2b8, '3f'),
            'angular_momentum': self.fields(physics + 0x2c4, '3f'),
            'angular_velocity': self.fields(physics + 0x214, '3f'),
        }

    def read_balance(self):
        frame = register('ebp')
        self.pending['balance'] = {'target': self.fields(frame - 0x310, '3f'),
                                   'retention': self.fields(frame - 0xd0, 'f')[0],
                                   'strength': self.fields(frame - 0x44, 'f')[0]}

    def read_response(self):
        physics = register('ebx')
        self.pending['response'] = {
            'position': self.fields(physics + 0x288, '3f'),
            'rotation': self.fields(physics + 0x294, '9f'),
            'momentum': self.fields(physics + 0x2b8, '3f'),
            'angular_momentum': self.fields(physics + 0x2c4, '3f'),
            'velocity': self.fields(physics + 0x208, '3f'),
            'angular_velocity': self.fields(physics + 0x214, '3f'),
        }

    def read_overlap(self):
        self.pending['overlap'] = {'normal': self.fields(register('ebp') - 0x518, '3f'), 'retries': []}

    def read_retry(self):
        self.pending['overlap']['retries'].append(register('eax') & 255)

    def read_jump(self):
        physics = register('ebx')
        controls, = self.fields(register('ebp') + 8, 'I')
        self.pending['jump'] = {
            'moving': self.fields(controls + 0x7c, 'B')[0],
            'pulse': self.fields(controls + 0x80, 'f')[0],
            'spin_flip': self.fields(controls + 0x64, '2f'),
            'position': self.fields(physics + 0x288, '3f'),
            'previous': self.fields(physics + 0x328, '3f'),
            'acceleration': self.fields(physics + 0x220, '3f'),
            'smooth': self.fields(physics + 0x42c, '3f'),
            'clearance': self.fields(physics + 0x398, 'f')[0],
        }

    def before_normalize(self):
        self.pending['before_normalize'] = self.fields(register('ebx') + 0x294, '9f')

    def read_finish(self):
        physics = register('ebx')
        self.pending['after_normalize'] = self.fields(physics + 0x294, '9f')
        self.pending['finish'] = {
            'position': self.fields(physics + 0x288, '3f'),
            'previous': self.fields(physics + 0x328, '3f'),
            'velocity': self.fields(physics + 0x37c, '6f'),
            'momentum': self.fields(physics + 0x2b8, '6f'),
            'cache': self.fields(physics + 0x394, '5f'),
            'smooth': self.fields(physics + 0x42c, '3f'),
        }
        self.log(self.pending)
        self.pending = None
        self.steps += 1
        if self.steps in (1, 100, 1000) or self.steps % 5000 == 0:
            print('Motion steps:', self.steps, flush=True)


def register(name):
    return int(gdb.parse_and_eval('$' + name)) & 0xffffffff


class Probe(gdb.Breakpoint):
    def __init__(self, trace, address, handler):
        super().__init__(f'*{address:#x}')
        self.trace = trace
        self.handler = handler

    def stop(self):
        if gdb.selected_inferior() != self.trace.process:
            return True
        self.handler()
        return self.trace.steps >= 30000


motion_trace = MotionTrace()
