/* Wii U skeleton (M0): boots under Aroma as a .wuhb, runs the GML VM core
   self-test against the embedded synthetic fixture (our own bytes, no game
   assets), reports over CafeOS log / UDP log.
 */
#include <coreinit/thread.h>
#include <coreinit/time.h>
#include <whb/log.h>
#include <whb/log_cafe.h>
#include <whb/log_console.h>
#include <whb/proc.h>

#include "../common/gmlvm.h"

/* generated at build time from tests/fixture.win */
#include "fixture_bin.h"

static int g_pass = 0, g_fail = 0;

static void check(const char *desc, int ok) {
    WHBLogPrintf("[%s] %s", ok ? "PASS" : "FAIL", desc);
    if (ok) g_pass++;
    else g_fail++;
}

static void run_selftest(void) {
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
    check("main=='hello world'", s && strcmp(s, "hello world") == 0);

    WHBLogPrintf("selftest: %d passed, %d failed", g_pass, g_fail);
    vm_destroy(vm);
}

int main(int argc, char **argv) {
    (void)argc; (void)argv;
    WHBLogCafeInit();
    WHBProcInit();
    const int console = WHBLogConsoleInit();
    WHBLogPrint("gmlrunner skeleton: boot ok");

    run_selftest();

    WHBLogPrintf("Result: %d passed, %d failed", g_pass, g_fail);
    WHBLogPrint("Press HOME to exit");
    while (WHBProcIsRunning()) {
        if (console) WHBLogConsoleDraw();
        OSSleepTicks(OSMillisecondsToTicks(16));
    }
    if (console) WHBLogConsoleFree();
    WHBProcShutdown();
    WHBLogCafeDeinit();
    return 0;
}
