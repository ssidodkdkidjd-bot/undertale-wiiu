/* Asset-free Wii U startup screen and VM smoke test. */
#include <stdio.h>
#include <stdlib.h>
#include <malloc.h>
#include <coreinit/cache.h>
#include <coreinit/screen.h>
#include <coreinit/thread.h>
#include <coreinit/time.h>
#include <whb/log.h>
#include <whb/log_cafe.h>
#include <whb/proc.h>
#include <whb/sdcard.h>
#include <whb/file.h>

#include "../common/gmlvm.h"
#include "../common/startup.h"
#include "../common/scene.h"
#include "../common/png.h"
#include "../common/diag.h"

/* generated at build time from tests/fixture.win */
#include "fixture_bin.h"
#include "fixture_v16_bin.h"
#include "fixture_startup_bin.h"
#include "fixture_v16linked_bin.h"
#include "fixture_scene_bin.h"

static int g_pass = 0, g_fail = 0;

/* Prototype startup scene: the entry script supplies the caption. This is
   not a GameMaker ROOM record and never reads assets from disk. */
typedef struct {
    char caption[40];
    char startup[56];
    int v16_pass;
    int v16_extra_pass;
    int v16l_pass;
    int scene_pass;
    /* Synthetic room view: placed instances captured from the room-mode
       scene run, rendered as colored blocks (position from the binary
       ROOM record, color from the Draw event's return value). */
    uint32_t vis_count;
    struct {
        int32_t x, y;
        int64_t status;
    } vis[SCENE_MAX_OBJECTS];
    /* Draw-API view: the last frame's recorded draw commands from the
       same run (bounded copy for display). */
    uint32_t cmd_count;
    SceneDrawCmd cmds[16];
    /* Decoded sprite page for the draw_sprite command (bounded). */
    int sprite_ok;
    int32_t sprite_w, sprite_h, sprite_ox, sprite_oy;
    uint8_t sprite_rgba[64 * 64 * 4];
    /* Opt-in SD diagnostic: present only when the user supplied an
       archive; the report carries no game strings. */
    int diag_present;
    DiagReport diag;
} StartupScene;

static void check(const char *desc, int ok) {
    WHBLogPrintf("[%s] %s", ok ? "PASS" : "FAIL", desc);
    if (ok) g_pass++;
    else g_fail++;
}

static void run_selftest(StartupScene *scene) {
    DwFile dw;
    int loaded = dw_open(&dw, fixture_win, fixture_win_size) == 0;
    check("dw_open", loaded);
    if (!loaded) return;
    check("2 code entries", dw.code_count == 2);
    Vm *vm = vm_create(&dw);
    check("vm_create", vm != 0);
    if (!vm) return;
    int linked = vm_link(vm) == 0;
    check("vm_link", linked);
    if (!linked) { vm_destroy(vm); return; }

    VmVal ret = vm_real(0);
    VmVal a20 = vm_real(20), a22 = vm_real(22);
    VmVal args[2] = {a20, a22};
    int ok = vm_call_script(vm, "gml_Script_add", args, 2, &ret) == 0;
    check("call add(20,22)", ok);
    check("add(20,22)==42", ok && vm_to_real(vm, ret) == 42);

    ok = vm_call_script(vm, "gml_Script_main", 0, 0, &ret) == 0;
    check("call main", ok);
    const char *s = ok ? vm_string(vm, ret) : 0;
    const int valid = s && strcmp(s, "hello world") == 0;
    check("main=='hello world'", valid);
    if (valid) {
        snprintf(scene->caption, sizeof scene->caption, "Script: %s", s);
        WHBLogPrintf("Startup scene caption: %s", scene->caption);
    }

    WHBLogPrintf("selftest: %d passed, %d failed", g_pass, g_fail);
    vm_destroy(vm);
}

static void run_v16_selftest(StartupScene *scene) {
    DwFile dw;
    Vm *vm = 0;
    if (dw_open(&dw, fixture_v16_win, fixture_v16_win_size) == 0 &&
        dw.code_version == 16)
        vm = vm_create(&dw);
    VmVal result = vm_int(0);
    scene->v16_pass = vm && vm_link(vm) == 0 &&
        vm_call_script(vm, "v16_startup", NULL, 0, &result) == 0 &&
        vm_to_real(vm, result) == 42;
    check("v16 synthetic branch and addition return 42", scene->v16_pass);
    int f = vm && vm_call_script(vm, "v16_float", NULL, 0, &result) == 0 &&
        vm_to_real(vm, result) == 42;
    check("v16 float constants and dup return 42", f);
    const char *str = 0;
    if (vm && vm_call_script(vm, "v16_string", NULL, 0, &result) == 0)
        str = vm_string(vm, result);
    int str_ok = str && strcmp(str, "hello v16") == 0;
    check("v16 string literal returns text", str_ok);
    int c = vm && vm_call_script(vm, "v16_cmp", NULL, 0, &result) == 0 &&
        vm_to_real(vm, result) == 1;
    check("v16 comparison branch returns 1", c);
    scene->v16_extra_pass = f && str_ok && c;
    if (vm) vm_destroy(vm);
}

/* Synthetic Create/Step/Draw startup: the plan's room order is explicit
   harness input, not GEN8 room order (unverified for v16). */
static void run_startup_selftest(StartupScene *scene) {
    DwFile dw;
    int loaded = dw_open(&dw, fixture_startup_win, fixture_startup_win_size) == 0
        && dw.code_version == 16;
    check("startup fixture opens as v16", loaded);
    if (!loaded) return;
    StartupObject boot_objs[] = {
        {"boot", "boot_Create", "boot_Step", "boot_Draw"},
        {"lamp", "lamp_Create", "lamp_Step", "lamp_Draw"},
    };
    StartupRoom rooms[] = {{"boot", boot_objs, 2}};
    StartupPlan plan = {rooms, 1, 41};
    StartupResult sr;
    int ok = startup_run(&dw, &plan, &sr) == 0;
    check("startup plan runs", ok);
    check("Create ran once per object", ok && sr.create_calls == 2);
    check("Step ran per object per frame", ok && sr.step_calls == 82);
    check("Draw ran per object per frame", ok && sr.draw_calls == 82);
    check("per-object counters are 42 and 305",
          ok && sr.objects[0].counter == 42 && sr.objects[1].counter == 305
          && sr.objects[0].draw_status == 42 && sr.objects[1].draw_status == 7);
    if (ok)
        snprintf(scene->startup, sizeof scene->startup,
                 "Room %s: %u objs, counters %lld+%lld",
                 sr.room, sr.object_count,
                 (long long)sr.objects[0].counter,
                 (long long)sr.objects[1].counter);
}

/* v16 with reference tables: verified chain encoding, count-controlled. */
static void run_v16linked_selftest(StartupScene *scene) {
    DwFile dw;
    Vm *vm = 0;
    if (dw_open(&dw, fixture_v16linked_win, fixture_v16linked_win_size) == 0 &&
        dw.code_version == 16 && (dw.vari_count || dw.func_count))
        vm = vm_create(&dw);
    check("v16 linked fixture opens with tables", vm != 0);
    int linked = vm && vm_link(vm) == 0;
    check("v16 reference tables link", linked);
    VmVal r = vm_int(0);
    int m = linked && vm_call_script(vm, "v16_main", NULL, 0, &r) == 0 &&
        vm_to_real(vm, r) == 2;
    check("v16 linked main returns 2", m);
    int sv = linked && vm_call_script(vm, "v16_selfvar", NULL, 0, &r) == 0 &&
        vm_to_real(vm, r) == 42;
    check("v16 linked instance var returns 42", sv);
    int f1 = linked && vm_call_script(vm, "gml_Script_f1", NULL, 0, &r) == 0 &&
        vm_to_real(vm, r) == 8;
    check("v16 linked nested call returns 8", f1);
    VmVal r2 = vm_int(0);
    int bad = linked && vm_call_script(vm, "v16_badtype", NULL, 0, &r2) != 0;
    check("v16 unsupported reference type rejected", bad);
    int lu = linked && vm_call_script(vm, "v16_localuse", NULL, 0, &r) == 0 &&
        vm_to_real(vm, r) == 42;
    check("v16 linked locals round trip 42", lu);

    int m2 = linked && vm_call_script(vm, "v16_main2", NULL, 0, &r) == 0 &&
        vm_to_real(vm, r) == 42;
    check("v16 linked args call returns 42", m2);

    int loc = linked && vm_call_script(vm, "v16_local", NULL, 0, &r2) != 0;
    check("v16 unlinked local load rejected", loc);
    scene->v16l_pass = m && sv && f1 && bad && lu && m2 && loc;
    if (vm) vm_destroy(vm);
}

/* Binary scene: events bound from the OBJT chunk; placements explicit. */
static void run_scene_selftest(StartupScene *scene) {
    DwFile dw;
    int loaded = dw_open(&dw, fixture_scene_win, fixture_scene_win_size) == 0 &&
        dw.code_version == 16 && dw.objt_count == 4;
    check("scene fixture opens with OBJT", loaded);
    if (!loaded) { scene->scene_pass = 0; return; }
    ScenePlacement placements[] = {{0}, {1}, {2}};
    ScenePlan plan = {placements, 3, 41};
    SceneResult sr;
    int ok = scene_run(&dw, &plan, &sr) == 0;
    check("scene plan runs", ok);
    check("events bound from OBJT",
          ok && sr.objects[0].create_code == 0 && sr.objects[0].step_code == 1
          && sr.objects[0].draw_code == 2 && sr.objects[1].create_code == 3);
    check("create ran once per bound object",
          ok && sr.objects[0].create_calls == 1 && sr.objects[1].create_calls == 1);
    check("step and draw ran per frame per object",
          ok && sr.objects[0].step_calls == 41 && sr.objects[1].draw_calls == 41);
    check("OBJT-bound draw statuses are 42 and 206",
          ok && sr.objects[0].draw_status == 42 && sr.objects[1].draw_status == 206);
    check("object without events dispatches nothing",
          ok && sr.objects[2].create_code == -1 && sr.objects[2].step_calls == 0
          && sr.objects[2].draw_calls == 0);
    scene->scene_pass = ok && sr.objects[0].draw_status == 42
        && sr.objects[1].draw_status == 206;
}

/* Room-mode scene: startup room from GEN8 order, placements from the
   binary GameObjects pointer table, creation code after Create. */
static void run_roomscene_selftest(StartupScene *scene) {
    DwFile dw;
    int loaded = dw_open(&dw, fixture_scene_win, fixture_scene_win_size) == 0 &&
        dw.room_count == 2 && dw.room_order_count == 2;
    check("scene fixture has rooms and room order", loaded);
    if (!loaded) return;
    ScenePlan plan = {NULL, 0, 41, SCENE_ROOM_ORDER};
    SceneResult sr;
    int ok = scene_run(&dw, &plan, &sr) == 0;
    check("room scene runs", ok);
    check("startup room from GEN8 order",
          ok && sr.room_index == 1 && sr.count == 3);
    check("placements from the binary pointer table",
          ok && sr.objects[0].instance_id == 100001
          && sr.objects[1].instance_id == 100002
          && sr.objects[2].instance_id == 100004);
    check("room create ran once per instance",
          ok && sr.objects[0].create_calls == 1
          && sr.objects[1].create_calls == 1
          && sr.objects[2].create_calls == 1);
    check("room step and draw ran per frame",
          ok && sr.objects[0].step_calls == 41
          && sr.objects[1].draw_calls == 41
          && sr.objects[2].step_calls == 41);
    check("creation code ran after Create",
          ok && sr.objects[0].cc_calls == 0 && sr.objects[1].cc_calls == 1
          && sr.objects[2].cc_calls == 1);
    check("two placements of one object keep isolated state",
          ok && sr.objects[0].draw_status == 42
          && sr.objects[2].object_index == sr.objects[0].object_index
          && sr.objects[2].draw_status == 142);
    check("Game Start runs once after instance creation code",
          ok && sr.objects[0].game_start_calls == 0
          && sr.objects[1].game_start_calls == 1
          && sr.objects[2].game_start_calls == 0);
    check("room draw statuses are 42 and 207",
          ok && sr.objects[0].draw_status == 42
          && sr.objects[1].draw_status == 207);
    scene->scene_pass = scene->scene_pass && ok
        && sr.objects[1].cc_calls == 1;
    /* Capture the placed instances for the on-screen room view. */
    if (ok) {
        scene->vis_count = sr.count;
        for (uint32_t i = 0; i < sr.count; i++) {
            scene->vis[i].x = sr.objects[i].x;
            scene->vis[i].y = sr.objects[i].y;
            scene->vis[i].status = sr.objects[i].draw_status;
        }
    }
    check("room view carries the placed instances",
          ok && scene->vis_count == 3
          && scene->vis[0].x == 30 && scene->vis[0].y == 40
          && scene->vis[1].x == 50 && scene->vis[1].y == 60
          && scene->vis[2].x == 90 && scene->vis[2].y == 100);
    /* Draw events emit real draw-API commands through the VM's builtin
       function path; capture the last frame's list for the display. */
    check("Draw events emitted real draw commands",
          ok && sr.draw_cmd_count == 10
          && sr.draw_cmds[0].op == SCENE_DRAW_SET_COLOR
          && sr.draw_cmds[0].color == 0x32C864
          && sr.draw_cmds[1].op == SCENE_DRAW_RECT
          && sr.draw_cmds[2].op == SCENE_DRAW_SET_COLOR
          && sr.draw_cmds[2].color == 0xFFFFFF
          && sr.draw_cmds[3].op == SCENE_DRAW_SPRITE
          && sr.draw_cmds[4].op == SCENE_DRAW_SET_COLOR
          && sr.draw_cmds[4].color == 0xC86432
          && sr.draw_cmds[5].op == SCENE_DRAW_RECT
          && sr.draw_cmds[6].op == SCENE_DRAW_SET_COLOR
          && sr.draw_cmds[7].op == SCENE_DRAW_RECT
          && sr.draw_cmds[8].op == SCENE_DRAW_SET_COLOR
          && sr.draw_cmds[9].op == SCENE_DRAW_SPRITE);
    check("draw rectangle args come from script arithmetic",
          ok && sr.draw_cmds[1].a[0] == 42 && sr.draw_cmds[1].a[1] == 10
          && sr.draw_cmds[1].a[2] == 72 && sr.draw_cmds[1].a[3] == 40
          && sr.draw_cmds[1].a[4] == 0
          && sr.draw_cmds[5].a[0] == 57 && sr.draw_cmds[5].a[1] == 80
          && sr.draw_cmds[5].a[2] == 87 && sr.draw_cmds[5].a[3] == 110
          && sr.draw_cmds[5].a[4] == 0);
    check("second placement draws from its own counter",
          ok && sr.draw_cmds[7].a[0] == 142 && sr.draw_cmds[7].a[1] == 10
          && sr.draw_cmds[7].a[2] == 172 && sr.draw_cmds[7].a[3] == 40
          && sr.draw_cmds[7].a[4] == 0);
    check("draw_sprite command carries its documented args",
          ok && sr.draw_cmds[3].a[0] == 0 && sr.draw_cmds[3].a[1] == 0
          && sr.draw_cmds[3].a[2] == 60 && sr.draw_cmds[3].a[3] == 120);
    /* Resolve the sprite the command references: SPRT -> TPAG -> TXTR ->
       PNG page, per the documented GMS 1.x layout. */
    {
        DwSpriteDef sdef;
        DwTpagEntry tp;
        DwTxtrEntry tx;
        PngImage img;
        int sok = ok
            && dw_sprite_def(&dw, 0, &sdef) == 0
            && dw_sprite_tpag(&dw, 0, 0, &tp) == 0
            && dw_txtr_entry(&dw, tp.sheet_id, &tx) == 0
            && png_decode_rgba(dw.file.data + tx.png_off,
                               dw.file.size - tx.png_off, &img) == 0;
        check("fixture sprite resolves through SPRT/TPAG/TXTR to a PNG",
              sok && sdef.origin_x == 1 && sdef.origin_y == 2
              && tp.width == 8 && tp.height == 8
              && img.width == 8 && img.height == 8);
        if (sok && img.width * img.height <= 64 * 64) {
            scene->sprite_ok = 1;
            scene->sprite_w = (int32_t)img.width;
            scene->sprite_h = (int32_t)img.height;
            scene->sprite_ox = sdef.origin_x;
            scene->sprite_oy = sdef.origin_y;
            memcpy(scene->sprite_rgba, img.rgba,
                   img.width * img.height * 4);
        }
        if (sok)
            png_image_free(&img);
    }
    if (ok) {
        scene->cmd_count = sr.draw_cmd_count <= 16 ? sr.draw_cmd_count : 16;
        for (uint32_t i = 0; i < scene->cmd_count; i++)
            scene->cmds[i] = sr.draw_cmds[i];
    }
    /* Documented subtype order (Step 1/0/2, Draw 72/0/73) against a
       fixture whose lists store the events shuffled: only subtype-aware
       dispatch reproduces the order-dependent objD counter. */
    ScenePlan order_plan = {NULL, 0, 3, 0};
    SceneResult osr;
    int ook = scene_run(&dw, &order_plan, &osr) == 0;
    check("subtype events bound out of list order",
          ook && osr.count == 2 && osr.objects[1].instance_id == 100003
          && osr.objects[1].step_begin_code == 8
          && osr.objects[1].step_code == 9
          && osr.objects[1].step_end_code == 10
          && osr.objects[1].draw_begin_code == 11
          && osr.objects[1].draw_code == 12
          && osr.objects[1].draw_end_code == 13);
    check("frame dispatch follows subtype order",
          ook && osr.objects[1].create_calls == 1
          && osr.objects[1].step_calls == 9
          && osr.objects[1].draw_calls == 9
          && osr.objects[1].draw_status == 4629420);
}

static void draw_cmd_view(const StartupScene *scene, OSScreenID screen) {
    /* Replay the recorded draw commands. GML color int: red in the low
       byte (0x00BBGGRR); OSScreen wants RGBX. Filled rects only need the
       5 documented args. Sprites blit with the captured color as a
       multiply tint (c_white is the identity) and src-over alpha against
       the known clear color. */
    const uint32_t ox = 600, oy = 300;
    for (uint32_t i = 0; i < scene->cmd_count; i++) {
        const SceneDrawCmd *c = &scene->cmds[i];
        if (c->op == SCENE_DRAW_SPRITE && scene->sprite_ok) {
            int64_t sx = ox + c->a[2] - scene->sprite_ox;
            int64_t sy = oy + c->a[3] - scene->sprite_oy;
            uint32_t tr = c->color & 0xFF, tg = (c->color >> 8) & 0xFF,
                tb = (c->color >> 16) & 0xFF;
            for (int32_t py = 0; py < scene->sprite_h; py++)
                for (int32_t px = 0; px < scene->sprite_w; px++) {
                    const uint8_t *p = &scene->sprite_rgba[
                        ((uint32_t)py * (uint32_t)scene->sprite_w
                         + (uint32_t)px) * 4];
                    if (!p[3])
                        continue; /* transparent: background shows */
                    uint32_t a = p[3];
                    uint32_t r = ((p[0] * tr / 255) * a + 0x18 * (255 - a)) / 255;
                    uint32_t g = ((p[1] * tg / 255) * a + 0x22 * (255 - a)) / 255;
                    uint32_t b = ((p[2] * tb / 255) * a + 0x38 * (255 - a)) / 255;
                    OSScreenPutPixelEx(screen, (uint32_t)(sx + px),
                                       (uint32_t)(sy + py),
                                       r << 24 | g << 16 | b << 8 | 0xFF);
                }
            continue;
        }
        if (c->op != SCENE_DRAW_RECT) continue;
        uint32_t color = ((c->color & 0xFF) << 24)
            | (c->color & 0xFF00) << 8
            | ((c->color >> 16) & 0xFF) << 8 | 0xFF;
        int64_t x1 = c->a[0], y1 = c->a[1], x2 = c->a[2], y2 = c->a[3];
        int outline = c->a[4] != 0;
        for (int64_t y = y1; y <= y2; y++)
            for (int64_t x = x1; x <= x2; x++) {
                if (outline && y != y1 && y != y2 && x != x1 && x != x2)
                    continue;
                OSScreenPutPixelEx(screen, (uint32_t)(ox + x),
                                   (uint32_t)(oy + y), color);
            }
    }
}

static void draw_room_view(const StartupScene *scene, OSScreenID screen) {
    /* Room view origin/scale chosen to fit both TV (1280x720) and DRC
       (854x480) without overlapping the text columns. */
    const uint32_t ox = 520, oy = 60, scale = 3, size = 64;
    for (uint32_t i = 0; i < scene->vis_count; i++) {
        int64_t s = scene->vis[i].status;
        uint32_t color = ((uint32_t)(s * 5) & 0xFF) << 24
            | ((uint32_t)(s * 9) & 0xFF) << 16
            | ((uint32_t)(s * 3) & 0xFF) << 8 | 0xFF;
        uint32_t px = ox + (uint32_t)scene->vis[i].x * scale;
        uint32_t py = oy + (uint32_t)scene->vis[i].y * scale;
        for (uint32_t dy = 0; dy < size; dy++)
            for (uint32_t dx = 0; dx < size; dx++)
                OSScreenPutPixelEx(screen, px + dx, py + dy, color);
    }
}

static void show_startup(const StartupScene *scene) {
    void *buffers[2] = { NULL, NULL };
    uint32_t sizes[2];
    char summary[48];
    snprintf(summary, sizeof summary, "%d passed, %d failed", g_pass, g_fail);

    OSScreenInit();
    for (int i = 0; i < 2; i++) {
        sizes[i] = OSScreenGetBufferSizeEx((OSScreenID)i);
        if (!sizes[i] || !(buffers[i] = memalign(0x100, sizes[i]))) {
            WHBLogPrint("Startup screen buffer allocation failed");
            goto done;
        }
    }
    for (int i = 0; i < 2; i++) {
        OSScreenID screen = (OSScreenID)i;
        OSScreenSetBufferEx(screen, buffers[i]);
        OSScreenEnableEx(screen, TRUE);
        for (int frame = 0; frame < 2; frame++) {
            OSScreenClearBufferEx(screen, 0x182238ffu);
            OSScreenPutFontEx(screen, 2, 2, "GML RUNNER");
            OSScreenPutFontEx(screen, 2, 4, "Synthetic startup test");
            OSScreenPutFontEx(screen, 2, 6, summary);
            if (scene->diag_present) {
                /* Diagnostic mode: the STOPPED reason must be readable
                   on screen without the log, so wrap lines across rows
                   instead of truncating; selftest details move aside. */
                int row = 8;
                OSScreenPutFontEx(screen, 2, row,
                                  "SD diagnostic (supplied archive):");
                row += 2;
                for (int i = 0; i < scene->diag.nlines && row < 29; i++) {
                    const char *p = scene->diag.lines[i];
                    while (*p && row < 29) {
                        char buf[77];
                        size_t take = strlen(p) <= 76 ? strlen(p) : 76;
                        if (p[take] && p[take] != ' ') {
                            size_t split = take;
                            while (split && p[split] != ' ') split--;
                            if (split) take = split;
                        }
                        memcpy(buf, p, take);
                        buf[take] = 0;
                        OSScreenPutFontEx(screen, 2, row++, buf);
                        p += take;
                        while (*p == ' ') p++;
                    }
                }
                /* text-only screen in diagnostic mode: the draw views
                   would overlap the report lines */
                DCFlushRange(buffers[i], sizes[i]);
                OSScreenFlipBuffersEx(screen);
                continue;
            }
            OSScreenPutFontEx(screen, 2, 8, scene->caption[0]
                                ? scene->caption : "Synthetic script did not complete");
            OSScreenPutFontEx(screen, 2, 10, scene->v16_pass
                                ? "v16 branch + add: PASS (42)" : "v16 branch + add: FAIL");
            OSScreenPutFontEx(screen, 2, 12, scene->v16_extra_pass
                                ? "v16 const + str + cmp: PASS" : "v16 const + str + cmp: FAIL");
            OSScreenPutFontEx(screen, 2, 14, scene->startup[0]
                                ? scene->startup : "Startup loop did not complete");
            OSScreenPutFontEx(screen, 2, 16, scene->v16l_pass
                                ? "v16 linked refs: PASS" : "v16 linked refs: FAIL");
            OSScreenPutFontEx(screen, 2, 18, scene->scene_pass
                                ? "Scene (OBJT-bound): PASS" : "Scene (OBJT-bound): FAIL");
            OSScreenPutFontEx(screen, 2, 20, scene->diag_present
                                ? "Diagnostic archive supplied"
                                : "No game files loaded");
            draw_room_view(scene, screen);
            draw_cmd_view(scene, screen);
            DCFlushRange(buffers[i], sizes[i]);
            OSScreenFlipBuffersEx(screen);
        }
    }
    WHBLogPrint("Startup screen presented");
    while (WHBProcIsRunning())
        OSSleepTicks(OSMillisecondsToTicks(16));
    OSScreenEnableEx(SCREEN_DRC, FALSE);
    OSScreenEnableEx(SCREEN_TV, FALSE);
done:
    OSScreenShutdown();
    free(buffers[0]);
    free(buffers[1]);
}

/* Opt-in startup diagnostic: runs only when the user has placed an
   archive at SD:/wiiu/apps/gmlrunner/diagnostic.win. Walks the startup
   pipeline and reports the first unsupported operation; bounded and
   free of game strings. */
static void run_diagnostic(StartupScene *scene) {
    if (!WHBMountSdCard())
        return;
    char path[256];
    snprintf(path, sizeof path, "%s/wiiu/apps/gmlrunner/diagnostic.win",
             WHBGetSdCardMountPath());
    int32_t h = WHBOpenFile(path, "r");
    if (h < 0) {
        WHBUnmountSdCard();
        return;
    }
    /* Size and read the same open handle. Never ask WHB to allocate or
       read the whole file on its own. */
    uint32_t size = WHBGetFileSize(h);
    void *data;
    DiagInputStatus status = diag_read_input(h, size, &data, memalign,
                                            free, WHBReadFile);
    WHBCloseFile(h);
    WHBUnmountSdCard();
    scene->diag_present = 1;
    if (status != DIAG_INPUT_OK) {
        const char *msg = status == DIAG_INPUT_SIZE ? "archive empty or size unavailable"
                        : status == DIAG_INPUT_LIMIT ? "archive exceeds 256 MiB limit"
                        : status == DIAG_INPUT_ALLOC ? "not enough memory for archive"
                        : "could not read the complete archive";
        scene->diag.stop_stage = 0;
        scene->diag.nlines = 1;
        snprintf(scene->diag.lines[0], DIAG_LINE_MAX,
                 "STOPPED at stage 0: %s", msg);
    } else {
        diag_run(data, size, &scene->diag);
        free(data);
    }
    for (int i = 0; i < scene->diag.nlines; i++)
        WHBLogPrintf("diagnostic: %s", scene->diag.lines[i]);
}

int main(void) {
    WHBLogCafeInit();
    WHBProcInit();
    WHBLogPrint("gmlrunner skeleton: boot ok");
    StartupScene scene = {0};
    run_selftest(&scene);
    run_v16_selftest(&scene);
    run_startup_selftest(&scene);
    run_v16linked_selftest(&scene);
    run_scene_selftest(&scene);
    run_roomscene_selftest(&scene);
    run_diagnostic(&scene);
    WHBLogPrintf("Result: %d passed, %d failed", g_pass, g_fail);
    show_startup(&scene);
    WHBProcShutdown();
    WHBLogCafeDeinit();
    return g_fail != 0;
}
