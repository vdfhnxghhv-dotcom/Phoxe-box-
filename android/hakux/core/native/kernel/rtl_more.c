/*
 * hakuX native core — the rest of the Xbox runtime library.
 *
 * rtl.c holds the critical-section hot paths and the ANSI/Unicode conversions
 * titles use at boot; this file is the long tail of counted-string, numeric,
 * stack-walk and assertion exports. It is separate so the fast file stays
 * small (and so rtl.c itself is untouched). The layouts are the Xbox ones:
 * ANSI_STRING / UNICODE_STRING { USHORT Length, MaximumLength; PVOID Buffer },
 * lengths in bytes, and CONTEXT's integer registers at 0x208..0x234.
 */
#include "native/kernel/kernel.h"
#include "native/kernel/rtl_case.h"

#include <stdio.h>
#include <string.h>

#define STATUS_BUFFER_OVERFLOW  0x80000005u
#define STATUS_BUFFER_TOO_SMALL 0xC0000023u
#define STATUS_INVALID_PARAMETER NC_STATUS_INVALID_PARAMETER

/* ---------------------------------------------------------------- strings */

static uint16_t s_len(NcKernel *k, uint32_t s)
{
    return s ? *(uint16_t *)nc_vm_host(k->vm, s) : 0;
}

static uint16_t s_max(NcKernel *k, uint32_t s)
{
    return s ? *(uint16_t *)nc_vm_host(k->vm, s + 2) : 0;
}

static uint32_t s_buf(NcKernel *k, uint32_t s)
{
    return s ? nc_vm_rd32(k->vm, s + 4) : 0;
}

static void s_set(NcKernel *k, uint32_t s, uint16_t len, uint16_t max, uint32_t buf)
{
    if (!s) {
        return;
    }
    *(uint16_t *)nc_vm_host(k->vm, s) = len;
    *(uint16_t *)nc_vm_host(k->vm, s + 2) = max;
    nc_vm_wr32(k->vm, s + 4, buf);
}

/* The same pool header as ExAllocatePool / rtl.c's string buffers. */
static uint32_t s_alloc(NcKernel *k, uint32_t size)
{
    const uint32_t h = nc_pool_alloc(k, size + 16);
    if (!h) {
        return 0;
    }
    nc_vm_wr32(k->vm, h, size);
    return h + 16;
}

/* A NUL-terminated guest ANSI string, stopping at an unmapped page. */
static const char *cstr(NcKernel *k, uint32_t va, char *buf, size_t cap)
{
    size_t n = 0;
    if (!va || !cap) {
        return "";
    }
    for (; n + 1 < cap; n++) {
        if ((!n || !((va + n) & (NC_PAGE - 1))) && nc_vm_phys(k->vm, va + (uint32_t)n) == UINT32_MAX) {
            break;
        }
        char c = *(const char *)nc_vm_host(k->vm, va + (uint32_t)n);
        if (!c) {
            break;
        }
        buf[n] = c;
    }
    buf[n] = 0;
    return buf;
}

/* RtlAppendStringToString(Destination, Source) */
static uint64_t RtlAppendStringToString(NcKernel *k, NcFrame *f, const uint32_t *a)
{
    if (!a[0] || !a[1]) {
        return STATUS_INVALID_PARAMETER;
    }
    const uint16_t len = s_len(k, a[0]), add = s_len(k, a[1]), max = s_max(k, a[0]);
    if ((uint32_t)len + add > max) {
        return STATUS_BUFFER_TOO_SMALL;
    }
    if (add) {
        memcpy(nc_vm_host(k->vm, s_buf(k, a[0]) + len), nc_vm_host(k->vm, s_buf(k, a[1])), add);
    }
    s_set(k, a[0], (uint16_t)(len + add), max, s_buf(k, a[0]));
    return NC_STATUS_SUCCESS;
}

/* RtlAppendUnicodeStringToString(Destination, Source): as above, 16-bit chars. */
static uint64_t RtlAppendUnicodeStringToString(NcKernel *k, NcFrame *f, const uint32_t *a)
{
    if (!a[0] || !a[1]) {
        return STATUS_INVALID_PARAMETER;
    }
    const uint16_t len = s_len(k, a[0]), add = s_len(k, a[1]) & ~1u, max = s_max(k, a[0]);
    if ((uint32_t)len + add > max) {
        return STATUS_BUFFER_TOO_SMALL;
    }
    if (add) {
        memcpy(nc_vm_host(k->vm, s_buf(k, a[0]) + len), nc_vm_host(k->vm, s_buf(k, a[1])), add);
    }
    s_set(k, a[0], (uint16_t)(len + add), max, s_buf(k, a[0]));
    return NC_STATUS_SUCCESS;
}

/* RtlAppendUnicodeToString(Destination, Source): Source is a NUL-terminated PCWSTR. */
static uint64_t RtlAppendUnicodeToString(NcKernel *k, NcFrame *f, const uint32_t *a)
{
    if (!a[0]) {
        return STATUS_INVALID_PARAMETER;
    }
    const uint16_t len = s_len(k, a[0]), max = s_max(k, a[0]);
    uint32_t add = 0;
    if (a[1]) {
        while (add + 2 <= 0x10000) {
            const uint32_t va = a[1] + add;
            if (!(add & (NC_PAGE - 1)) && nc_vm_phys(k->vm, va) == UINT32_MAX) {
                break;
            }
            if (!*(const uint16_t *)nc_vm_host(k->vm, va)) {
                break;
            }
            add += 2;
        }
    }
    if ((uint32_t)len + add > max) {
        return STATUS_BUFFER_TOO_SMALL;
    }
    if (add) {
        memcpy(nc_vm_host(k->vm, s_buf(k, a[0]) + len), nc_vm_host(k->vm, a[1]), add);
    }
    s_set(k, a[0], (uint16_t)(len + add), max, s_buf(k, a[0]));
    return NC_STATUS_SUCCESS;
}

static uint64_t copy_string(NcKernel *k, uint32_t dst, uint32_t src, bool unicode)
{
    if (!dst || !src) {
        return STATUS_INVALID_PARAMETER;
    }
    const uint16_t max = s_max(k, dst);
    uint16_t n = s_len(k, src);
    if (unicode) {
        n &= ~1u;
    }
    if (n > max) {
        n = max;
    }
    if (n) {
        memcpy(nc_vm_host(k->vm, s_buf(k, dst)), nc_vm_host(k->vm, s_buf(k, src)), n);
    }
    s_set(k, dst, n, max, s_buf(k, dst));
    return 0;
}

/* RtlCopyString(DestinationString, SourceString) */
static uint64_t RtlCopyString(NcKernel *k, NcFrame *f, const uint32_t *a)
{
    return copy_string(k, a[0], a[1], false);
}

/* RtlCopyUnicodeString(DestinationString, SourceString) */
static uint64_t RtlCopyUnicodeString(NcKernel *k, NcFrame *f, const uint32_t *a)
{
    return copy_string(k, a[0], a[1], true);
}

static int32_t compare_unicode(NcKernel *k, uint32_t s1, uint32_t s2, bool nocase)
{
    const uint16_t *p1 = nc_vm_host(k->vm, s_buf(k, s1)), *p2 = nc_vm_host(k->vm, s_buf(k, s2));
    const uint16_t n1 = s_len(k, s1) / 2, n2 = s_len(k, s2) / 2;
    for (uint16_t i = 0; i < n1 && i < n2; i++) {
        const uint16_t c1 = nocase ? nc_rtl_upcase(p1[i]) : p1[i];
        const uint16_t c2 = nocase ? nc_rtl_upcase(p2[i]) : p2[i];
        if (c1 != c2) {
            return (int32_t)c1 - (int32_t)c2;
        }
    }
    return (int32_t)n1 - (int32_t)n2;
}

/* RtlCompareUnicodeString(String1, String2, CaseInSensitive) -> LONG */
static uint64_t RtlCompareUnicodeString(NcKernel *k, NcFrame *f, const uint32_t *a)
{
    if (!a[0] || !a[1]) {
        return 0;
    }
    return (uint32_t)compare_unicode(k, a[0], a[1], (a[2] & 0xff) != 0);
}

/* RtlEqualUnicodeString(String1, String2, CaseInSensitive) -> BOOLEAN */
static uint64_t RtlEqualUnicodeString(NcKernel *k, NcFrame *f, const uint32_t *a)
{
    return a[0] && a[1] && s_len(k, a[0]) == s_len(k, a[1]) &&
           compare_unicode(k, a[0], a[1], (a[2] & 0xff) != 0) == 0;
}

/* RtlCreateUnicodeString(DestinationString, SourceString): allocate and copy
 * a NUL-terminated PCWSTR, as RtlInitUnicodeString does for static strings. */
static uint64_t RtlCreateUnicodeString(NcKernel *k, NcFrame *f, const uint32_t *a)
{
    if (!a[0] || !a[1]) {
        return 0;
    }
    uint32_t n = 0;
    while (n + 2 <= 0x10000) {
        const uint32_t va = a[1] + n;
        if (!(n & (NC_PAGE - 1)) && nc_vm_phys(k->vm, va) == UINT32_MAX) {
            break;
        }
        if (!*(const uint16_t *)nc_vm_host(k->vm, va)) {
            break;
        }
        n += 2;
    }
    const uint32_t buf = s_alloc(k, n + 2);
    if (!buf) {
        return 0;
    }
    if (n) {
        memcpy(nc_vm_host(k->vm, buf), nc_vm_host(k->vm, a[1]), n);
    }
    *(uint16_t *)nc_vm_host(k->vm, buf + n) = 0;
    s_set(k, a[0], (uint16_t)n, (uint16_t)(n + 2), buf);
    return 1;
}

/* The inverse of rtl_case.h's upcase for the simple one-to-one ranges. */
static uint16_t downcase(uint16_t c)
{
    if (c >= 'A' && c <= 'Z') {
        return (uint16_t)(c + 32);
    }
    if (c == 0x39C) {
        return 0xB5;
    }
    if (c >= 0xC0 && c <= 0xDE && c != 0xD7) {
        return (uint16_t)(c + 32);
    }
    if (c >= 0x391 && c <= 0x3AB && c != 0x3A2) {
        return (uint16_t)(c + 32);
    }
    if (c >= 0x410 && c <= 0x42F) {
        return (uint16_t)(c + 32);
    }
    if (c >= 0x400 && c <= 0x40F) {
        return (uint16_t)(c + 80);
    }
    if (c >= 0xFF21 && c <= 0xFF3A) {
        return (uint16_t)(c + 32);
    }
    return c;
}

/* RtlDowncaseUnicodeChar(SourceCharacter) */
static uint64_t RtlDowncaseUnicodeChar(NcKernel *k, NcFrame *f, const uint32_t *a)
{
    return downcase((uint16_t)a[0]);
}

/* RtlDowncaseUnicodeString(Destination, Source, AllocateDestinationString) */
static uint64_t RtlDowncaseUnicodeString(NcKernel *k, NcFrame *f, const uint32_t *a)
{
    if (!a[0] || !a[1]) {
        return STATUS_INVALID_PARAMETER;
    }
    const uint16_t n = s_len(k, a[1]) & ~1u;
    uint32_t buf = s_buf(k, a[0]);
    uint16_t max = s_max(k, a[0]);
    if (a[2] & 0xff) {
        max = n;
        buf = s_alloc(k, max);
        if (!buf) {
            return NC_STATUS_NO_MEMORY;
        }
    } else if (max < n) {
        return STATUS_BUFFER_OVERFLOW;
    }
    const uint16_t *src = nc_vm_host(k->vm, s_buf(k, a[1]));
    uint16_t *dst = nc_vm_host(k->vm, buf);
    for (uint16_t i = 0; i < n / 2; i++) {
        dst[i] = downcase(src[i]);
    }
    s_set(k, a[0], n, max, buf);
    return NC_STATUS_SUCCESS;
}

/* --------------------------------------------------------- code-page strings */

/* RtlMultiByteToUnicodeN(UnicodeString, MaxBytes, BytesInUnicodeString,
 * MultiByteString, BytesInMultiByteString): the Xbox's code page is treated
 * as Latin-1, as in rtl.c's ANSI conversions. */
static uint64_t RtlMultiByteToUnicodeN(NcKernel *k, NcFrame *f, const uint32_t *a)
{
    const uint32_t n = a[4] < a[1] / 2 ? a[4] : a[1] / 2;
    const uint8_t *src = nc_vm_host(k->vm, a[3]);
    uint16_t *dst = nc_vm_host(k->vm, a[0]);
    for (uint32_t i = 0; i < n; i++) {
        dst[i] = src[i];
    }
    if (a[2]) {
        nc_vm_wr32(k->vm, a[2], n * 2);
    }
    return NC_STATUS_SUCCESS;
}

static uint64_t RtlMultiByteToUnicodeSize(NcKernel *k, NcFrame *f, const uint32_t *a)
{
    if (a[0]) {
        nc_vm_wr32(k->vm, a[0], a[2] * 2);
    }
    return NC_STATUS_SUCCESS;
}

static uint64_t RtlUnicodeToMultiByteN(NcKernel *k, NcFrame *f, const uint32_t *a)
{
    const uint32_t n = a[4] / 2 < a[1] ? a[4] / 2 : a[1];
    const uint16_t *src = nc_vm_host(k->vm, a[3]);
    uint8_t *dst = nc_vm_host(k->vm, a[0]);
    for (uint32_t i = 0; i < n; i++) {
        dst[i] = src[i] < 0x100 ? (uint8_t)src[i] : '?';
    }
    if (a[2]) {
        nc_vm_wr32(k->vm, a[2], n);
    }
    return NC_STATUS_SUCCESS;
}

static uint64_t RtlUnicodeToMultiByteSize(NcKernel *k, NcFrame *f, const uint32_t *a)
{
    if (a[0]) {
        nc_vm_wr32(k->vm, a[0], a[2] / 2);
    }
    return NC_STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ numbers */

static int digit_of(char c)
{
    if (c >= '0' && c <= '9') {
        return c - '0';
    }
    if (c >= 'a' && c <= 'z') {
        return c - 'a' + 10;
    }
    if (c >= 'A' && c <= 'Z') {
        return c - 'A' + 10;
    }
    return -1;
}

static uint32_t parse_number(const char *s, uint32_t base, uint32_t *out)
{
    while (*s == ' ' || *s == '\t') {
        s++;
    }
    bool neg = false;
    if (*s == '+' || *s == '-') {
        neg = *s++ == '-';
    }
    if (!base) {
        base = 10;
        if (s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) {
            base = 16;
            s += 2;
        }
    }
    if (base < 2 || base > 36) {
        return STATUS_INVALID_PARAMETER;
    }
    uint32_t v = 0;
    unsigned n = 0;
    for (; *s; s++, n++) {
        const int d = digit_of(*s);
        if (d < 0 || (uint32_t)d >= base) {
            break;
        }
        v = v * base + (uint32_t)d;
    }
    if (!n) {
        return STATUS_INVALID_PARAMETER;
    }
    *out = neg ? 0u - v : v;
    return NC_STATUS_SUCCESS;
}

/* RtlCharToInteger(String, Base, Value) */
static uint64_t RtlCharToInteger(NcKernel *k, NcFrame *f, const uint32_t *a)
{
    char buf[64];
    uint32_t v = 0;
    const uint32_t st = parse_number(cstr(k, a[0], buf, sizeof(buf)), a[1], &v);
    if (st == NC_STATUS_SUCCESS && a[2]) {
        nc_vm_wr32(k->vm, a[2], v);
    }
    return st;
}

/* RtlUnicodeStringToInteger(String, Base, Value) */
static uint64_t RtlUnicodeStringToInteger(NcKernel *k, NcFrame *f, const uint32_t *a)
{
    if (!a[0]) {
        return STATUS_INVALID_PARAMETER;
    }
    char buf[64];
    size_t n = 0;
    const uint16_t *w = nc_vm_host(k->vm, s_buf(k, a[0]));
    const uint16_t len = s_len(k, a[0]) / 2;
    for (uint16_t i = 0; i < len && n + 1 < sizeof(buf); i++) {
        buf[n++] = w[i] < 0x100 ? (char)w[i] : '?';
    }
    buf[n] = 0;
    uint32_t v = 0;
    const uint32_t st = parse_number(buf, a[1], &v);
    if (st == NC_STATUS_SUCCESS && a[2]) {
        nc_vm_wr32(k->vm, a[2], v);
    }
    return st;
}

static const char *format_number(uint32_t value, uint32_t base, char *out, size_t cap)
{
    char tmp[32];
    size_t n = 0;
    if (!base) {
        base = 10;
    }
    if (base < 2 || base > 36 || cap < 2) {
        return "";
    }
    do {
        tmp[n++] = "0123456789abcdefghijklmnopqrstuvwxyz"[value % base];
        value /= base;
    } while (value && n < sizeof(tmp));
    for (size_t i = 0; i < n && i + 1 < cap; i++) {
        out[i] = tmp[n - 1 - i];
    }
    out[n < cap - 1 ? n : cap - 1] = 0;
    return out;
}

/* RtlIntegerToChar(Value, Base, OutputLength, String) */
static uint64_t RtlIntegerToChar(NcKernel *k, NcFrame *f, const uint32_t *a)
{
    const int32_t out_len = (int32_t)a[2];
    if (!a[3] || out_len <= 0 || (a[1] && (a[1] < 2 || a[1] > 36))) {
        return STATUS_INVALID_PARAMETER;
    }
    char buf[32];
    const char *s = format_number(a[0], a[1], buf, sizeof(buf));
    const size_t n = strlen(s) + 1;
    if (n > (size_t)out_len) {
        return STATUS_BUFFER_TOO_SMALL;
    }
    memcpy(nc_vm_host(k->vm, a[3]), s, n);
    return NC_STATUS_SUCCESS;
}

/* RtlIntegerToUnicodeString(Value, Base, String) */
static uint64_t RtlIntegerToUnicodeString(NcKernel *k, NcFrame *f, const uint32_t *a)
{
    if (!a[2] || (a[1] && (a[1] < 2 || a[1] > 36))) {
        return STATUS_INVALID_PARAMETER;
    }
    char buf[32];
    const char *s = format_number(a[0], a[1], buf, sizeof(buf));
    const uint16_t n = (uint16_t)(strlen(s) * 2);
    uint32_t str = a[2], wbuf = s_buf(k, str);
    uint16_t max = s_max(k, str);
    if (max < n + 2) {
        wbuf = s_alloc(k, n + 2);
        if (!wbuf) {
            return NC_STATUS_NO_MEMORY;
        }
        max = n + 2;
    }
    uint16_t *dst = nc_vm_host(k->vm, wbuf);
    for (uint16_t i = 0; i < n / 2; i++) {
        dst[i] = (uint8_t)s[i];
    }
    dst[n / 2] = 0;
    s_set(k, str, n, max, wbuf);
    return NC_STATUS_SUCCESS;
}

/* RtlExtendedIntegerMultiply(Multiplicand, Multiplier) -> LARGE_INTEGER */
static uint64_t RtlExtendedIntegerMultiply(NcKernel *k, NcFrame *f, const uint32_t *a)
{
    const uint64_t value = (uint64_t)a[0] | ((uint64_t)a[1] << 32);
    const int64_t multiplier = (int32_t)a[2];
    return value * (uint64_t)multiplier;
}

/* RtlExtendedLargeIntegerDivide(Dividend, Divisor, Remainder) -> quotient.
 * The divisor is a ULONG, so this is an unsigned 64/32 divide as NT's. */
static uint64_t RtlExtendedLargeIntegerDivide(NcKernel *k, NcFrame *f, const uint32_t *a)
{
    const uint64_t value = (uint64_t)a[0] | ((uint64_t)a[1] << 32);
    const uint32_t div = a[2];
    if (!div) {
        if (a[3]) {
            nc_vm_wr32(k->vm, a[3], 0);
        }
        return 0;
    }
    const uint64_t q = value / div;
    if (a[3]) {
        nc_vm_wr32(k->vm, a[3], (uint32_t)(value % div));
    }
    return q;
}

/* RtlExtendedMagicDivide(Dividend, MagicDivisor, ShiftCount): the compiler's
 * division-by-constant helper, (Dividend * Magic) >> (64 + Shift). The
 * dividend's sign is handled separately and the magic is unsigned. */
static uint64_t RtlExtendedMagicDivide(NcKernel *k, NcFrame *f, const uint32_t *a)
{
    const int64_t d = (int64_t)((uint64_t)a[0] | ((uint64_t)a[1] << 32));
    const uint64_t m = (uint64_t)a[2] | ((uint64_t)a[3] << 32);
    const int shift = (int8_t)a[4];
    const bool neg = d < 0;
    const uint64_t mag = neg ? 0u - (uint64_t)d : (uint64_t)d;
    const __int128 p = (__int128)mag * m;
    uint64_t r;
    if (shift > 63) {
        r = 0;
    } else if (shift <= -64) {
        r = (uint64_t)p;
    } else {
        r = (uint64_t)(p >> (64 + shift));
    }
    return neg ? 0u - r : r;
}

/* RtlMapGenericMask(AccessMask, GenericMapping) */
static uint64_t RtlMapGenericMask(NcKernel *k, NcFrame *f, const uint32_t *a)
{
    if (!a[0] || !a[1]) {
        return 0;
    }
    uint32_t mask = nc_vm_rd32(k->vm, a[0]);
    const uint32_t gr = nc_vm_rd32(k->vm, a[1]), gw = nc_vm_rd32(k->vm, a[1] + 4);
    const uint32_t ge = nc_vm_rd32(k->vm, a[1] + 8), ga = nc_vm_rd32(k->vm, a[1] + 0xC);
    if (mask & 0x80000000u) {
        mask |= gr;
    }
    if (mask & 0x40000000u) {
        mask |= gw;
    }
    if (mask & 0x20000000u) {
        mask |= ge;
    }
    if (mask & 0x10000000u) {
        mask |= ga;
    }
    nc_vm_wr32(k->vm, a[0], mask & 0x0FFFFFFFu);
    return 0;
}

/* ----------------------------------------------------------- context / stack */

/* RtlCaptureContext(ContextRecord): the integer and control registers of the
 * guest call, in CONTEXT's x86 layout (FloatSave 0x04, Ebp 0x220 .. Ss 0x234). */
static uint64_t RtlCaptureContext(NcKernel *k, NcFrame *f, const uint32_t *a)
{
    if (!a[0]) {
        return 0;
    }
    uint8_t *c = nc_vm_host(k->vm, a[0]);
    memset(c, 0, 0x238);
    nc_wr32(c, 0x10007u); /* CONTEXT_i386 | CONTROL | INTEGER | SEGMENTS */
    static const int regs[8] = {NC_EAX, NC_ECX, NC_EDX, NC_EBX, NC_ESP, NC_EBP, NC_ESI, NC_EDI};
    static const uint32_t off[8] = {0x21C, 0x218, 0x214, 0x210, 0x230, 0x220, 0x20C, 0x208};
    for (unsigned i = 0; i < 8; i++) {
        nc_wr32(c + off[i], nc_frame_gpr(f, regs[i]));
    }
    nc_wr32(c + 0x224, nc_frame_eip(f));
    nc_wr32(c + 0x228, 0x23); /* user CS */
    nc_wr32(c + 0x22C, nc_frame_eflags(f));
    nc_wr32(c + 0x234, 0x2B); /* user SS */
    return 0;
}

/* The return address chain: the kernel call's own return first, then the
 * frame pointers the compiler left behind. */
static unsigned frame_chain(NcKernel *k, NcFrame *f, uint32_t *out, unsigned cap)
{
    unsigned n = 0;
    const uint32_t esp = nc_frame_gpr(f, NC_ESP);
    if (nc_vm_phys(k->vm, esp) != UINT32_MAX) {
        out[n++] = nc_vm_rd32(k->vm, esp);
    }
    uint32_t bp = nc_frame_gpr(f, NC_EBP);
    for (unsigned d = 0; n < cap && d < 32; d++) {
        if (!bp || nc_vm_phys(k->vm, bp) == UINT32_MAX || nc_vm_phys(k->vm, bp + 4) == UINT32_MAX) {
            break;
        }
        const uint32_t up = nc_vm_rd32(k->vm, bp);
        out[n++] = nc_vm_rd32(k->vm, bp + 4);
        if (up <= bp) {
            break;
        }
        bp = up;
    }
    return n;
}

/* RtlCaptureStackBackTrace(FramesToSkip, FramesToCapture, BackTrace, Hash) */
static uint64_t RtlCaptureStackBackTrace(NcKernel *k, NcFrame *f, const uint32_t *a)
{
    uint32_t addrs[40];
    const unsigned avail = frame_chain(k, f, addrs, sizeof(addrs) / sizeof(addrs[0]));
    const unsigned skip = a[0] < avail ? a[0] : avail;
    uint32_t n = a[1] < avail - skip ? a[1] : avail - skip;
    if (n > 32) {
        n = 32;
    }
    uint32_t hash = 0;
    if (a[2]) {
        for (unsigned i = 0; i < n; i++) {
            nc_vm_wr32(k->vm, a[2] + 4 * i, addrs[skip + i]);
            hash = (hash << 3) ^ (hash >> 29) ^ addrs[skip + i];
        }
    }
    if (a[3]) {
        nc_vm_wr32(k->vm, a[3], hash);
    }
    return n;
}

/* RtlWalkFrameChain(Callers, Count, Flags) */
static uint64_t RtlWalkFrameChain(NcKernel *k, NcFrame *f, const uint32_t *a)
{
    uint32_t addrs[40];
    const unsigned n0 = frame_chain(k, f, addrs, sizeof(addrs) / sizeof(addrs[0]));
    const uint32_t n = a[1] < n0 ? a[1] : n0;
    if (a[0]) {
        for (uint32_t i = 0; i < n; i++) {
            nc_vm_wr32(k->vm, a[0] + 4 * i, addrs[i]);
        }
    }
    return n;
}

/* RtlGetCallersAddress(CallersAddress, CallersCaller) */
static uint64_t RtlGetCallersAddress(NcKernel *k, NcFrame *f, const uint32_t *a)
{
    uint32_t addrs[4];
    const unsigned n = frame_chain(k, f, addrs, 4);
    if (a[0]) {
        nc_vm_wr32(k->vm, a[0], n > 0 ? addrs[0] : 0);
    }
    if (a[1]) {
        nc_vm_wr32(k->vm, a[1], n > 1 ? addrs[1] : 0);
    }
    return 0;
}

/* --------------------------------------------------------------- diagnostics */

/* No kernel debugger is attached: report and carry on. */
static uint64_t RtlAssert(NcKernel *k, NcFrame *f, const uint32_t *a)
{
    char expr[256], file[256], msg[256];
    nc_log("hakuX-native-dbg", "assert %s:%u %s%s%s", cstr(k, a[1], file, sizeof(file)), a[2],
           cstr(k, a[0], expr, sizeof(expr)), a[3] ? ": " : "", a[3] ? cstr(k, a[3], msg, sizeof(msg)) : "");
    return 0;
}

static uint64_t RtlRip(NcKernel *k, NcFrame *f, const uint32_t *a)
{
    char api[256], expr[256], msg[256];
    nc_log("hakuX-native-dbg", "rip %s %s%s%s", cstr(k, a[0], api, sizeof(api)),
           cstr(k, a[1], expr, sizeof(expr)), a[2] ? ": " : "", a[2] ? cstr(k, a[2], msg, sizeof(msg)) : "");
    return 0;
}

static uint64_t RtlUlongByteSwap(NcKernel *k, NcFrame *f, const uint32_t *a)
{
    return __builtin_bswap32(a[0]);
}

static uint64_t RtlUshortByteSwap(NcKernel *k, NcFrame *f, const uint32_t *a)
{
    return (uint16_t)__builtin_bswap16((uint16_t)a[0]);
}

void nc_rtl_more_register(NcKernel *k)
{
    nc_kernel_impl(k, "RtlAppendStringToString", RtlAppendStringToString);
    nc_kernel_impl(k, "RtlAppendUnicodeStringToString", RtlAppendUnicodeStringToString);
    nc_kernel_impl(k, "RtlAppendUnicodeToString", RtlAppendUnicodeToString);
    nc_kernel_impl(k, "RtlCompareUnicodeString", RtlCompareUnicodeString);
    nc_kernel_impl(k, "RtlCopyString", RtlCopyString);
    nc_kernel_impl(k, "RtlCopyUnicodeString", RtlCopyUnicodeString);
    nc_kernel_impl(k, "RtlCreateUnicodeString", RtlCreateUnicodeString);
    nc_kernel_impl(k, "RtlDowncaseUnicodeChar", RtlDowncaseUnicodeChar);
    nc_kernel_impl(k, "RtlDowncaseUnicodeString", RtlDowncaseUnicodeString);
    nc_kernel_impl(k, "RtlEqualUnicodeString", RtlEqualUnicodeString);
    nc_kernel_impl(k, "RtlMultiByteToUnicodeN", RtlMultiByteToUnicodeN);
    nc_kernel_impl(k, "RtlMultiByteToUnicodeSize", RtlMultiByteToUnicodeSize);
    nc_kernel_impl(k, "RtlCharToInteger", RtlCharToInteger);
    nc_kernel_impl(k, "RtlUnicodeStringToInteger", RtlUnicodeStringToInteger);
    nc_kernel_impl(k, "RtlIntegerToChar", RtlIntegerToChar);
    nc_kernel_impl(k, "RtlIntegerToUnicodeString", RtlIntegerToUnicodeString);
    nc_kernel_impl(k, "RtlExtendedIntegerMultiply", RtlExtendedIntegerMultiply);
    nc_kernel_impl(k, "RtlExtendedLargeIntegerDivide", RtlExtendedLargeIntegerDivide);
    nc_kernel_impl(k, "RtlExtendedMagicDivide", RtlExtendedMagicDivide);
    nc_kernel_impl(k, "RtlMapGenericMask", RtlMapGenericMask);
    nc_kernel_impl(k, "RtlCaptureContext", RtlCaptureContext);
    nc_kernel_impl(k, "RtlCaptureStackBackTrace", RtlCaptureStackBackTrace);
    nc_kernel_impl(k, "RtlWalkFrameChain", RtlWalkFrameChain);
    nc_kernel_impl(k, "RtlGetCallersAddress", RtlGetCallersAddress);
    nc_kernel_impl(k, "RtlAssert", RtlAssert);
    nc_kernel_impl(k, "RtlRip", RtlRip);
    nc_kernel_impl(k, "RtlUlongByteSwap", RtlUlongByteSwap);
    nc_kernel_impl(k, "RtlUshortByteSwap", RtlUshortByteSwap);
    nc_kernel_impl(k, "RtlUnicodeToMultiByteN", RtlUnicodeToMultiByteN);
    nc_kernel_impl(k, "RtlUnicodeToMultiByteSize", RtlUnicodeToMultiByteSize);
}
