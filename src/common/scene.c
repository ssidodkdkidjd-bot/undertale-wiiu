#include "gmlrand.h"
#include "gmlstr.h"
#include "scene.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

/* Documented GameMaker draw API surface, minimal: draw_set_color,
   draw_rectangle and draw_sprite. Commands are recorded during the Draw
   phase and the list is cleared at each frame boundary, like a frame
   buffer; after a run it holds the last frame's commands for the host
   to replay. */
typedef SceneDrawSink DrawSink;

static int bn_set_color(Vm *vm, const VmVal *args, int argc, VmVal *ret,
                        void *ctx) {
    DrawSink *s = ctx;
    if (argc >= 1) s->color = (uint32_t)vm_to_int(vm, args[0]);
    if (*s->count < s->cap) {
        SceneDrawCmd *c = &s->cmds[*s->count];
        memset(c, 0, sizeof *c);
        c->op = SCENE_DRAW_SET_COLOR;
        c->color = s->color;
        (*s->count)++;
    } else {
        (*s->dropped)++;
    }
    *ret = vm_int(0);
    return 0;
}

static int bn_sprite(Vm *vm, const VmVal *args, int argc, VmVal *ret,
                     void *ctx) {
    DrawSink *s = ctx;
    if (*s->count < s->cap) {
        SceneDrawCmd *c = &s->cmds[*s->count];
        memset(c, 0, sizeof *c);
        c->op = SCENE_DRAW_SPRITE;
        c->color = s->color;
        for (int i = 0; i < 4; i++)
            c->a[i] = i < argc ? vm_to_int(vm, args[i]) : 0;
        (*s->count)++;
    } else {
        (*s->dropped)++;
    }
    *ret = vm_int(0);
    return 0;
}

static int bn_rectangle(Vm *vm, const VmVal *args, int argc, VmVal *ret,
                        void *ctx) {
    DrawSink *s = ctx;
    if (*s->count < s->cap) {
        SceneDrawCmd *c = &s->cmds[*s->count];
        c->op = SCENE_DRAW_RECT;
        c->color = s->color;
        for (int i = 0; i < 5; i++)
            c->a[i] = i < argc ? vm_to_int(vm, args[i]) : 0;
        (*s->count)++;
    } else {
        (*s->dropped)++;
    }
    *ret = vm_int(0);
    return 0;
}

/* The Steam client API is not integrated into this runner. */
static int bn_steam_initialised(Vm *vm, const VmVal *args, int argc,
                               VmVal *ret, void *ctx) {
    (void)vm; (void)args; (void)ctx;
    if (argc != 0) return -1;
    *ret = vm_int(0);
    return 0;
}

/* os_get_language: the public manual documents a two-letter ISO 639 code
   string, "en" for English. The runner reports English until a console
   language setting is wired in. */
static int bn_os_get_language(Vm *vm, const VmVal *args, int argc, VmVal *ret,
                              void *ctx) {
    (void)args; (void)argc; (void)ctx;
    *ret = vm_cstr(vm, "en");
    return 0;
}

/* os_get_region: documented as an ISO 3166-1 code string, or "" when the
   information is not available. The runner has no console region source
   yet, so it reports the documented "not available" value. */
static int bn_os_get_region(Vm *vm, const VmVal *args, int argc, VmVal *ret,
                            void *ctx) {
    (void)args; (void)argc; (void)ctx;
    *ret = vm_cstr(vm, "");
    return 0;
}

/* string_upper(string): upper-cases A-Z per the public manual. A non-string
   argument is a failure, not a silent conversion. */
static int bn_string_upper(Vm *vm, const VmVal *args, int argc, VmVal *ret,
                           void *ctx) {
    (void)ctx;
    const char *in = argc > 0 ? vm_string(vm, args[0]) : NULL;
    if (!in) return -1;
    size_t n = strlen(in);
    char *tmp = malloc(n + 1);
    if (!tmp) return -1;
    memcpy(tmp, in, n + 1);
    gml_ascii_upper(tmp);
    *ret = vm_cstr(vm, tmp);
    free(tmp);
    return 0;
}

static int bn_string_length(Vm *vm, const VmVal *args, int argc, VmVal *ret,
                            void *ctx) {
    (void)ctx;
    const char *in = argc == 1 ? vm_string(vm, args[0]) : NULL;
    size_t length;
    if (!in) return VM_BUILTIN_BAD_ARGS;
    if (gml_utf8_length(in, &length)) return -1;
    *ret = vm_real((double)length);
    return 0;
}

/* variable_global_exists(name): the manual documents a boolean for whether a
   global variable of that name exists. A non-string argument is a failure. */
static int bn_variable_global_exists(Vm *vm, const VmVal *args, int argc,
                                     VmVal *ret, void *ctx) {
    (void)ctx;
    const char *name = argc > 0 ? vm_string(vm, args[0]) : NULL;
    if (!name) return -1;
    *ret = vm_int(vm_global_exists(vm, name));
    return 0;
}

/* audio_channel_num(num): the legacy reference documents it as setting how
   many sounds can play at once (default 128), with lower-priority sounds
   evicted past the limit. There is no mixer or playback yet; the count is
   stored, validated and readable so later playback must enforce it. */
static int bn_audio_channel_num(Vm *vm, const VmVal *args, int argc,
                                VmVal *ret, void *ctx) {
    if (argc != 1 || (args[0].tag != VT_F64 && args[0].tag != VT_I32 &&
                      args[0].tag != VT_I64)) return -1;
    double n = vm_to_real(vm, args[0]);
    if (!(n >= 1 && n <= GML_AUDIO_MAX_CHANNELS) || n != (int32_t)n ||
        gml_audio_set_channels(ctx, (int32_t)n)) return -1;
    *ret = vm_int(0);
    return 0;
}

/* Random family, ranges per the public manual: randomize() reseeds from the
   wall clock; random(n) a float in [0, n]; irandom(n) an integer in [0, n];
   the range forms are inclusive at both ends. */
static uint64_t scene_rng_state = 0x853C49E6748FEA9BULL;

static int bn_randomize(Vm *vm, const VmVal *args, int argc, VmVal *ret,
                        void *ctx) {
    (void)args; (void)argc; (void)ctx;
    scene_rng_state = (uint64_t)time(NULL) * 0x9E3779B97F4A7C15ULL
                    + 0x853C49E6748FEA9BULL;
    *ret = vm_int(0);
    return 0;
}

static int bn_random(Vm *vm, const VmVal *args, int argc, VmVal *ret,
                     void *ctx) {
    (void)ctx;
    if (argc < 1) return -1;
    *ret = vm_real(gml_rng_unit(&scene_rng_state) * vm_to_real(vm, args[0]));
    return 0;
}

static int bn_irandom(Vm *vm, const VmVal *args, int argc, VmVal *ret,
                      void *ctx) {
    (void)ctx;
    if (argc < 1) return -1;
    *ret = vm_int(gml_rng_irandom(&scene_rng_state, vm_to_int(vm, args[0])));
    return 0;
}

static int bn_random_range(Vm *vm, const VmVal *args, int argc, VmVal *ret,
                           void *ctx) {
    (void)ctx;
    if (argc < 2) return -1;
    double a = vm_to_real(vm, args[0]), b = vm_to_real(vm, args[1]);
    *ret = vm_real(a + (b - a) * gml_rng_unit(&scene_rng_state));
    return 0;
}

static int bn_irandom_range(Vm *vm, const VmVal *args, int argc, VmVal *ret,
                            void *ctx) {
    (void)ctx;
    if (argc < 2) return -1;
    *ret = vm_int(gml_rng_irandom_range(&scene_rng_state,
                                        vm_to_int(vm, args[0]),
                                        vm_to_int(vm, args[1])));
    return 0;
}

/* Read-only INI namespace. There are no preloaded documents or writes, so
   each accepted logical name denotes a missing file. No OS path is used. */
static int ini_name_valid(const char *name) {
    if (!name || !*name || !strcmp(name, ".") || !strcmp(name, ".."))
        return 0;
    for (size_t i = 0; name[i]; ++i) {
        unsigned char c = (unsigned char)name[i];
        if (i >= 128 || c < 32 || c == 127 || c == '/' || c == '\\' ||
            c == ':') return 0;
    }
    return 1;
}

static int bn_ini_open(Vm *vm, const VmVal *args, int argc, VmVal *ret,
                       void *ctx) {
    DrawSink *s = ctx;
    if (argc != 1) return VM_BUILTIN_BAD_ARGS;
    const char *name = vm_string(vm, args[0]);
    if (!name) return VM_BUILTIN_BAD_ARGS;
    if (s->ini_open) return VM_BUILTIN_INI_ALREADY_OPEN;
    if (!ini_name_valid(name)) return VM_BUILTIN_INI_NAME;
    s->ini_open = 1;
    *ret = vm_int(0);
    return 0;
}

static int bn_ini_close(Vm *vm, const VmVal *args, int argc, VmVal *ret,
                        void *ctx) {
    DrawSink *s = ctx;
    (void)args;
    if (argc != 0) return VM_BUILTIN_BAD_ARGS;
    if (!s->ini_open) return VM_BUILTIN_INI_CLOSED;
    if (s->ini_empty.tag == VT_UNDEF) s->ini_empty = vm_cstr(vm, "");
    if (s->ini_empty.tag == VT_UNDEF) return -1;
    s->ini_open = 0;
    *ret = s->ini_empty;
    return 0;
}

static int ini_read_check(Vm *vm, const VmVal *args, int argc, DrawSink *s) {
    if (argc != 3) return VM_BUILTIN_INI_READ_COUNT;
    if (!vm_string(vm, args[0])) return VM_BUILTIN_INI_SECTION_TYPE;
    if (!vm_string(vm, args[1])) return VM_BUILTIN_INI_KEY_TYPE;
    return s->ini_open ? 0 : VM_BUILTIN_INI_CLOSED;
}

static int bn_ini_read_real(Vm *vm, const VmVal *args, int argc, VmVal *ret,
                            void *ctx) {
    int rc = ini_read_check(vm, args, argc, ctx);
    if (rc) return rc;
    if (args[2].tag != VT_I32 && args[2].tag != VT_I64 &&
        args[2].tag != VT_F64) return VM_BUILTIN_INI_DEFAULT_TYPE;
    *ret = args[2];
    return 0;
}

static int bn_ini_read_string(Vm *vm, const VmVal *args, int argc, VmVal *ret,
                              void *ctx) {
    int rc = ini_read_check(vm, args, argc, ctx);
    if (rc) return rc;
    if (!vm_string(vm, args[2])) return VM_BUILTIN_INI_DEFAULT_TYPE;
    *ret = args[2];
    return 0;
}

static int ini_exists(Vm *vm, const VmVal *args, int argc, VmVal *ret,
                      void *ctx) {
    DrawSink *s = ctx;
    if (!vm_string(vm, args[0]) || (argc == 2 && !vm_string(vm, args[1])))
        return VM_BUILTIN_BAD_ARGS;
    if (!s->ini_open) return VM_BUILTIN_INI_CLOSED;
    *ret = vm_int(0);
    return 0;
}

static int bn_ini_key_exists(Vm *vm, const VmVal *args, int argc, VmVal *ret,
                             void *ctx) {
    return argc == 2 ? ini_exists(vm, args, argc, ret, ctx) : VM_BUILTIN_BAD_ARGS;
}

static int bn_ini_section_exists(Vm *vm, const VmVal *args, int argc,
                                 VmVal *ret, void *ctx) {
    return argc == 1 ? ini_exists(vm, args, argc, ret, ctx) : VM_BUILTIN_BAD_ARGS;
}

static int bn_room_goto_next(Vm *vm, const VmVal *args, int argc, VmVal *ret,
                             void *ctx) {
    (void)vm; (void)args;
    DrawSink *sink = ctx;
    SceneRoomFlow *flow = sink->room;
    if (argc != 0) return VM_BUILTIN_BAD_ARGS;
    if (!flow || !flow->allow_request || flow->pending >= 0)
        return VM_BUILTIN_ROOM_SCOPE;
    int next = dw_next_room(flow->dw, flow->current);
    if (next < 0) return VM_BUILTIN_ROOM_NEXT;
    if (flow->completed) return VM_BUILTIN_ROOM_SCOPE;
    flow->pending = next;
    *ret = vm_int(0);
    return 0;
}

int scene_register_draw_builtins(Vm *vm, SceneDrawSink *sink) {
    sink->audio = gml_audio_init();
    sink->ini_open = 0;
    sink->ini_empty = (VmVal){ .tag = VT_UNDEF };
    return vm_register_builtin(vm, "audio_channel_num", 1,
                               bn_audio_channel_num, &sink->audio)
        || vm_register_builtin(vm, "randomize", 0, bn_randomize, 0)
        || vm_register_builtin(vm, "random", 1, bn_random, 0)
        || vm_register_builtin(vm, "irandom", 1, bn_irandom, 0)
        || vm_register_builtin(vm, "random_range", 2, bn_random_range, 0)
        || vm_register_builtin(vm, "irandom_range", 2, bn_irandom_range, 0)
        || vm_register_builtin(vm, "variable_global_exists", 1,
                               bn_variable_global_exists, 0)
        || vm_register_builtin(vm, "ini_open", 1, bn_ini_open, sink)
        || vm_register_builtin(vm, "ini_close", 0, bn_ini_close, sink)
        || vm_register_builtin(vm, "ini_read_real", 3, bn_ini_read_real, sink)
        || vm_register_builtin(vm, "ini_read_string", 3, bn_ini_read_string, sink)
        || vm_register_builtin(vm, "ini_key_exists", 2, bn_ini_key_exists, sink)
        || vm_register_builtin(vm, "ini_section_exists", 1, bn_ini_section_exists, sink)
        /* Writes, deletes and opening serialized data are unsupported. */
        || vm_register_builtin(vm, "steam_initialised", 0,
                               bn_steam_initialised, 0)
        || vm_register_builtin(vm, "os_get_language", 0, bn_os_get_language, 0)
        || vm_register_builtin(vm, "string_upper", 1, bn_string_upper, 0)
        || vm_register_builtin(vm, "string_length", 1, bn_string_length, 0)
        || vm_register_builtin(vm, "os_get_region", 0, bn_os_get_region, 0)
        || vm_register_builtin(vm, "room_goto_next", 0, bn_room_goto_next, sink)
        || vm_register_builtin(vm, "draw_set_color", 1, bn_set_color, sink)
        || vm_register_builtin(vm, "draw_rectangle", 5, bn_rectangle, sink)
        || vm_register_builtin(vm, "draw_sprite", 4, bn_sprite, sink)
            ? -1 : 0;
}

static int place_explicit(const ScenePlan *plan, SceneResult *out) {
    for (uint32_t i = 0; i < plan->placement_count; i++) {
        out->objects[i].object_index = plan->placements[i].object_index;
        out->objects[i].creation_code = -1;
    }
    return 0;
}

static int place_from_room(DwFile *dw, int32_t room_index, SceneResult *out) {
    int ri = room_index == SCENE_ROOM_ORDER ? dw_startup_room(dw) : room_index;
    if (ri < 0) return -1;
    out->room_index = (uint32_t)ri;
    DwRoomDef room;
    if (dw_room_def(dw, (uint32_t)ri, &room)) return -1;
    uint32_t n = dw_room_instance_count(dw, &room);
    if (!n || n > SCENE_MAX_OBJECTS) return -1;
    for (uint32_t i = 0; i < n; i++) {
        DwInstance inst;
        if (dw_room_instance(dw, &room, i, &inst)) return -1;
        if (inst.object_id < 0 || inst.object_id >= (int32_t)dw->objt_count)
            return -1;
        SceneObjectResult *res = &out->objects[i];
        res->object_index = (uint32_t)inst.object_id;
        res->instance_id = inst.instance_id;
        res->x = inst.x;
        res->y = inst.y;
        res->creation_code = inst.creation_code_id;
        if (res->creation_code >= (int32_t)dw->code_count) return -1;
    }
    return n;
}

static int room_fail(SceneRoomFlow *flow, const char *reason, int vm_failed) {
    flow->failure = reason;
    flow->vm_failed = vm_failed;
    return -1;
}

static int room_lifecycle_code(DwFile *dw, uint32_t object, uint32_t subtype,
                               int *code) {
    for (uint32_t depth = 0; depth < dw->objt_count; ++depth) {
        DwObjDef obj;
        if (dw_objt_def(dw, object, &obj) ||
            dw_objt_event_single_action(dw, &obj, SCENE_EVENT_OTHER,
                                        subtype, code)) return -1;
        if (*code >= 0 || obj.parent_id < 0) return 0;
        object = (uint32_t)obj.parent_id;
    }
    return -1; /* invalid parent chain */
}

static int room_other_events(SceneRoomFlow *flow, Vm *vm,
                             const SceneObjectResult *objects, uint32_t count,
                             uint32_t subtype, const char *phase) {
    int codes[SCENE_ROOM_CAP];
    if (count > SCENE_ROOM_CAP) return room_fail(flow, "room instance limit", 0);
    for (uint32_t i = 0; i < count; ++i) {
        if (room_lifecycle_code(flow->dw, objects[i].object_index, subtype,
                                &codes[i]))
            return room_fail(flow, "unsupported room lifecycle event layout", 0);
    }
    for (uint32_t i = 0; i < count; ++i) {
        VmVal ret;
        if (codes[i] >= 0 && vm_call_code_self(vm, codes[i], (int)i, NULL, 0, &ret))
            return room_fail(flow, phase, 1);
    }
    return 0;
}

int scene_room_entry_hooks(SceneRoomFlow *flow, Vm *vm,
                           const SceneObjectResult *objects, uint32_t count) {
    DwRoomDef room;
    if (dw_room_def(flow->dw, (uint32_t)flow->current, &room) ||
        room.creation_code_id < -1 || room.creation_code_id >= (int32_t)flow->dw->code_count)
        return room_fail(flow, "unsupported room creation code index", 0);
    if (room.creation_code_id >= 0) {
        VmVal ret;
        if (vm_call_room_code(vm, room.creation_code_id, &ret))
            return room_fail(flow, "room creation code", 1);
    }
    return room_other_events(flow, vm, objects, count, SCENE_OTHER_ROOM_START,
                             "room start");
}

static int room_object_events(DwFile *dw, SceneObjectResult *res, int strict) {
    DwObjDef obj;
    if (dw_objt_def(dw, res->object_index, &obj)) return -1;
    if (strict) {
        if (dw_objt_event_single_action(dw, &obj, SCENE_EVENT_CREATE, 0,
                                        &res->create_code)) return -1;
    } else {
        res->create_code = dw_objt_event_code(dw, &obj, SCENE_EVENT_CREATE);
    }
    res->step_code = dw_objt_event_code_subtype(dw, &obj, SCENE_EVENT_STEP, 0);
    res->step_begin_code = dw_objt_event_code_subtype(dw, &obj, SCENE_EVENT_STEP, 1);
    res->step_end_code = dw_objt_event_code_subtype(dw, &obj, SCENE_EVENT_STEP, 2);
    res->draw_code = dw_objt_event_code_subtype(dw, &obj, SCENE_EVENT_DRAW, 0);
    res->draw_begin_code = dw_objt_event_code_subtype(dw, &obj, SCENE_EVENT_DRAW, 72);
    res->draw_end_code = dw_objt_event_code_subtype(dw, &obj, SCENE_EVENT_DRAW, 73);
    return 0;
}

int scene_room_commit(SceneRoomFlow *flow, Vm *vm, SceneObjectResult *objects,
                      uint32_t *count, uint32_t cap) {
    if (flow->pending < 0) return 0;
    flow->allow_request = 0;
    DwFile *dw = flow->dw;
    DwRoomDef now, next;
    if (dw_room_def(dw, (uint32_t)flow->current, &now) ||
        dw_room_def(dw, (uint32_t)flow->pending, &next))
        return room_fail(flow, "room change could not read room metadata", 0);
    if (now.persistent || next.persistent || vm_room_persistence_modified(vm))
        return room_fail(flow, "room or runtime persistence is unsupported", 0);
    if (dw_room_instance_count(dw, &now) != *count)
        return room_fail(flow, "cannot change rooms from a capped placement list", 0);
    uint32_t n = dw_room_instance_count(dw, &next);
    if (!n || n > cap || n > SCENE_ROOM_CAP)
        return room_fail(flow, "unsupported destination placement count", 0);
    if (next.creation_code_id < -1 || next.creation_code_id >= (int32_t)dw->code_count)
        return room_fail(flow, "unsupported room creation code index", 0);
    SceneObjectResult upcoming[SCENE_ROOM_CAP] = {0};
    for (uint32_t i = 0; i < *count; ++i) {
        DwObjDef obj;
        if (dw_objt_def(dw, objects[i].object_index, &obj) || obj.persistent)
            return room_fail(flow, "outgoing persistent object is unsupported", 0);
    }
    for (uint32_t i = 0; i < n; ++i) {
        DwInstance in;
        DwObjDef obj;
        int ignored;
        if (dw_room_instance(dw, &next, i, &in) || in.object_id < 0 ||
            dw_objt_def(dw, (uint32_t)in.object_id, &obj) ||
            in.creation_code_id < -1 || in.creation_code_id >= (int32_t)dw->code_count)
            return room_fail(flow, "invalid destination placement", 0);
        if (obj.persistent || obj.parent_id >= 0)
            return room_fail(flow, "destination persistence or inheritance is unsupported", 0);
        SceneObjectResult *res = &upcoming[i];
        res->object_index = (uint32_t)in.object_id;
        res->instance_id = in.instance_id;
        res->x = in.x; res->y = in.y;
        res->creation_code = in.creation_code_id;
        if (room_object_events(dw, res, 1) ||
            room_lifecycle_code(dw, res->object_index, SCENE_OTHER_ROOM_START,
                                &ignored))
            return room_fail(flow, "unsupported destination lifecycle event layout", 0);
    }
    if (room_other_events(flow, vm, objects, *count, SCENE_OTHER_ROOM_END,
                          "room end")) return -1;
    if (vm_room_persistence_modified(vm))
        return room_fail(flow, "runtime persistence during room end is unsupported", 0);
    if (vm_drop_room_instances(vm))
        return room_fail(flow, "could not clear outgoing instance state", 0);
    memcpy(objects, upcoming, n * sizeof *objects);
    *count = n;
    flow->current = flow->pending;
    flow->pending = -1;
    flow->completed = 1;
    for (uint32_t i = 0; i < n; ++i) {
        SceneObjectResult *res = &objects[i];
        int slot = vm_instance_add(vm, (int32_t)(res->instance_id ? res->instance_id : i + 1));
        VmVal ret;
        if (slot != (int)i) return room_fail(flow, "destination instance limit", 0);
        if (res->create_code >= 0) {
            if (vm_call_code_self(vm, res->create_code, slot, NULL, 0, &ret))
                return room_fail(flow, "destination create", 1);
            res->create_calls++;
        }
        if (res->creation_code >= 0) {
            if (vm_call_code_self(vm, res->creation_code, slot, NULL, 0, &ret))
                return room_fail(flow, "destination placement code", 1);
            res->cc_calls++;
        }
    }
    if (scene_room_entry_hooks(flow, vm, objects, n)) return -1;
    if (vm_room_persistence_modified(vm))
        return room_fail(flow, "runtime persistence during room start is unsupported", 0);
    flow->allow_request = 1;
    return 1;
}

int scene_game_start(DwFile *dw, Vm *vm, uint32_t object_index, int slot) {
    DwObjDef obj;
    if (dw_objt_def(dw, object_index, &obj)) return -1;
    int code = dw_objt_event_code_subtype(dw, &obj, SCENE_EVENT_OTHER,
                                        SCENE_OTHER_GAME_START);
    if (code < 0) return 0;
    VmVal result = vm_int(0);
    return vm_call_code_self(vm, code, slot, NULL, 0, &result) ? -1 : 1;
}

int scene_run(DwFile *dw, const ScenePlan *plan, SceneResult *out) {
    if (!out) return -1;
    memset(out, 0, sizeof *out);
    out->room_index = (uint32_t)-1;
    if (!dw || dw->code_version != 16 || !plan ||
        plan->frames > SCENE_MAX_FRAMES)
        return -1;
    if (!plan->placements && plan->room_index < SCENE_ROOM_ORDER) return -1;
    Vm *vm = vm_create(dw);
    if (!vm) return -1;
    int rc = -1;
    SceneRoomFlow room_flow = { .dw = dw, .current = -1, .pending = -1 };
    DrawSink sink = { .cmds = out->draw_cmds, .cap = SCENE_DRAW_CMDS_MAX,
                      .count = &out->draw_cmd_count, .dropped = &out->draw_cmds_dropped,
                      .room = plan->placements ? NULL : &room_flow };
    if (scene_register_draw_builtins(vm, &sink))
        goto done;
    if (vm_link(vm)) goto done;
    int n;
    if (plan->placements) {
        if (!plan->placement_count ||
            plan->placement_count > SCENE_MAX_OBJECTS) goto done;
        n = (int)plan->placement_count;
        place_explicit(plan, out);
    } else {
        n = place_from_room(dw, plan->room_index, out);
        if (n < 0) goto done;
    }
    out->count = (uint32_t)n;
    for (uint32_t i = 0; i < out->count; i++) {
        SceneObjectResult *res = &out->objects[i];
        /* one VM instance slot per placement: several placements of the
           same object keep isolated self-variable state */
        int slot = vm_instance_add(vm, (int32_t)(res->instance_id
                                                 ? res->instance_id : i + 1));
        if (slot < 0) goto done;
        DwObjDef obj;
        if (dw_objt_def(dw, res->object_index, &obj)) goto done;
        res->create_code = dw_objt_event_code(dw, &obj, SCENE_EVENT_CREATE);
        res->step_code = dw_objt_event_code_subtype(dw, &obj, SCENE_EVENT_STEP, 0);
        res->step_begin_code = dw_objt_event_code_subtype(dw, &obj, SCENE_EVENT_STEP, 1);
        res->step_end_code = dw_objt_event_code_subtype(dw, &obj, SCENE_EVENT_STEP, 2);
        res->draw_code = dw_objt_event_code_subtype(dw, &obj, SCENE_EVENT_DRAW, 0);
        res->draw_begin_code = dw_objt_event_code_subtype(dw, &obj, SCENE_EVENT_DRAW, 72);
        res->draw_end_code = dw_objt_event_code_subtype(dw, &obj, SCENE_EVENT_DRAW, 73);
        if (res->create_code >= 0) {
            VmVal ret = vm_int(0);
            if (vm_call_code_self(vm, res->create_code, slot, NULL, 0, &ret)) goto done;
            res->create_calls++;
        }
        /* documented GML order: instance creation code runs after Create,
           in the instance's context */
        if (res->creation_code >= 0) {
            VmVal ret = vm_int(0);
            if (vm_call_code_self(vm, res->creation_code, slot, NULL, 0, &ret)) goto done;
            res->cc_calls++;
        }
    }
    /* Game Start runs once, after every placed instance's Create and
       instance creation code. Explicit placements model no room. */
    if (!plan->placements && (int32_t)out->room_index == dw_startup_room(dw)) {
        for (uint32_t i = 0; i < out->count; i++) {
            SceneObjectResult *res = &out->objects[i];
            int dispatched = scene_game_start(dw, vm, res->object_index, (int)i);
            if (dispatched < 0) goto done;
            res->game_start_calls = (uint32_t)dispatched;
        }
    }
    if (sink.room) {
        room_flow.current = (int32_t)out->room_index;
        if (scene_room_entry_hooks(&room_flow, vm, out->objects, out->count)) goto done;
        room_flow.allow_request = 1;
    }
    /* documented frame order: begin step, step, end step, then
       draw begin, draw, draw end (subtypes 1, 0, 2 and 72, 0, 73) */
    for (uint32_t f = 0; f < plan->frames; f++) {
        for (uint32_t i = 0; i < out->count; i++) {
            SceneObjectResult *res = &out->objects[i];
            int32_t steps[3] = {res->step_begin_code, res->step_code,
                                res->step_end_code};
            for (int k = 0; k < 3; k++) {
                if (steps[k] >= 0) {
                    VmVal ret = vm_int(0);
                    if (vm_call_code_self(vm, steps[k], (int)i, NULL, 0, &ret)) goto done;
                    res->step_calls++;
                    if (room_flow.pending >= 0) goto room_change;
                }
            }
        }
        out->draw_cmd_count = 0; /* frame clear, before Draw events */
        for (uint32_t i = 0; i < out->count; i++) {
            SceneObjectResult *res = &out->objects[i];
            int32_t draws[3] = {res->draw_begin_code, res->draw_code,
                                res->draw_end_code};
            for (int k = 0; k < 3; k++) {
                if (draws[k] >= 0) {
                    VmVal ret = vm_int(0);
                    if (vm_call_code_self(vm, draws[k], (int)i, NULL, 0, &ret)) goto done;
                    res->draw_calls++;
                    if (k == 1)
                        res->draw_status = vm_to_int(vm, ret);
                    if (room_flow.pending >= 0) goto room_change;
                }
            }
        }
        continue;
room_change:
        if (scene_room_commit(&room_flow, vm, out->objects, &out->count,
                              SCENE_MAX_OBJECTS) < 0) goto done;
        out->room_index = (uint32_t)room_flow.current;
        out->draw_cmd_count = 0; /* do not carry outgoing frame commands */
        sink.color = 0;
    }
    rc = 0;
done:
    vm_destroy(vm);
    return rc;
}
