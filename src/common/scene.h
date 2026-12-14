/* Binary scene runner: binds object Create/Step/Draw events from the
   data.win OBJT chunk (verified layout, docs/format.md) and dispatches
   them to explicitly placed instances. Instance placements are harness
   input, not ROOM records: the ROOM instance field layout is unverified.
   One placement per object index; per-object instance variables live in
   the VM's self-core storage. */
#ifndef GML_SCENE_H
#define GML_SCENE_H

#include "gmlvm.h"

#define SCENE_MAX_OBJECTS 8
#define SCENE_MAX_FRAMES 600

#define SCENE_EVENT_CREATE 0
#define SCENE_EVENT_STEP 3
#define SCENE_EVENT_DRAW 8

typedef struct {
    uint32_t object_index; /* into the OBJT table */
} ScenePlacement;

typedef struct {
    const ScenePlacement *placements; /* explicit; nothing read from ROOM */
    uint32_t placement_count;
    uint32_t frames;
} ScenePlan;

typedef struct {
    uint32_t object_index;
    int32_t create_code, step_code, draw_code; /* CODE indexes, -1 absent */
    uint32_t create_calls, step_calls, draw_calls;
    int64_t draw_status;
} SceneObjectResult;

typedef struct {
    uint32_t count;
    SceneObjectResult objects[SCENE_MAX_OBJECTS];
} SceneResult;

int scene_run(DwFile *dw, const ScenePlan *plan, SceneResult *out);

#endif
