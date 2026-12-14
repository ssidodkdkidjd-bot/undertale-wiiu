#!/usr/bin/env python3
"""Read-only aggregate check of OBJT events and ROOM instance layouts.

Usage: python3 tools/check_room_layout.py /path/to/data.win

Reports aggregate consistency counts only: no names, strings, bytes or
content offsets, and no game code is executed. The file is opened read-only
and never modified.

OBJT model (documented in the public corrections wiki): each object record
is a 44-byte prefix, a 9-field physics block, then the events section: a
pointer list with exactly 13 inner lists (one per event type), each inner
list holds events (subtype u32 + actions pointer list), and each action is
14 u32 fields with documented constants (1, 603, 7, 0, 0, 1, 2, string
pointer, CODE index, 1, -1, 0, 0, 0). Public sources disagree on extra
fields before the events section, so the checker tests candidate offsets
and reports how many objects are fully consistent at each.

ROOM model (documented GMS 1.x): each room record's object list pointer at
a documented offset leads to count-prefixed 36-byte instance records; each
instance references a valid object index and a creation code index of -1
or a valid CODE entry, with plausible scale floats.

What this settles: whether the documented events section and instance
records match the file, and at which offset the events section starts.
What it does not settle: event dispatch order, creation code semantics, or
any runtime behavior.
"""
import argparse
import json
import os
import stat
import struct
import sys

EVENT_LISTS = 13
ACTION_WORDS = 14
ACTION_MAGIC = (1, 603, 7, 0, 0, 1, 2)
MAX_INNER_EVENTS = 256
MAX_ACTIONS = 16
MAX_INSTANCES = 100000
CANDIDATE_OFFSETS = range(44 + 36, 44 + 36 + 8 * 4 + 1, 4)


def u32(buf, off):
    return struct.unpack_from('<I', buf, off)[0]


def i32(buf, off):
    return struct.unpack_from('<i', buf, off)[0]


def f32(buf, off):
    return struct.unpack_from('<f', buf, off)[0]


def read_container(stream):
    info = os.fstat(stream.fileno())
    if not stat.S_ISREG(info.st_mode):
        raise ValueError('expected a regular local file')
    buf = stream.read()
    if len(buf) != info.st_size or len(buf) < 8:
        raise ValueError('could not read the whole file')
    if buf[:4] != b'FORM' or u32(buf, 4) != len(buf) - 8:
        raise ValueError('invalid little-endian FORM header or file size')
    chunks = {}
    offset = 8
    for _ in range(4096):
        if offset == len(buf):
            break
        if len(buf) - offset < 8:
            raise ValueError('truncated chunk header')
        tag = buf[offset:offset + 4]
        size = u32(buf, offset + 4)
        offset += 8
        if size > len(buf) - offset:
            raise ValueError('chunk extends past FORM')
        if tag in (b'GEN8', b'CODE', b'OBJT', b'ROOM'):
            if tag in chunks:
                raise ValueError('duplicate %s chunk' % tag.decode())
            chunks[tag] = (offset, size)
        offset += size
    else:
        raise ValueError('too many chunks')
    for need in (b'GEN8', b'CODE', b'OBJT', b'ROOM'):
        if need not in chunks:
            raise ValueError('missing %s chunk' % need.decode())
    return buf, chunks


def ptr_table(buf, start, size):
    if size < 4:
        raise ValueError('short pointer table count')
    count = u32(buf, start)
    if count > (size - 4) // 4:
        raise ValueError('pointer table exceeds chunk')
    return [u32(buf, start + 4 + 4 * i) for i in range(count)]


def action_ok(buf, ptr, code_count, chunk_start, chunk_end):
    if not chunk_start <= ptr <= chunk_end - 4 * ACTION_WORDS:
        return False
    words = struct.unpack_from('<7I', buf, ptr)
    if words != ACTION_MAGIC:
        return False
    code_id = i32(buf, ptr + 32)
    if not (-1 <= code_id < code_count):
        return False
    return i32(buf, ptr + 40) == 1 and i32(buf, ptr + 44) == -1


def inner_list_ok(buf, ptr, code_count, chunk_start, chunk_end):
    if not chunk_start <= ptr <= chunk_end - 4:
        return False
    count = u32(buf, ptr)
    if count > MAX_INNER_EVENTS or ptr + 4 + 4 * count > chunk_end:
        return False
    for i in range(count):
        event = u32(buf, ptr + 4 + 4 * i)
        if not chunk_start <= event <= chunk_end - 8:
            return False
        aptr = event + 4
        acount = u32(buf, aptr)
        if not 1 <= acount <= MAX_ACTIONS or aptr + 4 + 4 * acount > chunk_end:
            return False
        for j in range(acount):
            if not action_ok(buf, u32(buf, aptr + 4 + 4 * j),
                             code_count, chunk_start, chunk_end):
                return False
    return True


def events_ok(buf, rec, offset, code_count, chunk_start, chunk_end):
    events = rec + offset
    if events + 4 > chunk_end or u32(buf, events) != EVENT_LISTS:
        return False
    if events + 4 + 4 * EVENT_LISTS > chunk_end:
        return False
    for i in range(EVENT_LISTS):
        if not inner_list_ok(buf, u32(buf, events + 4 + 4 * i),
                             code_count, chunk_start, chunk_end):
            return False
    return True


def check_objt(buf, chunks, code_count):
    start, size = chunks[b'OBJT']
    end = start + size
    records = ptr_table(buf, start, size)
    per_candidate = []
    for offset in CANDIDATE_OFFSETS:
        ok = 0
        for rec in records:
            if start + 4 + 4 * len(records) <= rec <= end - 44 and \
                    events_ok(buf, rec, offset, code_count, start, end):
                ok += 1
        per_candidate.append({'events_offset': offset,
                              'objects_consistent': ok,
                              'object_count': len(records)})
    best = None
    for cand in per_candidate:
        if cand['objects_consistent'] == cand['object_count']:
            best = cand['events_offset']
            break
    return {'candidates': per_candidate, 'winning_offset': best,
            'consistent': best is not None}


def check_rooms(buf, chunks, object_count, code_count):
    start, size = chunks[b'ROOM']
    end = start + size
    records = ptr_table(buf, start, size)
    rooms_ok = 0
    inst_ok = inst_total = 0
    for rec in records:
        if not start + 4 + 4 * len(records) <= rec <= end - 52:
            continue
        obj_list = u32(buf, rec + 48)
        if not start <= obj_list <= end - 4:
            continue
        count = u32(buf, obj_list)
        if count > MAX_INSTANCES or obj_list + 4 + 36 * count > end:
            continue
        good = True
        for i in range(count):
            inst = obj_list + 4 + 36 * i
            inst_total += 1
            obj_id = i32(buf, inst + 8)
            cc_id = i32(buf, inst + 16)
            sx, sy = f32(buf, inst + 20), f32(buf, inst + 24)
            ok = (0 <= obj_id < object_count
                  and (-1 <= cc_id < code_count)
                  and 0.001 <= sx <= 1000 and 0.001 <= sy <= 1000)
            inst_ok += ok
            good = good and ok
        rooms_ok += good
    return {'rooms_consistent': rooms_ok, 'rooms_total': len(records),
            'instances_consistent': inst_ok, 'instances_total': inst_total,
            'consistent': rooms_ok == len(records)
            and inst_ok == inst_total}


def check(buf, chunks):
    gen8_off, gen8_size = chunks[b'GEN8']
    if gen8_size < 60:
        raise ValueError('truncated GEN8 chunk')
    version = buf[gen8_off + 1]
    ide = '.'.join(map(str, struct.unpack_from('<4I', buf, gen8_off + 44)))
    if version not in (15, 16):
        raise ValueError('layout check is limited to WAD15/16 (GameMaker Studio 1.x)')
    code_off, code_size = chunks[b'CODE']
    code_count = u32(buf, code_off) if code_size >= 4 else 0
    objt = check_objt(buf, chunks, code_count)
    object_count = objt['candidates'][0]['object_count'] if objt['candidates'] else 0
    rooms = check_rooms(buf, chunks, object_count, code_count)
    return {
        'bytecode_version': version,
        'ide_version': ide,
        'code_entries': code_count,
        'object_count': object_count,
        'room_count': rooms['rooms_total'],
        'objt_events': objt,
        'room_instances': rooms,
        'consistent': objt['consistent'] and rooms['consistent'],
    }


def main():
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument('data_win')
    args = parser.parse_args()
    try:
        fd = os.open(args.data_win, os.O_RDONLY | getattr(os, 'O_BINARY', 0)
                     | getattr(os, 'O_NONBLOCK', 0))
        with os.fdopen(fd, 'rb') as stream:
            buf, chunks = read_container(stream)
        print(json.dumps(check(buf, chunks), sort_keys=True))
    except (OSError, ValueError, struct.error) as exc:
        print(f'check: {exc}', file=sys.stderr)
        return 1
    return 0


if __name__ == '__main__':
    sys.exit(main())
