# cmake -DIN=x.wasm -DOUT=x.c -DNAME=sym -P embed.cmake
file(READ ${IN} HEX HEX)
string(REGEX REPLACE "([0-9a-f][0-9a-f])" "0x\\1," BYTES "${HEX}")
file(WRITE ${OUT} "#include <stddef.h>\n#include <stdint.h>\nconst uint8_t ${NAME}[] = {${BYTES}};\nconst size_t ${NAME}_size = sizeof(${NAME});\n")
