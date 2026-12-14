/* Synthetic Create/Step/Draw startup harness.

   This is our own event-loop contract for testing the runner, not a
   GameMaker ROOM loader. The caller supplies the startup room order and the
   objects in each room explicitly; nothing here reads GEN8 room order or
   ROOM/OBJT chunks (their layouts are only partially verified). Each object
   maps to three code entries that use only the reference-free v16 subset:
     create: no arguments, returns the initial frame counter
     step:   no arguments, returns the counter delta for one frame
     draw:   no arguments, returns a frame status value
   Room startup runs every object's create in plan order; each frame runs
   every object's step, then every object's draw. */
#ifndef GML_STARTUP_H
#define GML_STARTUP_H

#include "gmlvm.h"

#define STARTUP_MAX_FRAMES 600
#define STARTUP_MAX_OBJECTS 8

typedef struct {
    const char *name;
    const char *create;
    const char *step;
    const char *draw;
} StartupObject;

typedef struct {
    const char *name;
    const StartupObject *objects;
    uint32_t object_count;
} StartupRoom;

typedef struct {
    const StartupRoom *rooms; /* explicit startup order; first entry runs */
    uint32_t room_count;
    uint32_t frames;          /* step+draw iterations for the startup room */
} StartupPlan;

typedef struct {
    char name[32];
    int64_t counter;
    int64_t draw_status;
} StartupObjectResult;

typedef struct {
    char room[32];
    uint32_t create_calls, step_calls, draw_calls;
    uint32_t object_count;
    StartupObjectResult objects[STARTUP_MAX_OBJECTS];
} StartupResult;

int startup_run(DwFile *dw, const StartupPlan *plan, StartupResult *out);

#endif
