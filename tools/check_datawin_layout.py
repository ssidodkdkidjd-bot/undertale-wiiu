#!/usr/bin/env python3
"""Read-only aggregate layout check for a local GameMaker data.win.

Usage: python3 tools/check_datawin_layout.py /path/to/data.win

Walks the VARI/FUNC reference chains under each candidate interpretation of
the v15/v16 chain encoding and reports aggregate consistency counts only:
no names, no strings, no bytes, no offsets of file content, and no game code
is executed. The file is opened read-only and never modified.

What the result CAN settle: which candidate chain encoding (where first and
next addresses anchor, and whether next offsets count 4-byte blocks or
bytes) is fully consistent with the file's own records, and whether the
file has reference tables at all. A wrong hypothesis scatters sites off
alignment or off reference-expecting opcodes, so consistency is meaningful
on a file with many occurrences.

What it CANNOT settle: runtime semantics (calling convention, argument
counts, instance types, event dispatch order), layouts not exercised by the
file, and the OBJT events-array offset. A consistent hypothesis is evidence,
not proof; structurally equivalent hypotheses may tie and are all reported.

Layout references:
https://github.com/UnderminersTeam/UndertaleModTool/wiki/Corrections-to-GameMaker-Studio-1.4-data.win-format-and-VM-bytecode%2C-.yydebug-format-and-debugger-instructions
https://pcy.ulyssis.be/undertale/decompilation-corrected
"""
import argparse
import json
import os
import stat
import struct
import sys

# Opcodes whose instruction carries a reference block (block 2).
REF_OPS = (0x45, 0xC1, 0xC2, 0xC3, 0xD9)
MAX_CHAIN_STEPS = 1 << 20


def u32(buf, off):
    return struct.unpack_from('<I', buf, off)[0]


def i24(buf, off):
    raw = buf[off] | buf[off + 1] << 8 | buf[off + 2] << 16
    return raw - 0x1000000 if raw & 0x800000 else raw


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
        if tag in (b'GEN8', b'CODE', b'VARI', b'FUNC'):
            if tag in chunks:
                raise ValueError('duplicate %s chunk' % tag.decode())
            chunks[tag] = (offset, size)
        offset += size
    else:
        raise ValueError('too many chunks')
    if b'GEN8' not in chunks:
        raise ValueError('missing GEN8 chunk')
    return buf, chunks


def collect_chains(buf, chunks):
    if b'CODE' not in chunks:
        raise ValueError('missing CODE chunk')
    code_off, code_size = chunks[b'CODE']
    chains = []
    vari_records = func_records = 0
    if b'VARI' in chunks:
        off, size = chunks[b'VARI']
        if size < 12 or (size - 12) % 20:
            raise ValueError('malformed VARI chunk')
        vari_records = (size - 12) // 20
        for i in range(vari_records):
            e = off + 12 + 20 * i
            first = u32(buf, e + 16)
            if first:
                chains.append(('VARI', struct.unpack_from('<i', buf, e + 4)[0],
                               u32(buf, e + 12), first))
    if b'FUNC' in chunks:
        off, size = chunks[b'FUNC']
        if size < 4:
            raise ValueError('malformed FUNC chunk')
        func_records = u32(buf, off)
        if func_records > (size - 4) // 12:
            raise ValueError('FUNC count exceeds chunk')
        for i in range(func_records):
            e = off + 4 + 12 * i
            first = u32(buf, e + 8)
            if first:
                chains.append(('FUNC', 0, u32(buf, e + 4), first))
    return code_off, code_size, vari_records, func_records, chains


def walk_chain16(buf, code_off, code_size, kind, occurrences, first):
    """Walk one v16 chain with the verified encoding (docs/format.md):
    instruction-start anchor, next offset as signed i24 in BYTES at
    block2+0, exactly `occurrences` sites; the final next is stale.
    Returns (sites_consistent, sites_total, clean)."""
    a = first
    sites_ok = 0
    want_ops = (0xD9,) if kind == 'FUNC' else (0x45, 0xC0, 0xC1, 0xC2, 0xC3)
    for step in range(occurrences):
        if a % 4 or not 0 <= a < len(buf) - 7:
            return sites_ok, step, False
        op = u32(buf, a) >> 24
        if not (code_off <= a < code_off + code_size) or op not in want_ops:
            return sites_ok, step, False
        sites_ok += 1
        if step + 1 == occurrences:
            return sites_ok, step + 1, True
        nxt = i24(buf, a + 4)
        if not nxt:
            return sites_ok, step + 1, False
        a += nxt
    return sites_ok, 0, occurrences == 0


def walk_chain(buf, code_off, code_size, occurrences, first, anchor, units):
    """Returns (sites_consistent, sites_total, clean) for one chain.

    anchor 'reference-block': addresses point at the reference block; the
    opcode sits 4 bytes before it and next is read at a+1.
    anchor 'instruction-start': addresses point at the instruction; the
    reference block is at a+4 and next is read at a+5.
    """
    a = first
    left = occurrences if occurrences else MAX_CHAIN_STEPS
    sites_ok = sites = 0
    while a and left:
        left -= 1
        sites += 1
        if anchor == 'reference-block':
            op_at, next_at = a - 4, a + 1
        else:
            op_at, next_at = a, a + 5
        if (a % 4 == 0 and code_off <= op_at < code_off + code_size
                and (u32(buf, op_at) >> 24) in REF_OPS):
            sites_ok += 1
        if next_at + 3 > len(buf):
            return sites_ok, sites, False
        nxt = i24(buf, next_at)
        if not nxt:
            return sites_ok, sites, occurrences == 0 or sites == occurrences
        a += nxt * units
        if not 0 <= a < len(buf):
            return sites_ok, sites, False
    return sites_ok, sites, False


def check(buf, chunks):
    gen8_off, gen8_size = chunks[b'GEN8']
    if gen8_size < 60:
        raise ValueError('truncated GEN8 chunk')
    version = buf[gen8_off + 1]
    ide = '.'.join(map(str, struct.unpack_from('<4I', buf, gen8_off + 44)))
    if version not in (15, 16):
        raise ValueError('layout check is limited to WAD15/16 (GameMaker Studio 1.x)')
    code_off, code_size, vari_n, func_n, chains = collect_chains(buf, chunks)
    code_count = u32(buf, code_off) if code_size >= 4 else 0
    report = {
        'bytecode_version': version,
        'ide_version': ide,
        'code_entries': code_count,
        'vari_records': vari_n,
        'func_records': func_n,
    }
    if version == 16:
        # Verified v16 encoding: instruction-start anchor, next offset as
        # signed i24 in bytes at block2+0, count-controlled termination.
        # Local variables (InstanceType -7) do not chain through
        # FirstAddress and are skipped, as documented.
        skipped = 0
        so = st = clean = total = 0
        for kind, itype, occurrences, first in chains:
            if kind == 'VARI' and itype == -7:
                skipped += 1
                continue
            total += 1
            o, t, c = walk_chain16(buf, code_off, code_size,
                                   kind, occurrences, first)
            so += o
            st += t
            clean += c
        report.update({
            'vari_local_records_skipped': skipped,
            'reference_chains': total,
            'model': 'instruction-start anchor, byte offsets at block2+0, count-controlled',
            'sites_consistent': so,
            'sites_total': st,
            'chains_clean': clean,
            'chains_total': total,
            'consistent': so == st and clean == total,
        })
        return report
    report['reference_chains'] = len(chains)
    report['hypotheses'] = []
    for anchor in ('reference-block', 'instruction-start'):
        for units, unit_name in ((4, 'blocks-of-4-bytes'), (1, 'bytes')):
            so = st = clean = 0
            for kind, itype, occurrences, first in chains:
                o, t, c = walk_chain(buf, code_off, code_size,
                                     occurrences, first, anchor, units)
                so += o
                st += t
                clean += c
            report['hypotheses'].append({
                'anchor': anchor,
                'offset_units': unit_name,
                'sites_consistent': so,
                'sites_total': st,
                'chains_clean': clean,
                'chains_total': len(chains),
                'consistent': so == st and clean == len(chains),
            })
    return report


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
