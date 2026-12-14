#!/usr/bin/env python3
"""Generate a synthetic data.win (bytecode v15) fixture.

Hand-assembles GML bytecode per docs/format.md. No game content here: the
fixture is our own mini "game" with two scripts and three variables, built to
exercise the parser and VM.
"""
import struct
import sys

I16 = 15
I32 = 2
F64 = 0
BOOL = 4
VAR = 5
STR = 6

INST_SELF = -1
INST_GLOBAL = -5
INST_LOCAL = -7

VT_NORMAL = 0xA0


class Asm:
    def __init__(self):
        self.buf = bytearray()
        self.base = 0  # absolute offset of buf[0], set at layout time
        self.var_sites = {}   # name -> [absolute block2 addresses]
        self.func_sites = {}  # name -> [absolute block2 addresses]

    def addr(self):
        return self.base + len(self.buf)

    def emit(self, *bs):
        self.buf += bytes(bs)

    def ref_block(self, kind, name):
        """Emit a 4-byte reference block; record the site for chain patching."""
        site = self.addr()
        self.emit(VT_NORMAL if kind == 'var' else 0, 0, 0, 0)
        table = self.var_sites if kind == 'var' else self.func_sites
        table.setdefault(name, []).append(site)

    def pushi16(self, v):
        self.emit(v & 0xFF, (v >> 8) & 0xFF, I16, 0x84)

    def pushcst_i32(self, v):
        self.emit(0, 0, I32, 0xC0)
        self.buf += struct.pack('<i', v)

    def pushcst_f64(self, v):
        self.emit(0, 0, F64, 0xC0)
        self.buf += struct.pack('<d', v)

    def pushcst_str(self, index):
        self.emit(0, 0, STR, 0xC0)
        self.buf += struct.pack('<I', index)

    def pushvar(self, op, inst, name):
        self.emit(inst & 0xFF, (inst >> 8) & 0xFF, VAR, op)
        self.ref_block('var', name)

    def pop(self, inst, name, types=(I32 | VAR << 4)):
        self.emit(types & 0xFF, inst & 0xFF, (inst >> 8) & 0xFF, 0x45)
        self.ref_block('var', name)

    def binop(self, op, t1=I32, t2=I32):
        self.emit(0, 0, (t1 | t2 << 4) & 0xFF, op)

    def add(self, t1=I32, t2=I32): self.binop(0x0C, t1, t2)
    def sub(self, t1=I32, t2=I32): self.binop(0x0D, t1, t2)
    def mul(self, t1=I32, t2=I32): self.binop(0x08, t1, t2)

    def cmp(self, cmptype, t1=I32, t2=I32):
        self.emit(0, cmptype, (t1 | t2 << 4) & 0xFF, 0x15)

    def branch(self, op, off):
        self.buf += struct.pack("<i", off)[0:3]
        self.emit(op)

    def call(self, argc, name, rettype=I32):
        self.emit(argc & 0xFF, (argc >> 8) & 0xFF, rettype, 0xD9)
        self.ref_block('func', name)

    def ret(self, t=I32): self.emit(0, 0, t, 0x9C)
    def exit(self): self.emit(0, 0, 0, 0x9D)
    def popz(self, t=I32): self.emit(0, 0, t, 0x9E)


def patch_chains(buf, base, sites):
    """Patch next-occurrence offsets. `sites` are relative to the script's
    bytecode buffer; `base` is that buffer's offset within `buf`."""
    for name, addrs in sites.items():
        for i, a in enumerate(addrs):
            nxt = 0 if i + 1 == len(addrs) else (addrs[i + 1] - a) // 4
            rel = base + a
            buf[rel + 1:rel + 4] = struct.pack("<i", nxt)[0:3]


def build():
    # ---- assemble scripts (addresses fixed after layout) ----
    add = Asm()
    add.pushvar(0xC1, INST_LOCAL, 'argument0')
    add.pushvar(0xC1, INST_LOCAL, 'argument1')
    add.add()
    add.ret()

    main = Asm()
    main.pushi16(40)
    main.pushi16(2)
    main.call(2, 'gml_Script_add')
    main.pushcst_i32(7)
    main.mul()
    main.pop(INST_GLOBAL, 'g_x')
    main.pushvar(0xC2, INST_GLOBAL, 'g_x')
    main.pushcst_i32(1)
    main.add()
    main.popz()
    main.pushvar(0xC2, INST_GLOBAL, 'g_x')
    main.pushcst_i32(294)
    main.cmp(3)  # EQ
    main.branch(0xB8, 0)  # bf -> placeholder, patched below
    bf_site = len(main.buf) - 4
    main.pushcst_str(0)  # placeholder, patched with a STRG index later
    str_hello_site = len(main.buf) - 4
    main.pushcst_str(0)
    str_world_site = len(main.buf) - 4
    main.add(STR, STR)
    main.ret(STR)
    skip_addr = len(main.buf)
    main.pushi16(0)
    main.ret()

    # patch bf: branch offset is relative to the branch instruction, in blocks
    bf_off = (skip_addr - bf_site) // 4
    main.buf[bf_site:bf_site + 3] = struct.pack("<i", bf_off)[0:3]

    # ---- layout ----
    # FORM header (8) | GEN8 | CODE | VARI | FUNC | STRG
    strings = [
        'fixture.win', 'Default', 'gmlvm-fixture', 'GMLVM Fixture',
        'gml_Script_add', 'gml_Script_main',
        'argument0', 'argument1', 'g_x',
        'hello', ' world',
    ]

    GEN8_SIZE = 104

    def chunk(name, body):
        return name + struct.pack('<I', len(body)) + body

    gen8 = bytearray(GEN8_SIZE)
    gen8[1] = 15  # documented bytecode version field
    # string pointers patched once STRG is placed
    struct.pack_into('<II', gen8, 12, 100006, 10000000)  # lastObj/lastTile (arbitrary)
    struct.pack_into('<I', gen8, 20, 586952641)          # game id
    struct.pack_into('<IIII', gen8, 44, 1, 0, 0, 0)      # version 1.0.0.0
    struct.pack_into('<II', gen8, 60, 640, 480)          # window

    # CODE: pointer list + entries + bytecode
    ncode = 2
    code_hdr = 4 + 4 * ncode
    e_add = code_hdr
    e_main = e_add + 20
    bc_add = e_main + 20
    bc_main = bc_add + len(add.buf)
    code_body = bytearray(code_hdr + 20 * ncode + len(add.buf) + len(main.buf))
    struct.pack_into('<I', code_body, 0, ncode)

    # VARI: three header counts, then fixed-size records
    varnames = ['argument0', 'argument1', 'g_x']
    nvari = len(varnames)
    vari_body = bytearray(12 + 20 * nvari)
    struct.pack_into('<III', vari_body, 0, 1, 1, 0)

    # FUNC: count, 12-byte records, then an empty locals table
    funcnames = ['gml_Script_add', 'gml_Script_main']
    func_body = bytearray(8 + 12 * len(funcnames))
    struct.pack_into('<I', func_body, 0, len(funcnames))

    # STRG: pointer list + length-prefixed strings
    strg_body = bytearray()
    strg_body += struct.pack('<I', len(strings))
    offs_pos = len(strg_body)
    strg_body += b'\0' * (4 * len(strings))
    str_ptrs = []
    for s in strings:
        b = s.encode()
        rec = struct.pack('<I', len(b)) + b + b'\0'
        str_ptrs.append(None)  # patched after placement
        strg_body += rec

    chunks = [
        (b'GEN8', gen8),
        (b'CODE', code_body),
        (b'VARI', vari_body),
        (b'FUNC', func_body),
        (b'STRG', strg_body),
    ]

    # compute absolute offsets
    pos = 8
    chunk_offsets = {}
    for name, body in chunks:
        chunk_offsets[name] = pos + 8
        pos += 8 + len(body)

    # place strings
    strg_abs = chunk_offsets[b'STRG']
    cursor = strg_abs + 4 + 4 * len(strings)
    str_abs = []
    for s in strings:
        b = s.encode()
        str_abs.append(cursor + 4)  # pointer -> chars
        cursor += 4 + len(b) + 1
    sidx = {s: a for s, a in zip(strings, str_abs)}
    # STRG offset table points at each string's length word; string
    # references elsewhere point at the chars (length word at ptr-4)
    for i in range(len(strings)):
        struct.pack_into('<I', strg_body, 4 + 4 * i, str_abs[i] - 4)

    # GEN8 string fields
    struct.pack_into('<I', gen8, 4, sidx['fixture.win'])
    struct.pack_into('<I', gen8, 8, sidx['Default'])
    struct.pack_into('<I', gen8, 40, sidx['gmlvm-fixture'])
    struct.pack_into('<I', gen8, 100, sidx['GMLVM Fixture'])

    # CODE entries + bytecode placement (sites stay buffer-relative; the
    # absolute base is applied when chains and VARI/FUNC records are written)
    code_abs = chunk_offsets[b'CODE']
    add.base = code_abs + bc_add
    main.base = code_abs + bc_main

    struct.pack_into('<I', code_body, 4, code_abs + e_add)
    struct.pack_into('<I', code_body, 8, code_abs + e_main)

    def entry(off, name_ptr, code, base, locals_, args_):
        struct.pack_into('<I', code_body, off, name_ptr)
        struct.pack_into('<I', code_body, off + 4, len(code))
        struct.pack_into('<HH', code_body, off + 8, locals_, args_)
        struct.pack_into('<i', code_body, off + 12,
                         base - (code_abs + off + 12))
        struct.pack_into('<I', code_body, off + 16, base)

    entry(e_add, sidx['gml_Script_add'], add.buf, add.base, 0, 2)
    entry(e_main, sidx['gml_Script_main'], main.buf, main.base, 0, 0)
    code_body[bc_add:bc_add + len(add.buf)] = add.buf
    code_body[bc_main:bc_main + len(main.buf)] = main.buf

    # patch string constants in main
    rel = str_hello_site
    code_body[bc_main + rel:bc_main + rel + 4] = struct.pack('<I', strings.index('hello'))
    rel = str_world_site
    code_body[bc_main + rel:bc_main + rel + 4] = struct.pack('<I', strings.index(' world'))

    # patch reference chains (offsets are deltas, so relative sites work)
    for asm, bc in ((add, bc_add), (main, bc_main)):
        patch_chains(code_body, bc, asm.var_sites)
        patch_chains(code_body, bc, asm.func_sites)

    # VARI entries
    for i, name in enumerate(varnames):
        sites = sorted([add.base + a for a in add.var_sites.get(name, [])] +
                       [main.base + a for a in main.var_sites.get(name, [])])
        e = 12 + 20 * i
        struct.pack_into('<I', vari_body, e, sidx[name])
        struct.pack_into('<II', vari_body, e + 4, 0, 0)
        struct.pack_into('<I', vari_body, e + 12, len(sites))
        struct.pack_into('<I', vari_body, e + 16, sites[0] if sites else 0)

    # FUNC entries
    for i, name in enumerate(funcnames):
        sites = sorted([add.base + a for a in add.func_sites.get(name, [])] +
                       [main.base + a for a in main.func_sites.get(name, [])])
        struct.pack_into('<I', func_body, 4 + 12 * i, sidx[name])
        struct.pack_into('<I', func_body, 4 + 12 * i + 4, len(sites))
        struct.pack_into('<I', func_body, 4 + 12 * i + 8, sites[0] if sites else 0)

    out = bytearray()
    body = b''.join(chunk(n, b) for n, b in chunks)
    out += b'FORM' + struct.pack('<I', len(body)) + body
    return bytes(out)


def build_v16():
    """Assemble a separate v16 test fixture with no reference tables.

    Entries use only the documented reference-free v16 subset: constants,
    conversions, arithmetic, comparisons, branches, dup/popz and STRG
    literals. No reference instructions or definition tables.
    """
    def chunk(tag, data):
        return struct.pack('<4sI', tag, len(data)) + data

    def startup(a):
        a.pushi16(1)
        a.branch(0xB7, 2)
        a.exit()
        a.pushi16(20)
        a.pushi16(22)
        a.add()
        a.ret()

    def floats(a):
        # (6 * 6) + 6 via dup, in f64
        a.pushcst_f64(6.0)
        a.emit(0, 0, F64, 0x86)  # dup
        a.mul(F64, F64)
        a.pushcst_f64(6.0)
        a.add(F64, F64)
        a.ret(F64)

    def string(a):
        a.pushcst_str(0)  # placeholder, patched with the literal's STRG index
        a.ret(STR)

    def compare(a):
        a.pushi16(99)
        a.popz()
        a.pushi16(5)
        a.pushi16(5)
        a.cmp(3)  # EQ
        a.branch(0xB7, 3)  # true: skip the pushi16 0 + ret below
        a.pushi16(0)
        a.ret()
        a.pushi16(1)
        a.ret()

    entries = [
        ('v16_startup', startup), ('v16_float', floats),
        ('v16_string', string), ('v16_cmp', compare),
    ]
    literal = 'hello v16'
    blobs = []
    for name, fn in entries:
        a = Asm()
        fn(a)
        blobs.append((name, a))

    gen8 = bytearray(104)
    gen8[1] = 16
    code_abs = 8 + 8 + len(gen8) + 8
    ncode = len(blobs)
    code_hdr = 4 + 4 * ncode
    recs_start = code_hdr
    bc_start = code_hdr + 20 * ncode
    code_body = bytearray(bc_start + sum(len(a.buf) for _, a in blobs))
    struct.pack_into('<I', code_body, 0, ncode)

    bc = bc_start
    rec_info = []
    for i, (name, a) in enumerate(blobs):
        rec = recs_start + 20 * i
        struct.pack_into('<I', code_body, 4 + 4 * i, code_abs + rec)
        struct.pack_into('<I', code_body, rec + 4, len(a.buf))
        struct.pack_into('<HH', code_body, rec + 8, 0, 0)
        struct.pack_into('<i', code_body, rec + 12, bc - rec - 12)
        code_body[bc:bc + len(a.buf)] = a.buf
        rec_info.append((name, rec))
        bc += len(a.buf)

    strg_abs = code_abs + len(code_body) + 8  # STRG chunk header
    names = [n for n, _ in blobs] + [literal]
    strg_body = bytearray(struct.pack('<I', len(names)))
    strg_body += b'\0' * (4 * len(names))
    chars = strg_abs + 4 + 4 * len(names)
    name_ptr = {}
    for i, n in enumerate(names):
        b = n.encode()
        struct.pack_into('<I', strg_body, 4 + 4 * i, chars)
        strg_body += struct.pack('<I', len(b)) + b + b'\0'
        name_ptr[n] = chars + 4
        chars += 4 + len(b) + 1
    for name, rec in rec_info:
        struct.pack_into('<I', code_body, rec, name_ptr[name])

    # patch the string constant in v16_string to the literal's STRG index
    bc_abs = bc_start
    for name, a in blobs:
        if name == 'v16_string':
            code_body[bc_abs + 4:bc_abs + 8] = struct.pack('<I', names.index(literal))
            break
        bc_abs += len(a.buf)

    return chunk(b'FORM', chunk(b'GEN8', gen8)
                 + chunk(b'CODE', bytes(code_body))
                 + chunk(b'STRG', bytes(strg_body)))


def build_startup():
    """Assemble a synthetic v16 Create/Step/Draw startup fixture.

    Carries two rooms' worth of event entries. The fixture does not say
    which room starts: the harness supplies that order explicitly, and the
    'alt' entries exist to prove unlisted events never run. All entries
    stay inside the reference-free v16 subset.
    """
    def chunk(tag, data):
        return struct.pack('<4sI', tag, len(data)) + data

    def create(a):
        a.pushi16(1)
        a.ret()

    def step(a):
        a.pushi16(2)
        a.pushi16(3)
        a.mul()
        a.pushi16(5)
        a.sub()
        a.ret()

    def draw(a):
        a.pushi16(20)
        a.pushi16(22)
        a.add()
        a.ret()

    def lamp_create(a):
        a.pushi16(100)
        a.ret()

    def lamp_step(a):
        a.pushi16(2)
        a.pushi16(5)
        a.mul()
        a.pushi16(5)
        a.sub()
        a.ret()

    def lamp_draw(a):
        a.pushi16(7)
        a.ret()

    def alt(a):
        a.pushi16(7)
        a.ret()

    entries = [
        ('boot_Create', create), ('boot_Step', step), ('boot_Draw', draw),
        ('lamp_Create', lamp_create), ('lamp_Step', lamp_step),
        ('lamp_Draw', lamp_draw),
        ('alt_Create', alt), ('alt_Step', alt), ('alt_Draw', alt),
    ]
    blobs = [(name, (lambda a: (fn(a), a.buf)[1])(Asm())) for name, fn in entries]

    gen8 = bytearray(104)
    gen8[1] = 16
    code_abs = 8 + 8 + len(gen8) + 8
    ncode = len(blobs)
    code_hdr = 4 + 4 * ncode
    recs_start = code_hdr
    bc_start = code_hdr + 20 * ncode
    code_body = bytearray(bc_start + sum(len(b) for _, b in blobs))
    struct.pack_into('<I', code_body, 0, ncode)

    bc = bc_start
    rec_info = []
    for i, (name, blob) in enumerate(blobs):
        rec = recs_start + 20 * i
        struct.pack_into('<I', code_body, 4 + 4 * i, code_abs + rec)
        struct.pack_into('<I', code_body, rec + 4, len(blob))
        struct.pack_into('<HH', code_body, rec + 8, 0, 0)
        struct.pack_into('<i', code_body, rec + 12, bc - rec - 12)
        code_body[bc:bc + len(blob)] = blob
        rec_info.append((name, rec))
        bc += len(blob)

    strg_abs = code_abs + len(code_body) + 8  # STRG chunk header
    names = [n for n, _ in entries]
    strg_body = bytearray(struct.pack('<I', len(names)))
    strg_body += b'\0' * (4 * len(names))
    chars = strg_abs + 4 + 4 * len(names)
    name_ptr = {}
    for i, n in enumerate(names):
        b = n.encode()
        struct.pack_into('<I', strg_body, 4 + 4 * i, chars)
        strg_body += struct.pack('<I', len(b)) + b + b'\0'
        name_ptr[n] = chars + 4
        chars += 4 + len(b) + 1
    for name, rec in rec_info:
        struct.pack_into('<I', code_body, rec, name_ptr[name])

    return chunk(b'FORM', chunk(b'GEN8', gen8)
                 + chunk(b'CODE', bytes(code_body))
                 + chunk(b'STRG', bytes(strg_body)))


if __name__ == '__main__':
    data = (build_v16() if sys.argv[2:] == ["--v16"]
            else build_startup() if sys.argv[2:] == ["--startup"]
            else build())
    path = sys.argv[1] if len(sys.argv) > 1 else 'tests/fixture.win'
    with open(path, 'wb') as f:
        f.write(data)
    print(f'wrote {path} ({len(data)} bytes)')
