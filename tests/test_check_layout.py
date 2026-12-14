'''Aggregate layout checker tests. All archives are synthetic.'''
import json
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import unittest

CHECK = Path(__file__).resolve().parent.parent / 'tools' / 'check_datawin_layout.py'
GEN = Path(__file__).resolve().parent / 'gen_fixture.py'


def chunk(tag, body):
    return tag + struct.pack('<I', len(body)) + body


def archive(*parts):
    body = b''.join(parts)
    return b'FORM' + struct.pack('<I', len(body)) + body


def gen8_block(version):
    gen8 = bytearray(104)
    gen8[1] = version
    return bytes(gen8)


def one_pop_file(anchor, occurrences=1, loop=False):
    """A tiny WAD15 file with one variable referenced by pop instructions.

    anchor 'reference-block': VARI first points at the reference block.
    anchor 'instruction-start': VARI first points at the instruction.
    With loop=True, two pops reference each other in a cycle and the
    occurrence count is huge, so a correct walker must hit its step cap.
    """
    gen8 = gen8_block(15)
    code_abs = 8 + 8 + len(gen8) + 8
    npops = 2 if loop else 1
    bc = bytearray()
    for i in range(npops):
        bc += bytes((0x52, 0xFF, 0xFF, 0x45))          # block1: pop
        bc += bytes((0xA0, 0, 0, 0))                   # block2: ref, next=0
    if loop:
        # block2 of pop0 -> block2 of pop1; block2 of pop1 -> block2 of pop0
        bc[5:8] = struct.pack('<i', 2)[0:3]
        bc[13:16] = struct.pack('<i', -2)[0:3]
    entry = code_abs + 8
    code_body = struct.pack('<2I', 1, entry) + struct.pack(
        '<IIHHiI', 0, len(bc), 0, 0, 8, 0) + bytes(bc)
    vari_abs = code_abs + len(code_body) + 8
    first_bc = code_abs + 8 + 20                    # first instruction
    first = first_bc + (0 if anchor == 'instruction-start' else 4)
    vari_body = struct.pack('<3I', 1, 0, 0) + struct.pack(
        '<5I', 0, 0, 0, occurrences, first)
    strg_abs = vari_abs + len(vari_body) + 8
    name = b'x'
    strg_body = struct.pack('<3I', 1, strg_abs + 8, len(name)) + name + b'\0'
    return archive(chunk(b'GEN8', gen8), chunk(b'CODE', code_body),
                   chunk(b'VARI', vari_body), chunk(b'STRG', strg_body))


def run_check(path):
    return subprocess.run([sys.executable, str(CHECK), str(path)],
                          capture_output=True, text=True, timeout=60)


class LayoutCheckTests(unittest.TestCase):
    def exercise(self, raw):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / 'case.win'
            path.write_bytes(raw)
            proc = run_check(path)
            self.assertEqual(path.read_bytes(), raw)  # never modifies input
            return proc

    def hypothesis(self, report, anchor, units):
        for h in report['hypotheses']:
            if h['anchor'] == anchor and h['offset_units'] == units:
                return h
        self.fail('hypothesis missing')

    def test_generated_v15_fixture_discriminates(self):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / 'fixture.win'
            subprocess.run([sys.executable, str(GEN), str(path)], check=True,
                           timeout=10)
            raw = path.read_bytes()
            proc = run_check(path)
            self.assertEqual(path.read_bytes(), raw)
        self.assertEqual(proc.returncode, 0, proc.stderr)
        report = json.loads(proc.stdout)
        self.assertEqual(report['bytecode_version'], 15)
        self.assertGreater(report['reference_chains'], 0)
        self.assertTrue(self.hypothesis(
            report, 'reference-block', 'blocks-of-4-bytes')['consistent'])
        for h in report['hypotheses']:
            if h['anchor'] != 'reference-block' or h['offset_units'] != 'blocks-of-4-bytes':
                self.assertFalse(h['consistent'], h)
        # aggregate only: no names, no addresses, no string content
        self.assertNotIn('gml_Script', proc.stdout)
        self.assertNotIn('hello', proc.stdout)

    def test_v16_linked_fixture_is_consistent(self):
        # The generated fixture also covers a backward (negative) chain link
        # and a stale out-of-bounds final next that must be ignored.
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / 'v16l.win'
            subprocess.run([sys.executable, str(GEN), str(path), '--v16linked'],
                           check=True, timeout=10)
            raw = path.read_bytes()
            proc = run_check(path)
            self.assertEqual(path.read_bytes(), raw)
        self.assertEqual(proc.returncode, 0, proc.stderr)
        report = json.loads(proc.stdout)
        self.assertTrue(report['consistent'], report)
        self.assertEqual(report['chains_clean'], report['chains_total'])
        self.assertEqual(report['sites_consistent'], report['sites_total'])
        self.assertGreater(report['sites_total'], 0)
        self.assertEqual(report['vari_local_records_skipped'], 1)
        self.assertNotIn('gml_Script', proc.stdout)

    def test_v16_corrupted_chain_is_inconsistent(self):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / 'v16l.win'
            subprocess.run([sys.executable, str(GEN), str(path), '--v16linked'],
                           check=True, timeout=10)
            raw = bytearray(path.read_bytes())
            # bump the first FUNC first_address by 4: the site then lands
            # mid-instruction and must fail the opcode check
            o = 8
            while True:
                tag = raw[o:o + 4]
                size = struct.unpack_from('<I', raw, o + 4)[0]
                if tag == b'FUNC':
                    struct.pack_into('<I', raw, o + 8 + 4 + 8,
                                     struct.unpack_from('<I', raw, o + 8 + 4 + 8)[0] + 4)
                    break
                o += 8 + size
            path.write_bytes(raw)
            proc = run_check(path)
        self.assertEqual(proc.returncode, 0, proc.stderr)
        report = json.loads(proc.stdout)
        self.assertFalse(report['consistent'], report)

    def test_v16_fixture_without_reference_tables(self):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / 'v16.win'
            subprocess.run([sys.executable, str(GEN), str(path), '--v16'],
                           check=True, timeout=10)
            proc = run_check(path)
        self.assertEqual(proc.returncode, 0, proc.stderr)
        report = json.loads(proc.stdout)
        self.assertEqual(report['bytecode_version'], 16)
        self.assertEqual(report['reference_chains'], 0)
        self.assertTrue(report['consistent'])

    def test_instruction_start_anchor_wins_when_file_uses_it(self):
        raw = one_pop_file('instruction-start')
        proc = self.exercise(raw)
        self.assertEqual(proc.returncode, 0, proc.stderr)
        report = json.loads(proc.stdout)
        self.assertTrue(self.hypothesis(
            report, 'instruction-start', 'blocks-of-4-bytes')['consistent'])
        self.assertFalse(self.hypothesis(
            report, 'reference-block', 'blocks-of-4-bytes')['consistent'])

    def test_reference_block_anchor_wins_when_file_uses_it(self):
        raw = one_pop_file('reference-block')
        proc = self.exercise(raw)
        self.assertEqual(proc.returncode, 0, proc.stderr)
        report = json.loads(proc.stdout)
        self.assertTrue(self.hypothesis(
            report, 'reference-block', 'blocks-of-4-bytes')['consistent'])
        self.assertFalse(self.hypothesis(
            report, 'instruction-start', 'blocks-of-4-bytes')['consistent'])

    def test_looped_chain_is_bounded_and_inconsistent(self):
        raw = one_pop_file('reference-block', occurrences=1 << 22, loop=True)
        proc = self.exercise(raw)
        self.assertEqual(proc.returncode, 0, proc.stderr)
        report = json.loads(proc.stdout)
        self.assertFalse(self.hypothesis(
            report, 'reference-block', 'blocks-of-4-bytes')['consistent'])

    def test_rejects_malformed_archives(self):
        good = one_pop_file('reference-block')
        for raw in (b'', good[:7], good[:-1], b'XORM' + good[4:]):
            with self.subTest(size=len(raw)):
                proc = self.exercise(raw)
                self.assertEqual(proc.returncode, 1, proc.stderr)
                self.assertEqual(proc.stdout, '')


if __name__ == '__main__':
    unittest.main(verbosity=2)
