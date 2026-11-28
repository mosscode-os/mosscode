/* Loops without ever calling the OS: only the interpreter can stop it. */
#include "imports.h"

APP_MAIN
{
    volatile uint32_t n = 0;
    for (;;) {
        n++;
    }
}
