/* Wants to grow its memory up to 1 MiB: more than its quota. */
#include "imports.h"

APP_MAIN
{
    return __builtin_wasm_memory_grow(0, 1) < 0 ? 1 : 0;
}
