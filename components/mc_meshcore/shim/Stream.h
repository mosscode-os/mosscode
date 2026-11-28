/* Minimal Print/Stream for the MeshCore core (see Arduino.h). */
#pragma once

#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>

class Print {
public:
    virtual ~Print() {}
    virtual size_t write(uint8_t c) { return write(&c, 1); }
    virtual size_t write(const uint8_t *buf, size_t n);
    size_t write(const char *s);
    size_t print(const char *s);
    size_t print(char c);
    size_t print(long v, int base = 10);
    size_t println(const char *s = "");
    size_t printf(const char *fmt, ...) __attribute__((format(printf, 2, 3)));
};

class Stream : public Print {
public:
    virtual int available() { return 0; }
    virtual int read() { return -1; }
    virtual size_t readBytes(uint8_t *buf, size_t n);
    size_t readBytes(char *buf, size_t n) { return readBytes((uint8_t *)buf, n); }
};
