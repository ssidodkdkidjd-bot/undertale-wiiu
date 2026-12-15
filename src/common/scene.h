/* Binary scene runner: binds object Create/Step/Draw events from the
   data.win OBJT chunk (verified layout, docs/format.md) and dispatches
   them to instances placed explicitly or read from the ROOM chunk's
   pointer table (verified). Several placements of the same object are
   supported: each placement gets a VM instance slot with isolated
   self-variable storage. Per frame, the Step and Draw event lists
   run in the documented subtype order (Step 1 begin, 0 normal, 2 end;
   Draw 72 begin, 0 normal, 73 end), not list order. Instance variables
   (InstanceType -1) live in per-instance storage; globals stay shared. */
#ifndef GML_SCENE_H
#define GML_SCENE_H

#include "gmlvm.h"
#include "gmlaudio.h"

#define SCENE_MAX_OBJECTS 8
#define SCENE_MAX_FRAMES 600
#define SCENE_DRAW_CMDS_MAX 256

#define SCENE_DRAW_SET_COLOR 1
#define SCENE_DRAW_RECT 2
#define SCENE_DRAW_SPRITE 3

/* One recorded draw-API command from a Draw event. GML colors are BGR
   (red in the low byte). A rect command captures the active color at
   emit time, like the documented draw-state model. A sprite command
   carries draw_sprite's four documented args: sprite index, sub-image,
   x, y. */
typedef struct {
    uint32_t op;
    uint32_t color;
    int64_t a[5];
} SceneDrawCmd;

#define SCENE_EVENT_CREATE 0
#define SCENE_EVENT_STEP 3
#define SCENE_EVENT_DRAW 8
#define SCENE_EVENT_OTHER 7
#define SCENE_OTHER_GAME_START 2
#define SCENE_OTHER_ROOM_START 4
#define SCENE_OTHER_ROOM_END 5
#define SCENE_ROOM_CAP 64

typedef struct {
    uint32_t object_index; /* into the OBJT table */
} ScenePlacement;

/* Room source for placements: SCENE_ROOM_ORDER follows the documented
   GEN8 room-order list to the startup room; any other nonnegative value
   is an explicit room index. Ignored when placements are given. */
#define SCENE_ROOM_ORDER (-1)

typedef struct {
    const ScenePlacement *placements; /* explicit; NULL reads the ROOM */
    uint32_t placement_count;
    uint32_t frames;
    int32_t room_index;
} ScenePlan;

typedef struct {
    uint32_t object_index;
    uint32_t instance_id;   /* 0 for explicit placements */
    int32_t x, y;           /* 0 for explicit placements */
    int32_t create_code, step_code, draw_code; /* CODE indexes, -1 absent */
    int32_t step_begin_code, step_end_code, draw_begin_code, draw_end_code;
    int32_t creation_code;  /* CODE index, -1 absent */
    uint32_t create_calls, game_start_calls, step_calls, draw_calls, cc_calls;
    int64_t draw_status;
} SceneObjectResult;

typedef struct {
    uint32_t count;
    uint32_t room_index;    /* room used for placements, or (uint32_t)-1 */
    uint32_t draw_cmd_count;   /* commands from the last frame */
    uint32_t draw_cmds_dropped;/* emissions past SCENE_DRAW_CMDS_MAX */
    SceneDrawCmd draw_cmds[SCENE_DRAW_CMDS_MAX];
    SceneObjectResult objects[SCENE_MAX_OBJECTS];
} SceneResult;

int scene_run(DwFile *dw, const ScenePlan *plan, SceneResult *out);

/* Run a placed instance's Game Start event. Caller must already have
   created all instances and be entering the initial room. Returns 1
   if dispatched, 0 if absent, -1 on failure. */
int scene_game_start(DwFile *dw, Vm *vm, uint32_t object_index, int slot);

/* Shared room transition state for scene and diagnostic. The current room
   and one pending successor are room resource indexes, not order slots. */
typedef struct {
    DwFile *dw;
    int32_t current, pending;
    int allow_request, completed;
    const char *failure; /* fixed runner reason, not archive data */
    int vm_failed;
} SceneRoomFlow;

int scene_room_entry_hooks(SceneRoomFlow *flow, Vm *vm,
                           const SceneObjectResult *objects, uint32_t count);
/* Call only after a root event returns. 0 = no request, 1 = room changed,
   -1 = stopped. On success the caller abandons remaining outgoing events. */
int scene_room_commit(SceneRoomFlow *flow, Vm *vm, SceneObjectResult *objects,
                      uint32_t *count, uint32_t cap);

/* Draw-API command sink used by the draw builtins; the diagnostic owns
   a small one so draw_set_color/draw_rectangle/draw_sprite resolve the
   same way outside a scene run. */
typedef struct {
    SceneDrawCmd *cmds;
    uint32_t cap;      /* slots in cmds[] */
    uint32_t *count;
    uint32_t *dropped;
    uint32_t color;
    GmlAudio audio;  /* shared by this run, not the process */
    int ini_open;    /* one handle in the empty in-memory INI namespace */
    VmVal ini_empty; /* cached serialization for this VM */
    SceneRoomFlow *room; /* NULL for an explicit-placement scene */
} SceneDrawSink;

int scene_register_draw_builtins(Vm *vm, SceneDrawSink *sink);

#endif
