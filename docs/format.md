# GameMaker data file format: working notes

These notes describe the prototype and its synthetic test format. FORM, the GEN8 version selector, and the signed v15 CODE offset were cross-checked against public references. VARI, FUNC, string operands and VM semantics are provisional. Synthetic fixtures do not verify compatibility with a shipped game. The retail bytecode version and compatibility have not been checked. Public format references:

- libgm spec notes, https://docs.rs/libgm/latest/libgm/_spec/index.html
- "Game Maker Language decompilation (corrected)", https://pcy.ulyssis.be/undertale/decompilation-corrected
- "Game Maker Studio unpacking (corrected)", https://tomat.dev/undertale/unpacking-corrected
- [GEN8 field offsets](https://reverseengineering.wiki/index.php/Fact:GameMaker_data_file/struct/GEN8_chunk_header_fields) and [CODE entry layout](https://reverseengineering.wiki/index.php/Fact:GameMaker_data_file/struct/CODE_entry_for_bytecode_15_and_later)
- [GameMaker 0x0F bytecode changes](https://gist.github.com/PoroCYon/45f947d576f715de3a4d)
- panzi's fileformat.md (hex-editor analysis), https://github.com/panzi/cook-serve-hoomans/blob/master/fileformat.md

Clean-room rule for this project: these are format specifications. We do not read or
reuse the source code of any existing runner (Cinnamon, Butterscotch, gmrunner, ...),
and we never touch Undertale's game assets. Fixtures in tests/ are synthetic, generated
by our own scripts.

## Overall structure

Little-endian throughout. The file is an IFF-style chunk container:

    "FORM" u32:form_size            # form_size = file size - 8
    repeated chunks:
        char[4] name
        u32 size                    # content size, excluding this 8-byte header
        u8[size] content

Chunk order matters (the real runner initializes in file order). Known chunks
(GMS 1.4): GEN8 OPTN EXTN SOND AGRP SPRT BGND PATH SCPT SHDR FONT TMLN OBJT ROOM
DAFL TPAG CODE VARI FUNC STRG TXTR AUDO.

## Lists

Two shapes:

- Simple list: u32 count, then count inline elements.
- Pointer list: u32 count, u32[count] absolute file offsets, then the elements.
  A null pointer is invalid.

## Strings (STRG)

Pointer list. Each string record is: u32 length (excluding terminator), char[N]
UTF-8 bytes, NUL. String references elsewhere in the file are absolute u32 offsets
that point **at the first character**, not at the length word; the length sits 4
bytes before the pointer.

## GEN8 (bytecode 14 through 16)

Fields, in order (offsets relative to chunk content start):

    0   u8 debugger flag
    1   u8 bytecode version
    2   u16 padding
    4   u32 -> file name (string)
    8   u32 -> config (string)
    12  u32 last object id
    16  u32 last tile id
    20  u32 game id
    24  u8[16] guid (4 u32s)
    40  u32 -> name (string)
    44  u32 major
    48  u32 minor
    52  u32 release
    56  u32 build
    60  u32 default window width
    64  u32 default window height
    68  u32 info flags
    72  u8[16] license md5
    88  u32 license crc32
    92  u64 timestamp
    100 u32 -> display name (string)
    ... later fields (active targets, steam app id, numbers) vary by version;
        parse defensively against the chunk size.

The reader selects the CODE layout from GEN8 payload byte 1. The synthetic fixture declares version 15. The local metadata probe reports the field without trying to execute code.

## CODE entry layout

Pointer list of code entries.

Bytecode 14 entry: u32 name(string), u32 length, then bytecode inline.

Bytecode 15 and 16 entry (20 bytes):

    0   u32 -> name (string)
    4   u32 length                  # bytecode size in bytes
    8   u16 locals_count
    10  u16 arguments_count         # mask off the high flag bit
    12  i32 bytecode_rel_offset     # absolute address of THIS field + value = bytecode start
    16  u32 offset field           # not a file pointer to the bytecode

The bytecode may precede the record. The signed displacement is relative to the address of the displacement field itself, and instructions must lie in CODE. The reader handles v14 through v16 CODE record layouts. The VM executes a provisional v15 subset and an experimental reference-free v16 subset (small integer arithmetic and branches). Archives with v16 variable or function definitions are not executable yet. The [public v15 vs v16 notes](https://github.com/UnderminersTeam/UndertaleModTool/wiki/Bytecode-version-differences) call out LANG and ROOM instance PreCreate as observed file-format differences, not a complete audit of VM behavior.

## VARI / FUNC (prototype fixture layout)

The VM resolves variables and functions at load time through occurrence chains.

VARI (bytecode 15 and 16): three u32 header counts, then 20-byte records through
chunk end. The header counts describe variable IDs, not the number of records.
Each record is a name pointer, an instance type, a variable ID, an occurrence
count, and a first-instruction address.

FUNC (bytecode 15 and 16): u32 function count, then 12-byte records consisting of a
name pointer, an occurrence count, and a first-instruction address. A separate
counted CodeLocals table follows. The reader stops at the counted function list
and does not parse the locals table yet.

References: [VARI and FUNC layouts](https://reverseengineering.wiki/index.php/Fact:GameMaker_data_file/struct/VARI_and_FUNC_layouts_by_bytecode)
and [bytecode differences](https://github.com/UnderminersTeam/UndertaleModTool/wiki/Bytecode-version-differences).

The VM and fixture still use a provisional occurrence-chain representation;
the documented first address points to the instruction header, not its operand.
The notes below describe current fixture behavior, not real-file compatibility.

Chain walking: at each referenced instruction, the reference block is
    u8 variable_type + u24 next_occurrence_offset (in 4-byte blocks, signed)
so next address = current address + next_offset * 4. The chain ends after
`occurrences` entries (offset 0 ends early). Functions have no type byte
semantics; the same block shape is used.

## Instruction encoding (prototype subset)

Code is a sequence of 32-bit blocks. The **most significant byte** of a block is
the opcode, i.e. on disk (little-endian) the opcode is the 4th byte of each block.
Instructions are 1-3 blocks depending on opcode and operand type.

TypePair byte: two 4-bit data types, low nibble = first, high nibble = second.

DataType: 0=Double 1=Float 2=Int32 3=Int64 4=Boolean 5=Variable 6=String 7=Instance 15=Int16

InstanceType (i16): 0=StackTopOrGlobal, -1=Self, -2=Other, -3=All, -4=Noone,
-5=Global, -7=Local; positive values are object indices.

ComparisonType: 1=LT 2=LTE 3=EQ 4=NEQ 5=GTE 6=GT

Opcodes (bytecode 15):

    0x07 conv   [pad,pad,types,op]                 b = pop; push((second)b)
    0x08 mul    [pad,pad,types,op]
    0x09 div    [pad,pad,types,op]
    0x0A rem    [pad,pad,types,op]                 C-style remainder
    0x0B mod    [pad,pad,types,op]                 GML mod (sign of divisor)
    0x0C add    [pad,pad,types,op]                 also string concat
    0x0D sub    [pad,pad,types,op]
    0x0E and    [pad,pad,types,op]
    0x0F or     [pad,pad,types,op]
    0x10 xor    [pad,pad,types,op]
    0x11 neg    [pad,pad,type,op]                  two's complement negate
    0x12 not    [pad,pad,type,op]                  one's complement
    0x13 shl    [pad,pad,types,op]
    0x14 shr    [pad,pad,types,op]
    0x15 cmp    [pad,cmptype,types,op]             comparison per cmptype
    0x45 pop    [types,inst_lo,inst_hi,op] + block2 = reference
    0x86 dup    [pad,pad,type,op]
    0x9C ret    [pad,pad,type,op]                  return pop()
    0x9D exit   [pad,pad,type,op]                  return no value
    0x9E popz   [pad,pad,type,op]                  discard pop()
    0xB6 b      [off0,off1,off2,op]                pc += off*4 (signed i23, see below)
    0xB7 bt     [off0,off1,off2,op]                if pop() != 0: pc += off*4
    0xB8 bf     [off0,off1,off2,op]                if pop() == 0: pc += off*4
    0xBA pushenv [off0,off1,off2,op]
    0xBB popenv [off0,off1,off2,op]
    0xC0 pushcst [v0,v1,type,op] (+ extra blocks by type)
    0xC1 pushloc [inst_lo,inst_hi,type,op] + block2 = reference (local var)
    0xC2 pushglb [inst_lo,inst_hi,type,op] + block2 = reference (global var)
    0xC3 pushvar [inst_lo,inst_hi,type,op] + block2 = reference (instance var)
    0x84 pushi16 [v0,v1,type,op]                   inline i16 constant
    0xD9 call   [argc_lo,argc_hi,rettype,op] + block2 = function reference
    0xFF break  [sig_lo,sig_hi,type,op]            guard/debug trap

Push constant operand sizes: Int32/Boolean/String = 1 extra block (u32; String is
a zero-based STRG index, not a metadata string pointer), Double/Int64 = 2 extra blocks, Int16 inline in block1.
For push with type Variable (any 0xC0-0xC3), block1 bytes 0-1 are the i16
InstanceType and block2 is the reference block.

Operand order for binary ops: push a, push b, op  computes  a OP b
(b is popped first).

Branch offsets are counted in 4-byte blocks, relative to the branch
instruction's own address. The public format corrections document the
displacement as signed 23-bit: bit 23 is a flag (the popenv with-loop exit
marker), not the sign bit. Negative offsets keep bits 23 and 22 set, so
signed-24-bit and signed-23-bit readings agree for them. The low-24 value
0xF00000 is the popenv exit magic and carries no branch target.

Known open items (to pin down when the user runs real-file probes on their own
legally-owned copy, or from more spec reading):

- Exact GEN8 tail layout per minor version (we parse defensively).
- Bytecode 16/17 deltas (v16 changes VARI/FUNC handling, v17 reshapes the code
  entry) — not implemented.
- The documented "magic array pop" pattern (block1 06 00 5F 45).
- pushenv/popenv semantics with instance targets (we keep an env stack; the
  offset operand's use is deferred until room/instance execution exists).

## Reference-free v16 execution subset (vm_v16_subset)

For bytecode 16 the VM executes only documented core instructions that carry
no reference block: push constants (i16 inline, i32/bool/string index,
f64/i64), dup/popz, conversions, arithmetic/bitwise ops, comparisons,
branches, ret and exit. A push constant with a Variable operand is a
reference and stays rejected, as do pop, pushloc/pushglb/pushvar, call,
pushenv/popenv and break. The public bytecode-difference notes list no v16
change to these core instructions, but this coverage is still verified only
against our own synthetic fixtures, not compiler output.

## v16 reference-chain encoding implemented by the runner

The VM linker uses the following record layout and rules:

- VARI records (20 bytes, counted from the chunk size): name, InstanceType
  (i32), VarID (i32), Occurrences, FirstAddress. FUNC records (12 bytes,
  count-prefixed): name, Occurrences, FirstAddress; a CodeLocals list
  follows the function records.
- FirstAddress points at the instruction start (block 1), not the
  reference block, matching the public corrections wiki.
- Block 2 of a reference instruction is [next-occurrence offset as signed
  i24 in BYTES from the current instruction's start][reference type byte].
  The type byte is 0xA0 for normal variables and 0 for functions; other
  values are rejected at runtime as unsupported reference types.
- Chains are walked exactly Occurrences sites. The final site's next value
  is stale, not a zero sentinel, and is never followed. Offsets are signed
  and may point backwards.
- Function sites are always opcode 0xD9 (call). Variable sites are 0x45
  (pop), 0xC0 (push with Variable type), 0xC2 (pushglb) or 0xC3 (pushvar).
- Local variables (InstanceType -7) chain through FirstAddress like other
  variables when they have occurrences; the VM interns them with
  frame-local storage, so pushloc (0xC1) and local pop work. argument0..N
  are locals resolved to the call frame by name. The CodeLocals list
  (counted records of LocalsCount, code entry name, Index/Name pairs after
  the FUNC function records) is parsed and bounds-checked, but execution
  does not need it: public notes describe it as debugger metadata the game
  runs without. Builtin variables use ID -6. A local reference without a
  chain fails explicitly as an unlinked variable.

The [public container notes](https://pcy.ulyssis.be/undertale/unpacking-corrected)
describe `SCPT` as a pointer list of script names and CODE indexes. For
v16 CALL resolution the runner also checks this exact, case-sensitive
resource name. Invalid records and ambiguous matches fail explicitly.
When both the resource mapping and the existing CODE name resolve, they
must agree; a registered builtin name cannot be replaced by an alias.
A record with no code does not make a call executable. No extension module
is loaded or inferred from the absence of a script match.

The VM grows the variable, function and linked reference tables as needed
(up to 32,768 variables, 16,384 functions and 1,048,576 sites). It sorts
sites once at link time and uses binary lookup during dispatch. A synthetic
room fixture exercises startup with larger tables and verifies the same
instance results as the small fixture. The ceilings bound storage, not
available console memory or shipped-game compatibility.

`CALL` pops argument 0 first. The caller therefore pushes the last
argument first, as described in the public
[instruction reference](https://docs.rs/libgm/latest/libgm/gml/instruction/enum.Instruction.html).
An original synthetic subtraction distinguishes this order from its reverse. Event dispatch order inside a
frame is documented (see the scene runner section below) and is covered
by synthetic fixtures only, not by any shipped game.

## Synthetic Create/Step/Draw startup harness (src/common/startup.c)

Our own event-loop contract for testing, not a GameMaker ROOM loader. The
caller supplies the startup room order explicitly in a StartupPlan; the
harness itself reads no GEN8 or ROOM chunks (the scene runner below does,
through the verified GEN8 room-order tail and ROOM pointer table). Each harness room lists its objects
explicitly, and each object maps to three reference-free v16 code entries:
create returns the initial frame counter, step returns the per-frame counter
delta, draw returns a frame status value. Room startup runs every object's
create in plan order; each frame runs every object's step, then every
object's draw, with per-object (per-instance) counters kept by the harness.
tests/gen_fixture.py --startup builds the matching synthetic fixture with
two boot-room objects. The host smoke test places 'alt' first in the plan
to verify that explicit order, rather than CODE table order, picks the
startup room.

## OBJT fixed record prefix (probe only)

tools/probe_datawin.py --object-index reads the documented GMS 1.x OBJT
pointer table (https://tomat.dev/undertale/unpacking-corrected) and returns
numeric fields from the fixed record prefix: sprite index, visible/solid/
persistent flags, depth, parent and texture mask ids. The name reference and
the variable-length physics/event tail are not read; the source notes extra
floats sometimes appear there under unknown conditions. This is metadata
inspection for later object loading, not object instantiation support.

## Aggregate layout checker (tools/check_datawin_layout.py)

A read-only diagnostic for a locally owned data.win. It walks the VARI/FUNC
reference chains under each candidate interpretation of the v15/v16 chain
encoding (anchor at the reference block or at the instruction start; next
offsets in 4-byte blocks or in bytes) and prints aggregate consistency
counts as JSON: sites whose preceding opcode expects a reference, chains
that terminate exactly at the documented occurrence count, per hypothesis.
It exports no names, strings, bytes or content offsets, executes no game
code and never modifies the file.

A fully consistent hypothesis on a file with many occurrences is strong
structural evidence for that chain encoding, because a wrong anchor or unit
scatters sites off alignment and off reference-expecting opcodes. It does
not settle runtime semantics (calling convention, argument counts, instance
types, event dispatch), layouts the file never exercises, or the OBJT
events-array offset, and structurally equivalent hypotheses may tie. Chain
walks are capped so corrupt or cyclic data terminates as inconsistent.

## OBJT events layout implemented by the runner (WAD16)

The reader treats each object record as a 44-byte prefix (name, sprite,
visible, solid, depth, persistent, parent, texture mask, physics flags,
collision shape), a 9-field physics block, then the events section at
offset 80. The events section is a pointer list of exactly 13 inner lists,
one per documented event type; each event is a subtype word plus an
actions pointer list. Each action is read as 14 words. The reader treats
the second word as variable and checks each action's CODE index. The
synthetic tests exercise this model with `tools/check_room_layout.py`.
ROOM instance lists anchor at the room record's offset-48 pointer: a
plain count followed by absolute pointers to 40-byte v16 instance
records (the documented 36-byte layout plus one extra word at offset
36, whose value is not constrained by the reader). Parsed fields:
X/Y at 0/4, ObjectID at 8, InstanceID at 12, CreationCodeID at 16,
scale X/Y at 20/24. tools/check_room_layout.py verifies this model too.

The binary scene runner (src/common/scene.c) binds Create/Step/Draw events
to CODE entries through this OBJT model and dispatches them to placed
instances. Placements are either explicit harness input or read from a
binary ROOM chunk: the startup room follows the GEN8 room-order list (the
NumberCount + Numbers tail, formerly PaddingNumbers), and each room's
GameObjects are the verified pointer table described above. Creation
code running after the Create event is documented GML behavior, verified
here only against synthetic fixtures. Several placements of the same
object are supported: each placement gets a VM instance slot whose self
(InstanceType -1) variables are isolated, and creation code runs in the
placing instance's context. Globals stay shared. Event code returns a
status value by synthetic contract.

Before the first Step, the binary scene runner and startup diagnostic
execute each placed instance's Game Start event (Other type 7, subtype 2)
in the initial GEN8 room, once per run, after the Create and placement
creation code of all instances. The
[GMS manual's event order](https://www.hitscan.org/dadiospice/000_using%20gamemaker/events/index.html)
and the public format corrections' Other subtype list describe those two
pieces. No event is dispatched on an explicit placement-only plan or in a
non-first room. One-off room creation code and Room Start are still outside
this subset.

Within a frame, each object's Step and Draw lists dispatch in the
documented subtype order (public corrections wiki: Step 1 begin, 0
normal, 2 end; Draw 72 begin, 0 normal, 73 end), not in list order.
The scene fixture stores objD's events shuffled against that order with
order-dependent arithmetic, so a list-order dispatch fails the check.

The scene runner also registers three documented draw-API functions as VM
builtins: draw_set_color, draw_rectangle and draw_sprite. Draw events in
the fixture call them through the ordinary call instruction with stack
arguments; the builtins record commands (GML colors carry red in the low
byte), the list is cleared at each frame boundary like a frame buffer,
and the host replays the last frame's list onto the screen. The function
semantics are ours, executed through the real reference/call machinery;
blending modes beyond src-over, views and the wider draw API are not
modeled.

## SPRT/TPAG/TXTR sprite path (documented layout, synthetic only)

Public notes (tomat.dev unpacking-corrected) establish the chain from a
sprite to its pixels: the SPRT record carries name (+0), width/height
(+4/+8), origin (+48/+52), texture count (+56) and an absolute TPAG
pointer list (+60); each TPAG item is eleven u16 fields (X, Y, Width,
Height, RenderX, RenderY, Bounding*, SpritesheetId) indexing a TXTR
sheet; each TXTR entry is an unnamed u32 plus an absolute pointer to PNG
data. src/common/datawin.c reads this path and src/common/png.c decodes
the page (non-interlaced 8-bit RGB/RGBA, all five scanline filters).
Not yet established: multi-entry TPAG padding/alignment, 16-bit or
palette pages, and any of this against a shipped game. The scene
fixture embeds one original 8x8 RGBA PNG; draw_sprite(s, subimg, x, y)
blits it at (x - origin_x, y - origin_y) with the current color as a
multiply tint, verified pixel-exact in Cemu.

## Startup diagnostic (opt-in, local only)

src/common/diag.c walks a supplied archive through the startup pipeline
one stage at a time (open, link, room, placements, create, frames) and
reports the first unsupported operation with a stage name and a
sanitized reason, instead of silently stalling. Script and function
names are game content, so error text passes through a filter that
replaces quoted spans with [name withheld]; lines otherwise carry only
stage names, counts and offsets. The host CLI exposes it as
`gmlrun diagnose <file>`; the Aroma app runs it only when the user has
placed an archive at SD:/wiiu/apps/gmlrunner/diagnostic.win (read whole
into memory; files over 256 MiB are refused before allocation; allocation
and read errors are reported). The limit is not a guarantee of free memory
on a console. The app shows
the same lines, wrapped so the full reason is readable on screen; the
log keeps them whole. The app reads only that file: it writes nothing
to SD or NAND and touches no saves. Nothing is uploaded: the report
stays on the local screen and
log. Verified against synthetic archives: a supported one completes 60
frames, one whose Create calls an unimplemented function stops at the
create stage with the name withheld, and one without a startup room
stops at the room stage.

## Read-only INI subset

The [GameMaker Studio 1.4 INI reference](https://www.hitscan.org/dadiospice/002_reference/file%20handling/ini%20files/index.html)
documents a single open INI file and typed defaults for missing keys. The
runner implements an empty per-run in-memory namespace. It accepts logical
filenames (one path component, at most 128 bytes) without accessing any
filesystem. Each name is therefore absent by design: reads return the
supplied defaults and existence checks return false. `ini_close` returns
an empty string for this empty document. An open while already open and
reads or close without an open document are rejected. No INI files are
loaded, created, modified or persisted. Write, delete and open-from-string
functions remain unsupported.

## Bounded room change

The [legacy manual for room_goto_next](https://www.hitscan.org/dadiospice/002_reference/rooms/room_goto_next.html)
puts the change at the end of the calling event. The runner queues a
successor from the GEN8 room order in a Step or Draw event, finishes
that event (including nested scripts), and changes rooms before any
remaining outgoing-frame event. The destination starts its frame events
on the next runner iteration.

The [legacy event order](https://www.hitscan.org/dadiospice/000_using%20gamemaker/events/index.html)
and [Other event definitions](https://www.hitscan.org/dadiospice/000_using%20gamemaker/events/other%20event.html)
cover Room End on outgoing instances, and destination Create, placement
code, room creation code, and Room Start. Game Start is not repeated.
Room code runs without an implicit instance; this subset rejects attempts
to use implicit instance state there. The runner preserves global scalars
and arrays and drops outgoing instance storage. The original two-room
fixture checks the event order and the storage boundary.

This subset permits one transition, only from a dispatched Step or Draw
event. Reentrant requests, absent successors, persistent rooms or instances,
capped or empty placement lists, inherited destination behavior, and
unsupported lifecycle event layouts stop explicitly. No filesystem access
is added.
