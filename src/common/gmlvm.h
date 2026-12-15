/* GML bytecode interpreter core (bytecode 15), from docs/format.md.
   Stack-based VM: arithmetic, comparisons, branches, variable get/set,
   script calls, and load-time reference-chain resolution (VARI/FUNC). */
#ifndef GMLVM_H
#define GMLVM_H

#include "datawin.h"

typedef enum {
    VT_UNDEF = 0,
    VT_F64,
    VT_I32,
    VT_I64,
    VT_STR_PTR, /* s = absolute offset of chars in the data file */
    VT_STR_ID   /* s = index into the VM's produced-string heap */
} VmTag;

typedef struct {
    VmTag tag;
    double f;
    int64_t i;
    uint32_t s;
} VmVal;

typedef struct Vm Vm;

/* Builtins return zero, -1 for an unspecified failure, or one of these
   fixed failures. Return values never encode argument content. */
enum {
    VM_BUILTIN_BAD_ARGS = -2,
    VM_BUILTIN_INI_ALREADY_OPEN = -3,
    VM_BUILTIN_INI_CLOSED = -4,
    VM_BUILTIN_INI_NAME = -5,
    VM_BUILTIN_INI_READ_COUNT = -6,
    VM_BUILTIN_INI_SECTION_TYPE = -7,
    VM_BUILTIN_INI_KEY_TYPE = -8,
    VM_BUILTIN_INI_DEFAULT_TYPE = -9,
    VM_BUILTIN_ROOM_SCOPE = -10,
    VM_BUILTIN_ROOM_NEXT = -11,
};

typedef int (*VmBuiltinFn)(Vm *vm, const VmVal *args, int argc, VmVal *ret,
                           void *ctx);

Vm *vm_create(DwFile *dw);
void vm_destroy(Vm *vm);

/* Walk VARI/FUNC occurrence chains and resolve every reference site. */
int vm_link(Vm *vm);

int vm_register_builtin(Vm *vm, const char *name, int min_args,
                        VmBuiltinFn fn, void *ctx);

/* Call a script/function code entry by name. */
int vm_call_script(Vm *vm, const char *name, const VmVal *args, int argc,
                   VmVal *ret);

/* Call a code entry by its CODE index (e.g. an OBJT event binding). */
int vm_call_code(Vm *vm, int32_t code_index, const VmVal *args, int argc,
                 VmVal *ret);

/* Register a placed instance (isolated self-variable storage) and bind
   calls to it. self_inst -1 runs without an instance context. */
int vm_instance_add(Vm *vm, int32_t id);
int vm_call_room_code(Vm *vm, int32_t code_index, VmVal *ret);
int vm_drop_room_instances(Vm *vm);
int vm_room_persistence_modified(const Vm *vm);
int vm_call_code_self(Vm *vm, int32_t code_index, int self_inst,
                      const VmVal *args, int argc, VmVal *ret);

/* Introspection for tests/tools. */
const char *vm_string(const Vm *vm, VmVal v); /* borrows; NULL if not string */
double vm_to_real(const Vm *vm, VmVal v);
int64_t vm_to_int(const Vm *vm, VmVal v);
VmVal vm_real(double d);
VmVal vm_int(int64_t i);
VmVal vm_cstr(Vm *vm, const char *s); /* heap copy */
int vm_get_error(const Vm *vm, char *buf, size_t n);
int vm_global_exists(const Vm *vm, const char *name);

/* Diagnostic codes carry no archive-supplied text. Keep existing numbers
   stable; append new codes instead of reusing them. */
typedef enum {
    VM_ERR_NONE = 0,
    VM_ERR_VAR_LIMIT = 1,
    VM_ERR_VAR_ALLOC = 2,
    VM_ERR_VAR_NAME_ALLOC = 3,
    VM_ERR_FUNC_LIMIT = 4,
    VM_ERR_FUNC_ALLOC = 5,
    VM_ERR_FUNC_NAME_ALLOC = 6,
    VM_ERR_SITE_LIMIT = 7,
    VM_ERR_SITE_ALLOC = 8,
    VM_ERR_SITE_DUPLICATE = 9,
    VM_ERR_CHAIN_RANGE = 10,
    VM_ERR_CODE_MISSING = 11,
    VM_ERR_VERSION = 12,
    VM_ERR_CHAIN16_RANGE = 13,
    VM_ERR_CHAIN16_OPCODE = 14,
    VM_ERR_CHAIN16_SHORT = 15,
    VM_ERR_FUNC_NAME = 16,
    VM_ERR_VAR_ENTRY = 17,
    VM_ERR_VAR_NAME = 18,
    VM_ERR_STACK_OVERFLOW = 19,
    VM_ERR_STACK_UNDERFLOW = 20,
    VM_ERR_INSTANCE_ALLOC = 21,
    VM_ERR_UNRESOLVED_FUNCTION = 22,
    VM_ERR_BINOP = 23,
    VM_ERR_TRUNCATED_INSN = 24,
    VM_ERR_SCRIPT_LIMIT = 25,
    VM_ERR_BOUNDARY_ALLOC = 26,
    VM_ERR_LINKED_INSN = 27,
    VM_ERR_UNLINKED_INSN = 28,
    VM_ERR_TRUNCATED_OPERAND = 29,
    VM_ERR_UNSUPPORTED_INSN = 30,
    VM_ERR_BRANCH_BOUNDARY = 31,
    VM_ERR_CODE_ENTRY = 32,
    VM_ERR_CALL_DEPTH = 33,
    VM_ERR_BUDGET = 34,
    VM_ERR_UNLINKED_STORE = 35,
    VM_ERR_VAR_REFERENCE = 36,
    VM_ERR_BRANCH_RANGE = 37,
    VM_ERR_UNLINKED_LOAD = 38,
    VM_ERR_STRING_INDEX = 39,
    VM_ERR_PUSH_TYPE = 40,
    VM_ERR_UNLINKED_CALL = 41,
    VM_ERR_FUNC_REFERENCE = 42,
    VM_ERR_BREAK = 43,
    VM_ERR_OPCODE = 44,
    VM_ERR_CODE_INDEX = 45,
    VM_ERR_INSTANCE_SLOT = 46,
    VM_ERR_SCRIPT_NOT_FOUND = 47,
    VM_ERR_BUILTIN_FAILED = 48,
    VM_ERR_BRANCH_MAGIC = 49,
    VM_ERR_ARRAY_LIMIT = 50,
    VM_ERR_ARRAY_TARGET = 51,
    VM_ERR_ARRAY_TYPES = 52,
    VM_ERR_ARRAY_INDEX = 53,
    VM_ERR_DUP_EXTRA = 54,
    VM_ERR_BUILTIN_BAD_ARGS = 55,
    VM_ERR_INI_ALREADY_OPEN = 56,
    VM_ERR_INI_CLOSED = 57,
    VM_ERR_INI_NAME = 58,
    VM_ERR_INI_READ_COUNT = 59,
    VM_ERR_INI_SECTION_TYPE = 60,
    VM_ERR_INI_KEY_TYPE = 61,
    VM_ERR_INI_DEFAULT_TYPE = 62,
    VM_ERR_ROOM_SCOPE = 63,
    VM_ERR_ROOM_NEXT = 64,
    VM_ERR_ROOM_CREATION_SELF = 65,
    VM_ERR_SCPT_MALFORMED = 66,
    VM_ERR_SCPT_AMBIGUOUS = 67,
    VM_ERR_SCPT_LIMIT = 68,
} VmErrorCode;

typedef struct {
    VmErrorCode code;
    uint32_t pc;       /* absolute archive offset for this failure site */
    int32_t entry;     /* CODE index for an executing/validated entry, or -1 */
    int16_t opcode;    /* instruction family byte if known, or -1 */
    int16_t builtin;   /* public-builtin catalog index for a failed call, or -1 */
    uint16_t name_len; /* unresolved call: name length only */
    int16_t argc;      /* unresolved call: argument count at the site */
    uint8_t prefixed;  /* unresolved call: name has the script prefix */
    uint8_t reftype;   /* VM_ERR_VAR_REFERENCE: raw reference-type byte */
    int16_t inst;      /* VM_ERR_VAR_REFERENCE: instruction's instance field */
    uint8_t scpt;      /* unresolved v16 CALL: 1 no match, 2 named but no code */
} VmFailure;

int vm_get_failure(const Vm *vm, VmFailure *out);
const char *vm_failure_reason(VmErrorCode code);

/* Public GameMaker builtin names from the runner's own catalog (public API
   surface, never archive text); NULL when idx has no catalog entry. */
const char *vm_public_builtin(int idx);

#endif
