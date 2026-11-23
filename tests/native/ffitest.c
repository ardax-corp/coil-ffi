// The C functions coil-ffi's tests call (built into libffitest by the Makefile).
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

int64_t add(int64_t a, int64_t b) { return a + b; }
int32_t neg32(int32_t x) { return -x; }
uint8_t low_byte(uint32_t x) { return (uint8_t)x; }
int8_t minus_one8(void) { return -1; }
double scale(double x, int64_t k) { return x * (double)k; }
bool both(bool a, bool b) { return a && b; }
int64_t length(const char *s) { return (int64_t)strlen(s); }
const char *greeting(void) { return "hello from C"; }
void nothing(void) {}

typedef struct { int32_t x; int32_t y; } Point;
typedef struct { Point a; Point b; double weight; } Segment;

Point make_point(int32_t x, int32_t y) { Point p = {x, y}; return p; }
int64_t manhattan(Point p) { return (int64_t)p.x + p.y; }
Segment flip(Segment s) { Segment r = {s.b, s.a, s.weight * 2}; return r; }

int64_t sum_n(int64_t n, ...) {
    va_list ap;
    va_start(ap, n);
    int64_t t = 0;
    for (int64_t i = 0; i < n; i++) {
        t += va_arg(ap, int64_t);
    }
    va_end(ap);
    return t;
}

double mix(int64_t n, ...) {
    va_list ap;
    va_start(ap, n);
    double t = 0;
    for (int64_t i = 0; i < n; i++) {
        t += va_arg(ap, double);
    }
    va_end(ap);
    return t;
}

static int64_t squares[4] = {0, 1, 4, 9};
const int64_t *squares_ptr(void) { return squares; }
