#pragma once

#include "MayaFlux/Kinesis/Discrete/Analysis.hpp"
#include "MayaFlux/Kinesis/Discrete/Resample.hpp"

#include <Eigen/Dense>

#include <algorithm>
#include <cmath>
#include <complex>
#include <numbers>
#include <optional>
#include <span>
#include <stdexcept>
#include <vector>

/**
 * @file Formants.hpp
 * @brief The held note of a sung vowel: where it is, its pitch, and its first three formants.
 *
 * Stands in for the Praat analysis of the overtone trainer (vowel.praat): pitch every 10 ms,
 * the longest voiced stretch within 20 dB of the loudest, its middle 60%, and formants by
 * Burg's method as Praat's "To Formant (burg)" does them (5 formants up to 5500 Hz, 5000 Hz
 * for a voice below 160 Hz, 25 ms Gaussian window, pre-emphasis from 50 Hz).
 */

namespace formants {

struct HeldNote {
    /** First and last sample of the voiced stretch, and of its middle 60%. */
    size_t first {}, end {}, steady_first {}, steady_end {};
    /** Median pitch over the middle 60%, Hz. */
    double f0 {};
    /** Median F1, F2, F3 over the middle 60%, Hz. */
    std::array<double, 3> formants {};
};

/** @brief Burg's coefficients a[0..order], a[0] = 1, of the model x[n] = -sum a[k] x[n-k]. */
[[nodiscard]] inline std::vector<double> burg(std::span<const double> x, size_t order)
{
    const size_t n = x.size();
    std::vector<double> a(order + 1, 0.0);
    a[0] = 1.0;
    if (n <= order + 1) {
        return a;
    }
    std::vector<double> f(x.begin(), x.end());
    std::vector<double> b(x.begin(), x.end());
    double d = 0.0;
    for (double v : x) {
        d += 2.0 * v * v;
    }
    d -= f[0] * f[0] + b[n - 1] * b[n - 1];
    for (size_t k = 0; k < order; ++k) {
        double mu = 0.0;
        for (size_t i = 0; i + k + 1 < n; ++i) {
            mu += f[i + k + 1] * b[i];
        }
        if (d <= 0.0) {
            break;
        }
        mu *= -2.0 / d;
        for (size_t i = 0; i <= (k + 1) / 2; ++i) {
            const double t1 = a[i] + mu * a[k + 1 - i];
            const double t2 = a[k + 1 - i] + mu * a[i];
            a[i] = t1;
            a[k + 1 - i] = t2;
        }
        for (size_t i = 0; i + k + 1 < n; ++i) {
            const double t1 = f[i + k + 1] + mu * b[i];
            const double t2 = b[i] + mu * f[i + k + 1];
            f[i + k + 1] = t1;
            b[i] = t2;
        }
        d = (1.0 - mu * mu) * d - f[k + 1] * f[k + 1] - b[n - k - 2] * b[n - k - 2];
    }
    return a;
}

/** @brief Resonance frequencies of an all-pole model, ascending, between @p low and @p high Hz. */
[[nodiscard]] inline std::vector<double> resonances(const std::vector<double>& a, double rate, double low, double high)
{
    const auto m = static_cast<Eigen::Index>(a.size() - 1);
    Eigen::MatrixXd companion = Eigen::MatrixXd::Zero(m, m);
    for (Eigen::Index i = 0; i < m; ++i) {
        companion(0, i) = -a[static_cast<size_t>(i) + 1];
        if (i > 0) {
            companion(i, i - 1) = 1.0;
        }
    }
    const Eigen::EigenSolver<Eigen::MatrixXd> solver(companion, false);
    std::vector<double> out;
    for (const auto& r : solver.eigenvalues()) {
        if (r.imag() <= 0.0) {
            continue;
        }
        const double f = std::arg(r) * rate / (2.0 * std::numbers::pi);
        if (f > low && f < high) {
            out.push_back(f);
        }
    }
    std::ranges::sort(out);
    return out;
}

[[nodiscard]] inline double median(std::vector<double> v)
{
    if (v.empty()) {
        return 0.0;
    }
    const auto mid = v.begin() + static_cast<std::ptrdiff_t>(v.size() / 2);
    std::ranges::nth_element(v, mid);
    if (v.size() % 2 == 1) {
        return *mid;
    }
    return 0.5 * (*mid + *std::max_element(v.begin(), mid));
}

/**
 * @brief The longest held, pitched stretch of @p x and what was sung there.
 * @throws std::invalid_argument When nothing is held for 0.4 s.
 */
[[nodiscard]] inline HeldNote held_note(std::span<const double> x, double rate)
{
    namespace D = MayaFlux::Kinesis::Discrete;
    const auto window = static_cast<uint32_t>(0.04 * rate);
    const auto hop = static_cast<uint32_t>(0.01 * rate);
    const size_t windows = D::num_windows(x.size(), window, hop);
    if (windows < 40) {
        throw std::invalid_argument("The recording is shorter than half a second.");
    }
    const auto level = D::rms(x, windows, hop, window);
    const auto [strength, lag] = D::periodicity(x, windows, hop, window,
        static_cast<uint32_t>(rate / 800.0), static_cast<uint32_t>(rate / 75.0));

    std::vector<double> db(windows);
    double loudest = -300.0;
    for (size_t i = 0; i < windows; ++i) {
        db[i] = 20.0 * std::log10(level[i] + 1e-12);
        loudest = std::max(loudest, db[i]);
    }
    const auto voiced = [&](size_t i) { return lag[i] > 0 && strength[i] >= 0.5 && db[i] > loudest - 20.0; };
    size_t best_first = 0, best_end = 0;
    for (size_t i = 0; i < windows;) {
        if (!voiced(i)) {
            ++i;
            continue;
        }
        size_t j = i;
        while (j < windows && voiced(j)) {
            ++j;
        }
        if (j - i > best_end - best_first) {
            best_first = i;
            best_end = j;
        }
        i = j;
    }
    if (best_end - best_first < 40) {
        throw std::invalid_argument("No held note found. Sing one vowel on one pitch for about 3 seconds.");
    }
    const size_t span = best_end - best_first;
    const size_t steady_first = best_first + span / 5;
    const size_t steady_end = best_end - span / 5;

    HeldNote note;
    note.first = best_first * hop;
    note.end = (best_end - 1) * hop + window;
    note.steady_first = steady_first * hop + window / 2;
    note.steady_end = (steady_end - 1) * hop + window / 2;

    // Pitch: each window's best lag, sharpened from the audio around it, every fourth window.
    std::vector<double> pitches;
    for (size_t i = steady_first; i < steady_end; i += 4) {
        const double estimate = rate / static_cast<double>(lag[i]);
        pitches.push_back(D::refine_fundamental(x, i * hop + window / 2, estimate, rate));
    }
    note.f0 = median(pitches);

    // Formants, as Praat measures them, over the middle 60%.
    const double max_formant = note.f0 < 160.0 ? 5000.0 : 5500.0;
    const auto low_rate = static_cast<uint32_t>(2.0 * max_formant);
    const size_t margin = static_cast<size_t>(0.05 * rate);
    const size_t a = note.steady_first > margin ? note.steady_first - margin : 0;
    const size_t b = std::min(x.size(), note.steady_end + margin);
    auto y = D::resample(x.subspan(a, b - a), static_cast<uint32_t>(rate), low_rate);
    const double emphasis = std::exp(-2.0 * std::numbers::pi * 50.0 / low_rate);
    for (size_t i = y.size(); i-- > 1;) {
        y[i] -= emphasis * y[i - 1];
    }
    const auto frame = static_cast<size_t>(0.05 * low_rate);
    const auto step = static_cast<size_t>(0.01 * low_rate);
    const auto skip = static_cast<size_t>(0.05 * low_rate) - frame / 2;
    const double edge = std::exp(-12.0);
    std::array<std::vector<double>, 3> found;
    std::vector<double> windowed(frame);
    for (size_t at = skip; at + frame + skip <= y.size(); at += step) {
        for (size_t i = 0; i < frame; ++i) {
            const double t = static_cast<double>(i) / static_cast<double>(frame - 1) - 0.5;
            windowed[i] = y[at + i] * (std::exp(-48.0 * t * t) - edge) / (1.0 - edge);
        }
        const auto r = resonances(burg(windowed, 10), low_rate, 50.0, max_formant - 50.0);
        for (size_t k = 0; k < 3 && k < r.size(); ++k) {
            found[k].push_back(r[k]);
        }
    }
    for (size_t k = 0; k < 3; ++k) {
        note.formants[k] = median(found[k]);
    }
    return note;
}

} // namespace formants
