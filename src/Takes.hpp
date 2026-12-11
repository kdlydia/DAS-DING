#pragma once

#include "MayaFlux/Transitive/Reflect/Describe.hpp"

#include <cmath>
#include <format>
#include <string>
#include <vector>

/**
 * @file Takes.hpp
 * @brief What the Python overtone trainer (vtl-kit/overtone) kept of a take, read to compare.
 *
 * Each take folder holds you.wav (the singer, 44.1 kHz) and result.json. Only the keys
 * below are read from result.json.
 */

namespace takes {

/** @brief One rung of the trainer's ladder. */
struct SavedStep {
    uint32_t n {};
    uint32_t index {};
    /** How far harmonic n rose over the others (h4 up) in the trainer's render, dB. */
    double rendered {};
};

MF_DESCRIBE(SavedStep)

struct SavedTake {
    std::string id;
    /** Pitch of the held note (Praat), Hz. */
    double f0 {};
    std::string note;
    /** F1, F2, F3 (Praat), Hz. */
    std::vector<double> formants;
    /** Nearest JD3 vowel to the singer's. */
    std::string vowel;
    /** Harmonic nearest the singer's F2. */
    uint32_t n0 {};
    std::vector<SavedStep> steps;
};

MF_DESCRIBE(SavedTake)

/** @brief "G3 +24c": the nearest note, and the cents off it when more than 15. */
[[nodiscard]] inline std::string note_name(double f)
{
    static constexpr std::array<const char*, 12> names { "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B" };
    if (!(f > 0.0)) {
        return "-";
    }
    const double m = 69.0 + 12.0 * std::log2(f / 440.0);
    const auto r = static_cast<int>(std::lround(m));
    auto out = std::format("{}{}", names[static_cast<size_t>(((r % 12) + 12) % 12)], r / 12 - 1);
    const double cents = (m - r) * 100.0;
    if (std::abs(cents) > 15.0) {
        out += std::format(" {:+d}c", static_cast<int>(std::lround(cents)));
    }
    return out;
}

} // namespace takes

#include "Takes.describe.hpp"
