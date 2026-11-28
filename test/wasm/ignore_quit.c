/* Ignores MC_UI_EV_QUIT: the shell must stop it by force after the timeout. */
#include "imports.h"

APP_MAIN
{
    char ev[12];
    for (;;) {
        mc_ui_next_event(ev, 20);
    }
}
