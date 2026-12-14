/* Host-side CLI: inspect a data.win and exercise the VM core.
   Usage:
     gmlrun info <file.win>            - FORM/GEN8/STRG/CODE summary
     gmlrun dis <file.win> [index]     - disassemble code entries (subset)
     gmlrun call <file.win> <name> [args...] - run a script (numeric args)
     gmlrun startup <file.win> <frames> [boot|alt] - run the synthetic Create/Step/Draw
         startup loop; the room order below is explicit harness input */
#include "../common/gmlvm.h"
#include "../common/startup.h"
#include "../common/scene.h"
#include "../common/diag.h"
#include <stdio.h>
#include <stdlib.h>
#include <errno.h>

static uint8_t *slurp(const char *path, size_t *size) {
    FILE *f = fopen(path, "rb");
    if (!f) return 0;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    uint8_t *buf = malloc((size_t)n);
    if (fread(buf, 1, (size_t)n, f) != (size_t)n) { fclose(f); free(buf); return 0; }
    fclose(f);
    *size = (size_t)n;
    return buf;
}

static int cmd_info(DwFile *dw) {
    printf("chunks (%d):\n", dw->nchunks);
    for (int i = 0; i < dw->nchunks; i++) {
        const DwChunk *c = &dw->chunks[i];
        printf("  %s off=0x%06x size=%u\n", c->name, c->offset, c->size);
    }
    if (dw->has_gen8) {
        printf("GEN8: name='%s' display='%s' file='%s' config='%s'\n",
               dw_str(dw, dw->gen8_name), dw_str(dw, dw->gen8_display_name),
               dw_str(dw, dw->gen8_filename), dw_str(dw, dw->gen8_config));
        printf("GEN8: version %u.%u.%u.%u window %ux%u gameid %u\n",
               dw->gen8_major, dw->gen8_minor, dw->gen8_release, dw->gen8_build,
               dw->gen8_window_w, dw->gen8_window_h, dw->gen8_game_id);
    }
    printf("STRG: %u strings\n", dw->strg_count);
    printf("CODE: %u entries (bytecode v%d layout)\n", dw->code_count,
           dw->code_version);
    for (uint32_t i = 0; i < dw->code_count; i++) {
        DwCodeEntry ce;
        if (dw_code_entry(dw, i, &ce) == 0)
            printf("  [%u] %s len=%u locals=%u args=%u code@0x%06x\n", i,
                   dw_str(dw, ce.name), ce.length, ce.locals_count,
                   ce.arguments_count, ce.code_offset);
    }
    printf("VARI: %u definitions\n", dw->vari_count);
    if (dw->codelocals_count)
        printf("CodeLocals: %u records\n", dw->codelocals_count);
    for (uint32_t i = 0; i < dw->vari_count; i++) {
        DwRefDef rd;
        if (dw_vari_def(dw, i, &rd) == 0)
            printf("  [%u] %s occurrences=%u first=0x%06x\n", i,
                   dw_str(dw, rd.name), rd.occurrences, rd.first_address);
    }
    for (uint32_t i = 0;; i++) {
        DwRefDef rd;
        if (dw_func_def(dw, i, &rd)) break;
        printf("  FUNC[%u] %s occurrences=%u first=0x%06x\n", i,
               dw_str(dw, rd.name), rd.occurrences, rd.first_address);
    }
    return 0;
}

static const char *op_name(uint32_t op, char *buf) {
    switch (op) {
    case 0x07: return "conv";
    case 0x08: return "mul";
    case 0x09: return "div";
    case 0x0A: return "rem";
    case 0x0B: return "mod";
    case 0x0C: return "add";
    case 0x0D: return "sub";
    case 0x0E: return "and";
    case 0x0F: return "or";
    case 0x10: return "xor";
    case 0x11: return "neg";
    case 0x12: return "not";
    case 0x13: return "shl";
    case 0x14: return "shr";
    case 0x15: return "cmp";
    case 0x45: return "pop";
    case 0x84: return "pushi16";
    case 0x86: return "dup";
    case 0x9C: return "ret";
    case 0x9D: return "exit";
    case 0x9E: return "popz";
    case 0xB6: return "b";
    case 0xB7: return "bt";
    case 0xB8: return "bf";
    case 0xBA: return "pushenv";
    case 0xBB: return "popenv";
    case 0xC0: return "pushcst";
    case 0xC1: return "pushloc";
    case 0xC2: return "pushglb";
    case 0xC3: return "pushvar";
    case 0xD9: return "call";
    case 0xFF: return "break";
    default: sprintf(buf, "op_%02x", op); return buf;
    }
}

static int cmd_dis(DwFile *dw, long only) {
    for (uint32_t i = 0; i < dw->code_count; i++) {
        if (only >= 0 && (long)i != only) continue;
        DwCodeEntry ce;
        if (dw_code_entry(dw, i, &ce)) continue;
        printf("== [%u] %s (len %u) ==\n", i, dw_str(dw, ce.name), ce.length);
        uint32_t pc = ce.code_offset, end = pc + ce.length;
        while (pc < end) {
            uint32_t block = bk_u32(&dw->file, pc);
            uint32_t op = block >> 24;
            char nb[16];
            printf("  %06x: %08x  %s", pc, block, op_name(op, nb));
            uint32_t adv = 4;
            int dtype = (int)((block >> 16) & 0xFF);
            if (op == 0xC0) {
                if (dtype == 2 || dtype == 4) { printf(" %d", bk_i32(&dw->file, pc + 4)); adv = 8; }
                else if (dtype == 0) { printf(" %g", bk_f64(&dw->file, pc + 4)); adv = 12; }
                else if (dtype == 3) { printf(" %lld", (long long)bk_u64(&dw->file, pc + 4)); adv = 12; }
                else if (dtype == 6) {
                    uint32_t ptr = end - pc >= 8u ? dw_str_index(dw, bk_u32(&dw->file, pc + 4)) : 0;
                    const char *literal = dw_str(dw, ptr);
                    if (literal) printf(" \"%s\"", literal);
                    else printf(" <invalid string index>");
                    adv = 8;
                }
                else if (dtype == 5) { printf(" <var>"); adv = 8; }
                else if (dtype == 15) { printf(" %d", (int16_t)(block & 0xFFFF)); }
            } else if (op == 0x45) {
                printf(" inst=%d ref@%06x", (int16_t)((block >> 8) & 0xFFFF), pc + 4);
                adv = 8;
            } else if (op == 0xC1 || op == 0xC2 || op == 0xC3) {
                printf(" inst=%d ref@%06x", (int16_t)(block & 0xFFFF), pc + 4);
                adv = 8;
            } else if (op == 0x84) {
                printf(" %d", (int16_t)(block & 0xFFFF));
            } else if (op == 0xD9) {
                printf(" argc=%d ref@%06x", (int)(block & 0xFFFF), pc + 4);
                adv = 8;
            } else if (op == 0xB6 || op == 0xB7 || op == 0xB8) {
                int32_t off = bk_i24(&dw->file, pc);
                printf(" %+d -> %06x", off, pc + (uint32_t)(off * 4));
            } else if (op == 0x15) {
                printf(" cmp=%d", (int)((block >> 8) & 0xFF));
            } else if (op == 0x07 || (op >= 0x08 && op <= 0x14)) {
                printf(" t=%d->%d", dtype & 0xF, dtype >> 4);
            }
            printf("\n");
            pc += adv;
        }
    }
    return 0;
}

static int cmd_startup(DwFile *dw, const char *count, const char *first) {
    char *end;
    errno = 0;
    long frames = strtol(count, &end, 10);
    if (errno || end == count || *end || frames < 0 || frames > STARTUP_MAX_FRAMES) {
        fprintf(stderr, "startup requires a frame count from 0 to %d\n", STARTUP_MAX_FRAMES);
        return 2;
    }
    /* Explicit startup order and object lists: harness input, not GEN8
       room order or OBJT records. */
    StartupObject boot_objs[] = {
        {"boot", "boot_Create", "boot_Step", "boot_Draw"},
        {"lamp", "lamp_Create", "lamp_Step", "lamp_Draw"},
    };
    StartupObject alt_objs[] = {{"alt", "alt_Create", "alt_Step", "alt_Draw"}};
    StartupRoom rooms[] = {{"boot", boot_objs, 2}, {"alt", alt_objs, 1}};
    if (strcmp(first, "alt") == 0) {
        StartupRoom tmp = rooms[0];
        rooms[0] = rooms[1];
        rooms[1] = tmp;
    } else if (strcmp(first, "boot") != 0) {
        fprintf(stderr, "startup room must be boot or alt\n");
        return 2;
    }
    StartupPlan plan = {rooms, 2, (uint32_t)frames};
    StartupResult sr;
    if (startup_run(dw, &plan, &sr)) {
        fprintf(stderr, "startup failed\n");
        return 1;
    }
    printf("room '%s': create=%u step=%u draw=%u\n",
           sr.room, sr.create_calls, sr.step_calls, sr.draw_calls);
    for (uint32_t i = 0; i < sr.object_count; i++)
        printf("  object %s: counter=%lld status=%lld\n", sr.objects[i].name,
               (long long)sr.objects[i].counter,
               (long long)sr.objects[i].draw_status);
    return 0;
}

static int cmd_scene(DwFile *dw, const char *count, int room_mode,
                     const char *room_arg) {
    char *end;
    errno = 0;
    long frames = strtol(count, &end, 10);
    if (errno || end == count || *end || frames < 0 || frames > SCENE_MAX_FRAMES) {
        fprintf(stderr, "scene requires a frame count from 0 to %d\n", SCENE_MAX_FRAMES);
        return 2;
    }
    /* Explicit placements: harness input, not ROOM records. With "room",
       placements come from the binary: the documented GEN8 room order,
       or an explicit room index after "room". */
    ScenePlacement placements[] = {{0}, {1}, {2}};
    ScenePlan plan = {placements, 3, (uint32_t)frames, 0};
    if (room_mode) {
        plan.placements = NULL;
        plan.placement_count = 0;
        plan.room_index = SCENE_ROOM_ORDER;
        if (room_arg) {
            char *rend;
            errno = 0;
            long ri = strtol(room_arg, &rend, 10);
            if (errno || rend == room_arg || *rend || ri < 0) {
                fprintf(stderr, "scene room index must be nonnegative\n");
                return 2;
            }
            plan.room_index = (int32_t)ri;
        }
    }
    SceneResult sr;
    if (scene_run(dw, &plan, &sr)) {
        fprintf(stderr, "scene failed\n");
        return 1;
    }
    if (sr.room_index != (uint32_t)-1)
        printf("scene: room %u (%s), %u placements\n",
               sr.room_index, room_arg ? "explicit" : "GEN8 order",
               sr.count);
    else
        printf("scene: %u objects\n", sr.count);
    for (uint32_t i = 0; i < sr.count; i++) {
        const SceneObjectResult *o = &sr.objects[i];
        if (sr.room_index != (uint32_t)-1)
            printf("  instance %u: object %u create=%u step=%u draw=%u cc_calls=%u status=%lld\n",
                   o->instance_id, o->object_index, o->create_calls,
                   o->step_calls, o->draw_calls, o->cc_calls,
                   (long long)o->draw_status);
        else
            printf("  object %u: create=%u step=%u draw=%u codes=%d/%d/%d status=%lld\n",
                   o->object_index, o->create_calls, o->step_calls, o->draw_calls,
                   o->create_code, o->step_code, o->draw_code,
                   (long long)o->draw_status);
    }
    printf("  draw commands (last frame): %u\n", sr.draw_cmd_count);
    return 0;
}

static int cmd_diagnose(const void *data, size_t size) {
    DiagReport rep;
    diag_run(data, size, &rep);
    for (int i = 0; i < rep.nlines; i++)
        printf("diagnostic: %s\n", rep.lines[i]);
    if (rep.stop_stage >= 0)
        printf("diagnostic: first unsupported operation at stage %d\n",
               rep.stop_stage);
    return 0;
}

int main(int argc, char **argv) {
    if (argc < 3) {
        fprintf(stderr, "usage: %s info|dis|call|startup|scene|diagnose <file.win> [...]\n", argv[0]);
        return 2;
    }
    size_t size;
    uint8_t *buf = slurp(argv[2], &size);
    if (!buf) { perror("open"); return 1; }
    /* diagnose opens the archive itself so a malformed file becomes a
       stage-0 report instead of a hard failure */
    if (strcmp(argv[1], "diagnose") == 0) {
        int status = cmd_diagnose(buf, size);
        free(buf);
        return status;
    }
    DwFile dw;
    int rc = dw_open(&dw, buf, size);
    if (rc) { fprintf(stderr, "dw_open failed: %d\n", rc); return 1; }
    if (strcmp(argv[1], "info") == 0)
        return cmd_info(&dw);
    if (strcmp(argv[1], "dis") == 0)
        return cmd_dis(&dw, argc > 3 ? atol(argv[3]) : -1);
    if (strcmp(argv[1], "scene") == 0 && argc >= 4 && argc <= 6) {
        if (argc >= 5 && strcmp(argv[4], "room") != 0) {
            fprintf(stderr, "usage: %s scene <file.win> <frames> [room [index]]\n", argv[0]);
            return 2;
        }
        int status = cmd_scene(&dw, argv[3], argc >= 5,
                               argc == 6 ? argv[5] : NULL);
        free(buf);
        return status;
    }
    if (strcmp(argv[1], "startup") == 0 && (argc == 4 || argc == 5)) {
        int status = cmd_startup(&dw, argv[3], argc == 5 ? argv[4] : "boot");
        free(buf);
        return status;
    }
    if (strcmp(argv[1], "call") == 0 && argc > 3) {
        Vm *vm = vm_create(&dw);
        if (vm_link(vm)) {
            char eb[160];
            vm_get_error(vm, eb, sizeof eb);
            fprintf(stderr, "link failed: %s\n", eb);
            return 1;
        }
        VmVal args[16];
        int n = 0;
        for (int i = 4; i < argc && n < 16; i++, n++)
            args[n] = vm_real(atof(argv[i]));
        VmVal ret = vm_real(0);
        if (vm_call_script(vm, argv[3], args, n, &ret)) {
            char eb[160];
            vm_get_error(vm, eb, sizeof eb);
            fprintf(stderr, "call failed: %s\n", eb);
            return 1;
        }
        const char *s = vm_string(vm, ret);
        if (s) printf("= \"%s\"\n", s);
        else if (ret.tag == VT_F64) printf("= %g\n", ret.f);
        else if (ret.tag == VT_UNDEF) printf("= undefined\n");
        else printf("= %lld\n", (long long)ret.i);
        return 0;
    }
    fprintf(stderr, "unknown command\n");
    return 2;
}
