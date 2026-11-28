/* Arduino stand-ins for the MeshCore core. Serial goes to the log (stdout). */
#include <stdio.h>
#include <string.h>

#include "Arduino.h"

Stream Serial;

size_t Print::write(const uint8_t *buf, size_t n)
{
    return fwrite(buf, 1, n, stdout);
}

size_t Print::write(const char *s)
{
    return write((const uint8_t *)s, strlen(s));
}

size_t Print::print(const char *s)
{
    return write(s);
}

size_t Print::print(char c)
{
    return write((uint8_t)c);
}

size_t Print::print(long v, int base)
{
    char buf[34];
    return write(ltoa(v, buf, base));
}

size_t Print::println(const char *s)
{
    return write(s) + write("\n");
}

size_t Print::printf(const char *fmt, ...)
{
    char buf[160];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    if (n < 0) {
        return 0;
    }
    return write((const uint8_t *)buf, (size_t)n < sizeof(buf) ? (size_t)n : sizeof(buf) - 1);
}

size_t Stream::readBytes(uint8_t *buf, size_t n)
{
    size_t got = 0;
    while (got < n) {
        int c = read();
        if (c < 0) {
            break;
        }
        buf[got++] = (uint8_t)c;
    }
    return got;
}

extern "C" char *ltoa(long value, char *buf, int base)
{
    if (base < 2 || base > 36) {
        buf[0] = '\0';
        return buf;
    }
    char tmp[34];
    unsigned long v = value < 0 && base == 10 ? (unsigned long)(-(value + 1)) + 1 : (unsigned long)value;
    int i = 0;
    do {
        int d = (int)(v % (unsigned long)base);
        tmp[i++] = (char)(d < 10 ? '0' + d : 'a' + d - 10);
        v /= (unsigned long)base;
    } while (v);
    int o = 0;
    if (value < 0 && base == 10) {
        buf[o++] = '-';
    }
    while (i) {
        buf[o++] = tmp[--i];
    }
    buf[o] = '\0';
    return buf;
}

/* The Crypto library's random generator, backed by the OS (hardware RNG on
 * the device, getrandom() on the host) instead of its own entropy pool. */
#include <RNG.h>

#include "mc_base.h"

RNGClass RNG;

RNGClass::RNGClass() : credits(0), firstSave(0), initialized(0), trngPending(0), timer(0), timeout(0), count(0), trngPosn(0)
{
}

RNGClass::~RNGClass()
{
}

void RNGClass::rand(uint8_t *data, size_t len)
{
    mc_random(data, len);
}

bool RNGClass::available(size_t) const
{
    return true;
}
