/* Runs the boot sequence on the PC with the host ports. */
#include <stdio.h>

#include "app_hello.h"
#include "mc_boot.h"
#include "mc_shell.h"
#include "mc_tasks.h"

int main(void)
{
    mc_boot(NULL);
    /* Without a display the greeting app only posts its notification. */
    if (mc_shell_launch(app_hello_manifest.id) != 0) {
        return 1;
    }
    if (!mc_tasks_wait_idle(5000)) {
        fprintf(stderr, "tasks still running after 5 s\n");
        return 1;
    }
    return 0;
}
