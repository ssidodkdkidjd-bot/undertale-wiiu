#include "gmlvm.h"
#include <stdio.h>
#include <stdlib.h>
#include <math.h>

#define VM_STACK_MAX 4096
#define VM_DEPTH_MAX 64
/* Resource ceilings, not eager allocations. Sizes are bounded on both
   32-bit Wii U and the host; actual console headroom is not assumed. */
#define VM_VARS_MAX (1 << 15)
#define VM_SITES_MAX (1 << 20)
#define VM_FUNCS_MAX (1 << 14)
#define VM_HEAP_INIT (1 << 16)
#define VM_BUDGET 10000000u
#define VM_INSTANCES_MAX 64
#define VM_ARRAY_MAX_ELEMS 131072 /* total stored array elements */

/* variable/function reference site kinds */
#define SITE_VAR 0
#define SITE_FUNC 1

typedef struct {
    char *name;      /* owned copy */
    int is_local;    /* resolved with InstanceType -7 at least once */
    int32_t inst_type; /* VARI InstanceType: -1 self, -5 global, -6 builtin, -7 local */
    VmVal value;     /* globals/self-core storage (no instance context) */
    int assigned;    /* global/core slot or global array element was stored */
} VmVar;

/* One placed instance: isolated storage for self (-1) variables. */
typedef struct {
    int32_t id;      /* instance id from the ROOM record (informational) */
    VmVal *ivars;    /* sparse, parallel to vm->vars */
    int ivars_cap;
} VmInst;

typedef struct {
    uint32_t addr;   /* absolute address of the reference block (block 2) */
    int kind;        /* SITE_VAR / SITE_FUNC */
    int id;          /* var id or function id */
    int aux;         /* nonzero: reference type not supported at runtime */
} VmSite;

typedef struct {
    const char *name; /* borrowed from validated STRG data */
    int32_t code;
} VmScriptAlias;

typedef struct {
    char *name;
    int min_args;
    VmBuiltinFn fn;
    void *ctx;
    int32_t code_index; /* >= 0: script in CODE chunk; -1: native builtin */
} VmFunc;

typedef struct {
    uint32_t code_off, code_len;
    uint32_t entry_off;
    int nlocals_decl;
    VmVal args[16];
    int nargs;
    VmVal *locals;   /* parallel to vm->vars, sparse by var id */
    int locals_cap;
    int self_inst;   /* instance slot running this frame, or -1 */
    uint32_t serial; /* unique per call: owner key for -7 (local) arrays */
} VmFrame;

/* One stored array element. Owner: -2 global, -1 core self, >= 0 instance
   slot, <= -16 a local frame serial. Index is the single int32 the 1.4
   bytecode pushes (2D access arrives already combined). */
typedef struct {
    int32_t owner, var, index;
    int used;
    VmVal val;
} VmArrEnt;

struct Vm {
    DwFile *dw;

    VmVal stack[VM_STACK_MAX];
    int sp;
    int stack_base; /* bottom of the currently executing script frame */

    VmVar *vars;
    int nvars, var_cap;

    VmInst insts[VM_INSTANCES_MAX];
    int ninsts;

    VmSite *sites;
    int nsites, site_cap;

    VmFunc *funcs;
    int nfuncs, func_cap;
    VmScriptAlias *aliases;
    uint32_t alias_count;

    char *heap;      /* produced strings */
    size_t heap_used, heap_cap;

    uint32_t budget;
    char error[160];
    VmFailure failure;
    int linked_done; /* vm_link completed (idempotent) */
    int v16_linked;  /* v16 reference tables linked with the verified model */

    int depth_guard;

    int32_t env[64]; /* pushenv/popenv stack */
    int env_sp;

    VmArrEnt *arr;   /* open-addressing table of array elements */
    uint32_t arr_cap, arr_n;
    uint32_t frame_serial;
    int room_persistence_modified, room_creation_scope;
};

/* ---------------------------------------------------------------- values */

VmVal vm_real(double d) { VmVal v; v.tag = VT_F64; v.f = d; v.i = 0; v.s = 0; return v; }
VmVal vm_int(int64_t i) { VmVal v; v.tag = VT_I32; v.f = 0; v.i = i; v.s = 0; return v; }
static VmVal vm_undef(void) { VmVal v; v.tag = VT_UNDEF; v.f = 0; v.i = 0; v.s = 0; return v; }

/* Standard GameMaker API names, from public Studio 1.4 documentation
   (the community built-in function list and the manual index).
   Only names in this catalog may appear in a diagnostic; the archive's
   own strings are compared against it and never copied out. */
static const char *const vm_public_builtins[] = {
#include "builtin_names.inc"
};

const char *vm_public_builtin(int idx) {
    if (idx < 0 || (size_t)idx >= sizeof vm_public_builtins
                                   / sizeof vm_public_builtins[0])
        return 0;
    return vm_public_builtins[idx];
}

static int vm_public_builtin_index(const char *name) {
    for (size_t i = 0; i < sizeof vm_public_builtins
                          / sizeof vm_public_builtins[0]; i++)
        if (strcmp(vm_public_builtins[i], name) == 0) return (int)i;
    return -1;
}

const char *vm_failure_reason(VmErrorCode code) {
    switch (code) {
    case VM_ERR_VAR_LIMIT: return "variable table limit reached";
    case VM_ERR_VAR_ALLOC: return "variable table allocation failed";
    case VM_ERR_VAR_NAME_ALLOC: return "variable name allocation failed";
    case VM_ERR_FUNC_LIMIT: return "function table limit reached";
    case VM_ERR_FUNC_ALLOC: return "function table allocation failed";
    case VM_ERR_FUNC_NAME_ALLOC: return "function name allocation failed";
    case VM_ERR_SITE_LIMIT: return "reference site limit reached";
    case VM_ERR_SITE_ALLOC: return "reference site allocation failed";
    case VM_ERR_SITE_DUPLICATE: return "duplicate reference site";
    case VM_ERR_CHAIN_RANGE: return "reference chain out of bounds";
    case VM_ERR_CODE_MISSING: return "no supported CODE entries available";
    case VM_ERR_VERSION: return "VM accepts v15 or v16 only";
    case VM_ERR_CHAIN16_RANGE: return "v16 reference chain out of bounds";
    case VM_ERR_CHAIN16_OPCODE: return "v16 reference site opcode mismatch";
    case VM_ERR_CHAIN16_SHORT: return "v16 reference chain ended early";
    case VM_ERR_FUNC_NAME: return "bad v16 FUNC name";
    case VM_ERR_VAR_ENTRY: return "bad VARI entry";
    case VM_ERR_VAR_NAME: return "bad VARI name";
    case VM_ERR_STACK_OVERFLOW: return "stack overflow";
    case VM_ERR_STACK_UNDERFLOW: return "stack underflow";
    case VM_ERR_INSTANCE_ALLOC: return "instance state allocation failed";
    case VM_ERR_UNRESOLVED_FUNCTION: return "unresolved function [name withheld]";
    case VM_ERR_BINOP: return "bad binop";
    case VM_ERR_TRUNCATED_INSN: return "truncated instruction";
    case VM_ERR_SCRIPT_LIMIT: return "script too large";
    case VM_ERR_BOUNDARY_ALLOC: return "could not allocate instruction map";
    case VM_ERR_LINKED_INSN: return "instruction outside the linked v16 subset";
    case VM_ERR_UNLINKED_INSN: return "instruction outside the reference-free v16 subset";
    case VM_ERR_TRUNCATED_OPERAND: return "truncated instruction operand";
    case VM_ERR_UNSUPPORTED_INSN: return "unsupported instruction";
    case VM_ERR_BRANCH_BOUNDARY: return "branch target is not an instruction boundary";
    case VM_ERR_CODE_ENTRY: return "bad code entry";
    case VM_ERR_CALL_DEPTH: return "call depth exceeded";
    case VM_ERR_BUDGET: return "instruction budget exhausted";
    case VM_ERR_UNLINKED_STORE: return "unlinked variable store";
    case VM_ERR_VAR_REFERENCE: return "unsupported variable reference type";
    case VM_ERR_BRANCH_RANGE: return "branch out of range";
    case VM_ERR_UNLINKED_LOAD: return "unlinked variable load";
    case VM_ERR_STRING_INDEX: return "bad string literal index";
    case VM_ERR_PUSH_TYPE: return "unsupported push type";
    case VM_ERR_UNLINKED_CALL: return "unlinked call site";
    case VM_ERR_FUNC_REFERENCE: return "unsupported function reference type";
    case VM_ERR_BREAK: return "break opcode hit";
    case VM_ERR_OPCODE: return "unknown opcode";
    case VM_ERR_CODE_INDEX: return "bad code entry index";
    case VM_ERR_INSTANCE_SLOT: return "bad instance slot";
    case VM_ERR_SCRIPT_NOT_FOUND: return "no such script [name withheld]";
    case VM_ERR_BUILTIN_FAILED: return "builtin call failed";
    case VM_ERR_BRANCH_MAGIC: return "popenv exit magic branch not supported";
    case VM_ERR_ARRAY_LIMIT: return "array element limit reached";
    case VM_ERR_ARRAY_TARGET: return "array instance target not supported";
    case VM_ERR_ARRAY_TYPES: return "array store value type not supported";
    case VM_ERR_ARRAY_INDEX: return "array index out of range";
    case VM_ERR_DUP_EXTRA: return "dup with an extra count not supported";
    case VM_ERR_BUILTIN_BAD_ARGS: return "invalid builtin arguments";
    case VM_ERR_INI_ALREADY_OPEN: return "an INI document is already open";
    case VM_ERR_INI_CLOSED: return "no INI document is open";
    case VM_ERR_INI_NAME: return "INI logical name rejected";
    case VM_ERR_INI_READ_COUNT: return "INI read argument count rejected";
    case VM_ERR_INI_SECTION_TYPE: return "INI section type rejected";
    case VM_ERR_INI_KEY_TYPE: return "INI key type rejected";
    case VM_ERR_INI_DEFAULT_TYPE: return "INI default type rejected";
    case VM_ERR_ROOM_SCOPE: return "room change outside supported event scope";
    case VM_ERR_ROOM_NEXT: return "no unambiguous next room in GEN8 order";
    case VM_ERR_ROOM_CREATION_SELF: return "room creation code cannot use implicit instance state";
    case VM_ERR_SCPT_MALFORMED: return "malformed SCPT resource metadata";
    case VM_ERR_SCPT_AMBIGUOUS: return "ambiguous SCPT script resource";
    case VM_ERR_SCPT_LIMIT: return "SCPT resource table exceeds runner capacity";
    default: return "VM operation failed without a reason code";
    }
}

int vm_get_failure(const Vm *vm, VmFailure *out) {
    *out = vm->failure;
    return out->code != VM_ERR_NONE;
}

static int vm_fail(Vm *vm, VmErrorCode code, uint32_t pc) {
    vm->failure = (VmFailure){ .code = code, .pc = pc, .entry = -1, .opcode = -1, .builtin = -1 };
    snprintf(vm->error, sizeof vm->error, "%s (pc=0x%06x)",
             vm_failure_reason(code), pc);
    return -1;
}

static void vm_clear_error(Vm *vm) {
    vm->error[0] = 0;
    vm->failure = (VmFailure){ .entry = -1, .opcode = -1, .builtin = -1 };
}

static void vm_annotate_entry(Vm *vm, int32_t entry, uint32_t start,
                              uint32_t end) {
    VmFailure *f = &vm->failure;
    if (f->code == VM_ERR_NONE || f->entry >= 0) return;
    f->entry = entry;
    if (f->pc >= start && f->pc < end && end - f->pc >= 4
        && (f->pc - start) % 4u == 0)
        f->opcode = (int16_t)(bk_u32(&vm->dw->file, f->pc) >> 24);
}

const char *vm_string(const Vm *vm, VmVal v) {
    if (v.tag == VT_STR_PTR)
        return dw_str(vm->dw, v.s);
    if (v.tag == VT_STR_ID && v.s < vm->heap_used)
        return vm->heap + v.s;
    return 0;
}

VmVal vm_cstr(Vm *vm, const char *s) {
    size_t n = strlen(s) + 1;
    if (vm->heap_used + n > vm->heap_cap) {
        size_t nc = (vm->heap_cap + n) * 2;
        char *nh = realloc(vm->heap, nc);
        if (!nh) return vm_undef();
        vm->heap = nh;
        vm->heap_cap = nc;
    }
    VmVal v = vm_undef();
    v.tag = VT_STR_ID;
    v.s = (uint32_t)vm->heap_used;
    memcpy(vm->heap + vm->heap_used, s, n);
    vm->heap_used += n;
    return v;
}

double vm_to_real(const Vm *vm, VmVal v) {
    switch (v.tag) {
    case VT_F64: return v.f;
    case VT_I32: case VT_I64: return (double)v.i;
    case VT_STR_PTR: case VT_STR_ID: {
        const char *s = vm_string(vm, v);
        return s ? atof(s) : 0;
    }
    default: return 0;
    }
}

int64_t vm_to_int(const Vm *vm, VmVal v) {
    switch (v.tag) {
    case VT_F64: return (int64_t)v.f;
    case VT_I32: case VT_I64: return v.i;
    case VT_STR_PTR: case VT_STR_ID: {
        const char *s = vm_string(vm, v);
        return s ? atoll(s) : 0;
    }
    default: return 0;
    }
}

static int vm_truth(Vm *vm, VmVal v) { return vm_to_real(vm, v) >= 0.5; }

/* ---------------------------------------------------------------- setup */

Vm *vm_create(DwFile *dw) {
    Vm *vm = calloc(1, sizeof(Vm));
    if (!vm) return 0;
    vm->dw = dw;
    vm->heap_cap = VM_HEAP_INIT;
    vm->heap = malloc(vm->heap_cap);
    if (!vm->heap) { free(vm); return NULL; }
    vm->heap[0] = 0;
    vm->heap_used = 1;
    return vm;
}

void vm_destroy(Vm *vm) {
    if (!vm) return;
    for (int i = 0; i < vm->nvars; i++) free(vm->vars[i].name);
    for (int i = 0; i < vm->ninsts; i++) free(vm->insts[i].ivars);
    for (int i = 0; i < vm->nfuncs; i++) free(vm->funcs[i].name);
    free(vm->vars);
    free(vm->funcs);
    free(vm->aliases);
    free(vm->sites);
    free(vm->heap);
    free(vm->arr);
    free(vm);
}

/* variable_global_exists: true once a global (-5) variable of that name has
   been stored (directly or as an array element). */
int vm_global_exists(const Vm *vm, const char *name) {
    for (int i = 0; i < vm->nvars; i++) {
        const VmVar *v = &vm->vars[i];
        if (v->inst_type == -5 && v->assigned && strcmp(v->name, name) == 0)
            return 1;
    }
    return 0;
}

int vm_get_error(const Vm *vm, char *buf, size_t n) {
    if (!vm->error[0]) return 0;
    snprintf(buf, n, "%s", vm->error);
    return 1;
}

static void *vm_grow_table(void *table, int *capacity, int limit,
                           size_t entry_size) {
    int next = *capacity ? *capacity * 2 : 64;
    if (next > limit) next = limit;
    if (next <= *capacity || (size_t)next > SIZE_MAX / entry_size)
        return NULL;
    void *grown = realloc(table, (size_t)next * entry_size);
    if (grown) *capacity = next;
    return grown;
}

static int vm_intern_var(Vm *vm, const char *name, int is_local,
                         int inst_type) {
    for (int i = 0; i < vm->nvars; i++)
        if (vm->vars[i].inst_type == inst_type
            && strcmp(vm->vars[i].name, name) == 0)
            return i;
    if (vm->nvars == VM_VARS_MAX)
        return vm_fail(vm, VM_ERR_VAR_LIMIT, 0);
    if (vm->nvars == vm->var_cap) {
        VmVar *grown = vm_grow_table(vm->vars, &vm->var_cap, VM_VARS_MAX,
                                    sizeof *vm->vars);
        if (!grown) return vm_fail(vm, VM_ERR_VAR_ALLOC, 0);
        vm->vars = grown;
    }
    VmVar *v = &vm->vars[vm->nvars];
    v->name = strdup(name);
    if (!v->name) return vm_fail(vm, VM_ERR_VAR_NAME_ALLOC, 0);
    v->is_local = is_local;
    v->inst_type = inst_type;
    v->value = vm_undef();
    return vm->nvars++;
}

int vm_instance_add(Vm *vm, int32_t id) {
    if (vm->ninsts >= VM_INSTANCES_MAX) return -1;
    VmInst *in = &vm->insts[vm->ninsts];
    in->id = id;
    in->ivars = NULL;
    in->ivars_cap = 0;
    return vm->ninsts++;
}

static int vm_add_func(Vm *vm, const char *name, int min_args, VmBuiltinFn fn,
                       void *ctx, int32_t code_index) {
    for (int i = 0; i < vm->nfuncs; i++)
        if (strcmp(vm->funcs[i].name, name) == 0) {
            if (fn) { vm->funcs[i].fn = fn; vm->funcs[i].ctx = ctx; }
            if (code_index >= 0) vm->funcs[i].code_index = code_index;
            return i;
        }
    if (vm->nfuncs == VM_FUNCS_MAX)
        return vm_fail(vm, VM_ERR_FUNC_LIMIT, 0);
    if (vm->nfuncs == vm->func_cap) {
        VmFunc *grown = vm_grow_table(vm->funcs, &vm->func_cap, VM_FUNCS_MAX,
                                     sizeof *vm->funcs);
        if (!grown) return vm_fail(vm, VM_ERR_FUNC_ALLOC, 0);
        vm->funcs = grown;
    }
    VmFunc *f = &vm->funcs[vm->nfuncs];
    f->name = strdup(name);
    if (!f->name) return vm_fail(vm, VM_ERR_FUNC_NAME_ALLOC, 0);
    f->min_args = min_args;
    f->fn = fn;
    f->ctx = ctx;
    f->code_index = code_index;
    return vm->nfuncs++;
}

int vm_register_builtin(Vm *vm, const char *name, int min_args,
                        VmBuiltinFn fn, void *ctx) {
    return vm_add_func(vm, name, min_args, fn, ctx, -1) < 0 ? -1 : 0;
}

static int vm_add_site(Vm *vm, uint32_t addr, int kind, int id, int aux) {
    if (vm->nsites == VM_SITES_MAX)
        return vm_fail(vm, VM_ERR_SITE_LIMIT, addr);
    if (vm->nsites == vm->site_cap) {
        VmSite *grown = vm_grow_table(vm->sites, &vm->site_cap, VM_SITES_MAX,
                                     sizeof *vm->sites);
        if (!grown) return vm_fail(vm, VM_ERR_SITE_ALLOC, addr);
        vm->sites = grown;
    }
    VmSite *s = &vm->sites[vm->nsites++];
    s->addr = addr;
    s->kind = kind;
    s->id = id;
    s->aux = aux;
    return 0;
}

static int vm_compare_sites(const void *av, const void *bv) {
    const VmSite *a = av, *b = bv;
    if (a->addr != b->addr) return a->addr < b->addr ? -1 : 1;
    return a->kind - b->kind;
}

/* Public tooling documents that a GML script's CODE entry carries the
   "gml_Script_" prefix while a call's FUNC name may or may not. Try the
   exact name, then the prefixed form, then the unprefixed form. */
#define VM_SCRIPT_PREFIX "gml_Script_"
static int32_t vm_find_code_exact(DwFile *dw, const char *name) {
    for (uint32_t c = 0; c < dw->code_count; c++) {
        DwCodeEntry ce;
        if (dw_code_entry(dw, c, &ce)) break;
        const char *cn = dw_str(dw, ce.name);
        if (cn && strcmp(cn, name) == 0) return (int32_t)c;
    }
    return -1;
}

static int32_t vm_find_script_code(DwFile *dw, const char *name) {
    int32_t c = vm_find_code_exact(dw, name);
    if (c >= 0) return c;
    const size_t pl = sizeof VM_SCRIPT_PREFIX - 1;
    if (strncmp(name, VM_SCRIPT_PREFIX, pl) == 0)
        return name[pl] ? vm_find_code_exact(dw, name + pl) : -1;
    char buf[256];
    if (strlen(name) + pl >= sizeof buf) return -1;
    memcpy(buf, VM_SCRIPT_PREFIX, pl);
    strcpy(buf + pl, name);
    return vm_find_code_exact(dw, buf);
}

static int alias_compare(const void *a, const void *b) {
    const VmScriptAlias *aa = a, *bb = b;
    return strcmp(aa->name, bb->name);
}

static int vm_parse_aliases(Vm *vm) {
    uint32_t count;
    if (dw_scpt_count(vm->dw, &count)) return vm_fail(vm, VM_ERR_SCPT_MALFORMED, 0);
    if (!count) return 0;
    if (count > VM_FUNCS_MAX) return vm_fail(vm, VM_ERR_SCPT_LIMIT, 0);
    VmScriptAlias *all = calloc(count, sizeof *all);
    if (!all) return vm_fail(vm, VM_ERR_FUNC_ALLOC, 0);
    uint32_t n = 0;
    for (uint32_t i = 0; i < count; ++i) {
        const char *name;
        int32_t code;
        if (dw_scpt_def(vm->dw, count, i, &name, &code)) {
            free(all);
            return vm_fail(vm, VM_ERR_SCPT_MALFORMED, 0);
        }
        if (name) all[n++] = (VmScriptAlias){name, code};
    }
    qsort(all, n, sizeof *all, alias_compare);
    for (uint32_t i = 1; i < n; ++i) {
        if (!alias_compare(&all[i - 1], &all[i])) {
            free(all);
            return vm_fail(vm, VM_ERR_SCPT_AMBIGUOUS, 0);
        }
    }
    free(vm->aliases);
    vm->aliases = all;
    vm->alias_count = n;
    return 0;
}

static const VmScriptAlias *vm_find_alias(const Vm *vm, const char *name) {
    if (!vm->alias_count) return NULL;
    const VmScriptAlias key = {name, -1};
    return bsearch(&key, vm->aliases, vm->alias_count, sizeof key, alias_compare);
}

/* The explicit resource mapping and an existing name-based match must
   agree if both have code. Do not treat a missing mapping as executable. */
static int vm_find_v16_call(Vm *vm, const char *name, int32_t *out) {
    int32_t by_name = vm_find_script_code(vm->dw, name);
    const VmScriptAlias *alias = vm_find_alias(vm, name);
    if (alias && alias->code >= 0) {
        if (by_name >= 0 && alias->code != by_name)
            return vm_fail(vm, VM_ERR_SCPT_AMBIGUOUS, 0);
        for (int i = 0; i < vm->nfuncs; ++i)
            if (vm->funcs[i].fn && !strcmp(vm->funcs[i].name, name))
                return vm_fail(vm, VM_ERR_SCPT_AMBIGUOUS, 0);
    }
    *out = alias && alias->code >= 0 ? alias->code : by_name;
    return 0;
}

static int vm_finish_link(Vm *vm) {
    if (vm->nsites > 1) {
        qsort(vm->sites, (size_t)vm->nsites, sizeof *vm->sites, vm_compare_sites);
        for (int i = 1; i < vm->nsites; i++) {
            if (!vm_compare_sites(&vm->sites[i - 1], &vm->sites[i]))
                return vm_fail(vm, VM_ERR_SITE_DUPLICATE, vm->sites[i].addr);
        }
    }
    vm->linked_done = 1;
    return 0;
}

static const VmSite *vm_find_site(const Vm *vm, uint32_t addr, int kind) {
    if (!vm->nsites) return NULL;
    const VmSite key = {addr, kind, 0, 0};
    return bsearch(&key, vm->sites, (size_t)vm->nsites,
                   sizeof *vm->sites, vm_compare_sites);
}

/* Walk one reference chain: first_address points at a reference block
   (block 2 of a push/pop/call instruction). Each block: u8 type + i24 next
   (in blocks). */
static int vm_walk_chain(Vm *vm, uint32_t first, uint32_t occurrences,
                         int kind, int id) {
    uint32_t a = first;
    uint32_t left = occurrences ? occurrences : 0x1000000u;
    while (a && left--) {
        if (!bk_in(&vm->dw->file, a, 4))
            return vm_fail(vm, VM_ERR_CHAIN_RANGE, a);
        if (vm_add_site(vm, a, kind, id, 0))
            return -1;
        int32_t next = bk_i24(&vm->dw->file, a + 1);
        if (!next)
            break;
        a = a + (uint32_t)next * 4u;
    }
    return 0;
}

static int vm_check_code_version(Vm *vm) {
    if (!vm->dw->code_count)
        return vm_fail(vm, VM_ERR_CODE_MISSING, 0);
    if (vm->dw->code_version == 16)
        return 0; /* tables linked by vm_link; per-entry subset enforced */
    if (vm->dw->code_version != 15)
        return vm_fail(vm, VM_ERR_VERSION, 0);
    return 0;
}

/* Walk one v16 reference chain with the verified encoding: FirstAddress
   points at the instruction start; block 2 is [next-occurrence offset as
   signed i24 in BYTES from the current instruction's start][type byte];
   exactly `occurrences` sites are visited and the final next value is
   stale and ignored. Sites are registered at block 2 (a + 4), where exec
   looks them up. */
static int vm_walk_chain16(Vm *vm, uint32_t first, uint32_t occurrences,
                           int kind, int id) {
    const Buf *b = &vm->dw->file;
    uint32_t a = first;
    for (uint32_t step = 0; step < occurrences; step++) {
        if (!bk_in(b, a, 8) || a % 4u)
            return vm_fail(vm, VM_ERR_CHAIN16_RANGE, a);
        uint32_t op = bk_u32(b, a) >> 24;
        int op_ok = (kind == SITE_FUNC)
            ? op == 0xD9
            : (op == 0x45 || (op >= 0xC0 && op <= 0xC3));
        if (!op_ok)
            return vm_fail(vm, VM_ERR_CHAIN16_OPCODE, a);
        uint32_t block2 = bk_u32(b, a + 4);
        uint32_t rtype = block2 >> 24;
        /* aux keeps the raw reference-type byte (bit 8 marks it set) so an
         * unsupported kind can be reported as a number, never as text. */
        int aux = (kind == SITE_FUNC) ? (rtype != 0)
                                      : (rtype != 0xA0 ? (int)(rtype | 0x100u) : 0);
        if (vm_add_site(vm, a + 4, kind, id, aux))
            return -1;
        if (step + 1 == occurrences)
            break; /* the final link is stale: never follow it */
        int32_t next = (int32_t)(block2 & 0xFFFFFFu);
        if (next & 0x800000) next -= 0x1000000;
        if (!next)
            return vm_fail(vm, VM_ERR_CHAIN16_SHORT, a);
        int64_t na = (int64_t)a + next; /* signed: may link backwards */
        if (na < 0 || na >= (int64_t)b->size)
            return vm_fail(vm, VM_ERR_CHAIN16_RANGE, a);
        a = (uint32_t)na;
    }
    return 0;
}

int vm_link(Vm *vm) {
    if (vm->linked_done) return 0;
    if (vm_check_code_version(vm)) return -1;
    DwFile *dw = vm->dw;
    if (dw->code_version == 16) {
        if (vm_parse_aliases(vm)) return -1;
        if (!dw->vari_count && !dw->func_count) {
            vm->linked_done = 1; /* stays on the reference-free subset */
            return 0;
        }
        for (uint32_t i = 0;; i++) {
            DwRefDef rd;
            if (dw_func_def(dw, i, &rd))
                break;
            const char *fname = dw_str(dw, rd.name);
            if (!fname)
                return vm_fail(vm, VM_ERR_FUNC_NAME, i);
            int32_t code_index;
            if (vm_find_v16_call(vm, fname, &code_index)) return -1;
            int id = vm_add_func(vm, fname, 0, 0, 0, code_index);
            if (id < 0)
                return -1;
            if (rd.first_address &&
                vm_walk_chain16(vm, rd.first_address, rd.occurrences,
                                SITE_FUNC, id))
                return -1;
        }
        for (uint32_t i = 0; i < dw->vari_count; i++) {
            DwRefDef rd;
            if (dw_vari_def(dw, i, &rd))
                return vm_fail(vm, VM_ERR_VAR_ENTRY, i);
            const char *vname = dw_str(dw, rd.name);
            if (!vname)
                return vm_fail(vm, VM_ERR_VAR_NAME, i);
            /* Locals (InstanceType -7) chain like other variables and use
               frame-local storage; CodeLocals is debugger metadata. */
            int id = vm_intern_var(vm, vname, rd.instance_type == -7,
                                   rd.instance_type);
            if (id < 0)
                return -1;
            if (rd.first_address &&
                vm_walk_chain16(vm, rd.first_address, rd.occurrences,
                                SITE_VAR, id))
                return -1;
        }
        vm->v16_linked = 1;
        return vm_finish_link(vm);
    }
    /* functions first: script names resolve to CODE entries */
    for (uint32_t i = 0;; i++) {
        DwRefDef rd;
        if (dw_func_def(dw, i, &rd))
            break;
        const char *fname = dw_str(dw, rd.name);
        if (!fname)
            break;
        int32_t code_index = vm_find_script_code(dw, fname);
        int id = vm_add_func(vm, fname, 0, 0, 0, code_index);
        if (id < 0)
            return -1;
        if (vm_walk_chain(vm, rd.first_address, rd.occurrences, SITE_FUNC, id))
            return -1;
    }
    /* variables */
    for (uint32_t i = 0; i < dw->vari_count; i++) {
        DwRefDef rd;
        if (dw_vari_def(dw, i, &rd))
            return vm_fail(vm, VM_ERR_VAR_ENTRY, i);
        const char *vname = dw_str(dw, rd.name);
        if (!vname)
            return vm_fail(vm, VM_ERR_VAR_NAME, i);
        /* local if any use site has InstanceType -7; the chain block carries
           the variable type only, so we check the instruction block (block 1
           sits 4 bytes before the reference block). */
        int is_local = 0;
        int16_t inst_type = 0;
        if (bk_in(&dw->file, rd.first_address, 8)) {
            int16_t inst = bk_i16(&dw->file, rd.first_address - 4 + 1);
            is_local = (inst == -7);
            inst_type = inst;
        }
        int id = vm_intern_var(vm, vname, is_local, inst_type);
        if (id < 0)
            return -1;
        if (vm_walk_chain(vm, rd.first_address, rd.occurrences, SITE_VAR, id))
            return -1;
    }
    return vm_finish_link(vm);
}

/* ---------------------------------------------------------------- stack */

static int vm_push(Vm *vm, VmVal v) {
    if (vm->sp >= VM_STACK_MAX) return vm_fail(vm, VM_ERR_STACK_OVERFLOW, 0);
    vm->stack[vm->sp++] = v;
    return 0;
}
static VmVal vm_pop(Vm *vm, uint32_t pc) {
    if (vm->sp <= vm->stack_base) { vm_fail(vm, VM_ERR_STACK_UNDERFLOW, pc); return vm_undef(); }
    return vm->stack[--vm->sp];
}
static VmVal vm_peek(Vm *vm, uint32_t pc) {
    if (vm->sp <= vm->stack_base) { vm_fail(vm, VM_ERR_STACK_UNDERFLOW, pc); return vm_undef(); }
    return vm->stack[vm->sp - 1];
}

/* ------------------------------------------------------- variable access */

/* ---------------------------------------------------------- array storage */

static uint32_t vm_arr_hash(int32_t owner, int32_t var, int32_t index) {
    uint32_t h = (uint32_t)owner * 73856093u ^ (uint32_t)var * 19349663u
               ^ (uint32_t)index * 83492791u;
    h ^= h >> 15;
    return h;
}

static VmArrEnt *vm_arr_find(Vm *vm, int32_t owner, int32_t var, int32_t index) {
    if (!vm->arr_cap) return NULL;
    uint32_t mask = vm->arr_cap - 1;
    for (uint32_t i = vm_arr_hash(owner, var, index) & mask;; i = (i + 1) & mask) {
        VmArrEnt *e = &vm->arr[i];
        if (!e->used) return NULL;
        if (e->owner == owner && e->var == var && e->index == index) return e;
    }
}

static int vm_arr_grow(Vm *vm) {
    uint32_t ncap = vm->arr_cap ? vm->arr_cap * 2 : 256;
    VmArrEnt *na = calloc(ncap, sizeof *na);
    if (!na) return vm_fail(vm, VM_ERR_ARRAY_LIMIT, 0);
    for (uint32_t i = 0; i < vm->arr_cap; i++) {
        const VmArrEnt *e = &vm->arr[i];
        if (!e->used) continue;
        uint32_t j = vm_arr_hash(e->owner, e->var, e->index) & (ncap - 1);
        while (na[j].used) j = (j + 1) & (ncap - 1);
        na[j] = *e;
    }
    free(vm->arr);
    vm->arr = na;
    vm->arr_cap = ncap;
    return 0;
}

/* Only global array elements survive removal of every room instance.
   Allocate before dropping any state so an allocation failure is explicit. */
int vm_drop_room_instances(Vm *vm) {
    if (vm->depth_guard || vm->sp || vm->env_sp) return -1;
    VmArrEnt *remaining = NULL;
    uint32_t count = 0;
    if (vm->arr_cap) {
        remaining = calloc(vm->arr_cap, sizeof *remaining);
        if (!remaining) return -1;
        for (uint32_t i = 0; i < vm->arr_cap; ++i) {
            VmArrEnt *e = &vm->arr[i];
            if (!e->used || e->owner != -2) continue;
            uint32_t mask = vm->arr_cap - 1;
            uint32_t j = vm_arr_hash(e->owner, e->var, e->index) & mask;
            while (remaining[j].used) j = (j + 1) & mask;
            remaining[j] = *e;
            ++count;
        }
    }
    free(vm->arr);
    vm->arr = remaining;
    vm->arr_n = count;
    for (int i = 0; i < vm->ninsts; ++i) free(vm->insts[i].ivars);
    vm->ninsts = 0;
    return 0;
}

int vm_room_persistence_modified(const Vm *vm) {
    return vm->room_persistence_modified;
}

static int vm_arr_set(Vm *vm, int32_t owner, int32_t var, int32_t index,
                      VmVal val, uint32_t pc) {
    VmArrEnt *e = vm_arr_find(vm, owner, var, index);
    if (e) { e->val = val; return 0; }
    if (vm->arr_n >= VM_ARRAY_MAX_ELEMS) return vm_fail(vm, VM_ERR_ARRAY_LIMIT, pc);
    if ((vm->arr_n + 1) * 10u > vm->arr_cap * 7u && vm_arr_grow(vm)) return -1;
    uint32_t mask = vm->arr_cap - 1;
    uint32_t i = vm_arr_hash(owner, var, index) & mask;
    while (vm->arr[i].used) i = (i + 1) & mask;
    vm->arr[i] = (VmArrEnt){owner, var, index, 1, val};
    vm->arr_n++;
    if (owner == -2 && var >= 0 && var < vm->nvars) vm->vars[var].assigned = 1;
    return 0;
}

/* Map the instance value the bytecode pushes before an array index to a
   storage owner. Only global (-5), self (-1) and local (-7) are modelled;
   anything else is an explicit, numeric stop. */
static int vm_arr_owner(Vm *vm, const VmFrame *fr, int64_t inst, uint32_t pc,
                        int32_t *owner) {
    if (inst == -5) { *owner = -2; return 0; }
    if (inst == -1) {
        if (vm->room_creation_scope) return vm_fail(vm, VM_ERR_ROOM_CREATION_SELF, pc);
        *owner = fr->self_inst >= 0 ? fr->self_inst : -1;
        return 0;
    }
    if (inst == -7) { *owner = -16 - (int32_t)(fr->serial & 0x3FFFFFFF); return 0; }
    vm_fail(vm, VM_ERR_ARRAY_TARGET, pc);
    vm->failure.inst = (int16_t)inst;
    return -1;
}

static VmVal vm_var_get(Vm *vm, VmFrame *fr, int var_id) {
    VmVar *v = &vm->vars[var_id];
    if (vm->room_creation_scope && v->inst_type == -1) {
        vm_fail(vm, VM_ERR_ROOM_CREATION_SELF, 0);
        return vm_undef();
    }
    if (v->is_local && fr) {
        if (var_id < fr->locals_cap && fr->locals[var_id].tag != VT_UNDEF)
            return fr->locals[var_id];
        return vm_undef();
    }
    /* self (-1) variables live in per-instance storage when the running
       frame is bound to an instance; otherwise the core slot is used. */
    if (v->inst_type == -1 && fr && fr->self_inst >= 0) {
        VmInst *in = &vm->insts[fr->self_inst];
        if (var_id < in->ivars_cap && in->ivars[var_id].tag != VT_UNDEF)
            return in->ivars[var_id];
        return vm_undef();
    }
    return v->value;
}

static void vm_var_set(Vm *vm, VmFrame *fr, int var_id, VmVal val) {
    VmVar *v = &vm->vars[var_id];
    if (vm->room_creation_scope && v->inst_type == -1) {
        vm_fail(vm, VM_ERR_ROOM_CREATION_SELF, 0);
        return;
    }
    if (!v->is_local && v->inst_type != -5 &&
        (!strcmp(v->name, "persistent") || !strcmp(v->name, "room_persistent")))
        vm->room_persistence_modified = 1;
    if (v->is_local && fr) {
        if (var_id >= fr->locals_cap) {
            int nc = var_id + 16;
            VmVal *nl = realloc(fr->locals, sizeof(VmVal) * (size_t)nc);
            if (!nl) return;
            for (int i = fr->locals_cap; i < nc; i++) nl[i] = vm_undef();
            fr->locals = nl;
            fr->locals_cap = nc;
        }
        fr->locals[var_id] = val;
        return;
    }
    if (v->inst_type == -1 && fr && fr->self_inst >= 0) {
        VmInst *in = &vm->insts[fr->self_inst];
        if (var_id >= in->ivars_cap) {
            int nc = var_id + 16;
            VmVal *nl = realloc(in->ivars, sizeof(VmVal) * (size_t)nc);
            if (!nl) { vm_fail(vm, VM_ERR_INSTANCE_ALLOC, 0); return; }
            for (int i = in->ivars_cap; i < nc; i++) nl[i] = vm_undef();
            in->ivars = nl;
            in->ivars_cap = nc;
        }
        in->ivars[var_id] = val;
        return;
    }
    v->value = val;
    v->assigned = 1;
}

/* "argument0".."argument15" are builtin variables bound to the call frame. */
static int vm_argument_index(const char *name) {
    if (strncmp(name, "argument", 8) != 0)
        return -1;
    const char *p = name + 8;
    if (!*p) return -1;
    int n = 0;
    while (*p) {
        if (*p < '0' || *p > '9') return -1;
        n = n * 10 + (*p - '0');
        p++;
    }
    return n <= 15 ? n : -1;
}

/* ------------------------------------------------------------ exec */

static int vm_exec(Vm *vm, int32_t code_index, int self_inst,
                   const VmVal *args, int nargs, VmVal *ret);

static int vm_invoke_func(Vm *vm, int func_id, int self_inst,
                          const VmVal *args, int argc, VmVal *ret,
                          uint32_t pc) {
    VmFunc *f = &vm->funcs[func_id];
    if (f->code_index >= 0)
        return vm_exec(vm, f->code_index, self_inst, args, argc, ret);
    if (f->fn) {
        int rc = f->fn(vm, args, argc, ret, f->ctx);
        if (rc && vm->failure.code == VM_ERR_NONE) {
            VmErrorCode code = VM_ERR_BUILTIN_FAILED;
            switch (rc) {
            case VM_BUILTIN_BAD_ARGS: code = VM_ERR_BUILTIN_BAD_ARGS; break;
            case VM_BUILTIN_INI_ALREADY_OPEN: code = VM_ERR_INI_ALREADY_OPEN; break;
            case VM_BUILTIN_INI_CLOSED: code = VM_ERR_INI_CLOSED; break;
            case VM_BUILTIN_INI_NAME: code = VM_ERR_INI_NAME; break;
            case VM_BUILTIN_INI_READ_COUNT: code = VM_ERR_INI_READ_COUNT; break;
            case VM_BUILTIN_INI_SECTION_TYPE: code = VM_ERR_INI_SECTION_TYPE; break;
            case VM_BUILTIN_INI_KEY_TYPE: code = VM_ERR_INI_KEY_TYPE; break;
            case VM_BUILTIN_INI_DEFAULT_TYPE: code = VM_ERR_INI_DEFAULT_TYPE; break;
            case VM_BUILTIN_ROOM_SCOPE: code = VM_ERR_ROOM_SCOPE; break;
            case VM_BUILTIN_ROOM_NEXT: code = VM_ERR_ROOM_NEXT; break;
            }
            vm_fail(vm, code, pc);
            vm->failure.builtin = (int16_t)vm_public_builtin_index(f->name);
            return -1;
        }
        return rc;
    }
    vm_fail(vm, VM_ERR_UNRESOLVED_FUNCTION, pc);
    vm->failure.builtin = (int16_t)vm_public_builtin_index(f->name);
    if (vm->dw->code_version == 16)
        vm->failure.scpt = vm_find_alias(vm, f->name) ? 2 : 1;
    /* Name-free facts only: shape of the call, never its text. */
    vm->failure.name_len = (uint16_t)strlen(f->name);
    vm->failure.argc = (int16_t)argc;
    vm->failure.prefixed = strncmp(f->name, VM_SCRIPT_PREFIX,
                                   sizeof VM_SCRIPT_PREFIX - 1) == 0;
    snprintf(vm->error, sizeof vm->error,
             "unresolved function '%s' (pc=0x%06x)", f->name, pc);
    return -1;
}

/* numeric/string binary op */
static int vm_binop(Vm *vm, uint32_t op, uint32_t types, uint32_t pc) {
    (void)types;
    VmVal b = vm_pop(vm, pc), a = vm_pop(vm, pc);
    if (vm->error[0]) return -1;

    if (op == 0x0C && (a.tag == VT_STR_PTR || a.tag == VT_STR_ID ||
                       b.tag == VT_STR_PTR || b.tag == VT_STR_ID)) {
        /* add with a string operand is concatenation */
        char abuf[64], bbuf[64];
        const char *as = vm_string(vm, a);
        const char *bs = vm_string(vm, b);
        if (!as) { snprintf(abuf, sizeof abuf, "%g", vm_to_real(vm, a)); as = abuf; }
        if (!bs) { snprintf(bbuf, sizeof bbuf, "%g", vm_to_real(vm, b)); bs = bbuf; }
        char *cat = malloc(strlen(as) + strlen(bs) + 1);
        strcpy(cat, as);
        strcat(cat, bs);
        VmVal r = vm_cstr(vm, cat);
        free(cat);
        return vm_push(vm, r);
    }

    switch (op) {
    case 0x08: case 0x09: case 0x0C: case 0x0D: {
        double x = vm_to_real(vm, a), y = vm_to_real(vm, b), r = 0;
        if (op == 0x08) r = x * y;
        else if (op == 0x09) r = x / y;
        else if (op == 0x0C) r = x + y;
        else r = x - y;
        return vm_push(vm, vm_real(r));
    }
    case 0x0A: { /* rem: C-style remainder, sign of dividend */
        double x = vm_to_real(vm, a), y = vm_to_real(vm, b);
        return vm_push(vm, vm_real(fmod(x, y)));
    }
    case 0x0B: { /* mod: GML modulo, sign of divisor */
        double x = vm_to_real(vm, a), y = vm_to_real(vm, b);
        double r = fmod(x, y);
        if (r != 0 && ((r < 0) != (y < 0))) r += y;
        return vm_push(vm, vm_real(r));
    }
    case 0x0E: case 0x0F: case 0x10: case 0x13: case 0x14: {
        int64_t x = vm_to_int(vm, a), y = vm_to_int(vm, b), r = 0;
        if (op == 0x0E) r = x & y;
        else if (op == 0x0F) r = x | y;
        else if (op == 0x10) r = x ^ y;
        else if (op == 0x13) r = x << (y & 63);
        else r = x >> (y & 63);
        return vm_push(vm, vm_int(r));
    }
    default:
        return vm_fail(vm, VM_ERR_BINOP, pc);
    }
}

static int vm_cmp(Vm *vm, uint32_t block, uint32_t pc) {
    int cmp_type = (int)((block >> 8) & 0xFF);
    VmVal b = vm_pop(vm, pc), a = vm_pop(vm, pc);
    if (vm->error[0]) return -1;
    int r = 0;
    const char *as = vm_string(vm, a);
    const char *bs = vm_string(vm, b);
    if (as && bs) {
        int c = strcmp(as, bs);
        r = (cmp_type == 1) ? c < 0 : (cmp_type == 2) ? c <= 0
            : (cmp_type == 3) ? c == 0 : (cmp_type == 4) ? c != 0
            : (cmp_type == 5) ? c >= 0 : c > 0;
    } else {
        double x = vm_to_real(vm, a), y = vm_to_real(vm, b);
        r = (cmp_type == 1) ? x < y : (cmp_type == 2) ? x <= y
            : (cmp_type == 3) ? x == y : (cmp_type == 4) ? x != y
            : (cmp_type == 5) ? x >= y : x > y;
    }
    return vm_push(vm, vm_int(r));
}

/* Instruction widths for the v15 subset this VM executes. */
static uint32_t vm_insn_size(uint32_t word) {
    switch (word >> 24) {
    case 0x45: case 0xC1: case 0xC2: case 0xC3: case 0xD9:
        return 8;
    case 0xC0:
        switch ((word >> 16) & 0xFF) {
        case 0: case 3: return 12;
        case 1: case 2: case 4: case 5: case 6: return 8;
        case 15: return 4;
        default: return 0;
        }
    case 0x07: case 0x08: case 0x09: case 0x0A: case 0x0B: case 0x0C:
    case 0x0D: case 0x0E: case 0x0F: case 0x10: case 0x11: case 0x12:
    case 0x13: case 0x14: case 0x15: case 0x84: case 0x86: case 0x9C:
    case 0x9D: case 0x9E: case 0xB6: case 0xB7: case 0xB8: case 0xBA:
    case 0xBB: case 0xFF:
        return 4;
    default: return 0;
    }
}

/* The public format corrections document the branch displacement as a
   signed 23-bit word count: bit 23 is a flag (the popenv with-loop exit
   marker), not the sign bit. Negative displacements keep bits 23 and 22
   set, so Int24 and Int23 two's-complement agree for them; the readings
   differ exactly when exactly one of bits 22/23 is set, which is the
   corrected case. */
static int64_t vm_branch_target(uint32_t word, uint32_t pc) {
    const uint32_t raw = word & 0x7FFFFFu;
    const int32_t delta = (int32_t)raw - ((raw & 0x400000u) ? 0x800000 : 0);
    return (int64_t)pc + (int64_t)delta * 4;
}

/* The documented popenv exit magic carries no branch target. */
static int vm_branch_is_magic(uint32_t word) {
    return (word & 0xFFFFFFu) == 0xF00000u;
}

/* Reference-free v16 subset, without VM references or game APIs. These are
   the documented core instructions (docs/format.md) that carry no reference
   block; the public bytecode-difference notes list no v16 change to them.
   Reference instructions (pop, pushloc/pushglb/pushvar, call), pushenv and
   break stay rejected. */
static int vm_v16_subset(uint32_t word) {
    switch (word >> 24) {
    case 0x84: case 0x86: /* push.i16 and dup */
    case 0x9C: case 0x9D: case 0x9E: /* return, exit, popz */
    case 0xB6: case 0xB7: case 0xB8: /* branches */
    case 0x07: case 0x08: case 0x09: case 0x0A: case 0x0B: case 0x0C:
    case 0x0D: case 0x0E: case 0x0F: case 0x10: case 0x11: case 0x12:
    case 0x13: case 0x14: case 0x15: /* conversions, arithmetic, compare */
        return 1;
    case 0xC0: /* push constant; a Variable operand would be a reference */
        return ((word >> 16) & 0xFF) != 5;
    default:
        return 0;
    }
}

/* Instructions allowed for v16 once its reference tables are linked:
   the reference-free subset plus the reference-carrying instructions
   (pop, push variable, call, push local). */
static int vm_v16_linked_subset(uint32_t word) {
    switch (word >> 24) {
    case 0x45: case 0xC1: case 0xC2: case 0xC3: case 0xD9:
        return 1;
    case 0xC0:
        return 1; /* a Variable operand resolves through a linked site */
    default:
        return vm_v16_subset(word);
    }
}

static int vm_validate_code(Vm *vm, const DwCodeEntry *ce) {
    const Buf *b = &vm->dw->file;
    const uint32_t start = ce->code_offset;
    const uint32_t end = start + ce->length;
    if (ce->length % 4u) return vm_fail(vm, VM_ERR_TRUNCATED_INSN, end);
    if (ce->length > 1024u * 1024u) return vm_fail(vm, VM_ERR_SCRIPT_LIMIT, start);
    uint8_t *boundary = calloc(ce->length / 4u + 1u, 1);
    if (!boundary) return vm_fail(vm, VM_ERR_BOUNDARY_ALLOC, start);
    int rc = 0;
    for (uint32_t pc = start; pc < end;) {
        const uint32_t word = bk_u32(b, pc);
        if (vm->dw->code_version == 16) {
            int ok = vm->v16_linked
                ? vm_v16_linked_subset(word) : vm_v16_subset(word);
            if (!ok) {
                rc = vm_fail(vm, vm->v16_linked
                    ? VM_ERR_LINKED_INSN : VM_ERR_UNLINKED_INSN, pc);
                goto done;
            }
        }
        const uint32_t width = vm_insn_size(word);
        if (!width || width > end - pc) {
            rc = vm_fail(vm, width ? VM_ERR_TRUNCATED_OPERAND : VM_ERR_UNSUPPORTED_INSN, pc);
            goto done;
        }
        boundary[(pc - start) / 4u] = 1;
        pc += width;
    }
    boundary[ce->length / 4u] = 1; /* branch to exact end means exit */
    for (uint32_t pc = start; pc < end;) {
        uint32_t word = bk_u32(b, pc);
        uint32_t op = word >> 24;
        if ((op == 0xB6 || op == 0xB7 || op == 0xB8)
            && !vm_branch_is_magic(word)) {
            const int64_t target = vm_branch_target(word, pc);
            if (target < start || target > end || !boundary[(target - start) / 4u]) {
                rc = vm_fail(vm, VM_ERR_BRANCH_BOUNDARY, pc);
                goto done;
            }
        }
        pc += vm_insn_size(word);
    }
done:
    free(boundary);
    return rc;
}

static int vm_exec(Vm *vm, int32_t code_index, int self_inst,
                   const VmVal *args, int nargs, VmVal *ret) {
    DwCodeEntry ce;
    if (dw_code_entry(vm->dw, (uint32_t)code_index, &ce))
        return vm_fail(vm, VM_ERR_CODE_ENTRY, 0);
    if (vm->depth_guard >= VM_DEPTH_MAX)
        return vm_fail(vm, VM_ERR_CALL_DEPTH, 0);
    if (vm_validate_code(vm, &ce)) {
        vm_annotate_entry(vm, code_index, ce.code_offset, ce.code_offset + ce.length);
        return -1;
    }

    VmFrame fr;
    memset(&fr, 0, sizeof fr);
    fr.code_off = ce.code_offset;
    fr.code_len = ce.length;
    fr.entry_off = ce.entry_offset;
    fr.nlocals_decl = ce.locals_count;
    fr.self_inst = self_inst;
    fr.serial = ++vm->frame_serial;
    fr.nargs = nargs > 16 ? 16 : nargs;
    for (int i = 0; i < fr.nargs; i++) fr.args[i] = args[i];

    const Buf *b = &vm->dw->file;
    uint32_t pc = ce.code_offset;
    uint32_t end = ce.code_offset + ce.length;
    int rc = -1;
    const int caller_base = vm->stack_base;
    const int frame_base = vm->sp;
    vm->stack_base = frame_base;
    vm->depth_guard++;

    while (pc < end) {
        if (!vm->budget--) {
            vm_fail(vm, VM_ERR_BUDGET, pc);
            goto out;
        }
        uint32_t block = bk_u32(b, pc);
        uint32_t op = block >> 24;
        uint32_t types = (block >> 16) & 0xFF;
        const uint32_t adv = vm_insn_size(block);

        switch (op) {
        case 0x07: { /* conv */
            VmVal v = vm_pop(vm, pc);
            int to = (int)(types >> 4);
            VmVal r = v;
            if (to == 0) { r = vm_real(vm_to_real(vm, v)); }
            else if (to == 1) { r = vm_real((float)vm_to_real(vm, v)); }
            else if (to == 2 || to == 4) { r = vm_int((int32_t)vm_to_int(vm, v)); r.tag = VT_I32; }
            else if (to == 3) { r = vm_int(vm_to_int(vm, v)); r.tag = VT_I64; }
            else if (to == 6) {
                if (!vm_string(vm, v)) {
                    char nb[64];
                    snprintf(nb, sizeof nb, "%g", vm_to_real(vm, v));
                    r = vm_cstr(vm, nb);
                }
            }
            if (vm_push(vm, r)) goto out;
            break;
        }
        case 0x08: case 0x09: case 0x0A: case 0x0B: case 0x0C: case 0x0D:
        case 0x0E: case 0x0F: case 0x10: case 0x13: case 0x14:
            if (vm_binop(vm, op, types, pc)) goto out;
            break;
        case 0x11: { /* neg */
            VmVal v = vm_pop(vm, pc);
            if (vm_push(vm, vm_int(-vm_to_int(vm, v)))) goto out;
            break;
        }
        case 0x12: { /* not */
            VmVal v = vm_pop(vm, pc);
            if (vm_push(vm, vm_int(~vm_to_int(vm, v)))) goto out;
            break;
        }
        case 0x15:
            if (vm_cmp(vm, block, pc)) goto out;
            break;
        case 0x45: { /* pop: block1 [inst i16, types, op], block2 reference */
            uint32_t ref = pc + 4;
            const VmSite *s = vm_find_site(vm, ref, SITE_VAR);
            if (s && s->aux == 0x100) { /* reference type 0x00: array element */
                /* Public corrections: with Type1 Int32 the value is on top;
                   with Variable it sits below the index and instance. */
                int t1 = (int)(types & 0xF);
                if (t1 != 2 && t1 != 5) { vm_fail(vm, VM_ERR_ARRAY_TYPES, pc); goto out; }
                VmVal val = vm_undef();
                if (t1 == 2) val = vm_pop(vm, pc);
                VmVal vidx = vm_pop(vm, pc);
                VmVal vinst = vm_pop(vm, pc);
                if (t1 == 5) val = vm_pop(vm, pc);
                if (vm->error[0]) goto out;
                int64_t idx = vm_to_int(vm, vidx);
                if (idx < 0 || idx > INT32_MAX) { vm_fail(vm, VM_ERR_ARRAY_INDEX, pc); goto out; }
                int32_t owner;
                if (vm_arr_owner(vm, &fr, vm_to_int(vm, vinst), pc, &owner)) goto out;
                if (vm_arr_set(vm, owner, s->id, (int32_t)idx, val, pc)) goto out;
                break;
            }
            int16_t inst = (int16_t)(block & 0xFFFF);
            VmVal v = vm_pop(vm, pc);
            if (vm->error[0]) goto out;
            if (!s) { vm_fail(vm, VM_ERR_UNLINKED_STORE, pc); goto out; }
            if (s->aux) {
                vm_fail(vm, VM_ERR_VAR_REFERENCE, pc);
                vm->failure.reftype = (uint8_t)(s->aux & 0xFF);
                vm->failure.inst = inst;
                goto out;
            }
            if (inst == -3 || inst == -2) {
                /* other/all assignment: outside the core model */
            }
            vm_var_set(vm, &fr, s->id, v);
            break;
        }
        case 0x86: { /* dup */
            /* The public corrections say the word's extra field counts the
               items copied. Only the single-item form is modelled. */
            if (block & 0xFFFFu) { vm_fail(vm, VM_ERR_DUP_EXTRA, pc); goto out; }
            VmVal v = vm_peek(vm, pc);
            if (vm->error[0]) goto out;
            if (vm_push(vm, v)) goto out;
            break;
        }
        case 0x9C: { /* ret */
            *ret = vm_pop(vm, pc);
            if (vm->error[0]) goto out;
            rc = 0;
            goto out;
        }
        case 0x9D: /* exit */
            *ret = vm_undef();
            rc = 0;
            goto out;
        case 0x9E: /* popz */
            vm_pop(vm, pc);
            if (vm->error[0]) goto out;
            break;
        case 0xB6: { /* b */
            if (vm_branch_is_magic(block)) {
                vm_fail(vm, VM_ERR_BRANCH_MAGIC, pc);
                goto out;
            }
            pc = (uint32_t)vm_branch_target(block, pc);
            if (pc < ce.code_offset || pc > end) {
                vm_fail(vm, VM_ERR_BRANCH_RANGE, pc);
                goto out;
            }
            continue;
        }
        case 0xB7: case 0xB8: { /* bt / bf */
            VmVal v = vm_pop(vm, pc);
            if (vm->error[0]) goto out;
            int t = vm_truth(vm, v);
            if ((op == 0xB7 && t) || (op == 0xB8 && !t)) {
                if (vm_branch_is_magic(block)) {
                    vm_fail(vm, VM_ERR_BRANCH_MAGIC, pc);
                    goto out;
                }
                pc = (uint32_t)vm_branch_target(block, pc);
                if (pc < ce.code_offset || pc > end) {
                    vm_fail(vm, VM_ERR_BRANCH_RANGE, pc);
                    goto out;
                }
                continue;
            }
            break;
        }
        case 0xBA: { /* pushenv: pop instance id onto env stack */
            VmVal v = vm_pop(vm, pc);
            if (vm->env_sp < 64)
                vm->env[vm->env_sp++] = (int32_t)vm_to_int(vm, v);
            break;
        }
        case 0xBB: /* popenv */
            if (vm->env_sp > 0) vm->env_sp--;
            break;
        case 0x84: { /* pushi16 */
            int16_t val = (int16_t)(block & 0xFFFF);
            VmVal v = vm_int(val);
            v.tag = VT_I32;
            if (vm_push(vm, v)) goto out;
            break;
        }
        case 0xC0: case 0xC1: case 0xC2: case 0xC3: { /* push family */
            int dtype = (int)types;
            if (op == 0x84) break;
            if (dtype == 5 || op != 0xC0) {
                /* variable reference: inst i16 in block1, ref in block2 */
                uint32_t ref = pc + 4;
                const VmSite *s = vm_find_site(vm, ref, SITE_VAR);
                if (!s) { vm_fail(vm, VM_ERR_UNLINKED_LOAD, pc); goto out; }
                if (s->aux == 0x100) { /* array element: index, then instance */
                    VmVal vidx = vm_pop(vm, pc);
                    VmVal vinst = vm_pop(vm, pc);
                    if (vm->error[0]) goto out;
                    int64_t idx = vm_to_int(vm, vidx);
                    if (idx < 0 || idx > INT32_MAX) { vm_fail(vm, VM_ERR_ARRAY_INDEX, pc); goto out; }
                    int32_t owner;
                    if (vm_arr_owner(vm, &fr, vm_to_int(vm, vinst), pc, &owner)) goto out;
                    const VmArrEnt *e = vm_arr_find(vm, owner, s->id, (int32_t)idx);
                    if (vm_push(vm, e ? e->val : vm_undef())) goto out;
                    break;
                }
                if (s->aux) {
                    vm_fail(vm, VM_ERR_VAR_REFERENCE, pc);
                    vm->failure.reftype = (uint8_t)(s->aux & 0xFF);
                    vm->failure.inst = (int16_t)(block & 0xFFFF);
                    goto out;
                }
                const char *vname = vm->vars[s->id].name;
                int argi = vm_argument_index(vname);
                VmVal v;
                if (argi >= 0)
                    v = argi < fr.nargs ? fr.args[argi] : vm_undef();
                else
                    v = vm_var_get(vm, &fr, s->id);
                if (vm_push(vm, v)) goto out;
            } else if (dtype == 2 || dtype == 4) { /* i32 / bool */
                VmVal v = vm_int(bk_i32(b, pc + 4));
                if (vm_push(vm, v)) goto out;
            } else if (dtype == 0) { /* double */
                if (vm_push(vm, vm_real(bk_f64(b, pc + 4)))) goto out;
            } else if (dtype == 3) { /* int64 */
                VmVal v = vm_int((int64_t)bk_u64(b, pc + 4));
                v.tag = VT_I64;
                if (vm_push(vm, v)) goto out;
            } else if (dtype == 1) { /* float */
                uint32_t u = bk_u32(b, pc + 4);
                float fv;
                memcpy(&fv, &u, 4);
                if (vm_push(vm, vm_real(fv))) goto out;
            } else if (dtype == 6) { /* string */
                VmVal v = vm_undef();
                v.tag = VT_STR_PTR;
                v.s = end - pc >= 8u ? dw_str_index(vm->dw, bk_u32(b, pc + 4)) : 0;
                if (!v.s) {
                    vm_fail(vm, VM_ERR_STRING_INDEX, pc);
                    goto out;
                }
                if (vm_push(vm, v)) goto out;
            } else if (dtype == 15) { /* int16 constant via pushcst */
                VmVal v = vm_int((int16_t)(block & 0xFFFF));
                if (vm_push(vm, v)) goto out;
            } else {
                vm_fail(vm, VM_ERR_PUSH_TYPE, pc);
                goto out;
            }
            break;
        }
        case 0xD9: { /* call */
            int argc = (int)(block & 0xFFFF);
            uint32_t ref = pc + 4;
            const VmSite *s = vm_find_site(vm, ref, SITE_FUNC);
            if (!s) { vm_fail(vm, VM_ERR_UNLINKED_CALL, pc); goto out; }
            if (s->aux) { vm_fail(vm, VM_ERR_FUNC_REFERENCE, pc); goto out; }
            VmVal fargs[16];
            int n = argc > 16 ? 16 : argc;
            /* CALL pops argument 0 first: bytecode pushes the last first. */
            for (int i = 0; i < n; i++)
                fargs[i] = vm_pop(vm, pc);
            if (vm->error[0]) goto out;
            /* script call: args and the caller's instance context */
            VmVal rv = vm_undef();
            int crc = vm_invoke_func(vm, s->id, fr.self_inst, fargs, n, &rv, pc);
            if (crc) goto out;
            if (vm_push(vm, rv)) goto out;
            break;
        }
        case 0xFF: { /* break / guard */
            vm_fail(vm, VM_ERR_BREAK, pc);
            goto out;
        }
        default:
            vm_fail(vm, VM_ERR_OPCODE, pc);
            goto out;
        }
        if (vm->error[0]) goto out;
        pc += adv;
    }
    /* fell off the end: implicit exit */
    *ret = vm_undef();
    rc = 0;
out:
    if (rc) vm_annotate_entry(vm, code_index, ce.code_offset, end);
    vm->sp = frame_base;
    vm->stack_base = caller_base;
    free(fr.locals);
    vm->depth_guard--;
    return rc;
}

int vm_call_code_self(Vm *vm, int32_t code_index, int self_inst,
                      const VmVal *args, int argc, VmVal *ret) {
    vm_clear_error(vm);
    if (vm_check_code_version(vm)) return -1;
    if (!vm->linked_done && vm_link(vm)) return -1;
    if (code_index < 0 || code_index >= (int32_t)vm->dw->code_count)
        return vm_fail(vm, VM_ERR_CODE_INDEX, 0);
    if (self_inst < -1 || self_inst >= vm->ninsts)
        return vm_fail(vm, VM_ERR_INSTANCE_SLOT, 0);
    vm->budget = VM_BUDGET;
    return vm_exec(vm, code_index, self_inst, args, argc, ret);
}

int vm_call_code(Vm *vm, int32_t code_index, const VmVal *args, int argc,
                 VmVal *ret) {
    return vm_call_code_self(vm, code_index, -1, args, argc, ret);
}

int vm_call_room_code(Vm *vm, int32_t code_index, VmVal *ret) {
    vm->room_creation_scope = 1;
    int rc = vm_call_code(vm, code_index, NULL, 0, ret);
    vm->room_creation_scope = 0;
    return rc;
}

int vm_call_script(Vm *vm, const char *name, const VmVal *args, int argc,
                   VmVal *ret) {
    vm_clear_error(vm);
    if (vm_check_code_version(vm)) return -1;
    if (!vm->linked_done && vm_link(vm)) return -1;
    int fid = -1;
    for (int i = 0; i < vm->nfuncs; i++)
        if (strcmp(vm->funcs[i].name, name) == 0) { fid = i; break; }
    if (fid < 0 && vm->dw->code_version == 16 && vm_find_alias(vm, name)) {
        int32_t code;
        if (vm_find_v16_call(vm, name, &code)) return -1;
        if (code >= 0) fid = vm_add_func(vm, name, 0, 0, 0, code);
    }
    if (fid < 0) {
        /* also allow calling a code entry directly by name */
        for (uint32_t c = 0; c < vm->dw->code_count; c++) {
            DwCodeEntry ce;
            if (dw_code_entry(vm->dw, c, &ce)) break;
            const char *cn = dw_str(vm->dw, ce.name);
            if (cn && strcmp(cn, name) == 0) {
                fid = vm_add_func(vm, name, 0, 0, 0, (int32_t)c);
                break;
            }
        }
    }
    if (fid < 0) {
        if (vm->failure.code != VM_ERR_NONE) return -1;
        vm_fail(vm, VM_ERR_SCRIPT_NOT_FOUND, 0);
        snprintf(vm->error, sizeof vm->error, "no such script '%s'", name);
        return -1;
    }
    vm->budget = VM_BUDGET;
    return vm_invoke_func(vm, fid, -1, args, argc, ret, 0);
}
