/* Passes a string outside its memory; the runtime must refuse it. */
#include "imports.h"

APP_MAIN
{
    return mc_notify((const char *)0x30000);
}
