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

#endif
