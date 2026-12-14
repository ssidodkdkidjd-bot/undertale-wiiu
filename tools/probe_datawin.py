#!/usr/bin/env python3
"""Read local GameMaker data.win metadata only; no assets or code are decoded.

Usage: python3 tools/probe_datawin.py /path/to/data.win
The output contains numeric version fields and CODE chunk presence/size only.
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


def probe(stream):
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
    return metadata


def main():
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument('data_win')
    args = parser.parse_args()
    try:
        # Nonblocking open lets the regular-file check reject pipes promptly.
        fd = os.open(args.data_win, os.O_RDONLY | getattr(os, 'O_BINARY', 0)
                     | getattr(os, 'O_NONBLOCK', 0))
        with os.fdopen(fd, 'rb') as stream:
            print(json.dumps(probe(stream), sort_keys=True))
    except (OSError, ValueError) as exc:
        print(f'probe: {exc}', file=sys.stderr)
        return 1
    return 0


if __name__ == '__main__':
    sys.exit(main())
