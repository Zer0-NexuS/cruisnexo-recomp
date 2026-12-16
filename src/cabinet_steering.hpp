#pragma once
#include <algorithm>
#include <cstdint>

namespace cabinet_steering {

// Exotica 2.4 keeps the operator's integer steering calibration in C32 short-float form.
// Return -1 until a usable 8-bit calibration value is loaded.
inline int calibrated_value(std::uint32_t word) {
    if (word == 0x80000000) return 0;
    const unsigned exponent = word >> 24;
    if (exponent > 7 || (word & 0x800000)) return -1;
    const unsigned mantissa = (word & 0x7fffff) | 0x800000;
    const unsigned shift = 23 - exponent;
    const int value = int(mantissa >> shift);
    if ((mantissa & ((1u << shift) - 1)) || value > 255) return -1;
    return value;
}

inline std::uint16_t sample(std::uint8_t position, std::uint32_t filtered,
                           std::uint32_t low_word, std::uint32_t center_word,
                           std::uint32_t high_word) {
    const int center = calibrated_value(center_word);
    if (center < 5 || center > 250 || filtered > 255) return position;

    int target = center;
    if (position < 128) {
        const int low = calibrated_value(low_word);
        if (low < 0 || low >= center) return position;
        target -= ((center - low) * (128 - position) + 64) / 128;
    } else if (position > 128) {
        const int high = calibrated_value(high_word);
        if (high <= center) return position;
        target += ((high - center) * (position - 128) + 63) / 127;
    }

    // The original filter truncates each update. Drive it toward the mapped
    // position so a held input settles at the same count from either direction.
    const int correction = std::clamp(2 * (target - int(filtered)), -4, 4);
    // The original ADC read retains ten bits, including the guard counts
    // above an operator-calibrated endpoint of 255.
    return std::uint16_t(std::max(0, target + 1 + correction));
}

}
