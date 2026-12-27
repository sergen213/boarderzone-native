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

from native_coverage import independent_results, native_links, pinned_images, reviewed_rows


# These are supplied system redistributables and an uninstaller, not game logic.
EXCLUDED = {'mfc42.dll', 'msvcp60.dll', 'msvcrt.dll', 'ws2help.dll', 'ws2_32.dll', 'uninstall.exe'}


def original_modules(us_directory, eu_directory, eu_host):
    for edition, directory in [('US', us_directory), ('EU', eu_directory)]:
        files = [path for path in directory.iterdir() if path.is_file() and path.suffix.lower() in ('.exe', '.dll')
                 and path.name.lower() not in EXCLUDED]
        if edition == 'EU':
            files.append(eu_host)
        names = {path.name.lower() for path in files}
        if len(names) != len(files) or not {'supreme_game.dll', 'supreme_server.dll', 'main_menu.dll',
                                             'boarderz.exe' if edition == 'US' else 'supreme.exe'} <= names:
            raise ValueError(f'{edition}: missing core game modules or duplicate module names')
        for path in sorted(files, key=lambda module: module.name.lower()):
            with path.open('rb') as image:
                yield edition, path, hashlib.file_digest(image, 'sha256').hexdigest()


def json_command(*args):
    return json.loads(subprocess.check_output(args))


def sweep_entries(store, digest, sweep_id, operation):
    offset = 0
    while offset is not None:
        page = json_command('zword', operation, '--store', store, digest, sweep_id,
                            '--offset', str(offset), '--limit', '128')
        if (page['binary_id'], page['sweep_id'], page['offset']) != (digest, sweep_id, offset):
            raise ValueError(f'{digest}: inconsistent {operation} page')
        yield from page['entries']
        next_offset = page['next_offset']
        if next_offset is not None and (not page['entries'] or next_offset != offset + len(page['entries'])):
            raise ValueError(f'{digest}: discontinuous {operation}')
        offset = next_offset


def sweep_image(store, digest, path, workers):
    sweep = json_command('zword', 'sweep-prepare', '--store', store, path)
    if sweep['binary_id'] != digest:
        raise ValueError(f'Image changed during import: {path.name}')
    sweep_id = sweep['sweep_id']
    if sweep['pending']:
        subprocess.run(['zword', 'sweep-run', '--store', store, digest, sweep_id, '--all', '--workers', str(workers)],
                       stdout=subprocess.DEVNULL, check=True)
        sweep = json_command('zword', 'sweep-progress', '--store', store, digest, sweep_id)
    entries = sweep_entries(store, digest, sweep_id, 'sweep-page')
    checks = sweep_entries(store, digest, sweep_id, 'sweep-integrity')
    records = {}
    for index, (entry, check) in enumerate(zip(entries, checks, strict=True)):
        address = entry['candidate']['address']
        result = entry['result']
        if (address in records or not result or result['address'] != address or check['index'] != index or
                check['integrity'] != 'verified' or check['recorded_status'] != result['status']):
            raise ValueError(f'{path.name} {address:#x}: unverified result {check}')
        records[address] = dict(origin='sweep', status=result['status'], artifact=result['decompilation_artifact_id'])
    if len(records) != sweep['candidate_count'] or sweep['pending']:
        raise ValueError(f'{path.name}: incomplete sweep')
    return sweep, records


def radare2_starts(path):
    # A second, independent entry-point finder recovers indirect methods missed by
    # the PE index. Use addresses only, not inferred sizes or translated text.
    functions = json_command('r2', '-N', '-q', '-A', '-c', 'aflj', path.resolve())
    return {row['addr'] for row in functions if row['type'] == 'fcn' and row['ninstrs'] > 0}


def import_slots(path, image_base):
    # GNU objdump prints PE32 import slots as RVAs. An ordinal identifies a
    # slot in one DLL, not a symbol name. Do not guess names from other images.
    headers = subprocess.check_output(['objdump', '-p', path.resolve()], env=dict(os.environ, LC_ALL='C'))
    imports = {}
    library = None
    for line in headers.decode('ascii', errors='replace').splitlines():
        fields = line.split()
        if fields[:2] == ['DLL', 'Name:'] and len(fields) == 3:
            library = fields[2]
        elif library and len(fields) == 4 and re.fullmatch('[0-9a-f]{8}', fields[0]):
            rva, ordinal, hint, symbol = fields
            if ordinal == '<none>' and symbol != '<none>':
                imports[image_base + int(rva, 16)] = (library, symbol)
            elif ordinal.isdecimal() and hint == symbol == '<none>':
                imports[image_base + int(rva, 16)] = (library, '#' + ordinal)
    return imports


def _crt_jump(code_sections, imports, address, symbol):
    jump = _section_at(code_sections, address, 6)
    if jump is None or jump[:2] != b'\xff\x25':
        return False
    library, name = imports.get(int.from_bytes(jump[2:], 'little'), ('', ''))
    return library.lower() == 'msvcrt.dll' and name == symbol


def _exit_registrars(imports, code_sections):
    """Validate both the process and DLL arms of the CRT exit wrapper."""
    registrars = set()
    pattern = re.compile(rb'\x83\x3d(....)\xff\x75\x0c\xff\x74\x24\x04\xff\x15(....)\x59\xc3'
                         rb'\x68(....)\x68\1\xff\x74\x24\x0c\xe8(....)\x83\xc4\x0c\xc3'
                         rb'\xff\x74\x24\x04\xe8\xcb\xff\xff\xff\xf7\xd8\x1b\xc0\x59\xf7\xd8\x48\xc3', re.S)
    for start, code in code_sections:
        for match in pattern.finditer(code):
            end, slot, begin, delta = struct.unpack('<IIIi', b''.join(match.groups()))
            library, symbol = imports.get(slot, ('', ''))
            wrapper = start + match.start() + 44
            if (begin + 4 == end and library.lower() == 'msvcrt.dll' and symbol == '_onexit' and
                    _crt_jump(code_sections, imports, wrapper - 4 + delta, '__dllonexit')):
                registrars.add(wrapper)
    return registrars


def stream_initializers(imports, code_sections, registrars):
    """Recognize complete MSVC narrow/wide stream lifetime groups, not arbitrary thunks."""
    stream_roles = {}
    # call constructor; tail-jump to registration. Both object methods load
    # the same this pointer and jump through complementary named imports.
    pattern = re.compile(rb'\xe8\x0b\0\0\0\xe9\x16\0\0\0.{6}'
                         rb'\xb9(.{4})\xff\x25(.{4}).{5}'
                         rb'\x68(.{4})\xe8(.{4})\x59\xc3.{4}'
                         rb'\xb9\1\xff\x25(.{4})', re.S)
    for section_start, code in code_sections:
        for match in pattern.finditer(code):
            entry = section_start + match.start()
            guard, constructor_slot, callback, registrar_delta, destructor_slot = struct.unpack(
                '<IIIiI', b''.join(match.groups()))
            if callback != entry + 48:
                continue
            library, constructor_name = imports.get(constructor_slot, ('', ''))
            if constructor_name not in ('??0Init@ios_base@std@@QAE@XZ', '??0_Winit@std@@QAE@XZ'):
                continue
            if imports.get(destructor_slot) != (library, '??1' + constructor_name[3:]):
                continue
            if entry + 42 + registrar_delta not in registrars:
                continue
            stream = 'wide' if '_Winit' in constructor_name else 'narrow'
            for index, role in enumerate(('initialize', 'construct', 'register destruction', 'destroy')):
                stream_roles[entry + index * 16] = f'{role} {stream} stream guard {guard:#010x}'
    return stream_roles


def _scene_methods(section_start, code, data_sections, table_targets, factory, factory_callees):
    """Trace only the compact factory forms where the primary table is explicit."""
    placement_constructor, resource_constructor, deallocator = factory_callees
    factory_offset = factory - section_start
    # (relative base call, primary table store). Both act on the allocation in ESI.
    for call_offset, store_offset, base_constructor in (
            (0x40, 0x45, placement_constructor), (0x33, 0x49, resource_constructor),
            (0x35, 0x4a, resource_constructor), (0x35, 0x51, resource_constructor),
            (0x33, 0x38, resource_constructor)):
        call = factory_offset + call_offset
        store = factory_offset + store_offset
        if code[call - 2:call + 1] != b'\x8b\xce\xe8' or code[store:store + 2] != b'\xc7\x06':
            continue
        constructor_delta, = struct.unpack_from('<i', code, call + 1)
        if factory + call_offset + 5 + constructor_delta != base_constructor:
            continue
        table_address, = struct.unpack_from('<I', code, store + 2)
        for data_start, section in data_sections:
            if data_start <= table_address <= data_start + len(section) - 12:
                slots = struct.unpack_from('<III', section, table_address - data_start)
                break
        else:
            raise ValueError(f'Invalid scene table {table_address:#x}')
        if not all(method in table_targets for method in slots):
            raise ValueError(f'Non-method in scene table {table_address:#x}')
        # Slot zero destroys unconditionally and frees only for flag bit 0.
        deleting_destructor = slots[0]
        offset = deleting_destructor - section_start
        if (code[offset:offset + 4] != b'\x56\x8b\xf1\xe8' or
                code[offset + 8:offset + 17] != b'\xf6\x44\x24\x08\x01\x74\x09\x56\xe8' or
                code[offset + 21:offset + 30] != b'\x83\xc4\x04\x8b\xc6\x5e\xc2\x04\x00'):
            raise ValueError(f'Unexpected deleting destructor at {deleting_destructor:#x}')
        destructor_delta, deallocator_delta = struct.unpack_from('<i9xi', code, offset + 4)
        if deleting_destructor + 21 + deallocator_delta != deallocator:
            raise ValueError(f'Unexpected deallocator for {table_address:#x}')
        yield deleting_destructor, f'destroy and conditionally free (table {table_address:#010x})'
        yield deleting_destructor + 8 + destructor_delta, 'destructor'
        for slot in (1, 2):
            yield slots[slot], f'table {table_address:#010x} slot +{4 * slot:02x}'
        return


def scene_initializers(code_sections, data_sections, table_targets):
    """Recover complete named Initialiser groups in the two pinned game DLLs."""
    # Initializer constructor -> destructor, CRT exit registrar and factory callees.
    targets_by_constructor = {
        0x100d9da0: (0x100d9e90, 0x1014404c, (0x100d33f0, 0x100d9f80, 0x10143d4a)),
        0x100d9d00: (0x100d9df0, 0x10143fac, (0x100d3350, 0x100d9ee0, 0x10143caa))}
    identifier = re.compile(rb'\w+\0')
    # The CRT startup table calls a binder then jumps to exit registration.
    setup = re.compile(rb'\xe8\x0b\0\0\0\xe9(.{4}).{6}'
                       rb'\x68(.{4})\x68(.{4})\xb9(.{4})\xe8(.{4})\xc3', re.S)
    # Register the callback. It tests and sets the same bit in the same byte
    # before tail-jumping to the destructor with the bound object as this.
    cleanup = re.compile(rb'\x68(.{4})\xe8(.{4})\x59\xc3.{4}'
                         rb'\x8a\x0d(.{4})\xb0(.)\x84\xc8\x75\x12\x0a\xc8\x88\x0d\3'
                         rb'\xb9(.{4})\xe9(.{4})\xc3', re.S)
    roles = {}
    names_by_factory = {}
    method_owners = {}
    exit_guards = set()
    for section_start, code in code_sections:
        for match in setup.finditer(code):
            entry = section_start + match.start()
            if entry not in table_targets:
                continue
            registration_delta, factory, name_address, initializer, constructor_delta = struct.unpack(
                '<iIIIi', b''.join(match.groups()))
            constructor = entry + 36 + constructor_delta
            if constructor not in targets_by_constructor:
                continue
            destructor, exit_registrar, factory_callees = targets_by_constructor[constructor]
            registration = entry + 10 + registration_delta
            cleanup_match = cleanup.match(code, registration - section_start) if section_start <= registration else None
            if not cleanup_match:
                raise ValueError(f'Missing initializer cleanup at {registration:#x}')
            callback, registrar_delta, guard_byte, mask, cleanup_object, destructor_delta = struct.unpack(
                '<IiIBIi', b''.join(cleanup_match.groups()))
            if (callback != registration + 16 or registration + 10 + registrar_delta != exit_registrar or
                    callback + 30 + destructor_delta != destructor or cleanup_object != initializer or
                    mask.bit_count() != 1 or (guard_byte, mask) in exit_guards or
                    not section_start <= factory < section_start + len(code)):
                raise ValueError(f'Inconsistent initializer at {entry:#x}')
            exit_guards.add((guard_byte, mask))
            name_match = next((identifier.match(section, name_address - data_start)
                               for data_start, section in data_sections
                               if data_start <= name_address < data_start + len(section)), None)
            if not name_match:
                raise ValueError(f'Invalid initializer name at {name_address:#x}')
            name = name_match[0][:-1].decode('ascii')
            roles[entry] = f'initialize {name} then register cleanup at {registration:#010x}'
            roles[entry + 16] = f'bind {name} to factory {factory:#010x} on {initializer:#010x}'
            roles[registration] = f'register {name} exit callback {callback:#010x}'
            roles[callback] = f'unlink {name} on first exit only: {guard_byte:#010x} mask {mask:#04x}'
            if factory not in names_by_factory:
                for address, role in _scene_methods(section_start, code, data_sections, table_targets,
                                                    factory, factory_callees):
                    method_owners.setdefault(address, []).append((factory, role))
            names_by_factory.setdefault(factory, []).append(name)
    if len(roles) != 4 * len(exit_guards) or roles.keys() & names_by_factory.keys():
        raise ValueError('Overlapping initializer groups')
    for factory, names in names_by_factory.items():
        roles[factory] = 'factory for ' + ', '.join(names)
    if roles.keys() & method_owners.keys():
        raise ValueError('Scene method overlaps an initializer or factory')
    for address, owners in method_owners.items():
        roles[address] = 'method: ' + '; '.join(
            f'{role} of {", ".join(names_by_factory[factory])}' for factory, role in owners)
    return roles


def _section_at(sections, address, size):
    for start, section in sections:
        offset = address - start
        if 0 <= offset <= len(section) - size:
            return section[offset:offset + size]
    return None


def _startup_entries(imports, code_sections, data_sections):
    # The linker supplies two null sentinels. The DLL prologue also saves
    # a global between pushing the range and calling _initterm.
    pattern = re.compile(rb'\x68(....)\x68(....)(?:\xa3....)?\xe8(....)', re.S)
    for start, code in code_sections:
        for match in pattern.finditer(code):
            end, begin, delta = struct.unpack('<IIi', b''.join(match.groups()))
            if (begin >= end or (end - begin) % 4 or
                    not _crt_jump(code_sections, imports, start + match.end() + delta, '_initterm')):
                continue
            pointers = _section_at(data_sections, begin, end - begin + 4)
            if pointers is None or pointers[:4] != bytes(4) or pointers[-4:] != bytes(4):
                continue
            for index, (address,) in enumerate(struct.iter_unpack('<I', pointers[4:-4]), 1):
                if address:
                    yield begin + 4 * index, address


def _startup_object(data_sections, constructor, cleanup):
    # Pair the three adjacent string fields with the buffer pointer loaded
    # by the exit callback. A static literal is read only from file-backed data.
    string = re.match(rb'\x51\x8a\x44\x24\x03\x53\x56\x33\xd2\x83\xc9\xff\x57\x33\xf6\xa2(....)'
                      rb'\x33\xc0\xbf(....)\xf2\xae\xf7\xd1\x49\x8b\xd9\x83\xfb\xfd'
                      rb'\x89\x15(....)\x89\x15(....)\x89\x35(....)', constructor, re.S)
    if string:
        obj, literal, buffer, length, capacity = struct.unpack('<5I', b''.join(string.groups()))
        if (buffer, length, capacity) != (obj + 4, obj + 8, obj + 12):
            return None
        # The guarded versions either save the new flag in DL and load
        # the buffer into EAX, or write CL back before reusing ECX.
        release = re.match(rb'(?:\x8a\x0d(....)\xb0.\x84\xc8\x75.'
                           rb'(?:\x8a\xd1\x0a\xd0|\x0a\xc8\x88\x0d\1))?'
                           rb'(?:\xa1(....)\x85\xc0|\x8b\x0d(....)\x85\xc9)', cleanup, re.S)
        if not release or int.from_bytes(release[2] or release[3], 'little') != buffer:
            return None
        for start, section in data_sections:
            offset = literal - start
            if 0 <= offset < len(section):
                text = re.match(rb'([ -~]{1,96})\0', section[offset:offset + 97])
                if text:
                    return "static string '" + text[1].decode('ascii') + "'"
        return 'static string'
    # A newly allocated node links both ways to itself, followed by a zero
    # count. Guarded and unguarded finalizers reload that same sentinel.
    ring = re.match(rb'\x51\x8a\x44\x24\x03\x6a\x0c\xa2(....)\xe8....\x89\x00\x89\x40\x04'
                    rb'\xa3(....)\xc7\x05(....)\0\0\0\0\x83\xc4\x08\xc3', constructor, re.S)
    if ring:
        obj, sentinel, count = struct.unpack('<III', b''.join(ring.groups()))
        release = re.match(rb'(?:\x56\x57|\x8a\x0d....\xb0.\x84\xc8\x75.\x56\x0a\xc8\x57)'
                           rb'\x8b\x3d(....)(?:\x88\x0d....)?\x8b\x37\x3b\xf7', cleanup, re.S)
        if sentinel == obj + 4 and count == obj + 8 and release and int.from_bytes(release[1], 'little') == sentinel:
            return 'static circular list'
    return None


def _startup_roles(imports, code_sections, data_sections, registrars, streams, scenes):
    roles = {}
    for slot, entry in _startup_entries(imports, code_sections, data_sections):
        if entry in streams or entry in scenes:
            continue
        # call entry+16; jump to the exit-registration routine. Do not
        # assume a constructor or callback size from the next aligned entry.
        head = _section_at(code_sections, entry, 10)
        if head is None or head[:6] != b'\xe8\x0b\0\0\0\xe9':
            continue
        registration = entry + 10 + struct.unpack_from('<i', head, 6)[0]
        register = _section_at(code_sections, registration, 12)
        if register is None or not re.fullmatch(rb'\x68....\xe8....\x59\xc3', register, re.S):
            continue
        cleanup = struct.unpack_from('<I', register, 1)[0]
        target = registration + 10 + struct.unpack_from('<i', register, 6)[0]
        if target not in registrars or cleanup != registration + 16 or registration <= entry + 16:
            continue
        constructor = _section_at(code_sections, entry + 16, registration - entry - 16)
        finalizer = _section_at(code_sections, cleanup, 32)
        if constructor is None or finalizer is None:
            continue
        obj = _startup_object(data_sections, constructor, finalizer)
        # The table and both CRT arms identify the dispatcher and registrar
        # even when the concrete object has not been recovered.
        actions = {entry: f'Initialize {obj} and register cleanup' if obj else 'Call startup routine and register exit callback',
                   registration: f'Register cleanup for {obj}' if obj else 'Register module exit callback'}
        if obj:
            actions[entry + 16] = f'Initialize {obj}'
            actions[cleanup] = f'Clean up {obj} at exit'
        for address, action in actions.items():
            roles[address] = f'{action} via startup slot {slot:#010x}'
    return roles


_RTTI_PATH = rb'[A-Za-z_]\w*(?:@[A-Za-z_]\w*)*'
_RTTI_CLASS = re.compile(rb'[VU](' + _RTTI_PATH + rb')@@')
_RTTI_TEMPLATE = re.compile(rb'[VU]\?\$([A-Za-z_]\w*)@')
_RTTI_OUTER_SCOPE = re.compile(rb'@(?:(' + _RTTI_PATH + rb')@)?@')
_RTTI_SCALARS = {b'_N': 'bool', b'H': 'int', b'I': 'unsigned int', b'K': 'unsigned long', b'M': 'float'}


def _rtti_path(encoded):
    return '::'.join(reversed(encoded.decode('ascii').split('@')))


def _class_name(data_sections, type_info):
    for start, section in data_sections:
        pos = type_info + 8 - start
        if type_info < start or section[pos:pos + 3] != b'.?A':
            continue
        pos += 3
        # Only unary templates with an explicit type argument. A nested
        # argument has its own scope, independent of the enclosing template.
        templates = []
        while template := _RTTI_TEMPLATE.match(section, pos):
            templates.append(template[1])
            pos = template.end()
        if leaf := _RTTI_CLASS.match(section, pos):
            name = _rtti_path(leaf[1])
            pos = leaf.end()
        elif templates:
            size = 2 if section[pos:pos + 1] == b'_' else 1
            name = _RTTI_SCALARS.get(bytes(section[pos:pos + size]))
            if not name:
                return None
            pos += size
        else:
            return None
        for template in reversed(templates):
            # Require the argument terminator and the entire outer scope.
            # Never silently drop extra arguments or name backreferences.
            scope = _RTTI_OUTER_SCOPE.match(section, pos)
            if not scope:
                return None
            name = f'{template.decode("ascii")}<{name}>'
            if scope[1]:
                name = f'{_rtti_path(scope[1])}::{name}'
            pos = scope.end()
        return name if section[pos:pos + 1] == b'\0' else None
    return None


def _table_owner(data_sections, locator):
    # Require an MSVC complete-object locator, its hierarchy and the
    # self descriptor to agree. A nearby type-name string alone is not enough.
    header = _section_at(data_sections, locator, 20)
    if header is None:
        return None
    signature, offset, displacement, type_info, hierarchy = struct.unpack('<5I', header)
    if signature or displacement:
        return None
    tree = _section_at(data_sections, hierarchy, 16)
    if tree is None:
        return None
    signature, _, count, bases = struct.unpack('<4I', tree)
    base_array = _section_at(data_sections, bases, 4 * count)
    if signature or not count or base_array is None:
        return None
    first_base, = struct.unpack_from('<I', base_array)
    descriptor = _section_at(data_sections, first_base, 20)
    if descriptor is None or struct.unpack('<5I', descriptor) != (type_info, count - 1, 0, 0xffffffff, 0):
        return None
    owner = _class_name(data_sections, type_info)
    if not owner:
        return None
    if not offset:
        return owner, None, 0, base_array
    # The first base at this offset precedes its own ancestors in the array.
    # Virtual bases need a dynamic adjustment and cannot be named this way.
    for base, in struct.iter_unpack('<I', base_array[4:]):
        descriptor = _section_at(data_sections, base, 20)
        if descriptor is None:
            return None
        info, _, distance, vbptr, displacement = struct.unpack('<5I', descriptor)
        if distance == offset and vbptr == 0xffffffff and displacement == 0:
            base_name = _class_name(data_sections, info)
            return (owner, base_name, offset, None) if base_name else None
    return None


def _receiver_target(code_sections, address, offset):
    # sub ecx, imm8/imm32; jmp rel32. Both immediates are signed.
    code = _section_at(code_sections, address, 8)
    if code is None:
        return None
    if code[:2] == b'\x81\xe9':
        code = _section_at(code_sections, address, 11)
        if code is None:
            return None
    elif code[:2] != b'\x83\xe9':
        return None
    if code[-5] != 0xe9 or int.from_bytes(code[2:-5], 'little', signed=True) != offset:
        return None
    target = address + len(code) + int.from_bytes(code[-4:], 'little', signed=True)
    if _section_at(code_sections, target, 1) is not None:
        return target
    return None


def _crt_deallocation(code_sections, imports, release):
    adapter = _section_at(code_sections, release, 11)
    if adapter is not None and re.fullmatch(rb'\xff\x74\x24\x04\xe8....\x59\xc3', adapter, re.S):
        release += 9 + struct.unpack_from('<i', adapter, 5)[0]
    jump = _section_at(code_sections, release, 6)
    if jump is None or jump[:2] != b'\xff\x25':
        return False
    library, symbol = imports.get(int.from_bytes(jump[2:], 'little'), ('', ''))
    return library.lower() == 'msvcrt.dll' and symbol in ('free', '??3@YAXPAX@Z')


def _deletion_target(code_sections, imports, address, table):
    # A trivial body just restores its own primary table. In this form the
    # flag test precedes the save of ESI; the intervening moves preserve ZF.
    code = _section_at(code_sections, address, 31)
    if code is not None and re.fullmatch(
            rb'\xf6\x44\x24\x04\x01\x56\x8b\xf1\xc7\x06....\x74\x09\x56\xe8....'
            rb'\x83\xc4\x04\x8b\xc6\x5e\xc2\x04\x00', code, re.S):
        release = address + 22 + struct.unpack_from('<i', code, 18)[0]
        if struct.unpack_from('<I', code, 10)[0] == table and _crt_deallocation(code_sections, imports, release):
            return address
        return None

    # Otherwise save this in ESI, call the body, test flags & 1, skip
    # exactly the free path if clear, and return this.
    code = _section_at(code_sections, address, 30)
    if code is None or code[:4] != b'\x56\x8b\xf1\xe8' or code[8:14] != b'\xf6\x44\x24\x08\x01\x74':
        return None
    if code[14] == 13:
        # SurRender objects use the imported heap as the receiver of free.
        code = _section_at(code_sections, address, 34)
        if code is None or not re.fullmatch(
                rb'\x8b\x0d....\x56\xff\x15....\x8b\xc6\x5e\xc2\x04\x00', code[15:], re.S):
            return None
        for offset, expected in ((17, '?srHeap@@3V0@A'), (24, '?free@srHeap@@QAEXPAX@Z')):
            slot, = struct.unpack_from('<I', code, offset)
            library, symbol = imports.get(slot, ('', ''))
            if library.lower() != 'sr.dll' or symbol != expected:
                return None
    else:
        if not re.match(rb'(?:\x09\x56\xe8....\x83\xc4\x04|\x07\x56\xe8....\x59)\x8b\xc6\x5e\xc2\x04\x00',
                        code[14:], re.S):
            return None
        release = address + 21 + struct.unpack_from('<i', code, 17)[0]
        if not _crt_deallocation(code_sections, imports, release):
            return None
    body = address + 8 + struct.unpack_from('<i', code, 4)[0]
    if _section_at(code_sections, body, 1) is not None:
        return body
    return None


def _scene_initializer(data_sections, bases):
    for address, in struct.iter_unpack('<I', bases):
        descriptor = _section_at(data_sections, address, 20)
        if descriptor is None:
            return False
        info, _, distance, vbptr, displacement = struct.unpack('<5I', descriptor)
        if (distance == 0 and vbptr == 0xffffffff and displacement == 0 and
                _class_name(data_sections, info) == 'Housemarque::Supreme_Snowboarding::Initialiser'):
            return True
    return False


def _class_methods(code_sections, data_sections, imports, tables):
    slots = {}
    wrappers = {}
    bodies = {}
    receivers = {}
    hooks = {}
    for (owner, base, offset, bases), table, methods in tables:
        receiver = f'{owner} via {base} at +{offset:#x}' if base else owner
        # The level segment reader invokes +4 after deserialization. The
        # session release pass can call +8 before erasing and deleting.
        if (not base and owner.endswith('_Initialiser') and len(methods) >= 3 and
                _scene_initializer(data_sections, bases)):
            name = owner.rsplit('::', 1)[-1].removesuffix('_Initialiser').removeprefix('MD_')
            for address, phase in ((methods[1], 'load'), (methods[2], 'cleanup')):
                hooks.setdefault(address, set()).add((name, phase))
        for index, address in enumerate(methods):
            slots.setdefault(address, []).append(f'{receiver} table {table:#010x} slot +{4 * index:02x}')
            if base:
                target = _receiver_target(code_sections, address, offset)
                if target is not None:
                    receivers.setdefault(address, set()).add((owner, base, target))
                continue
            body = _deletion_target(code_sections, imports, address, table)
            if body is not None:
                wrappers.setdefault(address, set()).add((owner, body))
                if body != address:
                    bodies.setdefault(body, set()).add(owner)
    # Shared code cannot safely be named after just one concrete type.
    lifetimes = {}
    for address, targets in wrappers.items():
        if len(targets) == 1:
            owner, body = next(iter(targets))
            via = '' if body == address else f' via body {body:#010x}'
            lifetimes[address] = f'Destroy {owner} and optionally free storage{via}'
    for address, owners in bodies.items():
        if len(owners) == 1 and address not in slots:
            lifetimes[address] = f'Destroy {next(iter(owners))}'
    adjustments = {}
    for address, targets in receivers.items():
        if len(targets) != 1:
            continue
        owner, base, target = next(iter(targets))
        action = f'Forward {base} callback to {owner}'
        if target in lifetimes and target in wrappers and next(iter(wrappers[target]))[0] == owner:
            action = f'Destroy {owner} through its {base} interface'
        adjustments[address] = f'{action} via target {target:#010x}'
    scene_hooks = {}
    for address, uses in hooks.items():
        phases = {phase for _, phase in uses}
        if len(phases) != 1 or len(uses) != len(slots[address]):
            continue
        phase = next(iter(phases))
        shared = len(uses) > 1
        label = 'shared' if shared else next(iter(uses))[0]
        empty = _section_at(code_sections, address, 1) == b'\xc3'
        if shared and not empty:
            continue
        action = 'Return immediately from' if empty else 'Run'
        scene_hooks[address] = f'{action} the {label} scene {phase} hook'
    return {'class_slot': {address: '; '.join(roles) for address, roles in slots.items()},
            'lifetime': lifetimes, 'receiver': adjustments, 'scene_hook': scene_hooks}


def _course_context_readers(code_sections):
    # Supreme::Set_Game_Mode reads the basic-controller override, then the
    # eleven-way event selector. Both reads must use the same getter.
    selectors = set()
    for start, code in code_sections:
        for match in re.finditer(rb'\xe8(....)\x8b\x40\x34\x8a\x48\x6c\x84\xc9\x74\x09'
                                 rb'\x8b\x56\x14\x52\xe9....\xe8(....)\x8b\x40\x34\x8b\x00'
                                 rb'\x83\xf8\x0a\x0f\x87....\xff\x24\x85....', code, re.S):
            first = start + match.end(1) + int.from_bytes(match[1], 'little', signed=True)
            second = start + match.end(2) + int.from_bytes(match[2], 'little', signed=True)
            if first == second:
                selectors.add(first)
    if len(selectors) != 1:
        return {}
    # The getter and setter adjacent to the session constructor must agree
    # on the pointer. Other identical getters are separate compiler copies.
    pair = _section_at(code_sections, selectors.pop(), 26)
    if pair is None or not re.fullmatch(rb'\xa1(....)\xc3\x90{10}\x8b\x44\x24\x04\xa3\1\xc3', pair, re.S):
        return {}
    getter = re.escape(bytes(pair[:6]))
    slot = int.from_bytes(pair[1:5], 'little')
    return {start + match.start(): f'Read the shared course context at {slot:#010x}'
            for start, code in code_sections for match in re.finditer(getter, code)}


# US image, preferred address, complete byte length through the last return,
# and the operation visible in the body. All branches stay within the body;
# these names do not identify a particular container type or caller.
_CONTAINER_SEEDS = {
    ('US', 'BoarderZ.exe'): (
        (0x0041b260, 46, 'Copy a range of 4-byte entries forward, skipping null destinations'),
        (0x004232e0, 37, 'Repeat a 4-byte value, skipping null destinations'),
        (0x004235c0, 17, 'Copy 4 bytes if the destination is non-null'),
        (0x00405380, 19, 'Count 4-byte entries, returning zero for a null start'),
        (0x00411a00, 38, 'Copy a range of 4-byte entries forward'),
        (0x0040f520, 21, 'Clear the pointer and call its first virtual method with flag one if present'),
        (0x00407430, 24, 'Copy the initial byte and clear the three 4-byte fields at offsets 4, 8 and 12'),
        (0x0040bb00, 14, 'Follow the pointer at offset 4 and copy its first link to the output'),
        (0x0041b3e0, 15, 'Advance along the first link and write the previous pointer to the output'),
        (0x00407c40, 19, 'Count 16-byte entries, returning zero for a null start'),
        (0x004088c0, 29, 'Copy 12 bytes if the destination is non-null'),
        (0x00461790, 12, 'Copy the 4-byte field at offset 4 to the output'),
        (0x00407d70, 32, 'Count 12-byte entries, returning zero for a null start'),
        (0x00422ac0, 50, 'Erase a range of 4-byte entries by shifting the tail and updating the end'),
        (0x00407de0, 57, 'Repeat a 12-byte value, skipping null destinations'),
        (0x004276b0, 52, 'Erase one 4-byte entry by shifting the tail and updating the end'),
    ),
    ('US', 'HMG_3DE.dll'): (
        (0x1001d7d0, 23, 'Copy 8 bytes if the destination is non-null'),
    ),
}


def _container_bodies(pinned, seed_sections):
    bodies = {}
    for identity, seeds in _CONTAINER_SEEDS.items():
        _, code_sections, _ = seed_sections[pinned[identity]]
        for address, size, role in seeds:
            body = _section_at(code_sections, address, size)
            if body is None:
                raise ValueError(f'{identity}: container operation at {address:#x} outside code')
            # Keep just the small bodies, not views into the full seed images.
            prefix, = struct.unpack_from('<I', body)
            bodies.setdefault(prefix, []).append((bytes(body), role))
    return bodies


def _exact_operation(code_sections, address, bodies):
    start = _section_at(code_sections, address, 4)
    if start is not None:
        prefix, = struct.unpack_from('<I', start)
        for body, role in bodies.get(prefix, ()):
            if _section_at(code_sections, address, len(body)) == body:
                return role
    return None


def _surrender_heap_bodies(sr):
    heap = sr.get('?srHeap@@3V0@A')
    free = sr.get('?free@srHeap@@QAEXPAX@Z')
    allocate = sr.get('?allocate@srHeap@@QAEPAXK@Z')
    bodies = {}

    def add(body, name):
        prefix, = struct.unpack_from('<I', body)
        bodies.setdefault(prefix, []).append((body, name))

    if heap and free:
        release = b'\x8b\x0d' + heap + b'\x50\xff\x15' + free
        add(b'\x8b\x44\x24\x04' + release + b'\xc3', 'Free a pointer on the SurRender heap')
        # A null pointer skips only free; both fields are still cleared.
        add(b'\x56\x8b\xf1\x8b\x06\x85\xc0\x74\x0d' + release +
            b'\xc7\x06\0\0\0\0\xc7\x46\x04\0\0\0\0\x5e\xc3',
            'Release a SurRender buffer and clear its pointer and count')
    if heap and allocate:
        load_heap = b'\x8b\x0d' + heap
        # Scaled LEA, or a shift after optionally tripling the count.
        for stride, size in ((4, b'\x8d\x0c\x85\0\0\0\0\x51' + load_heap),
                             (8, b'\x8d\x0c\xc5\0\0\0\0\x51' + load_heap),
                             (12, load_heap + b'\x8d\x04\x40\xc1\xe0\x02\x50'),
                             (16, load_heap + b'\xc1\xe0\x04\x50')):
            add(b'\x8b\x44\x24\x04' + size + b'\xff\x15' + allocate + b'\xc2\x04\0',
                f'Allocate SurRender storage for {stride}-byte entries')
    return bodies


def _matches_parts(code_sections, address, *parts):
    # Missing imports must never act as wildcards.
    for part in parts:
        if part is None or _section_at(code_sections, address, len(part)) != part:
            return False
        address += len(part)
    return True


# Registered class ID, immediate parent, parent ID. The engine's own
# subclasses can return a base name but register a different class number.
_SR_CLASSES = {
    'srScene': (0x1010, 'srNode', 0x1000),
    'srModelInstance': (0x1100, 'srNode', 0x1000),
    'srCamera': (0x1400, 'srNode', 0x1000),
    'srTextureMap': (0x2111, 'srTexture', 0x2110),
    'srTextureFile': (0x2112, 'srTexture', 0x2110),
    'srMaterial': (0x2210, 'srMaterialIFace', 0x2200),
    'srColorSurface': (0x3110, 'srColorSurfaceIFace', 0x3100),
}


def _surrender_registration(code, data, sr, owner, methods):
    number, parent, parent_number = _SR_CLASSES[owner]
    child_id = struct.pack('<I', number)
    parent_id = struct.pack('<I', parent_number)
    if not _matches_parts(code, methods[4], b'\xb8', child_id, b'\xc3'):
        return False
    # Slot +0c either returns the exact registration string or forwards
    # directly to the same imported class-name getter used below.
    name = _section_at(code, methods[3], 6)
    local = parent in ('srNode', 'srTexture')
    if local:
        if name is None or name[0] != 0xb8 or name[5] != 0xc3:
            return False
        text = owner.encode('ascii') + b'\0'
        if _section_at(data, int.from_bytes(name[1:5], 'little'), len(text)) != text:
            return False
    else:
        getter = sr.get(f'?sGetClassName@{owner}@@SAPBDXZ')
        if not _matches_parts(code, methods[3], b'\xff\x25', getter):
            return False

    core = sr.get('?srCore@@3V0@A')
    lookup = sr.get('?getClassNode@srRegistry@@QAEPAVClassNode@1@K@Z')
    register = sr.get('?registerClass@srRegistry@@QAEPAVClassNode@1@PBDPAV21@KH@Z')
    root = sr.get('?sGetClassNode@srClass@@SAPAVClassNode@srRegistry@@XZ')
    parent_name = sr.get(f'?sGetClassName@{parent}@@SAPBDXZ')
    if parent == 'srTexture':
        # These two also ensure that the texture interface (2100h)
        # exists before installing the texture node and its concrete child.
        interface = _section_at(code, methods[5] + 101, 4)
        if interface is None or _section_at(data, int.from_bytes(interface, 'little'), 15) != b'srTextureIFace\0':
            return False
        return _matches_parts(
            code, methods[5], b'\x51\xa1', core, b'\x56\x8b\x35', lookup, b'\x57\x8b\x78\x2c\x68', child_id,
            b'\x8b\xcf\x89\x7c\x24\x0c\xff\xd6\x85\xc0\x75\x75\x8b\x0d', core, b'\x53\x8b\x59\x2c\x55\x68',
            parent_id, b'\x8b\xcb\xff\xd6\x85\xc0\x8b\x2d', register, b'\x75\x44\x8b\x15', core,
            b'\x8b\x7a\x2c\x68\0\x21\0\0\x8b\xcf\xff\xd6\x85\xc0\x75\x17\x6a\x01\x68\0\x21\0\0\xff\x15',
            root, b'\x50\x68', interface, b'\x8b\xcf\xff\xd5\x6a\0\x68', parent_id, b'\x50\xff\x15',
            parent_name, b'\x50\x8b\xcb\xff\xd5\x8b\x7c\x24\x10\x6a\0\x68', child_id, b'\x50\x68',
            name[1:5], b'\x8b\xcf\xff\xd5\x5d\x5b\x5f\x5e\x59\xc3')

    # Lookup child, ensure its parent exists with flag one, then register
    # the child with flag zero. The skip distance depends on the getter.
    return _matches_parts(
        code, methods[5], b'\xa1', core, b'\x53\x8b\x1d', lookup, b'\x57\x8b\x78\x2c\x68', child_id,
        b'\x8b\xcf\xff\xd3\x85\xc0\x75', b'\x48' if local else b'\x4a', b'\x8b\x0d', core,
        b'\x56\x8b\x71\x2c\x68', parent_id, b'\x8b\xce\xff\xd3\x85\xc0\x8b\x1d', register,
        b'\x75\x19\x6a\x01\x68', parent_id, b'\xff\x15', root, b'\x50\xff\x15', parent_name,
        b'\x50\x8b\xce\xff\xd3\x6a\0\x68', child_id, b'\x50\x68' if local else b'\x50\xff\x15',
        name[1:5] if local else getter, b'' if local else b'\x50', b'\x8b\xcf\xff\xd3\x5e\x5f\x5b\xc3')


def _surrender_methods(code, data, sr, tables, slots):
    roles = {}
    for (owner, base, _, _), _, methods in tables:
        if base or owner not in _SR_CLASSES or len(methods) < 10:
            continue
        # Require the virtual factory and the exact matching assignment.
        # Local overrides with more work after assignment are not copies.
        if not _matches_parts(code, methods[8], b'\xff\x25', sr.get(f'?vInstance@{owner}@@UAEPAVsrClass@@XZ')):
            continue
        if not _matches_parts(code, methods[9], b'\x56\x8b\xf1\x8b\x06\x57\xff\x50\x20\x8b\xf8\x56\x8b\xcf\xff\x15',
                              sr.get(f'??4{owner}@@QAEAAV0@ABV0@@Z'), b'\x8b\xc7\x5f\x5e\xc3'):
            continue
        if all(use.endswith(' slot +24') for use in slots[methods[9]].split('; ')):
            roles[methods[9]] = f'Create a virtual instance and copy the {owner} state into it'
        if ';' not in slots[methods[0]] and any(_matches_parts(
                code, methods[0], b'\x56\x8b\xf1\xff\x15', sr.get(f'??1{owner}@@{access}AE@XZ'),
                b'\xf6\x44\x24\x08\x01\x74\x0d\x8b\x0d', sr.get('?srHeap@@3V0@A'),
                b'\x56\xff\x15', sr.get('?free@srHeap@@QAEXPAX@Z'), b'\x8b\xc6\x5e\xc2\x04\0')
                for access in ('M', 'U')):
            roles[methods[0]] = f'Destroy {owner} and optionally free its storage on the SurRender heap'
        if _surrender_registration(code, data, sr, owner, methods):
            parent = _SR_CLASSES[owner][1]
            if parent in ('srNode', 'srTexture'):
                roles[methods[3]] = f'Return the {owner} class name'
            roles[methods[4]] = f'Return the {owner} class identifier'
            roles[methods[5]] = f'Register {owner} under {parent} on demand'
    return roles


def _forwarded_entries(code_sections, table_targets, records, new_origins):
    # An aligned near jump skips exactly eleven NOPs. Require the first
    # non-padding byte at the next boundary in the same executable section.
    jump = re.compile(rb'\xe9\x0b\x00\x00\x00\x90{11}[^\x90\xcc\x00]')
    forwarded_from = {}
    for starts in (records, new_origins):
        for source in starts:
            if source % 16:
                continue
            target = source + 16
            # Other indexed jumps can explain an existing pair, but only a
            # table entry is independent evidence for adding a missing body.
            if source not in table_targets and target not in records and target not in new_origins:
                continue
            entry = _section_at(code_sections, source, 17)
            if entry is not None and jump.fullmatch(entry):
                forwarded_from[target] = f'0x{source:08x}'
    return forwarded_from


def _image_sections(path):
    image = memoryview(path.read_bytes())
    pe_offset, = struct.unpack_from('<I', image, 60)
    section_count, = struct.unpack_from('<H', image, pe_offset + 6)
    optional_header_size, = struct.unpack_from('<H', image, pe_offset + 20)
    image_base, = struct.unpack_from('<I', image, pe_offset + 24 + 28)
    section_table = pe_offset + 24 + optional_header_size
    code_sections = []
    data_sections = []
    for index in range(section_count):
        name, virtual_size, rva, raw_size, file_offset, flags = struct.unpack_from(
            '<8sIIII12xI', image, section_table + 40 * index)
        section = image[file_offset:file_offset + min(virtual_size, raw_size)]
        if flags & 0x20000000:
            code_sections.append((image_base + rva, section))
        elif name.rstrip(b'\0') in (b'.data', b'.rdata'):
            data_sections.append((image_base + rva, section))
    return image_base, code_sections, data_sections


def scan_image(path, image_base, code_sections, data_sections):
    # Only called for the pinned PE32 originals. A run of code pointers picks
    # up indirect calls (notably the speech vtable) and CRT initializers.
    # Alignment after a return is weaker evidence; keep it in its own bucket.
    code_ranges = []
    aligned_starts = set()
    for section_start, section in code_sections:
        code_ranges.append((section_start, section_start + len(section)))
        for match in re.finditer(rb'(?:\xc3|\xc2.\x00)(?:\x90{2,}|\xcc{2,})(?=[^\x90\xcc\x00])', section, re.S):
            address = section_start + match.end()
            if address % 16 == 0:
                aligned_starts.add(address)
    table_targets = set()
    tables = []
    for section_start, section in data_sections:
        previous = None
        methods = None
        for index, (pointer,) in enumerate(struct.iter_unpack('<I', section[:len(section) // 4 * 4])):
            if not any(start <= pointer < end for start, end in code_ranges):
                previous = None
                methods = None
                continue
            if previous is not None:
                table_targets.update((previous, pointer))
            elif index:
                locator, = struct.unpack_from('<I', section, 4 * (index - 1))
                if identity := _table_owner(data_sections, locator):
                    methods = []
                    tables.append((identity, section_start + 4 * index, methods))
            if methods is not None:
                methods.append(pointer)
            previous = pointer
    imports = import_slots(path, image_base)
    import_jumps = {}
    for section_start, code in code_sections:
        # Only classify an existing candidate whose very first instruction
        # transfers to an actual import. Never discover starts by opcode alone.
        for match in re.finditer(rb'\xff\x25(.{4})', code, re.S):
            slot = int.from_bytes(match[1], 'little')
            if slot in imports:
                library, symbol = imports[slot]
                import_jumps[section_start + match.start()] = f'forward to {library}!{symbol} via {slot:#010x}'
    scene_roles = scene_initializers(code_sections, data_sections, table_targets) if path.name == 'Supreme_Game.dll' else {}
    annotations = _class_methods(code_sections, data_sections, imports, tables)
    # Single-slot tables have no adjacent code pointer, but the locator
    # and self descriptor provide the missing evidence.
    table_targets.update(annotations['class_slot'])
    annotations['scene'] = scene_roles
    annotations['course_context'] = _course_context_readers(code_sections) if path.name == 'Supreme_Game.dll' else {}
    registrars = _exit_registrars(imports, code_sections)
    annotations['runtime'] = stream_initializers(imports, code_sections, registrars)
    annotations['startup'] = _startup_roles(imports, code_sections, data_sections, registrars,
                                            annotations['runtime'], scene_roles)
    sr = {symbol: struct.pack('<I', slot) for slot, (library, symbol) in imports.items()
          if library.lower() == 'sr.dll'}
    annotations['surrender'] = _surrender_methods(code_sections, data_sections, sr, tables,
                                                  annotations['class_slot']) if sr else {}
    return table_targets, aligned_starts, annotations, import_jumps, _surrender_heap_bodies(sr)


def decompile_entry(store, digest, address):
    # Zword saves the whole artifact. Do not export its text into this report.
    response = json_command('zword', 'decompile-at', '--store', store, digest, hex(address), '--limit', '1')
    if response.get('binary_id') != digest or response.get('address') != address or not response.get('decompilation'):
        raise ValueError(f'{digest} {address:#x}: {response.get("error", "no pinned result")}')
    result = response['decompilation']
    status = result['status']
    if status == 'complete' and response['graph']['status'] != 'complete':
        status = 'partial'
    return address, dict(status=status, artifact=result['artifact_id'])


def analyze_image(directory, digest, path, workers, reviewed_starts, refresh, sections, container_bodies):
    store = directory / 'store'
    inventory_path = directory / f'{digest}.json'
    if inventory_path.exists() and not refresh:
        saved = json.loads(inventory_path.read_text())
        sweep = saved['sweep']
        if sweep['binary_id'] != digest or not store.is_dir():
            raise ValueError(f'{path.name}: invalid cached analysis; refresh required')
        records = {int(address, 16): row for address, row in saved['functions'].items()}
        radare2_count = saved['independent_candidates']
        radare2_candidates = set()
    else:
        sweep, records = sweep_image(store, digest, path, workers)
        radare2_candidates = radare2_starts(path)
        radare2_count = len(radare2_candidates)
    table_targets, aligned_starts, annotations, import_jumps, heap_bodies = scan_image(path, *sections)
    symbols = {}
    independent = independent_results(directory, digest, symbols=symbols)
    ghidra_starts = {address for address, (_, is_handler) in independent.items() if not is_handler}
    new_origins = {}
    for origin, addresses in [('additional', radare2_candidates), ('table', table_targets),
                              ('alignment', aligned_starts), ('manual', reviewed_starts), ('ghidra', ghidra_starts),
                              ('runtime', annotations['runtime'].keys()), ('initializer', annotations['scene'].keys()),
                              ('lifetime', annotations['lifetime'].keys())]:
        for address in addresses - records.keys():
            new_origins.setdefault(address, origin)
    forwarded_from = _forwarded_entries(sections[1], table_targets, records, new_origins)
    annotations['forwarded_from'] = forwarded_from
    for address in forwarded_from.keys() - records.keys():
        new_origins.setdefault(address, 'forward')
    annotations['runtime'].update((address, role) for address, role in import_jumps.items()
                                  if address in records or address in new_origins)
    # Exact copies can name existing starts but never supply discovery evidence.
    annotations['container'] = {
        address: role for starts in (records, new_origins) for address in starts
        if (role := _exact_operation(sections[1], address, container_bodies))
    }
    # Never use these matches to discover starts or displace a reviewed
    # behavior, independent symbol, or previously identified operation.
    surrender = annotations['surrender']
    if heap_bodies:
        for starts in (records, new_origins):
            for address in starts:
                if role := _exact_operation(sections[1], address, heap_bodies):
                    surrender[address] = role
    if surrender:
        annotations['surrender'] = {
            address: role for address, role in surrender.items()
            if address not in reviewed_starts and address not in symbols
            and not any(address in annotations[key] for key in
                        ('runtime', 'lifetime', 'receiver', 'scene_hook', 'startup', 'course_context', 'container'))
            and annotations['scene'].get(address, 'method: ').startswith('method: ')
        }
    if not new_origins and inventory_path.exists() and not refresh:
        if all(row.get(key) == roles.get(address) for key, roles in annotations.items()
               for address, row in records.items()):
            return
    print(f'{path.name}: {len(records)} indexed, {len(new_origins)} new starts', flush=True)
    with ThreadPoolExecutor(max_workers=workers) as pool:
        for address, entry in pool.map(lambda start: decompile_entry(store, digest, start), sorted(new_origins)):
            records[address] = dict(origin=new_origins[address], **entry)
    for key, roles in annotations.items():
        for address, row in records.items():
            if address in roles:
                row[key] = roles[address]
            else:
                row.pop(key, None)
    pending = inventory_path.with_suffix('.tmp')
    with pending.open('w') as inventory:
        json.dump(dict(sweep=sweep, independent_candidates=radare2_count,
                       functions={hex(address): row for address, row in sorted(records.items())}), inventory)
    pending.replace(inventory_path)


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
    directory = args.out.resolve()
    for media_root in [args.us, args.eu, args.host.parent]:
        if directory.is_relative_to(media_root.resolve()):
            parser.error('Do not write analysis inside original media')
    directory.mkdir(parents=True, exist_ok=True)
    modules = list(original_modules(args.us, args.eu, args.host))
    pinned = pinned_images()
    if {(edition, path.name): digest for edition, path, digest in modules} != pinned:
        parser.error('Missing, extra or changed game module: expected the pinned US and EU media')
    reviewed = native_links(pinned).keys() | reviewed_rows(pinned, 'original_rules.tsv').keys()
    images = [{'edition': edition, 'module': path.name, 'sha256': digest} for edition, path, digest in modules]
    manifest = directory / 'images.json'
    if manifest.exists() and json.loads(manifest.read_text()) != images:
        parser.error('Image set changed: choose a separate analysis directory')
    manifest.write_text(json.dumps(images, indent=2) + '\n')
    paths = {digest: path for _, path, digest in modules}
    seed_sections = {pinned[key]: _image_sections(paths[pinned[key]]) for key in _CONTAINER_SEEDS}
    container_bodies = _container_bodies(pinned, seed_sections)
    for digest, path in paths.items():
        reviewed_starts = {address for image_hash, address in reviewed if image_hash == digest}
        sections = seed_sections.pop(digest, None) or _image_sections(path)
        analyze_image(directory, digest, path, args.workers, reviewed_starts, args.refresh, sections, container_bodies)


if __name__ == '__main__':
    main()
