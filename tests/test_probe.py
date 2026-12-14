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


if __name__ == '__main__':
    unittest.main(verbosity=2)
