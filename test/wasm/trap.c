/* Crashes inside the sandbox; the OS must survive it. */
#include "imports.h"

APP_MAIN
{
    __builtin_trap();
}
