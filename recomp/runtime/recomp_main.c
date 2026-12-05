// Device-side harness: load the original executable and run the recompiled
// image from its entry point, reporting where it stops.
//
// This is the first-boot driver. It is intentionally not a game yet: it proves
// the recompiled ARM64 code loads the real PE, relocates it, enters guest code
// and executes until it needs something the host has not implemented.
#include "recomp_runtime.h"
#include "gles_platform.h"

#include <stdio.h>
#include <string.h>

int         recomp_boot(const char *exe_path);
const char *recomp_stop_reason_name(void);
const char *recomp_stop_detail_text(void);
extern const size_t kRecompDispatchCount;

int main(int argc, char **argv) {
    setvbuf(stdout, NULL, _IOLBF, 0);
    const char *path = argc > 1 ? argv[1] : "Battle_Realms_F.exe";

    printf("Battle Realms static recompilation -- first boot\n");
    printf("recompiled functions : %zu\n", kRecompDispatchCount);
    printf("guest image          : %s\n\n", path);

    int result = recomp_boot(path);
    gles_shutdown();

    printf("\nresult : %s\n", result == 0 ? "ran to completion" : "stopped early");
    printf("reason : %s\n", recomp_stop_reason_name());
    printf("detail : %s\n", recomp_stop_detail_text());
    return result;
}
