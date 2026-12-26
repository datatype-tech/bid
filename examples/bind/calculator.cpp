#include "calculator.hpp"
#include <limits>
#include <stdexcept>

std::int32_t calculator::add(std::int32_t a, std::int32_t b) {
    auto sum = static_cast<std::int64_t>(a) + b;
    if (sum < std::numeric_limits<std::int32_t>::min() ||
        sum > std::numeric_limits<std::int32_t>::max()) {
        throw std::overflow_error("integer sum out of range");
    }
    return static_cast<std::int32_t>(sum);
}

double calculator::add(double a, double b) noexcept {
    return a + b;
}
