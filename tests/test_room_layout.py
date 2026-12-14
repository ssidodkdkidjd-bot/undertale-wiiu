'''Aggregate OBJT/ROOM layout checker tests. All archives are synthetic.'''
import json
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import unittest

CHECK = Path(__file__).resolve().parent.parent / 'tools' / 'check_room_layout.py'
MAGIC = (1, 603, 7, 0, 0, 1, 2)


def chunk(tag, body):
    return tag + struct.pack('<I', len(body)) + body


def archive(*parts):
    body = b''.join(parts)
    return b'FORM' + struct.pack('<I', len(body)) + body


def build(events_offset=80, bad_action=False, bad_instance=False,
          extra_word=0xFFFFFFFF):
    gen8 = bytearray(104)
    gen8[1] = 16
    code_abs = 8 + 8 + len(gen8) + 8
    code_body = struct.pack('<2I', 1, code_abs + 8) + struct.pack(
        '<IIHHiI', 0, 4, 0, 0, 8, 0) + bytes((0, 0, 0, 0x9D))
    objt_abs = code_abs + len(code_body) + 8
    room_abs_placeholder = 0  # patched below

    # ---- OBJT ----
    objs = []
    for idx in range(2):
        rec = bytearray(44 + 36)
        rec += b'\0' * (events_offset - 80)  # optional extra fields
        objs.append(rec)
    hdr = 4 + 4 * 2
    recs_abs = objt_abs + hdr
    rec_stride = events_offset + 56  # records include their events header
    events_abs = recs_abs + 2 * rec_stride
    # inner lists: object 0 has one Create event; object 1 all empty
    create_list = events_abs + 4 + 4 * 13
    other_lists = create_list + 8
    event_rec = other_lists + 12 * 4
    action_rec = event_rec + 12  # subtype, action count, one action pointer
    end_objt = action_rec + 56
    objt_body = bytearray(end_objt - objt_abs)
    struct.pack_into('<I', objt_body, 0, 2)
    for i in range(2):
        struct.pack_into('<I', objt_body, 4 + 4 * i, recs_abs + i * rec_stride)
        rec = recs_abs + i * rec_stride
        struct.pack_into('<I', objt_body, rec - objt_abs + events_offset, 13)
        ev = rec - objt_abs + events_offset
        for j in range(13):
            ptr = create_list if (i == 0 and j == 0) else other_lists + 4 * j
            struct.pack_into('<I', objt_body, ev + 4 + 4 * j, ptr)
    struct.pack_into('<I', objt_body, create_list - objt_abs, 1)
    struct.pack_into('<I', objt_body, create_list - objt_abs + 4, event_rec)
    for j in range(12):
        struct.pack_into('<I', objt_body, other_lists - objt_abs + 4 * j, 0)
    struct.pack_into('<I', objt_body, event_rec - objt_abs, 0)  # subtype 0
    struct.pack_into('<I', objt_body, event_rec - objt_abs + 4, 1)  # 1 action
    struct.pack_into('<I', objt_body, event_rec - objt_abs + 8, action_rec)
    magic = (99,) + MAGIC[1:] if bad_action else MAGIC
    struct.pack_into('<7I', objt_body, action_rec - objt_abs, *magic)
    struct.pack_into('<I', objt_body, action_rec - objt_abs + 28, 0)  # str ptr
    struct.pack_into('<i', objt_body, action_rec - objt_abs + 32, 0)  # CodeId
    struct.pack_into('<i', objt_body, action_rec - objt_abs + 40, 1)
    struct.pack_into('<i', objt_body, action_rec - objt_abs + 44, -1)

    # ---- ROOM: pointer-table instances; the +36 extra word carries the
    # given value (0xFFFFFFFF mirrors the checked archive) ----
    room_abs = objt_abs + len(objt_body) + 8
    rec_abs = room_abs + 8
    list_abs = rec_abs + 84
    insts = [(10, 20, 0, 100000, -1), (30, 40, 1, 100001, 0)]
    room_body = bytearray(8 + 84 + 4 + 4 * len(insts) + 40 * len(insts))
    struct.pack_into('<I', room_body, 0, 1)
    struct.pack_into('<I', room_body, 4, rec_abs)
    struct.pack_into('<I', room_body, 8 + 48, list_abs)  # object list pointer
    struct.pack_into('<I', room_body, 8 + 84, len(insts))
    recs_base = 8 + 84 + 4 + 4 * len(insts)
    for j, (x, y, oid, iid, ccid) in enumerate(insts):
        ptr = 8 + 84 + 4 + 4 * j  # relative to room_body
        target = room_abs + recs_base + 40 * j
        if bad_instance and j == 1:
            target += 2  # misaligned record pointer
        struct.pack_into('<I', room_body, ptr, target)
        inst = recs_base + 40 * j
        struct.pack_into('<3i', room_body, inst, x, y, oid)
        struct.pack_into('<I', room_body, inst + 12, iid)
        struct.pack_into('<i', room_body, inst + 16, ccid)
        struct.pack_into('<2f', room_body, inst + 20, 1.0, 1.0)
        struct.pack_into('<I', room_body, inst + 28, 0xFFFFFFFF)
        struct.pack_into('<f', room_body, inst + 32, 0.0)
        struct.pack_into('<I', room_body, inst + 36, extra_word)

    return archive(chunk(b'GEN8', bytes(gen8)), chunk(b'CODE', code_body),
                   chunk(b'OBJT', bytes(objt_body)),
                   chunk(b'ROOM', bytes(room_body)))


def run_check(path):
    return subprocess.run([sys.executable, str(CHECK), str(path)],
                          capture_output=True, text=True, timeout=30)


class RoomLayoutTests(unittest.TestCase):
    def exercise(self, raw):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / 'rooms.win'
            path.write_bytes(raw)
            proc = run_check(path)
            self.assertEqual(path.read_bytes(), raw)
            return proc

    def test_documented_layout_is_consistent(self):
        proc = self.exercise(build())
        self.assertEqual(proc.returncode, 0, proc.stderr)
        report = json.loads(proc.stdout)
        self.assertTrue(report['consistent'], report)
        self.assertEqual(report['objt_events']['offset_votes'], {'80': 2})
        self.assertEqual(report['objt_events']['objects_without_valid_offset'], 0)
        self.assertEqual(report['room_instances']['instances_consistent'], 2)
        self.assertEqual(report['room_instances']['extra_word_all_ones'], 2)
        self.assertEqual(report['room_instances']['extra_word_distinct'], 1)
        self.assertNotIn('Create', proc.stdout)

    def test_extra_word_value_is_not_required(self):
        # 0xFFFFFFFF was verified for one checked archive only; another
        # value must still be consistent, and is reported as an aggregate.
        proc = self.exercise(build(extra_word=0))
        self.assertEqual(proc.returncode, 0, proc.stderr)
        report = json.loads(proc.stdout)
        self.assertTrue(report['room_instances']['consistent'], report)
        self.assertEqual(report['room_instances']['extra_word_all_ones'], 0)
        self.assertEqual(report['room_instances']['extra_word_distinct'], 1)

    def test_alternate_events_offset_is_detected(self):
        proc = self.exercise(build(events_offset=88))
        self.assertEqual(proc.returncode, 0, proc.stderr)
        report = json.loads(proc.stdout)
        self.assertEqual(report['objt_events']['offset_votes'], {'88': 2})

    def test_broken_action_magic_is_inconsistent(self):
        proc = self.exercise(build(bad_action=True))
        self.assertEqual(proc.returncode, 0, proc.stderr)
        report = json.loads(proc.stdout)
        self.assertEqual(report['objt_events']['offset_votes'], {'80': 1})
        self.assertEqual(report['objt_events']['objects_without_valid_offset'], 1)
        self.assertFalse(report['consistent'])

    def test_misaligned_record_pointer_is_inconsistent(self):
        proc = self.exercise(build(bad_instance=True))
        self.assertEqual(proc.returncode, 0, proc.stderr)
        report = json.loads(proc.stdout)
        self.assertFalse(report['room_instances']['consistent'])
        self.assertFalse(report['consistent'])


if __name__ == '__main__':
    unittest.main(verbosity=2)
