#include "diag.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "datawin.h"
#include "gmlvm.h"
#include "scene.h"

static void diag_line(DiagReport *r, const char *fmt, ...) {
    if (r->nlines >= DIAG_MAX_LINES)
        return;
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(r->lines[r->nlines], DIAG_LINE_MAX, fmt, ap);
    va_end(ap);
    r->nlines++;
}

static void diag_stop(DiagReport *r, int stage, const char *fmt, ...) {
    char body[DIAG_LINE_MAX];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(body, sizeof body, fmt, ap);
    va_end(ap);
    r->stop_stage = stage;
    diag_line(r, "STOPPED at stage %d: %s", stage, body);
}

static void diag_terminal(DiagReport *r) {
    /* Preserve a terminal status even if the detail lines filled the report. */
    if (r->nlines == DIAG_MAX_LINES) --r->nlines;
    if (r->stop_stage >= 0)
        diag_line(r, "terminal: halted at stage %d", r->stop_stage);
    else diag_line(r, "terminal: completed");
}

static void diag_vm_stop(DiagReport *r, Vm *vm, int stage, const char *what,
                         uint32_t a, int32_t b) {
    VmFailure failure;
    if (!vm_get_failure(vm, &failure)) {
        diag_stop(r, stage, "%s %u (object %d) failed: VM reason unavailable",
                  what, a, (int)b);
        return;
    }
    const char *reason = vm_failure_reason(failure.code);
    char named[160];
    if (failure.code == VM_ERR_UNRESOLVED_FUNCTION
        && vm_public_builtin(failure.builtin)) {
        snprintf(named, sizeof named, "unresolved builtin: %s",
                 vm_public_builtin(failure.builtin));
        reason = named;
    }
    diag_stop(r, stage, "%s %u (object %d) failed: %s", what, a, (int)b,
              reason);
    if (failure.code == VM_ERR_UNRESOLVED_FUNCTION)
        diag_line(r, "call: name_len=%u args=%d script_prefix=%u",
                  (unsigned)failure.name_len, (int)failure.argc,
                  (unsigned)failure.prefixed);
    if (failure.code == VM_ERR_UNRESOLVED_FUNCTION && failure.scpt)
        diag_line(r, "call resource: %s", failure.scpt == 2
                  ? "SCPT name has no code" : "no exact SCPT match");
    if (failure.code != VM_ERR_UNRESOLVED_FUNCTION &&
        vm_public_builtin(failure.builtin))
        diag_line(r, "builtin: %s", vm_public_builtin(failure.builtin));
    if (failure.code == VM_ERR_VAR_REFERENCE
        || failure.code == VM_ERR_ARRAY_TARGET)
        diag_line(r, "var: ref_type=0x%02x inst=%d",
                  (unsigned)failure.reftype, (int)failure.inst);
    if (failure.opcode >= 0)
        diag_line(r, "VM-%02u: CODE %d, pc=0x%06x, opcode=0x%02x",
                  (unsigned)failure.code, (int)failure.entry, failure.pc,
                  (unsigned)failure.opcode);
    else
        diag_line(r, "VM-%02u: pc=0x%06x", (unsigned)failure.code, failure.pc);
}

int diag_run(const void *data, size_t size, DiagReport *out) {
    memset(out, 0, sizeof *out);
    out->stop_stage = -1;

    DwFile dw;
    memset(&dw, 0, sizeof dw); /* absent chunks read as zero counts */
    if (dw_open(&dw, data, size)) {
        diag_stop(out, 0, "open: not a readable WAD14/15/16 archive");
        diag_terminal(out);
        return 0;
    }
    diag_line(out, "open: bytecode v%d, %u code entries, %u objects, %u rooms",
              dw.code_version, dw.code_count, dw.objt_count, dw.room_count);

    Vm *vm = vm_create(&dw);
    if (!vm) {
        diag_stop(out, 1, "link: could not create the VM");
        diag_terminal(out);
        return 0;
    }
    /* Resolve the same draw builtins a scene run provides, into a small
       throwaway sink: a Draw event calling them is not unsupported. */
    SceneDrawCmd cmds[8];
    uint32_t cmd_count = 0, cmd_dropped = 0;
    SceneRoomFlow room_flow = { .dw = &dw, .current = -1, .pending = -1 };
    SceneDrawSink sink = { .cmds = cmds, .cap = 8, .count = &cmd_count,
                           .dropped = &cmd_dropped, .room = &room_flow };
    if (scene_register_draw_builtins(vm, &sink)) {
        diag_stop(out, 1, "link: could not register draw builtins");
        goto done;
    }
    if (vm_link(vm)) {
        diag_vm_stop(out, vm, 1, "reference chain", 0, -1);
        goto done;
    }
    diag_line(out, "link: %s",
              dw.vari_count || dw.func_count
                  ? "reference tables linked"
                  : "no reference tables (reference-free subset only)");

    int ri = dw_startup_room(&dw);
    if (ri < 0) {
        diag_stop(out, 2, "room: no startup room in the GEN8 order list");
        goto done;
    }
    DwRoomDef room;
    if (dw_room_def(&dw, (uint32_t)ri, &room)) {
        diag_stop(out, 2, "room: startup room %d is not readable", ri);
        goto done;
    }
    uint32_t n = dw_room_instance_count(&dw, &room);
    diag_line(out, "room: startup room %d with %u instances%s", ri, n,
              n > DIAG_MAX_INSTANCES ? " (capped)" : "");
    if (!n) {
        diag_stop(out, 3, "placements: startup room has no instances");
        goto done;
    }
    if (n > DIAG_MAX_INSTANCES)
        n = DIAG_MAX_INSTANCES;

    room_flow.current = ri;
    SceneObjectResult placements[DIAG_MAX_INSTANCES] = {0};
    int32_t creates[DIAG_MAX_INSTANCES];
    int32_t ccs[DIAG_MAX_INSTANCES];
    int slots[DIAG_MAX_INSTANCES];
    for (uint32_t i = 0; i < n; i++) {
        DwInstance inst;
        if (dw_room_instance(&dw, &room, i, &inst)) {
            diag_stop(out, 3, "placements: instance %u is not readable", i);
            goto done;
        }
        if (inst.object_id < 0 || inst.object_id >= (int32_t)dw.objt_count) {
            diag_stop(out, 3, "placements: instance %u has object index %d",
                      i, inst.object_id);
            goto done;
        }
        placements[i].object_index = inst.object_id;
        slots[i] = vm_instance_add(vm, inst.instance_id
                                   ? (int32_t)inst.instance_id
                                   : (int32_t)(i + 1));
        if (slots[i] < 0) {
            diag_stop(out, 3, "placements: too many instances for this "
                      "build (cap %d)", DIAG_MAX_INSTANCES);
            goto done;
        }
        DwObjDef obj;
        if (dw_objt_def(&dw, (uint32_t)inst.object_id, &obj)) {
            diag_stop(out, 3, "placements: object %d is not readable",
                      inst.object_id);
            goto done;
        }
        creates[i] = dw_objt_event_code(&dw, &obj, SCENE_EVENT_CREATE);
        ccs[i] = inst.creation_code_id;
        if (ccs[i] >= (int32_t)dw.code_count) {
            diag_stop(out, 3, "placements: instance %u has a bad creation "
                      "code index", i);
            goto done;
        }
    }
    diag_line(out, "placements: %u instances with isolated state", n);

    /* per-call error state is reset inside vm_call_code (PR #7 fix) */
    for (uint32_t i = 0; i < n; i++) {
        VmVal ret = vm_int(0);
        if (creates[i] >= 0
            && vm_call_code_self(vm, creates[i], slots[i], NULL, 0, &ret)) {
            diag_vm_stop(out, vm, 4, "create: instance", i, placements[i].object_index);
            goto done;
        }
        if (ccs[i] >= 0
            && vm_call_code_self(vm, ccs[i], slots[i], NULL, 0, &ret)) {
            diag_vm_stop(out, vm, 4, "creation code: instance", i, placements[i].object_index);
            goto done;
        }
    }
    diag_line(out, "create: %u instances created", n);

    for (uint32_t i = 0; i < n; i++) {
        if (scene_game_start(&dw, vm, (uint32_t)placements[i].object_index, slots[i]) < 0) {
            diag_vm_stop(out, vm, 4, "game start: instance", i, placements[i].object_index);
            goto done;
        }
    }

    diag_line(out, "room: initial lifecycle begin");
    if (scene_room_entry_hooks(&room_flow, vm, placements, n)) {
        if (room_flow.vm_failed)
            diag_vm_stop(out, vm, 4, room_flow.failure, 0, -1);
        else diag_stop(out, 4, "%s", room_flow.failure);
        goto done;
    }
    diag_line(out, "room: initial lifecycle complete");
    room_flow.allow_request = 1;
    for (uint32_t f = 0; f < DIAG_FRAMES; f++) {
        for (uint32_t i = 0; i < n; i++) {
            DwObjDef obj;
            if (dw_objt_def(&dw, (uint32_t)placements[i].object_index, &obj)) {
                diag_stop(out, 5, "frames: object %d unreadable", placements[i].object_index);
                goto done;
            }
            int32_t seq[6] = {
                dw_objt_event_code_subtype(&dw, &obj, SCENE_EVENT_STEP, 1),
                dw_objt_event_code_subtype(&dw, &obj, SCENE_EVENT_STEP, 0),
                dw_objt_event_code_subtype(&dw, &obj, SCENE_EVENT_STEP, 2),
                dw_objt_event_code_subtype(&dw, &obj, SCENE_EVENT_DRAW, 72),
                dw_objt_event_code_subtype(&dw, &obj, SCENE_EVENT_DRAW, 0),
                dw_objt_event_code_subtype(&dw, &obj, SCENE_EVENT_DRAW, 73),
            };
            for (int k = 0; k < 6; k++) {
                if (seq[k] < 0)
                    continue;
                VmVal ret = vm_int(0);
                if (vm_call_code_self(vm, seq[k], (int)i, NULL, 0, &ret)) {
                    diag_vm_stop(out, vm, 5, "frames: frame", f, placements[i].object_index);
                    goto done;
                }
                if (room_flow.pending >= 0) goto room_change;
            }
        }
        continue;
room_change:
        diag_line(out, "room: deferred transition begin");
        if (scene_room_commit(&room_flow, vm, placements, &n, DIAG_MAX_INSTANCES) < 0) {
            if (room_flow.vm_failed)
                diag_vm_stop(out, vm, 5, room_flow.failure, f, -1);
            else diag_stop(out, 5, "%s", room_flow.failure);
            goto done;
        }
        diag_line(out, "room: completed one deferred transition");
        cmd_count = 0;
        sink.color = 0;
    }
    diag_line(out, "frames: %d frames dispatched for %u instances",
              DIAG_FRAMES, n);
    diag_line(out, "diagnostic completed: no unsupported startup operation "
              "in the first %d frames", DIAG_FRAMES);
done:
    vm_destroy(vm);
    diag_terminal(out);
    return 0;
}

DiagInputStatus diag_read_input(int32_t handle, uint32_t size, void **out,
                               void *(*allocate)(size_t, size_t),
                               void (*release)(void *),
                               uint32_t (*read_data)(int32_t, void *, uint32_t, uint32_t)) {
    *out = NULL;
    if (!size) return DIAG_INPUT_SIZE;
    if (size > DIAG_ARCHIVE_MAX_BYTES) return DIAG_INPUT_LIMIT;
    void *data = allocate(64, (size + 63u) & ~63u);
    if (!data) return DIAG_INPUT_ALLOC;
    if (read_data(handle, data, 1, size) != size) {
        release(data);
        return DIAG_INPUT_READ;
    }
    *out = data;
    return DIAG_INPUT_OK;
}
