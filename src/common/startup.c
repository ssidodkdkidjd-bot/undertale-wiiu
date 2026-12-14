#include "startup.h"

#include <stdio.h>
#include <string.h>

static int call_int(Vm *vm, const char *entry, int64_t *out) {
    VmVal ret = vm_int(0);
    if (vm_call_script(vm, entry, NULL, 0, &ret)) return -1;
    *out = vm_to_int(vm, ret);
    return 0;
}

int startup_run(DwFile *dw, const StartupPlan *plan, StartupResult *out) {
    if (!dw || !plan || !out || !plan->room_count || !plan->rooms) return -1;
    memset(out, 0, sizeof *out);
    const StartupRoom *room = &plan->rooms[0]; /* explicit startup order */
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
