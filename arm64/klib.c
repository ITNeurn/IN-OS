// klib.c — 裸机 libc 替代 + printf (输出经 cons_putc 抽象)
#include "inOS.h"

void *kmemset(void *dst, int c, unsigned long n) {
    unsigned char *d = (unsigned char*)dst;
    while (n--) *d++ = (unsigned char)c;
    return dst;
}
void *kmemcpy(void *dst, const void *src, unsigned long n) {
    unsigned char *d = (unsigned char*)dst; const unsigned char *s = (const unsigned char*)src;
    while (n--) *d++ = *s++;
    return dst;
}
int kstrcmp(const char *a, const char *b) {
    while (*a && *a == *b) { a++; b++; }
    return (int)(unsigned char)*a - (int)(unsigned char)*b;
}
int katoi(const char *s) {
    int sign = 1, v = 0;
    while (*s == ' ' || *s == '\t') s++;
    if (*s == '-') { sign = -1; s++; } else if (*s == '+') s++;
    while (*s >= '0' && *s <= '9') { v = v * 10 + (*s - '0'); s++; }
    return v * sign;
}
unsigned long kstrtoul(const char *s, int base) {
    unsigned long v = 0;
    while (*s == ' ' || *s == '\t') s++;
    if (base == 0 || base == 16) {
        if (s[0]=='0' && (s[1]=='x'||s[1]=='X')) { s += 2; base = 16; }
        else if (base == 0) base = 10;
    }
    while (*s) {
        int d;
        if (*s >= '0' && *s <= '9') d = *s - '0';
        else if (*s >= 'a' && *s <= 'f') d = *s - 'a' + 10;
        else if (*s >= 'A' && *s <= 'F') d = *s - 'A' + 10;
        else break;
        if (d >= base) break;
        v = v * base + d; s++;
    }
    return v;
}

void kprintf(const char *fmt, ...) {
    __builtin_va_list ap;
    __builtin_va_start(ap, fmt);
    while (*fmt) {
        if (*fmt != '%') { cons_putc(*fmt++); continue; }
        fmt++;
        int left = 0, zero = 0, width = 0;
        while (*fmt == '-' || *fmt == '0') { if (*fmt == '-') left = 1; else zero = 1; fmt++; }
        while (*fmt >= '0' && *fmt <= '9') { width = width * 10 + (*fmt - '0'); fmt++; }
        int lng = 0; if (*fmt == 'l') { lng = 1; fmt++; }
        char conv = *fmt;
        if (conv == '%') { cons_putc('%'); fmt++; continue; }
        char tmp[64]; int len = 0;
        switch (conv) {
            case 'd': {
                long v = lng ? (long)__builtin_va_arg(ap, long) : (long)__builtin_va_arg(ap, int);
                if (v < 0) { tmp[len++] = '-'; v = -v; }
                unsigned long uv = (unsigned long)v;
                char b[24]; int i = 0; if (uv == 0) b[i++] = '0';
                while (uv > 0) { b[i++] = '0' + (int)(uv % 10); uv /= 10; }
                while (i > 0) tmp[len++] = b[--i];
                break;
            }
            case 'u': {
                unsigned long v = lng ? __builtin_va_arg(ap, unsigned long) : (unsigned long)__builtin_va_arg(ap, unsigned int);
                char b[24]; int i = 0; if (v == 0) b[i++] = '0';
                while (v > 0) { b[i++] = '0' + (int)(v % 10); v /= 10; }
                while (i > 0) tmp[len++] = b[--i];
                break;
            }
            case 'x': case 'X': {
                unsigned long v = lng ? __builtin_va_arg(ap, unsigned long) : (unsigned long)__builtin_va_arg(ap, unsigned int);
                char b[24]; int i = 0; if (v == 0) b[i++] = '0';
                while (v > 0) { int d = (int)(v % 16); b[i++] = d<10?'0'+d:(conv=='X'?'A':'a')+d-10; v /= 16; }
                while (i > 0) tmp[len++] = b[--i];
                break;
            }
            case 's': {
                const char *s = __builtin_va_arg(ap, const char*);
                if (!s) s = "(null)";
                while (*s && len < 63) tmp[len++] = *s++;
                break;
            }
            case 'c': tmp[len++] = (char)__builtin_va_arg(ap, int); break;
            default: tmp[len++] = '?'; break;
        }
        int pad = width - len; if (pad < 0) pad = 0;
        if (!left) while (pad-- > 0) cons_putc(zero ? '0' : ' ');
        for (int i = 0; i < len; i++) cons_putc(tmp[i]);
        if (left) while (pad-- > 0) cons_putc(' ');
        fmt++;
    }
    __builtin_va_end(ap);
}
