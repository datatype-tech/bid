#include "runtime.h"

#include <math.h>

static double checked(double value) {
    bid_clear_error();
    if (!isfinite(value)) bid_fail("math domain or range error");
    return value;
}

double bid_math_sqrt(double value) { return checked(sqrt(value)); }
double bid_math_floor(double value) { return checked(floor(value)); }
double bid_math_ceil(double value) { return checked(ceil(value)); }
double bid_math_round(double value) { return checked(round(value)); }
double bid_math_trunc(double value) { return checked(trunc(value)); }
double bid_math_sin(double value) { return checked(sin(value)); }
double bid_math_cos(double value) { return checked(cos(value)); }
double bid_math_tan(double value) { return checked(tan(value)); }
double bid_math_log(double value) { return checked(log(value)); }
double bid_math_exp(double value) { return checked(exp(value)); }
double bid_math_pow(double x, double y) { return checked(pow(x, y)); }
double bid_math_abs(double value) { return checked(fabs(value)); }
double bid_math_min(double x, double y) { return checked(fmin(x, y)); }
double bid_math_max(double x, double y) { return checked(fmax(x, y)); }
int32_t bid_math_finite(double x) { return isfinite(x) != 0; }
int64_t bid_math_min_int(int64_t a, int64_t b) { return a < b ? a : b; }
int64_t bid_math_max_int(int64_t a, int64_t b) { return a > b ? a : b; }
int64_t bid_math_abs_int(int64_t value) {
    bid_clear_error();
    if (value == INT64_MIN) {
        bid_fail("absolute value out of range");
        return 0;
    }
    return value < 0 ? -value : value;
}
int32_t bid_math_abs_i32(int32_t value) {
    bid_clear_error();
    if (value == INT32_MIN) {
        bid_fail("absolute value out of range");
        return 0;
    }
    return value < 0 ? -value : value;
}
