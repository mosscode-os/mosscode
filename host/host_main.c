/* Runs the boot sequence on the PC with the host ports. */
#include <stdio.h>

#include "mc_boot.h"
#include "mc_tasks.h"

int main(void)
{
    mc_boot(NULL);
    if (!mc_tasks_wait_idle(5000)) {
        fprintf(stderr, "tasks still running after 5 s\n");
        return 1;
    }
    return 0;
}
