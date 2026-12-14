#!/usr/bin/env python3
"""Read local GameMaker data.win metadata only; no assets or code are decoded.

Usage: python3 tools/probe_datawin.py /path/to/data.win
By default prints version and CODE size; --room-index and --object-index read numeric ROOM/OBJT metadata.
A reported version is not a claim that this runner can execute the game.
GEN8 layout reference:
https://reverseengineering.wiki/index.php/Fact:GameMaker_data_file/struct/GEN8_chunk_header_fields
"""
import argparse
import json
import os
import stat
import struct
import sys


def read_exact(stream, size):
    value = stream.read(size)
    if len(value) != size:
        raise ValueError('unexpected end of file')
    return value


def probe(stream, room_index=None, object_index=None):
    info = os.fstat(stream.fileno())
    if not stat.S_ISREG(info.st_mode):
        raise ValueError('expected a regular local file')
    magic, length = struct.unpack('<4sI', read_exact(stream, 8))
    if magic != b'FORM' or length != info.st_size - 8:
        raise ValueError('invalid little-endian FORM header or file size')
    end = info.st_size
    offset = 8
    metadata = None
    code_bytes = None
    room = None
    objt = None
    for _ in range(4096):
        if offset == end:
            break
        if end - offset < 8:
            raise ValueError('truncated chunk header')
        stream.seek(offset)
        tag, size = struct.unpack('<4sI', read_exact(stream, 8))
        offset += 8
        if size > end - offset:
            raise ValueError('chunk extends past FORM')
        if tag == b'GEN8':
            if metadata is not None or size < 60:
                raise ValueError('duplicate or truncated GEN8 chunk')
            prefix = read_exact(stream, 60)
            metadata = {
                'bytecode_version': prefix[1],
                'ide_version': '.'.join(map(str, struct.unpack_from('<4I', prefix, 44))),
            }
        elif tag == b'ROOM' and room_index is not None:
            if room is not None:
                raise ValueError('duplicate ROOM chunk')
            room = (offset, size)
        elif tag == b'OBJT' and object_index is not None:
            if objt is not None:
                raise ValueError('duplicate OBJT chunk')
            objt = (offset, size)
        elif tag == b'CODE':
            if code_bytes is not None:
                raise ValueError('duplicate CODE chunk')
            code_bytes = size
        offset += size
    if offset != end:
        raise ValueError('too many chunks')
    if metadata is None:
        raise ValueError('missing GEN8 chunk')
    metadata['code_chunk_bytes'] = code_bytes
    if room_index is None and object_index is None:
        return metadata
    if metadata['bytecode_version'] not in (15, 16) or not metadata['ide_version'].startswith('1.'):
        raise ValueError('ROOM/OBJT metadata inspection is limited to GameMaker Studio 1.x WAD15/16')
    if room_index is not None:
        if room is None:
            raise ValueError('missing ROOM chunk')
        return probe_room(stream, *room, room_index)
    if objt is None:
        raise ValueError('missing OBJT chunk')
    return probe_object(stream, *objt, object_index)


def probe_room(stream, start, size, index):
    # GMS 1.x ROOM is an absolute pointer table. Its fixed record prefix
    # starts with the name and caption references, then width, height, speed.
    # https://tomat.dev/undertale/unpacking-corrected
    if size < 4:
        raise ValueError('short ROOM count')
    stream.seek(start)
    count, = struct.unpack('<I', read_exact(stream, 4))
    if count > (size - 4) // 4:
        raise ValueError('ROOM pointer table exceeds chunk')
    if not 0 <= index < count:
        raise ValueError('ROOM index out of range')
    stream.seek(start + 4 + 4 * index)
    rec, = struct.unpack('<I', read_exact(stream, 4))
    if not start + 4 + 4 * count <= rec <= start + size - 20:
        raise ValueError('ROOM record prefix exceeds chunk')
    stream.seek(rec + 8)
    width, height, speed = struct.unpack('<3I', read_exact(stream, 12))
    return dict(room_index=index, room_count=count, width=width, height=height, speed=speed)


def main():
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument('data_win')
    parser.add_argument('--room-index', type=int, help='Inspect a ROOM table index (not startup order)')
    parser.add_argument('--object-index', type=int, help='Inspect an OBJT table index')
    args = parser.parse_args()
    try:
        # Nonblocking open lets the regular-file check reject pipes promptly.
        fd = os.open(args.data_win, os.O_RDONLY | getattr(os, 'O_BINARY', 0)
                     | getattr(os, 'O_NONBLOCK', 0))
        with os.fdopen(fd, 'rb') as stream:
            print(json.dumps(probe(stream, args.room_index, args.object_index), sort_keys=True))
    except (OSError, ValueError) as exc:
        print(f'probe: {exc}', file=sys.stderr)
        return 1
    return 0


def probe_object(stream, start, size, index):
    # GMS 1.x OBJT is an absolute pointer table. Only the documented fixed
    # record prefix is read: name reference, then sprite index, flags, depth,
    # parent and texture mask ids. The physics tail varies and is not read.
    # https://tomat.dev/undertale/unpacking-corrected
    if size < 4:
        raise ValueError('short OBJT count')
    stream.seek(start)
    count, = struct.unpack('<I', read_exact(stream, 4))
    if count > (size - 4) // 4:
        raise ValueError('OBJT pointer table exceeds chunk')
    if not 0 <= index < count:
        raise ValueError('OBJT index out of range')
    stream.seek(start + 4 + 4 * index)
    rec, = struct.unpack('<I', read_exact(stream, 4))
    if not start + 4 + 4 * count <= rec <= start + size - 32:
        raise ValueError('OBJT record prefix exceeds chunk')
    stream.seek(rec + 4)
    sprite, visible, solid, depth, persistent, parent, mask = struct.unpack(
        '<7i', read_exact(stream, 28))
    for flag in (visible, solid, persistent):
        if flag not in (0, 1):
            raise ValueError('OBJT bool flag is not 0 or 1')
    return dict(object_index=index, object_count=count, sprite_index=sprite,
                visible=visible, solid=solid, depth=depth,
                persistent=persistent, parent_id=parent, texture_mask_id=mask)


if __name__ == '__main__':
    sys.exit(main())
