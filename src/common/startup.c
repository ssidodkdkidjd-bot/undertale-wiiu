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

static int add_sat(int64_t *counter, int64_t delta) {
    if ((delta > 0 && *counter > INT64_MAX - delta) ||
        (delta < 0 && *counter < INT64_MIN - delta)) return -1;
    *counter += delta;
    return 0;
}

int startup_run(DwFile *dw, const StartupPlan *plan, StartupResult *out) {
    if (!out) return -1;
    memset(out, 0, sizeof *out);
    if (!dw || dw->code_version != 16 || !plan || !plan->room_count ||
        !plan->rooms || plan->frames > STARTUP_MAX_FRAMES) return -1;
    const StartupRoom *room = &plan->rooms[0]; /* explicit startup order */
    if (!room->name || !room->object_count ||
        room->object_count > STARTUP_MAX_OBJECTS || !room->objects) return -1;
    snprintf(out->room, sizeof out->room, "%s", room->name);
    out->object_count = room->object_count;
    Vm *vm = vm_create(dw);
    if (!vm) return -1;
    int rc = -1;
    if (vm_link(vm)) goto done;
    int64_t v;
    for (uint32_t i = 0; i < room->object_count; i++) {
        const StartupObject *obj = &room->objects[i];
        StartupObjectResult *res = &out->objects[i];
        if (!obj->name || !obj->create || !obj->step || !obj->draw) goto done;
        snprintf(res->name, sizeof res->name, "%s", obj->name);
        if (call_int(vm, obj->create, &v)) goto done;
        out->create_calls++;
        res->counter = v;
    }
    for (uint32_t f = 0; f < plan->frames; f++) {
        for (uint32_t i = 0; i < room->object_count; i++) {
            if (call_int(vm, room->objects[i].step, &v)) goto done;
            out->step_calls++;
            if (add_sat(&out->objects[i].counter, v)) goto done;
        }
        for (uint32_t i = 0; i < room->object_count; i++) {
            if (call_int(vm, room->objects[i].draw, &v)) goto done;
            out->draw_calls++;
            out->objects[i].draw_status = v;
        }
    }
    rc = 0;
done:
    vm_destroy(vm);
    return rc;
}
