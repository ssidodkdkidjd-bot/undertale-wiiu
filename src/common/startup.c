#include "startup.h"

#include <stdio.h>

static int call_int(Vm *vm, const char *entry, int64_t *out) {
    VmVal ret = vm_int(0);
    if (vm_call_script(vm, entry, NULL, 0, &ret)) return -1;
    if (ret.tag == VT_F64 && ret.f >= -0x1p63 && ret.f < 0x1p63) {
        int64_t n = (int64_t)ret.f;
        if ((double)n != ret.f) return -1;
        *out = n;
    } else if (ret.tag == VT_I32 || ret.tag == VT_I64) {
        *out = ret.i;
    } else {
        return -1;
    }
    return 0;
}

int startup_run(DwFile *dw, const StartupPlan *plan, StartupResult *out) {
    if (!out) return -1;
    memset(out, 0, sizeof *out);
    if (!dw || dw->code_version != 16 || !plan || !plan->room_count ||
        !plan->rooms || plan->frames > STARTUP_MAX_FRAMES) return -1;
    const StartupRoom *room = &plan->rooms[0]; /* explicit startup order */
    if (!room->name || !room->create || !room->step || !room->draw) return -1;
    snprintf(out->room, sizeof out->room, "%s", room->name);
    Vm *vm = vm_create(dw);
    if (!vm) return -1;
    int rc = -1;
    if (vm_link(vm)) goto done;
    int64_t v;
    if (call_int(vm, room->create, &v)) goto done;
    out->create_calls++;
    out->counter = v;
    for (uint32_t f = 0; f < plan->frames; f++) {
        if (call_int(vm, room->step, &v)) goto done;
        out->step_calls++;
        if ((v > 0 && out->counter > INT64_MAX - v) ||
            (v < 0 && out->counter < INT64_MIN - v)) goto done;
        out->counter += v;
        if (call_int(vm, room->draw, &v)) goto done;
        out->draw_calls++;
        out->draw_status = v;
    }
    rc = 0;
done:
    vm_destroy(vm);
    return rc;
}
