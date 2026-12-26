#ifndef EXAMPLE_CALCULATOR_HPP
#define EXAMPLE_CALCULATOR_HPP

#include <cstdint>

namespace calculator {
    std::int32_t add(std::int32_t a, std::int32_t b);
    double add(double a, double b) noexcept;
}

#endif
