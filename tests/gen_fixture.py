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
    main.pushi16(2)
    main.pushi16(40)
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


def build_v16_linked():
    """Assemble a v16 fixture WITH VARI/FUNC tables in the verified encoding.

    Reference instructions are two blocks: block1 (instance, type, opcode)
    and block2 = [next-occurrence offset as signed i24 in BYTES from the
    instruction start][reference type byte]. Chains are count-controlled;
    the final next value is stale and must be ignored. g_x's chain starts at
    its highest-address site and links backwards, exercising negative
    displacements, and its final link points out of bounds on purpose.
    See docs/format.md for the implemented layout.
    """
    def chunk(tag, data):
        return struct.pack('<4sI', tag, len(data)) + data

    NORMAL = 0xA0
    sites = {}

    class A16:
        def __init__(self, index):
            self.index = index
            self.buf = bytearray()

        def _site(self, name):
            sites.setdefault(name, []).append((self.index, len(self.buf)))

        def pushi16(self, v):
            self.buf += bytes((v & 0xFF, (v >> 8) & 0xFF, 15, 0x84))

        def pushi32(self, v):
            self.buf += bytes((0, 0, 2, 0xC0)) + struct.pack('<i', v)

        def add(self):
            self.buf += bytes((0, 0, 0x22, 0x0C))

        def ret(self, t=2):
            self.buf += bytes((0, 0, t, 0x9C))

        def popz(self):
            self.buf += bytes((0, 0, 2, 0x9E))

        def call(self, name, argc=0):
            self._site(name)
            self.buf += bytes((argc & 0xFF, (argc >> 8) & 0xFF, 2, 0xD9)) + b'\0\0\0\0'

        def pushref(self, op, inst, name, rtype=NORMAL):
            self._site(name)
            self.buf += bytes((inst & 0xFF, (inst >> 8) & 0xFF, 5, op))
            self.buf += bytes((0, 0, 0, rtype))

        def pop(self, inst, name, rtype=NORMAL):
            self._site(name)
            self.buf += bytes((2 | 5 << 4, inst & 0xFF, (inst >> 8) & 0xFF, 0x45))
            self.buf += bytes((0, 0, 0, rtype))

    builders = []
    for i in range(10):
        builders.append(A16(i))
    inc, f1, f2, main, selfvar, badtype, local, add2, localuse, main2 = builders

    inc.pushref(0xC2, -5, 'g_x')
    inc.pushi32(1)
    inc.add()
    inc.pop(-5, 'g_x')
    inc.pushi16(0)
    inc.ret()

    f1.call('gml_Script_f2')
    f1.pushi32(1)
    f1.add()
    f1.ret()

    f2.pushi16(7)
    f2.ret()

    main.call('gml_Script_f1')
    main.popz()
    main.call('gml_Script_inc')
    main.popz()
    main.call('gml_Script_inc')
    main.popz()
    main.pushref(0xC2, -5, 'g_x')
    main.ret()

    selfvar.pushi32(42)
    selfvar.pop(-1, 'myvar')
    selfvar.pushref(0xC3, -1, 'myvar')
    selfvar.ret()

    badtype.pushref(0xC3, -1, 'g_arr', rtype=0x80)
    badtype.ret()

    local.pushref(0xC1, -7, 'l_missing')
    local.ret()

    add2.pushref(0xC1, -7, 'argument0')
    add2.pushref(0xC1, -7, 'argument1')
    add2.buf += bytes((0, 0, 0x22, 0x0D))  # argument0 - argument1
    add2.ret()

    localuse.pushi32(5)
    localuse.pop(-7, 'l_tmp')
    localuse.pushref(0xC1, -7, 'l_tmp')
    localuse.pushi32(37)
    localuse.add()
    localuse.ret()

    main2.pushi32(22)  # argument 1 pushed first
    main2.pushi32(64)  # argument 0 is on top
    main2.call('gml_Script_sub2', argc=2)
    main2.ret()

    names = ['gml_Script_inc', 'gml_Script_f1', 'gml_Script_f2', 'v16_main',
             'v16_selfvar', 'v16_badtype', 'v16_local', 'gml_Script_sub2',
             'v16_localuse', 'v16_main2']
    var_specs = [  # name, instance_type, var_id, chain order (entry, buf off)
        ('g_x', -5, 0, [sites['g_x'][2], sites['g_x'][0], sites['g_x'][1]]),
        ('myvar', -1, 1, sites['myvar']),
        ('g_arr', -5, 2, sites['g_arr']),
        ('l_tmp', -7, 2, sites['l_tmp']),
        ('argument0', -7, 0, sites['argument0']),
        ('argument1', -7, 1, sites['argument1']),
    ]
    func_specs = [  # name, chain order
        ('gml_Script_f1', sites['gml_Script_f1']),
        ('gml_Script_f2', sites['gml_Script_f2']),
        ('gml_Script_inc', sites['gml_Script_inc']),
        ('gml_Script_sub2', sites['gml_Script_sub2']),
    ]
    # Documented CodeLocals metadata (debugger-only; execution uses chains)
    codelocals = [
        ('gml_Script_sub2', ['argument0', 'argument1']),
        ('v16_localuse', ['l_tmp']),
    ]
    stale_link = {'g_x': 0x7FFF00}  # final next: nonzero, out of bounds

    gen8 = bytearray(104)
    gen8[1] = 16
    code_abs = 8 + 8 + len(gen8) + 8
    ncode = len(builders)
    code_hdr = 4 + 4 * ncode
    bc_start = code_hdr + 20 * ncode
    code_body = bytearray(bc_start + sum(len(b.buf) for b in builders))
    struct.pack_into('<I', code_body, 0, ncode)
    bases = {}
    bc = bc_start
    for i, b in enumerate(builders):
        rec = code_hdr + 20 * i
        struct.pack_into('<I', code_body, 4 + 4 * i, code_abs + rec)
        struct.pack_into('<I', code_body, rec + 4, len(b.buf))
        struct.pack_into('<HH', code_body, rec + 8, 0, 0)
        struct.pack_into('<i', code_body, rec + 12, bc - rec - 12)
        code_body[bc:bc + len(b.buf)] = b.buf
        bases[i] = code_abs + bc
        bc += len(b.buf)

    def patch_chain(chain, rtype, stale=0):
        addrs = [bases[e] + off for e, off in chain]
        for i, a in enumerate(addrs):
            last = i + 1 == len(addrs)
            nxt = stale if last else addrs[i + 1] - a
            rel = a - code_abs
            code_body[rel + 4:rel + 7] = struct.pack('<i', nxt)[0:3]
            code_body[rel + 7] = rtype
        return addrs[0], len(addrs)

    # STRG (VARI and FUNC chunks sit between CODE and STRG in the FORM)
    vari_len = 12 + 20 * len(var_specs)
    func_len = (4 + 12 * len(func_specs) + 4
                + sum(8 + 8 * len(locals_) for _, locals_ in codelocals))
    strg_abs = code_abs + len(code_body) + 8 + vari_len + 8 + func_len + 8
    all_names = list(dict.fromkeys(
        names + [v[0] for v in var_specs] + [f[0] for f in func_specs]))
    strg_body = bytearray(struct.pack('<I', len(all_names)))
    strg_body += b'\0' * (4 * len(all_names))
    chars = strg_abs + 4 + 4 * len(all_names)
    name_ptr = {}
    for i, n in enumerate(all_names):
        b = n.encode()
        struct.pack_into('<I', strg_body, 4 + 4 * i, chars)
        strg_body += struct.pack('<I', len(b)) + b + b'\0'
        name_ptr[n] = chars + 4
        chars += 4 + len(b) + 1
    for i, b in enumerate(builders):
        rec = code_hdr + 20 * i
        struct.pack_into('<I', code_body, rec, name_ptr[names[i]])
        if names[i] == 'gml_Script_sub2':
            struct.pack_into('<H', code_body, rec + 10, 2)  # declared args

    # VARI
    vari_body = bytearray(struct.pack('<3I', 2, 2, 2))
    for name, itype, varid, chain in var_specs:
        rtype = 0x80 if name == 'g_arr' else NORMAL
        first, occ = patch_chain(chain, rtype, stale_link.get(name, 0))
        vari_body += struct.pack('<IiiII', name_ptr[name], itype, varid, occ, first)
    # FUNC (+ documented CodeLocals list)
    func_body = bytearray(struct.pack('<I', len(func_specs)))
    for name, chain in func_specs:
        first, occ = patch_chain(chain, 0)
        func_body += struct.pack('<3I', name_ptr[name], occ, first)
    func_body += struct.pack('<I', len(codelocals))
    for entry_name, locals_ in codelocals:
        func_body += struct.pack('<2I', len(locals_), name_ptr[entry_name])
        for index, local_name in enumerate(locals_):
            func_body += struct.pack('<2I', index, name_ptr[local_name])

    return chunk(b'FORM', chunk(b'GEN8', gen8)
                 + chunk(b'CODE', bytes(code_body))
                 + chunk(b'VARI', bytes(vari_body))
                 + chunk(b'FUNC', bytes(func_body))
                 + chunk(b'STRG', bytes(strg_body)))


def png_rgba(rows):
    """Build a minimal standards-compliant PNG (8-bit RGBA, one IDAT)
    from pixel rows of (r, g, b, a) tuples. zlib is Python stdlib."""
    import zlib
    w, h = len(rows[0]), len(rows)
    raw = b''.join(b'\0' + b''.join(bytes(px) for px in row)
                   for row in rows)

    def chunk_(tag, data):
        return (struct.pack('>I', len(data)) + tag + data
                + struct.pack('>I', zlib.crc32(tag + data) & 0xFFFFFFFF))

    ihdr = struct.pack('>IIBBBBB', w, h, 8, 6, 0, 0, 0)
    return (b'\x89PNG\r\n\x1a\n' + chunk_(b'IHDR', ihdr)
            + chunk_(b'IDAT', zlib.compress(raw)) + chunk_(b'IEND', b''))


def build_scene(unresolved=False, link_scale=False, unresolved_start=False, swap_rooms=False,
                bad_insn=False, quote_name=False, stack_fail=False,
                branch_flag=False, branch_magic=False, catalog_call=False,
                prefixed_script=False, os_language=False,
                upper_bad_arg=False, array_ref=False,
                array_roundtrip=False, array_bad_target=False,
                global_exists=False, random_calls=False, audio_chan=False,
                steam_status=False, ini_case=None, string_length=False, room_case=None,
                scpt_case=None):
    """Assemble a v16 fixture with binary OBJT event bindings.

    Four objects in the verified OBJT layout (44-byte prefix, 36-byte
    physics, events at offset 80): objA and objB bind Create/Step/Draw
    events to code entries through 13-list event tables; objC binds
    none; objD binds the documented Step subtypes (0 normal, 1 begin,
    2 end) and Draw subtypes (0 normal, 72 begin, 73 end) with the
    list order shuffled, so only subtype-aware dispatch reproduces the
    documented begin/normal/end execution order. Instance placements
    live in the ROOM chunk (verified pointer-table layout). One sprite
    on a synthetic PNG page is bound through SPRT/TPAG/TXTR. With
    unresolved=True, objA's Create also calls an unimplemented function,
    for the startup diagnostic's first-unsupported-operation stop.
    bad_insn puts an opcode outside the validated subset in objA's
    Create; quote_name calls an unimplemented function whose synthetic
    name carries a quote; stack_fail pops from an empty stack in
    objA's Create. Each exercises one structured VM failure code
    without any archive-supplied text in the report. branch_flag
    encodes objA's Create branch with the documented Int23 flag bit
    set over a wrong write, so only flag-aware decoding keeps the
    expected counter; branch_magic uses the popenv exit magic, which
    validates without a target and stops execution with its own
    structured code. """
    def chunk(tag, data):
        return struct.pack('<4sI', tag, len(data)) + data

    NORMAL = 0xA0
    sites = {}

    class A16:
        def __init__(self, index):
            self.index = index
            self.buf = bytearray()

        def _site(self, name):
            sites.setdefault(name, []).append((self.index, len(self.buf)))

        def pushi16(self, v):
            self.buf += bytes((v & 0xFF, (v >> 8) & 0xFF, 15, 0x84))

        def pushi32(self, v):
            self.buf += bytes((0, 0, 2, 0xC0)) + struct.pack('<i', v)

        def add(self):
            self.buf += bytes((0, 0, 0x22, 0x0C))

        def sub(self):
            self.buf += bytes((0, 0, 0x22, 0x0D))

        def mul(self):
            self.buf += bytes((0, 0, 0x22, 0x08))

        def popz(self):
            self.buf += bytes((0, 0, 2, 0x9E))

        def call(self, name, argc=0):
            self._site(name)
            self.buf += bytes((argc & 0xFF, (argc >> 8) & 0xFF, 2, 0xD9))
            self.buf += bytes((0, 0, 0, 0))

        def ret(self, t=2):
            self.buf += bytes((0, 0, t, 0x9C))

        def eq_strings(self):
            self.buf += bytes((0, 3, 0x66, 0x15))

        def branch_flag(self, off):
            # Documented Int23 displacement with the bit-23 flag set:
            # Int24 decoding reads this as a huge negative offset.
            self.buf += bytes((off & 0xFF, (off >> 8) & 0xFF,
                               ((off >> 16) & 0x7F) | 0x80, 0xB6))

        def branch_magic(self):
            self.buf += bytes((0, 0, 0xF0, 0xB6))

        def pushref(self, op, inst, name, rtype=NORMAL):
            self._site(name)
            self.buf += bytes((inst & 0xFF, (inst >> 8) & 0xFF, 5, op))
            self.buf += bytes((0, 0, 0, rtype))

        def pushstr(self, index):
            self.buf += bytes((0, 0, 6, 0xC0)) + struct.pack('<i', index)

        def pop_doc(self, inst, name, types, rtype):
            # Documented layout: instance int16 low, TypePair byte, opcode.
            self._site(name)
            self.buf += bytes((inst & 0xFF, (inst >> 8) & 0xFF, types, 0x45))
            self.buf += bytes((0, 0, 0, rtype))

        def pop(self, inst, name, rtype=NORMAL):
            self._site(name)
            self.buf += bytes((2 | 5 << 4, inst & 0xFF, (inst >> 8) & 0xFF, 0x45))
            self.buf += bytes((0, 0, 0, rtype))

    builders = [A16(i) for i in range(17)]
    ac, ast, adr, bc, bst, bdr, cc = builders[:7]
    dcr, dbst, dst, dest, dbdr, ddr, dedr = builders[7:14]
    ccb, get_counter, game_start = builders[14:]
    ac.pushi32(1); ac.pop(-1, 'a_count')
    if unresolved:
        # Synthetic non-catalog name: the report must withhold it.
        ac.pushi16(1); ac.call('fixture_private_sound', 1); ac.popz()
    if array_ref:
        # Reference type 0x80 (stack top) is not modelled: stop with VM-36
        # and report the numeric type and instance field.
        ac.pushi32(1); ac.pop_doc(-1, 'fixture_stack_var', 0x25, 0x80)
    if audio_chan:
        # The setter stores and validates a channel count (unit-tested in C);
        # here the call only has to resolve and run.
        ac.pushi32(16); ac.call('audio_channel_num', 1); ac.popz()
    if random_calls:
        # Every documented random family member once; ranges are asserted in
        # the C unit test, here the calls only have to resolve and run.
        ac.call('randomize', 0); ac.popz()
        ac.pushi32(5); ac.call('irandom', 1); ac.popz()
        ac.pushi32(1); ac.call('random', 1); ac.popz()
        ac.pushi32(4); ac.pushi32(2); ac.call('irandom_range', 2); ac.popz()
        ac.pushi32(1); ac.pushi32(0); ac.call('random_range', 2); ac.popz()
    if global_exists:
        # g_probe is stored, fixture_missing_global never is. STRG indexes 0
        # and 1 hold those two names (all_names is ordered for this flag).
        ac.pushi16(5); ac.pop(-5, 'g_probe')
        ac.pushstr(0); ac.call('variable_global_exists', 1)
        ac.pushi32(40); ac.add()
        ac.pushstr(1); ac.call('variable_global_exists', 1); ac.add()
        ac.pop(-1, 'a_count')
    if array_roundtrip:
        # arr[3] = 42 on the global scope, then a_count = arr[3].
        ac.pushi16(42); ac.pushi16(-5); ac.pushi16(3)
        ac.pop_doc(0, 'fixture_array_var', 0x25, 0x00)
        ac.pushi16(-5); ac.pushi16(3)
        ac.pushref(0xC3, 0, 'fixture_array_var', rtype=0x00)
        ac.pop(-1, 'a_count')
    if array_bad_target:
        # An object-id instance target is outside the model: VM-51.
        ac.pushi16(42); ac.pushi16(7); ac.pushi16(3)
        ac.pop_doc(0, 'fixture_array_var', 0x25, 0x00)
    if upper_bad_arg:
        # string_upper needs a string; an integer argument must stop with
        # the builtin-failure code, not convert silently.
        ac.pushi16(1); ac.call('string_upper', 1); ac.popz()
    if string_length:
        ac.pushstr(0); ac.call('string_length', 1)
        ac.pushstr(1); ac.call('string_length', 1); ac.add()
        ac.pushstr(2); ac.call('string_length', 1); ac.add()
        ac.pop(-1, 'a_count')
    if ini_case:
        # STRG prefix (below): two logical names, section, key, test values.
        def open_ini(index):
            ac.pushstr(index); ac.call('ini_open', 1); ac.popz()
        if ini_case in ('reads', 'double', 'write', 'arity', 'section', 'key', 'default'):
            open_ini(0)
        if ini_case == 'reads':
            ac.pushi32(12); ac.pushstr(3); ac.pushstr(2)
            ac.call('ini_read_real', 3)
            ac.pushstr(3); ac.pushstr(2); ac.call('ini_key_exists', 2); ac.add()
            ac.pushstr(2); ac.call('ini_section_exists', 1); ac.add()
            ac.pushstr(4); ac.pushstr(3); ac.pushstr(2)
            ac.call('ini_read_string', 3); ac.call('string_upper', 1)
            ac.pushstr(5); ac.eq_strings(); ac.add()
            ac.call('ini_close', 0); ac.call('string_upper', 1)
            ac.pushstr(6); ac.eq_strings(); ac.add()
            open_ini(1)
            ac.pushi32(7); ac.pushstr(3); ac.pushstr(2)
            ac.call('ini_read_real', 3); ac.add(); ac.pop(-1, 'a_count')
            ac.call('ini_close', 0); ac.popz()
        elif ini_case == 'double':
            open_ini(1)
        elif ini_case == 'closed':
            ac.pushi32(1); ac.pushstr(3); ac.pushstr(2)
            ac.call('ini_read_real', 3); ac.popz()
        elif ini_case == 'path':
            open_ini(7)
        elif ini_case == 'type':
            ac.pushi32(1); ac.call('ini_open', 1); ac.popz()
        elif ini_case in ('arity', 'section', 'key', 'default'):
            if ini_case != 'arity':
                ac.pushstr(4) if ini_case == 'default' else ac.pushi32(12)
            ac.pushi32(1) if ini_case == 'key' else ac.pushstr(3)
            ac.pushi32(1) if ini_case == 'section' else ac.pushstr(2)
            ac.call('ini_read_real', 2 if ini_case == 'arity' else 3); ac.popz()
        elif ini_case == 'write':
            ac.pushstr(4); ac.pushstr(3); ac.pushstr(2)
            ac.call('ini_write_string', 3); ac.popz()
    if steam_status:
        # A true result would increment the counter by one.
        ac.call('steam_initialised', 0)
        ac.pushi32(40); ac.add(); ac.pop(-1, 'a_count')
    if os_language:
        # Zero-argument public builtin whose result is discarded.
        ac.call('os_get_language', 0); ac.popz()
        ac.call('os_get_region', 0); ac.popz()
    if catalog_call:
        # Public catalog builtin: the report may name it.
        ac.pushi16(1); ac.call('audio_play_sound', 1); ac.popz()
    if bad_insn:
        ac.buf += bytes((0, 0, 0, 0x7F))  # outside every validated subset
    if quote_name:
        ac.pushi16(1); ac.call("fixture_unimplemented'quoted", 1); ac.popz()
    if stack_fail:
        ac.popz()  # nothing was pushed: underflow at this pc
    if branch_flag:
        ac.branch_flag(5)  # skip the 4-word wrong write below
        ac.pushi32(99); ac.pop(-1, 'a_count')
    if branch_magic:
        ac.branch_magic()
    ac.pushi16(0); ac.ret()
    ast.pushref(0xC3, -1, 'a_count'); ast.pushi32(1); ast.add()
    ast.pop(-1, 'a_count'); ast.pushi16(0); ast.ret()
    adr.pushi32(0x32C864)  # GML color (red in the low byte)
    adr.call('draw_set_color', 1); adr.popz()
    adr.pushi16(0); adr.pushi32(40)
    adr.pushref(0xC3, -1, 'a_count'); adr.pushi32(30); adr.add()
    adr.pushi32(10); adr.pushref(0xC3, -1, 'a_count')
    adr.call('draw_rectangle', 5); adr.popz()
    adr.pushi32(0xFFFFFF)  # c_white: draw_sprite tint is the identity
    adr.call('draw_set_color', 1); adr.popz()
    adr.pushi32(120); adr.pushi32(60); adr.pushi16(0); adr.pushi16(0)
    adr.call('draw_sprite', 4); adr.popz()
    adr.pushref(0xC3, -1, 'a_count'); adr.ret()
    bc.pushi32(1); bc.pop(-1, 'b_count'); bc.pushi16(0); bc.ret()
    bst.pushref(0xC3, -1, 'b_count'); bst.pushi32(5); bst.add()
    bst.pop(-1, 'b_count'); bst.pushi16(0); bst.ret()
    bdr.pushi32(0xC86432)
    bdr.call('draw_set_color', 1); bdr.popz()
    bdr.pushi16(0); bdr.pushi32(110)
    bdr.pushref(0xC3, -1, 'b_count'); bdr.pushi32(120); bdr.sub()
    bdr.pushi32(80)
    bdr.pushref(0xC3, -1, 'b_count'); bdr.pushi32(150); bdr.sub()
    bdr.call('draw_rectangle', 5); bdr.popz()
    bdr.pushref(0xC3, -1, 'b_count'); bdr.ret()
    cc.pushi32(1); cc.pop(-5, 'g_cc'); cc.pushi16(0); cc.ret()
    # Only the initial room dispatches this. Reading the placement's
    # global distinguishes running before vs. after its creation code.
    if unresolved_start:
        game_start.call('fixture_missing_start'); game_start.popz()
    game_start.pushref(0xC3, -1, 'b_count')
    game_start.pushref(0xC2, -5, 'g_cc'); game_start.add()
    game_start.pop(-1, 'b_count'); game_start.pushi16(0); game_start.ret()
    # boost creation code: runs in the placing instance's context, so two
    # placements of objA diverge (42 vs 142) iff instance state is
    # isolated
    get_counter.pushref(0xC3, -1, 'a_count'); get_counter.ret()
    if link_scale:
        # Real call sites, executed during startup rather than just parsed.
        for _ in range(17000):
            ccb.call('fixture_read_counter'); ccb.popz()
    ccb.call('fixture_read_counter'); ccb.pushi32(100); ccb.add()
    ccb.pop(-1, 'a_count'); ccb.pushi16(0); ccb.ret()
    # objD: one instance var, seven entries. Create sets d = 0; each
    # frame the documented subtype order runs begin (+1), normal (*2),
    # end (+100) steps, then begin (*10), normal (return d), end
    # (+10000) draws. The draw status after 3 frames is 4629420 iff
    # dispatch follows the subtype values, not the list order.
    dcr.pushi32(0); dcr.pop(-1, 'd_count'); dcr.pushi16(0); dcr.ret()
    dbst.pushref(0xC3, -1, 'd_count'); dbst.pushi32(1); dbst.add()
    dbst.pop(-1, 'd_count'); dbst.pushi16(0); dbst.ret()
    dst.pushref(0xC3, -1, 'd_count'); dst.pushi32(2); dst.mul()
    dst.pop(-1, 'd_count'); dst.pushi16(0); dst.ret()
    dest.pushref(0xC3, -1, 'd_count'); dest.pushi32(100); dest.add()
    dest.pop(-1, 'd_count'); dest.pushi16(0); dest.ret()
    dbdr.pushref(0xC3, -1, 'd_count'); dbdr.pushi32(10); dbdr.mul()
    dbdr.pop(-1, 'd_count'); dbdr.pushi16(0); dbdr.ret()
    ddr.pushref(0xC3, -1, 'd_count'); ddr.ret()
    dedr.pushref(0xC3, -1, 'd_count'); dedr.pushi32(10000); dedr.add()
    dedr.pop(-1, 'd_count'); dedr.pushi16(0); dedr.ret()

    names = ['objA_Create', 'objA_Step', 'objA_Draw',
             'objB_Create', 'objB_Step', 'objB_Draw', 'gml_RoomCC_test',
             'objD_Create', 'objD_BeginStep', 'objD_Step', 'objD_EndStep',
             'objD_DrawBegin', 'objD_Draw', 'objD_DrawEnd',
             'gml_RoomCC_boost', 'fixture_read_counter', 'objB_GameStart']
    if room_case:
        def make(name):
            code = A16(len(builders)); builders.append(code); names.append(name)
            return code
        def digit(code, n):
            code.pushref(0xC2, -5, 'g_room_trace'); code.pushi32(10); code.mul()
            code.pushi32(n); code.add(); code.pop(-5, 'g_room_trace')
        def effect(name, n):
            code = make(name); digit(code, n); code.pushi16(0); code.ret()
            return code.index
        def forbidden(name):
            code = make(name); code.call('fixture_room_lifecycle_wrong')
            code.popz(); code.pushi16(0); code.ret()
            return code.index
        initial = make('fixture_initial_room_start'); initial.pushi32(9)
        initial.pop(-5, 'g_room_trace')
        initial.pushi32(11); initial.pushi16(-5); initial.pushi16(3)
        initial.pop_doc(0, 'fixture_room_global_array', 0x25, 0x00)
        initial.pushi32(1); initial.pushi16(-1); initial.pushi16(3)
        initial.pop_doc(0, 'fixture_room_self_array', 0x25, 0x00)
        initial.pushi16(0); initial.ret()
        req = make('gml_Script_fixture_request_next')
        req.call('room_goto_next'); req.popz(); digit(req, 1)
        req.pushi16(0); req.ret()
        request_step = make('fixture_step_requests_room')
        request_step.call('fixture_request_next'); request_step.popz()
        digit(request_step, 2); request_step.pushi16(0); request_step.ret()
        end_a = effect('fixture_room_end_a', 3)
        if room_case == 'reentrant':
            end_b = make('fixture_room_end_reentrant')
            end_b.call('room_goto_next'); end_b.popz(); end_b.pushi16(0); end_b.ret()
            end_b = end_b.index
        else:
            end_b = effect('fixture_room_end_b', 4)
        dest_create = effect('fixture_destination_create', 5)
        dest_place = effect('fixture_destination_placement', 6)
        dest_room = effect('fixture_destination_room_code', 7)
        dest_start = effect('fixture_destination_room_start', 8)
        dest_draw = make('fixture_destination_draw')
        dest_draw.pushref(0xC2, -5, 'g_room_trace')
        # The outgoing Create set a_count in slot 0; destination slot 0 is fresh.
        dest_draw.pushref(0xC3, -1, 'a_count'); dest_draw.add()
        dest_draw.pushi16(-5); dest_draw.pushi16(3)
        dest_draw.pushref(0xC3, 0, 'fixture_room_global_array', rtype=0x00)
        dest_draw.add(); dest_draw.pushi32(11); dest_draw.sub()
        dest_draw.pushi16(-1); dest_draw.pushi16(3)
        dest_draw.pushref(0xC3, 0, 'fixture_room_self_array', rtype=0x00)
        dest_draw.add(); dest_draw.pushi32(912345678)
        dest_draw.buf += bytes((0, 3, 0x22, 0x15))  # compare equal
        dest_draw.buf += bytes((4, 0, 0, 0xB7))  # skip 2-word call + pop if equal
        dest_draw.call('fixture_room_lifecycle_wrong'); dest_draw.popz()
        dest_draw.pushref(0xC2, -5, 'g_room_trace'); dest_draw.ret()
        wrong = forbidden('fixture_outgoing_event_after_request')
    if scpt_case and scpt_case != 'conflict':
        names[15] = 'fixture_distinct_code_entry'
    if prefixed_script:
        # Documented naming: the script's CODE entry carries the prefix
        # while the call's FUNC name does not.
        names[15] = 'gml_Script_fixture_read_counter'
    var_specs = [('a_count', -1, 0, sites['a_count']),
                 ('b_count', -1, 1, sites['b_count']),
                 ('g_cc', -5, 2, sites['g_cc']),
                 ('d_count', -1, 3, sites['d_count'])]
    if room_case:
        var_specs.append(('g_room_trace', -5, 6, sites['g_room_trace']))
        var_specs.append(('fixture_room_global_array', -5, 7, sites['fixture_room_global_array']))
        var_specs.append(('fixture_room_self_array', -1, 8, sites['fixture_room_self_array']))
    if array_ref:
        var_specs.append(('fixture_stack_var', -1, 4, sites['fixture_stack_var']))
    if global_exists:
        var_specs.append(('g_probe', -5, 5, sites['g_probe']))
    if array_roundtrip or array_bad_target:
        var_specs.append(('fixture_array_var', -1, 4, sites['fixture_array_var']))
    if link_scale:
        var_specs = [(f'fixture_var_{i}', -5, i, []) for i in range(12000)] + var_specs

    # documented GEN8 tail: NumberCount + Numbers = the room order list
    gen8 = bytearray(128)
    gen8[1] = 16
    if room_case == 'last':
        gen8 += struct.pack('<2I', 1, 1)
    else:
        gen8 += struct.pack('<3I', 2, *(range(2) if swap_rooms else (1, 0)))

    # ---- OBJT with verified events sections ----
    # (name, [(event type, subtype, code index), ...]) - objD lists its
    # Step subtypes as [0, 2, 1] and Draw as [0, 73, 72], shuffled
    # against the documented begin/normal/end execution order.
    bindings = [('objA', [(0, 0, 0), (3, 0, 1), (8, 0, 2)]),
                ('objB', [(0, 0, 3), (3, 0, 4), (8, 0, 5), (7, 2, 16)]),
                ('objC', None),
                ('objD', [(0, 0, 7),
                          (3, 0, 9), (3, 2, 10), (3, 1, 8),
                          (8, 0, 12), (8, 73, 13), (8, 72, 11)])]
    if room_case:
        bindings[0] = ('objA', [(0, 0, 0), (3, 0, request_step.index), (8, 0, wrong),
                                 (7, 4, initial.index), (7, 5, end_a)])
        bindings[1] = ('objB', [(0, 0, 3), (3, 0, wrong), (7, 5, end_b)])
        bindings[3] = ('objD', [(0, 0, dest_create), (8, 0, dest_draw.index),
                                 (7, 2, wrong), (7, 4, dest_start)])
    nobj = len(bindings)
    hdr = 4 + 4 * nobj
    rec_stride = 136  # 44 prefix + 36 physics + 56 events header
    recs_abs_rel = hdr
    lists_rel = recs_abs_rel + nobj * rec_stride
    objt = bytearray(lists_rel)
    struct.pack_into('<I', objt, 0, nobj)
    ptr_fixups = []  # (objt offset of pointer, relative target)
    empty_ptr_at = []  # unbound event lists -> final zero word
    for i, (objname, codes) in enumerate(bindings):
        rec = recs_abs_rel + i * rec_stride
        struct.pack_into('<i', objt, rec + 24, -1)  # parent
        if room_case == 'instance-persistent' and i == 1:
            struct.pack_into('<I', objt, rec + 20, 1)
        struct.pack_into('<i', objt, rec + 28, -1)  # texture mask
        struct.pack_into('<I', objt, rec + 8, 1)    # visible
        ev = rec + 80
        struct.pack_into('<I', objt, ev, 13)
        bound = {}
        if codes is not None:
            for etype, subtype, code_id in codes:
                bound.setdefault(etype, []).append((subtype, code_id))
        for etype in range(13):
            if etype not in bound:
                empty_ptr_at.append(ev + 4 + 4 * etype)
        for etype, events in bound.items():
            lst = len(objt)
            objt += struct.pack('<I', len(events))
            ptr_fixups.append((ev + 4 + 4 * etype, lst))
            events_base = lst + 4 + 4 * len(events)
            for k in range(len(events)):
                ptr_fixups.append((lst + 4 + 4 * k, events_base + 68 * k))
            objt += b'\0' * (4 * len(events))
            for subtype, code_id in events:
                event = len(objt)
                objt += struct.pack('<I', subtype)
                objt += struct.pack('<I', 1)  # 1 action
                ptr_fixups.append((len(objt), event + 12))
                objt += b'\0' * 4
                action = len(objt)  # 56 bytes, verified action layout
                objt += struct.pack('<7I', 1, 603, 7, 0, 0, 1, 2)
                objt += b'\0' * 4
                objt += struct.pack('<i', code_id)
                objt += b'\0' * 4
                objt += struct.pack('<i', 1)
                objt += struct.pack('<i', -1)
                objt += b'\0' * 8
                assert len(objt) == action + 56
    final_word = len(objt)
    objt += b'\0' * 4
    for at in empty_ptr_at:
        ptr_fixups.append((at, final_word))

    code_abs = 8 + 8 + len(gen8) + 8
    ncode = len(builders)
    code_hdr = 4 + 4 * ncode
    bc_start = code_hdr + 20 * ncode
    code_body = bytearray(bc_start + sum(len(b.buf) for b in builders))
    struct.pack_into('<I', code_body, 0, ncode)
    bases = {}
    bc = bc_start
    for i, b in enumerate(builders):
        rec = code_hdr + 20 * i
        struct.pack_into('<I', code_body, 4 + 4 * i, code_abs + rec)
        struct.pack_into('<I', code_body, rec + 4, len(b.buf))
        struct.pack_into('<HH', code_body, rec + 8, 0, 0)
        struct.pack_into('<i', code_body, rec + 12, bc - rec - 12)
        code_body[bc:bc + len(b.buf)] = b.buf
        bases[i] = code_abs + bc
        bc += len(b.buf)

    vari_len = 12 + 20 * len(var_specs)
    func_specs = [('draw_set_color', sites['draw_set_color']),
                  ('draw_rectangle', sites['draw_rectangle']),
                  ('draw_sprite', sites['draw_sprite']),
                  ('fixture_read_counter', sites['fixture_read_counter'])]
    if room_case:
        for n in ('room_goto_next', 'fixture_request_next', 'fixture_room_lifecycle_wrong'):
            func_specs.append((n, sites[n]))
    if unresolved:
        func_specs.append(('fixture_private_sound', sites['fixture_private_sound']))
    if upper_bad_arg:
        func_specs.append(('string_upper', sites['string_upper']))
    if audio_chan:
        func_specs.append(('audio_channel_num', sites['audio_channel_num']))
    if random_calls:
        for n, a in (('randomize', 0), ('irandom', 1), ('random', 1),
                     ('irandom_range', 2), ('random_range', 2)):
            func_specs.append((n, sites[n]))
    if global_exists:
        func_specs.append(('variable_global_exists', sites['variable_global_exists']))
    if string_length:
        func_specs.append(('string_length', sites['string_length']))
    if ini_case:
        for n in ('ini_open', 'ini_close', 'ini_read_real', 'ini_read_string',
                  'ini_key_exists', 'ini_section_exists', 'ini_write_string',
                  'string_upper'):
            if n in sites:
                func_specs.append((n, sites[n]))
    if steam_status:
        func_specs.append(('steam_initialised', sites['steam_initialised']))
    if os_language:
        func_specs.append(('os_get_language', sites['os_get_language']))
        func_specs.append(('os_get_region', sites['os_get_region']))
    if catalog_call:
        func_specs.append(('audio_play_sound', sites['audio_play_sound']))
    if unresolved_start:
        func_specs.append(('fixture_missing_start', sites['fixture_missing_start']))
    if quote_name:
        func_specs.append(("fixture_unimplemented'quoted",
                           sites["fixture_unimplemented'quoted"]))
    if link_scale:
        func_specs = [(f'fixture_func_{i}', []) for i in range(512)] + func_specs
    func_len = 4 + 12 * len(func_specs) + 4
    objt_abs = code_abs + len(code_body) + 8 + vari_len + 8 + func_len + 8

    # ---- ROOM: pointer-table GameObjects (documented), v16 40-byte
    # records with the extra word appended (explicit fixture assumption) ----
    room_abs = objt_abs + len(objt) + 8
    instances = [  # room -> [(x, y, object_id, instance_id, creation_code)]
        [(10, 20, 2, 100000, -1), (70, 80, 3, 100003, -1)],
        [(30, 40, 0, 100001, -1), (50, 60, 1, 100002, 6),
         (90, 100, 0, 100004, 14)],  # second objA placement, boosted
    ]
    if room_case:
        instances = [[(10, 20, 3, 100001, dest_place)],
                     [(30, 40, 0, 100001, -1), (50, 60, 1, 100002, -1)]]
    room_hdr = 4 + 4 * len(instances)
    room_rec = 84
    lists_rel = room_hdr + room_rec * len(instances)
    room = bytearray(lists_rel + sum(4 + 4 * len(v) + 40 * len(v)
                                     for v in instances))
    struct.pack_into('<I', room, 0, len(instances))
    cur = lists_rel
    room_names = ['room0', 'room1']
    for i, insts in enumerate(instances):
        rec = room_hdr + room_rec * i
        struct.pack_into('<I', room, 4 + 4 * i, room_abs + rec)
        struct.pack_into('<3I', room, rec + 8, 640, 480, 30)
        room_code = dest_room if room_case and i == 0 else -1
        if room_case == 'initial-failure' and i == 1:
            room_code = wrong
        struct.pack_into('<i', room, rec + 32, room_code)
        if room_case == 'persistent' and i == 1:
            struct.pack_into('<I', room, rec + 20, 1)
        struct.pack_into('<I', room, rec + 48, room_abs + cur)
        struct.pack_into('<I', room, cur, len(insts))
        cur += 4
        records_base = cur + 4 * len(insts)
        for j, (x, y, oid, iid, ccid) in enumerate(insts):
            struct.pack_into('<I', room, cur, room_abs + records_base + 40 * j)
            cur += 4
        for j, (x, y, oid, iid, ccid) in enumerate(insts):
            struct.pack_into('<3i', room, cur, x, y, oid)
            struct.pack_into('<2I', room, cur + 12, iid, 0)
            struct.pack_into('<i', room, cur + 16, ccid)
            struct.pack_into('<2f', room, cur + 20, 1.0, 1.0)
            struct.pack_into('<I', room, cur + 28, 0xFFFFFFFF)
            struct.pack_into('<f', room, cur + 32, 0.0)
            struct.pack_into('<I', room, cur + 36, 0xFFFFFFFF)  # extra v16
            # word; the synthetic fixture chooses 0xFFFFFFFF.
            cur += 40

    # ---- SPRT/TPAG/TXTR: one sprite on one synthetic PNG page ----
    # Documented layouts (docs/format.md): sprite record with origin and
    # a TPAG pointer list; 11-u16 TPAG item; TXTR entry = unknown u32 +
    # absolute PNG pointer.
    R = (255, 0, 0, 255); G = (0, 255, 0, 255)
    B = (0, 0, 255, 255); W = (255, 255, 255, 255); T = (0, 0, 0, 0)
    rows = [[T, R, R, R, G, G, G, G]] + [[R, R, R, R, G, G, G, G]] * 3 \
        + [[B, B, B, B, W, W, W, W]] * 4
    png = png_rgba(rows)
    sprt_len = 8 + 64
    tpag_len = 8 + 22
    txtr_len = 8 + 8 + len(png)
    sprt_abs = room_abs + len(room) + 8
    tpag_abs = sprt_abs + sprt_len + 8
    txtr_abs = tpag_abs + tpag_len + 8

    sprt = bytearray(sprt_len)
    struct.pack_into('<2I', sprt, 0, 1, sprt_abs + 8)
    struct.pack_into('<2i', sprt, 8 + 4, 8, 8)       # width, height
    struct.pack_into('<2i', sprt, 8 + 48, 1, 2)      # origin (1, 2)
    struct.pack_into('<iI', sprt, 8 + 56, 1, tpag_abs + 8)

    tpag = bytearray(tpag_len)
    struct.pack_into('<2I', tpag, 0, 1, tpag_abs + 8)
    struct.pack_into('<11H', tpag, 8, 0, 0, 8, 8, 0, 0, 0, 0, 8, 8, 0)

    txtr = bytearray(txtr_len)
    struct.pack_into('<2I', txtr, 0, 1, txtr_abs + 8)
    struct.pack_into('<2I', txtr, 8, 0, txtr_abs + 16)
    txtr[16:] = png

    strg_abs = txtr_abs + txtr_len + 8

    all_names = list(dict.fromkeys((['g_probe', 'fixture_missing_global']
                                    if global_exists else [])
                                   + (['one.ini', 'two.ini', 'Options', 'User',
                                       'guest', 'GUEST', '', '../no.ini']
                                      if ini_case else [])
                                   + (['\u00e9\u6f22\U0001f600e\u0301', '', 'abc']
                                      if string_length else [])
                                   + (['Fixture_Read_Counter'] if scpt_case == 'case' else [])
                                   + names + [v[0] for v in var_specs]
                                   + [b[0] for b in bindings]
                                   + [f[0] for f in func_specs]
                                   + ['spr_test', 'room0', 'room1']))
    strg_body = bytearray(struct.pack('<I', len(all_names)))
    strg_body += b'\0' * (4 * len(all_names))
    chars = strg_abs + 4 + 4 * len(all_names)
    name_ptr = {}
    for i, n in enumerate(all_names):
        b = n.encode()
        struct.pack_into('<I', strg_body, 4 + 4 * i, chars)
        strg_body += struct.pack('<I', len(b)) + b + b'\0'
        name_ptr[n] = chars + 4
        chars += 4 + len(b) + 1

    for i, b in enumerate(builders):
        rec = code_hdr + 20 * i
        struct.pack_into('<I', code_body, rec, name_ptr[names[i]])
    struct.pack_into('<I', sprt, 8, name_ptr['spr_test'])

    # patch OBJT absolute pointers now that objt_abs is known
    for i, (objname, codes) in enumerate(bindings):
        rec_rel = recs_abs_rel + i * rec_stride
        struct.pack_into('<I', objt, 4 + 4 * i, objt_abs + rec_rel)
        struct.pack_into('<I', objt, rec_rel, name_ptr[objname])
    for i in range(len(instances)):
        rec = room_hdr + room_rec * i
        struct.pack_into('<I', room, rec, name_ptr[room_names[i]])
        struct.pack_into('<I', room, rec + 4, name_ptr[room_names[i]])
    for at, target in ptr_fixups:
        struct.pack_into('<I', objt, at, objt_abs + target)

    # VARI with patched chains
    vari_body = bytearray(struct.pack('<3I', 1, 1, 0))
    for name, itype, varid, chain in var_specs:
        addrs = [bases[e] + off for e, off in chain]
        for j, a in enumerate(addrs):
            rel = a - code_abs
            nxt = 0 if j + 1 == len(addrs) else addrs[j + 1] - a
            code_body[rel + 4:rel + 7] = struct.pack('<i', nxt)[0:3]
            # only the array fixture's own variable carries another type
            code_body[rel + 7] = {'fixture_array_var': 0x00,
                                  'fixture_room_global_array': 0x00,
                                  'fixture_room_self_array': 0x00,
                                  'fixture_stack_var': 0x80}.get(name, NORMAL)
        vari_body += struct.pack('<IiiII', name_ptr[name], itype, varid,
                                 len(addrs), addrs[0] if addrs else 0)
    # FUNC with patched chains (same encoding, type byte 0)
    func_body = bytearray(struct.pack('<I', len(func_specs)))
    for i, (name, chain) in enumerate(func_specs):
        addrs = [bases[e] + off for e, off in chain]
        for j, a in enumerate(addrs):
            rel = a - code_abs
            nxt = 0 if j + 1 == len(addrs) else addrs[j + 1] - a
            code_body[rel + 4:rel + 7] = struct.pack('<i', nxt)[0:3]
            code_body[rel + 7] = 0
        func_body += struct.pack('<3I', name_ptr[name], len(addrs), addrs[0] if addrs else 0)
    func_body += struct.pack('<I', 0)  # no CodeLocals

    scpt_chunk = b''
    if scpt_case:
        resource = 'Fixture_Read_Counter' if scpt_case == 'case' else 'fixture_read_counter'
        if scpt_case == 'native-conflict':
            resource = 'draw_sprite'
        target = {'bad-code': len(names), 'conflict': 5, 'empty': -1}.get(scpt_case, 15)
        name = name_ptr[resource] if scpt_case != 'bad-name' else 1
        count = 2 if scpt_case in ('alias', 'duplicate') else 1
        start = strg_abs + len(strg_body) + 8
        record = start + 4 + 4 * count
        ptrs = [record if scpt_case != 'bad-ptr' else start]
        if count == 2:
            ptrs.append(record + 8 if scpt_case == 'duplicate' else 0)
        body = struct.pack('<I', 3 if scpt_case == 'bad-count' else count)
        body += struct.pack('<' + 'I' * count, *ptrs)
        body += struct.pack('<Ii', name, target)
        if scpt_case == 'duplicate':
            body += struct.pack('<Ii', name, 5)
        scpt_chunk = chunk(b'SCPT', body)

    return chunk(b'FORM', chunk(b'GEN8', bytes(gen8))
                 + chunk(b'CODE', bytes(code_body))
                 + chunk(b'VARI', bytes(vari_body))
                 + chunk(b'FUNC', func_body)
                 + chunk(b'OBJT', bytes(objt))
                 + chunk(b'ROOM', bytes(room))
                 + chunk(b'SPRT', bytes(sprt))
                 + chunk(b'TPAG', bytes(tpag))
                 + chunk(b'TXTR', bytes(txtr))
                 + chunk(b'STRG', bytes(strg_body))
                 + scpt_chunk)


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
            else build_v16_linked() if sys.argv[2:] == ["--v16linked"]
            else build_scene() if sys.argv[2:] == ["--scene"]
            else build_scene(unresolved=True) if sys.argv[2:] == ["--scene-unresolved"]
            else build_scene(link_scale=True) if sys.argv[2:] == ["--scene-link-scale"]
            else build_scene(unresolved_start=True) if sys.argv[2:] == ["--scene-unresolved-start"]
            else build_scene(swap_rooms=True) if sys.argv[2:] == ["--scene-nonfirst"]
            else build_scene(bad_insn=True) if sys.argv[2:] == ["--scene-bad-insn"]
            else build_scene(quote_name=True) if sys.argv[2:] == ["--scene-quote-name"]
            else build_scene(stack_fail=True) if sys.argv[2:] == ["--scene-stack-fail"]
            else build_scene(branch_flag=True) if sys.argv[2:] == ["--scene-branch-flag"]
            else build_scene(branch_magic=True) if sys.argv[2:] == ["--scene-branch-magic"]
            else build_scene(prefixed_script=True) if sys.argv[2:] == ["--scene-prefixed-script"]
            else build_scene(audio_chan=True) if sys.argv[2:] == ["--scene-audio-chan"]
            else build_scene(random_calls=True) if sys.argv[2:] == ["--scene-random"]
            else build_scene(global_exists=True) if sys.argv[2:] == ["--scene-global-exists"]
            else build_scene(array_ref=True) if sys.argv[2:] == ["--scene-array-ref"]
            else build_scene(array_roundtrip=True) if sys.argv[2:] == ["--scene-array-roundtrip"]
            else build_scene(array_bad_target=True) if sys.argv[2:] == ["--scene-array-bad-target"]
            else build_scene(string_length=True) if sys.argv[2:] == ["--scene-string-length"]
            else build_scene(upper_bad_arg=True) if sys.argv[2:] == ["--scene-upper-bad-arg"]
            else build_scene(ini_case=sys.argv[2][12:])
                 if sys.argv[2:] in [["--scene-ini-" + case] for case in
                                     ("reads", "double", "closed", "path", "type", "write",
                                      "arity", "section", "key", "default")]
            else build_scene(room_case=sys.argv[2][13:])
                 if sys.argv[2:] in [["--scene-room-" + case] for case in
                                     ("next", "last", "persistent", "instance-persistent", "reentrant",
                                      "initial-failure")]
            else build_scene(scpt_case=sys.argv[2][13:])
                 if sys.argv[2:] in [["--scene-scpt-" + case] for case in
                                     ("alias", "duplicate", "bad-code", "conflict", "native-conflict",
                                      "empty", "case", "bad-name", "bad-ptr", "bad-count")]
            else build_scene(steam_status=True) if sys.argv[2:] == ["--scene-steam-status"]
            else build_scene(os_language=True) if sys.argv[2:] == ["--scene-os-language"]
            else build_scene(catalog_call=True) if sys.argv[2:] == ["--scene-catalog-call"]
            else build())
    path = sys.argv[1] if len(sys.argv) > 1 else 'tests/fixture.win'
    with open(path, 'wb') as f:
        f.write(data)
    print(f'wrote {path} ({len(data)} bytes)')
