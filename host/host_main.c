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
    /* OS tasks (alarms) keep running; the app must end by itself. */
    for (int t = 0; mc_shell_running(app_hello_manifest.id); t += 10) {
        if (t >= 5000) {
            fprintf(stderr, "app still running after 5 s\n");
            return 1;
        }
        mc_tasks_sleep_ms(10);
    }
    return 0;
}
