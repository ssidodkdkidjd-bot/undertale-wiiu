#include "scene.h"

#include <stdio.h>

int scene_run(DwFile *dw, const ScenePlan *plan, SceneResult *out) {
    if (!out) return -1;
    memset(out, 0, sizeof *out);
    if (!dw || dw->code_version != 16 || !plan || !plan->placement_count ||
        plan->placement_count > SCENE_MAX_OBJECTS || !plan->placements ||
        plan->frames > SCENE_MAX_FRAMES)
        return -1;
    out->count = plan->placement_count;
    Vm *vm = vm_create(dw);
    if (!vm) return -1;
    int rc = -1;
    if (vm_link(vm)) goto done;
    for (uint32_t i = 0; i < plan->placement_count; i++) {
        SceneObjectResult *res = &out->objects[i];
        res->object_index = plan->placements[i].object_index;
        for (uint32_t j = 0; j < i; j++)
            if (out->objects[j].object_index == res->object_index)
                goto done; /* duplicate placement: one instance per object */
        DwObjDef obj;
        if (dw_objt_def(dw, res->object_index, &obj)) goto done;
        res->create_code = dw_objt_event_code(dw, &obj, SCENE_EVENT_CREATE);
        res->step_code = dw_objt_event_code(dw, &obj, SCENE_EVENT_STEP);
        res->draw_code = dw_objt_event_code(dw, &obj, SCENE_EVENT_DRAW);
        if (res->create_code >= 0) {
            VmVal ret = vm_int(0);
            if (vm_call_code(vm, res->create_code, NULL, 0, &ret)) goto done;
            res->create_calls++;
        }
    }
    for (uint32_t f = 0; f < plan->frames; f++) {
        for (uint32_t i = 0; i < out->count; i++) {
            SceneObjectResult *res = &out->objects[i];
            if (res->step_code >= 0) {
                VmVal ret = vm_int(0);
                if (vm_call_code(vm, res->step_code, NULL, 0, &ret)) goto done;
                res->step_calls++;
            }
        }
        for (uint32_t i = 0; i < out->count; i++) {
            SceneObjectResult *res = &out->objects[i];
            if (res->draw_code >= 0) {
                VmVal ret = vm_int(0);
                if (vm_call_code(vm, res->draw_code, NULL, 0, &ret)) goto done;
                res->draw_calls++;
                res->draw_status = vm_to_int(vm, ret);
            }
        }
    }
    rc = 0;
done:
    vm_destroy(vm);
    return rc;
}
