"""CLI-level checks. All archives in these tests are synthetic."""
import json
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import unittest


PROBE = Path(__file__).resolve().parents[1] / 'tools' / 'probe_datawin.py'


def chunk(name, payload):
    return struct.pack('<4sI', name, len(payload)) + payload


def archive(*chunks):
    return chunk(b'FORM', b''.join(chunks))


class MetadataProbeTests(unittest.TestCase):
    def setUp(self):
        self.directory = tempfile.TemporaryDirectory()
        self.addCleanup(self.directory.cleanup)
        self.file = Path(self.directory.name) / 'fixture.win'
        metadata = bytearray(60)
        metadata[1] = 16
        struct.pack_into('<4I', metadata, 44, 1, 4, 0, 1804)
        self.gen8 = chunk(b'GEN8', metadata)
        self.code = chunk(b'CODE', b'synthetic payload, not bytecode')

    def run_probe(self, contents):
        self.file.write_bytes(contents)
        result = subprocess.run([sys.executable, str(PROBE), str(self.file)],
                                capture_output=True, text=True, timeout=5)
        self.assertEqual(self.file.read_bytes(), contents)
        return result

    def check_valid(self, contents, code_bytes):
        result = self.run_probe(contents)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(result.stderr, '')
        self.assertEqual(json.loads(result.stdout), {
            'bytecode_version': 16,
            'ide_version': '1.4.0.1804',
            'code_chunk_bytes': code_bytes,
        })

    def test_numeric_metadata_without_decoding_payload(self):
        self.check_valid(archive(self.gen8, self.code), len(self.code) - 8)

    def test_code_absent(self):
        self.check_valid(archive(self.gen8), None)

    def test_code_empty(self):
        self.check_valid(archive(self.gen8, chunk(b'CODE', b'')), 0)

    def test_rejects_malformed_archives(self):
        cases = {
            'short FORM header': b'FORM',
            'truncated FORM body': archive(self.gen8, self.code)[:-1],
            'bytes past FORM': archive(self.gen8) + b'\0',
            'short chunk header': archive(self.gen8, b'x'),
            'chunk extends past FORM': archive(self.gen8, struct.pack('<4sI', b'CODE', 1)),
            'missing GEN8': archive(self.code),
            'short GEN8': archive(chunk(b'GEN8', self.gen8[8:-1])),
            'duplicate GEN8': archive(self.gen8, self.gen8),
            'duplicate CODE after empty CODE': archive(self.gen8, chunk(b'CODE', b''), self.code),
        }
        for label, contents in cases.items():
            with self.subTest(case=label):
                result = self.run_probe(contents)
                self.assertEqual(result.returncode, 1, result.stderr)
                self.assertEqual(result.stdout, '')
                self.assertTrue(result.stderr.startswith('probe: '), result.stderr)


class CodeLayoutTests(unittest.TestCase):
    def check_entry(self, version, relative, wanted):
        # Independently assembled: bytecode precedes its own record.
        gen8 = bytearray(104)
        gen8[1] = version
        code_start = 8 + 8 + len(gen8) + 8
        record = code_start + 12
        name = record + 20 + 8 + 4
        code = (struct.pack('<2I', 1, record) + b'\0' * 4
                + struct.pack('<IIHHiI', name, 4, 2, 0x8003, relative, 4))
        raw = archive(chunk(b'GEN8', gen8), chunk(b'CODE', code),
                      chunk(b'STRG', b'\0' * 4 + b'test\0'))
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / 'layout.win'
            path.write_bytes(raw)
            output = subprocess.check_output(
                [str(PROBE.parents[1] / 'gmlrun'), 'info', str(path)],
                text=True, timeout=5)
        rows = [line.strip() for line in output.splitlines()
                if line.startswith('  [0]')]
        self.assertEqual(rows, wanted)

    def test_signed_offset_and_masked_argument_count(self):
        self.check_entry(15, -16, ['[0] test len=4 locals=2 args=3 code@0x000088'])

    def test_v16_code_uses_same_relative_layout(self):
        self.check_entry(16, -16, ['[0] test len=4 locals=2 args=3 code@0x000088'])

    def test_out_of_chunk_offset_is_not_used(self):
        self.check_entry(15, -200, [])

    def test_unknown_bytecode_version_is_not_guessed(self):
        self.check_entry(99, -16, [])

    def test_v14_is_inspectable_but_not_executable(self):
        gen8 = bytearray(104)
        gen8[1] = 14
        code_start = 8 + 8 + len(gen8) + 8
        entry = code_start + 8
        name = entry + 12 + 8 + 4
        code = struct.pack('<4I', 1, entry, name, 4) + bytes.fromhex('0000009d')
        raw = archive(chunk(b'GEN8', gen8), chunk(b'CODE', code),
                      chunk(b'STRG', b'\0' * 4 + b'test\0'))
        runner = str(PROBE.parents[1] / 'gmlrun')
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / 'v14.win'
            path.write_bytes(raw)
            inspected = subprocess.check_output([runner, 'info', str(path)],
                                                text=True, timeout=5)
            result = subprocess.run([runner, 'call', str(path), 'test'],
                                    capture_output=True, text=True, timeout=5)
        self.assertIn('CODE: 1 entries (bytecode v14 layout)', inspected)
        self.assertIn('[0] test len=4', inspected)
        self.assertEqual(result.returncode, 1)
        self.assertEqual(result.stdout, '')
        self.assertIn('VM accepts v15 or v16 only', result.stderr)


class StringLiteralTests(unittest.TestCase):
    def run_case(self, index, issue=None):
        # The name remains an absolute pointer. The operand is a table index.
        gen8 = bytearray(104)
        gen8[1] = 15
        code_start = 8 + 8 + len(gen8) + 8
        entry = code_start + 8
        instructions = struct.pack('<3I', 0xC0060000, index, 0x9C060000)
        strg = entry + 20 + len(instructions) + 8
        name_record = strg + 12
        name = name_record + 4
        literal_record = name_record + 4 + len(b'init\0')
        code = (struct.pack('<2I', 1, entry)
                + struct.pack('<IIHHiI', name, len(instructions), 0, 0, 8, 0)
                + instructions)
        count = 0x40000002 if issue == 'table overflow' else 2
        end_byte = b'!' if issue == 'missing terminator' else b'\0'
        strings = (struct.pack('<3I', count, name_record, literal_record)
                   + struct.pack('<I', 4) + b'init\0'
                   + struct.pack('<I', 5) + b'hello' + end_byte)
        # Extra bytes after STRG must not rescue a table that runs past STRG.
        raw = archive(chunk(b'GEN8', gen8), chunk(b'CODE', code),
                      chunk(b'STRG', strings), chunk(b'JUNK', b'\0' * 64))
        runner = str(PROBE.parents[1] / 'gmlrun')
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / 'literal.win'
            path.write_bytes(raw)
            dis = subprocess.check_output([runner, 'dis', str(path), '0'],
                                          text=True, timeout=5)
            call = subprocess.run([runner, 'call', str(path), 'init'],
                                  capture_output=True, text=True, timeout=5)
        return call, dis

    def test_literal_uses_index_not_absolute_pointer(self):
        call, dis = self.run_case(1)
        self.assertEqual(call.returncode, 0, call.stderr)
        self.assertEqual(call.stdout.strip(), '= "hello"')
        self.assertIn('pushcst "hello"', dis)

    def test_bad_literal_indexes_and_records_are_rejected(self):
        for index, issue in [(2, None), (1, 'table overflow'),
                             (1, 'missing terminator')]:
            with self.subTest(index=index, issue=issue):
                call, dis = self.run_case(index, issue)
                self.assertEqual(call.returncode, 1)
                self.assertIn('bad string literal index', call.stderr)
                self.assertIn('pushcst <invalid string index>', dis)


class DefinitionTableTests(unittest.TestCase):
    def test_counted_functions_skip_local_metadata(self):
        gen8 = bytearray(104)
        gen8[1] = 16
        # A single VARI entry, one FUNC entry, and a distinct CodeLocals row.
        name = 8 + 112 + 12 + 40 + 36 + 8 + 8
        vari = struct.pack('<8I', 87, 87, 91, name, 0, 7, 0, 0)
        func = struct.pack('<7I', 1, name, 0, 0, 1, 0, name)
        chunks = [chunk(b'GEN8', gen8), chunk(b'CODE', bytes(4)),
                  chunk(b'VARI', vari), chunk(b'FUNC', func),
                  chunk(b'STRG', struct.pack('<2I', 0, 4) + b'name\0')]
        runner = str(PROBE.parents[1] / 'gmlrun')
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / 'defs.win'
            path.write_bytes(archive(*chunks))
            output = subprocess.check_output([runner, 'info', str(path)],
                                             text=True, timeout=5)
            self.assertIn('VARI: 1 definitions', output)
            self.assertIn('[0] name occurrences=0', output)
            self.assertIn('FUNC[0] name occurrences=0', output)
            self.assertNotIn('FUNC[1]', output)
            for index, replacement in ((2, chunk(b'VARI', bytes(13))),
                                       (3, chunk(b'FUNC', struct.pack('<I', 9)))):
                with self.subTest(chunk=index):
                    broken = chunks.copy()
                    broken[index] = replacement
                    path.write_bytes(archive(*broken))
                    result = subprocess.run([runner, 'info', str(path)],
                                            capture_output=True, text=True, timeout=5)
                    self.assertEqual(result.returncode, 1)
                    self.assertIn('dw_open failed', result.stderr)


class StackFrameTests(unittest.TestCase):
    def run_nested(self, underflow=False):
        from gen_fixture import Asm, build
        from unittest.mock import patch

        # Run the existing two-argument addition program with one harmless
        # scratch value left below the callee's return value. The caller's
        # own pending operand must survive the return.
        original_add = Asm.add
        original_call = Asm.call
        original_pushvar = Asm.pushvar

        def pushvar_with_underflow(asm, op, inst, name):
            if underflow and name == "argument0":
                asm.popz()
            original_pushvar(asm, op, inst, name)

        def add_with_temporary(asm, *args):
            if not args and not asm.func_sites:
                # Calculate the sum, duplicate it as a disposable temporary.
                original_add(asm, *args)
                asm.emit(0, 0, 2, 0x86)
            else:
                original_add(asm, *args)

        def call_with_pending_operand(asm, argc, name, *args):
            # The fixture pushes 40 and 2 immediately ahead of this call.
            # Insert a pending value before those arguments, then use it
            # in a subtraction with the callee's result to see whether the caller kept it.
            if name == 'gml_Script_add':
                args_bytes = asm.buf[-8:]
                del asm.buf[-8:]
                asm.pushi16(41)
                asm.buf.extend(args_bytes)
                original_call(asm, argc, name, *args)
                asm.binop(0x0D)
                asm.ret()
            else:
                original_call(asm, argc, name, *args)

        with (patch.object(Asm, 'add', add_with_temporary),
              patch.object(Asm, 'call', call_with_pending_operand),
              patch.object(Asm, 'pushvar', pushvar_with_underflow)):
            raw = build()
        runner = PROBE.parents[1] / 'gmlrun'
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / 'nested.win'
            path.write_bytes(raw)
            return subprocess.run([str(runner), 'call', str(path), 'gml_Script_main'],
                                  text=True, capture_output=True, timeout=5)

    def test_callee_temporaries_do_not_replace_callers_operand(self):
        result = self.run_nested()
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(result.stdout.strip(), '= -1')  # 41 minus (40 + 2)

    def test_callee_cannot_pop_callers_operand(self):
        result = self.run_nested(underflow=True)
        self.assertEqual(result.returncode, 1)
        self.assertIn('stack underflow', result.stderr)


class InstructionBoundaryTests(unittest.TestCase):
    def run_code(self, *words, version=15, definitions=False):
        gen8 = bytearray(104)
        gen8[1] = version
        entry = 136
        name = entry + 20 + 4 * len(words) + 8 + 4
        code = (struct.pack('<2I', 1, entry)
                + struct.pack('<IIHHiI', name, 4 * len(words), 0, 0, 8, 0)
                + struct.pack(f'<{len(words)}I', *words))
        raw = archive(chunk(b'GEN8', gen8), chunk(b'CODE', code),
                      chunk(b'STRG', b'\0' * 4 + b'entry\0'),
                      *([chunk(b'FUNC', struct.pack('<4I', 1, name, 0, 0))]
                        if definitions else []))
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / 'boundary.win'
            path.write_bytes(raw)
            return subprocess.run([str(PROBE.parents[1] / 'gmlrun'), 'call',
                                   str(path), 'entry'], text=True,
                                  capture_output=True, timeout=5)

    def test_truncated_operand(self):
        result = self.run_code(0xC0020000)
        self.assertEqual(result.returncode, 1)
        self.assertIn('truncated instruction operand', result.stderr)

    def test_jump_to_an_operand_fails(self):
        result = self.run_code(0xB6000002, 0xC0020000, 0x9D000000, 0x9D000000)
        self.assertEqual(result.returncode, 1)
        self.assertIn('branch target is not an instruction boundary', result.stderr)

    def test_jump_to_an_instruction_works(self):
        result = self.run_code(0xB6000003, 0xC0020000, 0x9D000000,
                               0x840F0007, 0x9C020000)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(result.stdout.strip(), '= 7')


    def test_v16_reference_free_conditional_branch_and_arithmetic(self):
        result = self.run_code(0x840F0001, 0xB7000002, 0x9D000000,
                               0x840F0014, 0x840F0016, 0x0C220000,
                               0x9C020000, version=16)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(result.stdout.strip(), '= 42')

    def test_v16_does_not_run_linked_code(self):
        for result, message in [
            (self.run_code(0xD9000000, 0, 0x9D000000, version=16),
             'instruction outside the reference-free v16 subset'),
            (self.run_code(0x45000000, 0, 0x9D000000, version=16),
             'instruction outside the reference-free v16 subset'),
            (self.run_code(0xC0050000, 0, 0x9D000000, version=16),
             'instruction outside the reference-free v16 subset'),
        ]:
            self.assertEqual(result.returncode, 1)
            self.assertIn(message, result.stderr)

    def test_v16_with_tables_links_and_runs(self):
        # A v16 file with definition tables links; reference-free code runs.
        result = self.run_code(0x9D000000, version=16, definitions=True)
        self.assertEqual(result.returncode, 0, result.stderr)
        # A call whose chain never registered the site fails explicitly.
        result = self.run_code(0xD9000000, 0, 0x9D000000, version=16,
                               definitions=True)
        self.assertEqual(result.returncode, 1)
        self.assertIn('unlinked call site', result.stderr)
        # pushloc is rejected with an explicit locals message.
        result = self.run_code(0xC1F90500, 0, 0x9D000000, version=16,
                               definitions=True)
        self.assertEqual(result.returncode, 1)
        self.assertIn('v16 locals via CodeLocals are not supported',
                      result.stderr)


class RoomMetadataTests(unittest.TestCase):
    def test_reads_explicit_room_index_not_startup_order(self):
        gen8 = bytearray(104)
        gen8[1] = 16
        struct.pack_into('<4I', gen8, 44, 1, 0, 0, 1500)
        start = 8 + 8 + len(gen8) + 8
        result = {'room_index': 1, 'room_count': 2,
                  'width': 640, 'height': 480, 'speed': 30}
        rooms = (struct.pack('<3I', 2, start + 12, start + 32)
                 + struct.pack('<5I', 0, 0, 320, 240, 60)
                 + struct.pack('<5I', 0, 0, 640, 480, 30))
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / 'rooms.win'
            for label, body, valid in (
                ('two rooms', rooms, True),
                ('short record', rooms[:-1], False),
                ('table too large', struct.pack('<I', 99) + rooms[4:], False),
                ('record inside table', rooms[:8] + struct.pack('<I', start) + rooms[12:], False),
            ):
                with self.subTest(case=label):
                    raw = archive(chunk(b'GEN8', gen8), chunk(b'ROOM', body))
                    path.write_bytes(raw)
                    proc = subprocess.run([sys.executable, str(PROBE), str(path),
                                           '--room-index', '1'], capture_output=True,
                                          text=True, timeout=5)
                    self.assertEqual(path.read_bytes(), raw)
                    if valid:
                        self.assertEqual(proc.returncode, 0, proc.stderr)
                        self.assertEqual(json.loads(proc.stdout), result)
                    else:
                        self.assertEqual(proc.returncode, 1, proc.stderr)
                        self.assertEqual(proc.stdout, '')


class ObjectMetadataTests(unittest.TestCase):
    def test_reads_explicit_object_index(self):
        gen8 = bytearray(104)
        gen8[1] = 16
        struct.pack_into('<4I', gen8, 44, 1, 0, 0, 1539)
        start = 8 + 8 + len(gen8) + 8
        result = {'object_index': 1, 'object_count': 2, 'sprite_index': 3,
                  'visible': 1, 'solid': 0, 'depth': -2, 'persistent': 0,
                  'parent_id': -1, 'texture_mask_id': -1}
        objt = (struct.pack('<3I', 2, start + 12, start + 44)
                + struct.pack('<8i', 0, 1, 1, 1, 0, 0, -1, -1)
                + struct.pack('<8i', 0, 3, 1, 0, -2, 0, -1, -1))
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / 'objects.win'
            for label, body, valid in (
                ('two objects', objt, True),
                ('short record', objt[:-1], False),
                ('table too large', struct.pack('<I', 99) + objt[4:], False),
                ('record inside table', objt[:8] + struct.pack('<I', start) + objt[12:], False),
                ('flag out of range', objt[:52] + struct.pack('<i', 2) + objt[56:], False),
            ):
                with self.subTest(case=label):
                    raw = archive(chunk(b'GEN8', gen8), chunk(b'OBJT', body))
                    path.write_bytes(raw)
                    proc = subprocess.run([sys.executable, str(PROBE), str(path),
                                           '--object-index', '1'], capture_output=True,
                                          text=True, timeout=5)
                    self.assertEqual(path.read_bytes(), raw)
                    if valid:
                        self.assertEqual(proc.returncode, 0, proc.stderr)
                        self.assertEqual(json.loads(proc.stdout), result)
                    else:
                        self.assertEqual(proc.returncode, 1, proc.stderr)
                        self.assertEqual(proc.stdout, '')


if __name__ == '__main__':
    unittest.main(verbosity=2)
