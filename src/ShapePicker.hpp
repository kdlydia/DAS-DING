#pragma once

#include "Formants.hpp"
#include "Npy.hpp"
#include "Vtl.hpp"

#include <unsupported/Eigen/FFT>

#include <algorithm>
#include <array>
#include <cmath>
#include <filesystem>
#include <limits>
#include <numeric>
#include <string>
#include <vector>

/**
 * @file ShapePicker.hpp
 * @brief Tongue and lip shapes that lift one harmonic of a sung drone at a time, checked by
 *        rendering them: the overtone trainer's picker (vtl-kit/overtone overtones.py, design.py).
 *
 * The library is 5689 JD3 tract shapes with their transfer functions to 4.3 kHz
 * (library.py). For a drone at f0 the picker
 * 1. renders four vowels to measure the glottal source at each harmonic,
 * 2. predicts from the transfer functions which shapes lift each harmonic most above all
 *    the others from h4 up, staying near the singer's vowel,
 * 3. renders the best few for each harmonic and measures what really comes out,
 * 4. chooses one per harmonic so that the lift is high and the mouth moves little between steps.
 */

namespace picker {

namespace fs = std::filesystem;

/** JD3's vowels, the first rows of the library, in its order. */
inline const std::array<std::string, 15> k_vowels { "a", "e", "i", "o", "u", "y", "2", "E", "O", "@", "U", "I", "Y", "9", "E:" };
/** Parameter limits of JD3, so a distance between shapes weighs every parameter alike. */
inline constexpr vtl::Tract k_low { 0, -6, -0.5, -7, -1, -2, 0, -0.1, -3, -3, 1.5, -3, -3, -3, -4, -6, 0, 0, -1 };
inline constexpr vtl::Tract k_high { 1, -3.5, 0, 0, 1, 4, 1, 1, 4, 1, 5.5, 2.5, 4, 5, 2, 0, 1, 1, 1 };
/** The parameters that shape the mouth: HY JA LP LD TCX TCY TTX TTY TBX TBY. */
inline constexpr std::array<size_t, 10> k_mouth { 1, 3, 4, 5, 8, 9, 10, 11, 12, 13 };
/** Harmonics measured: 1 to 24. */
inline constexpr int k_harmonics = 24;

using Levels = std::array<double, k_harmonics>;

struct Library {
    std::vector<vtl::Tract> shapes;
    npy::Array tf;
    double df {};
    /** First three resonances of each shape above 150 Hz, NaN where there are fewer. */
    std::vector<std::array<double, 3>> peaks;

    /** @throws std::runtime_error When a file of the folder is missing or not as library.py writes it. */
    explicit Library(const fs::path& folder)
    {
        const auto params = npy::read(folder / "params.npy");
        tf = npy::read(folder / "tf.npy");
        df = npy::read(folder / "df.npy").values.at(0);
        if (params.columns != vtl::k_tract_params || params.rows != tf.rows) {
            throw std::runtime_error("The shape library in " + folder.string() + " does not fit together");
        }
        shapes.resize(params.rows);
        for (size_t r = 0; r < params.rows; ++r) {
            std::copy_n(params.row(r), vtl::k_tract_params, shapes[r].begin());
        }
        peaks.resize(tf.rows);
        for (size_t r = 0; r < tf.rows; ++r) {
            const double* db = tf.row(r);
            auto& p = peaks[r];
            p.fill(std::numeric_limits<double>::quiet_NaN());
            size_t found = 0;
            for (size_t i = 1; i + 1 < tf.columns && found < 3; ++i) {
                if (db[i] > db[i - 1] && db[i] >= db[i + 1] && static_cast<double>(i) * df > 150.0) {
                    p[found++] = static_cast<double>(i) * df;
                }
            }
        }
    }

    /** @brief Transfer function of a shape at a frequency, held at the ends (as np.interp). */
    [[nodiscard]] double tf_at(size_t s, double f) const
    {
        const double* db = tf.row(s);
        const double x = f / df;
        if (x <= 0.0) {
            return db[0];
        }
        if (x >= static_cast<double>(tf.columns - 1)) {
            return db[tf.columns - 1];
        }
        const auto i = static_cast<size_t>(x);
        const double u = x - static_cast<double>(i);
        return db[i] * (1.0 - u) + db[i + 1] * u;
    }

    /** @brief Mouth distance between two shapes, 0 for the same mouth. */
    [[nodiscard]] static double distance(const vtl::Tract& a, const vtl::Tract& b)
    {
        double sum = 0.0;
        for (size_t p : k_mouth) {
            const double d = (a[p] - b[p]) / (k_high[p] - k_low[p]);
            sum += d * d;
        }
        return std::sqrt(sum / static_cast<double>(k_mouth.size()));
    }

    /**
     * @brief The shape whose first three resonances best match measured formants.
     *
     * JD3 is an adult male tract, so above 160 Hz the formants are first scaled down by
     * 1/1.17, the ratio of typical female to male formant averages.
     */
    [[nodiscard]] size_t match_vowel(const std::array<double, 3>& formants, double f0) const
    {
        const double scale = f0 > 160.0 ? 1.0 / 1.17 : 1.0;
        constexpr std::array<double, 3> weight { 1.0, 1.0, 0.3 };
        size_t best = 0;
        double best_error = std::numeric_limits<double>::infinity();
        for (size_t s = 0; s < peaks.size(); ++s) {
            double e = 0.0;
            for (size_t k = 0; k < 3; ++k) {
                const double d = std::log(peaks[s][k]) - std::log(formants[k] * scale);
                e += d * d * weight[k];
            }
            if (e < best_error) {
                best_error = e;
                best = s;
            }
        }
        return best;
    }

    [[nodiscard]] std::string nearest_vowel(const vtl::Tract& shape) const
    {
        size_t best = 0;
        for (size_t v = 1; v < k_vowels.size(); ++v) {
            if (distance(shapes[v], shape) < distance(shapes[best], shape)) {
                best = v;
            }
        }
        return k_vowels[best];
    }
};

/** @brief Level in dB of harmonics 1..24 over the middle 60% of @p audio (overtones.measure). */
[[nodiscard]] inline Levels measure(std::span<const double> audio, double f0, double rate = vtl::k_rate)
{
    Levels out;
    out.fill(-200.0);
    const size_t n = audio.size();
    const auto first = static_cast<size_t>(static_cast<double>(n) * 0.2);
    const auto end = static_cast<size_t>(static_cast<double>(n) * 0.8);
    if (end <= first + 2) {
        return out;
    }
    const size_t m = end - first;
    std::vector<double> x(m);
    for (size_t i = 0; i < m; ++i) {
        x[i] = audio[first + i] * (0.5 - 0.5 * std::cos(2.0 * std::numbers::pi * static_cast<double>(i) / static_cast<double>(m - 1)));
    }
    Eigen::FFT<double> fft;
    fft.SetFlag(Eigen::FFT<double>::HalfSpectrum);
    std::vector<std::complex<double>> spectrum;
    fft.fwd(spectrum, x);
    const double bin = rate / static_cast<double>(m);
    for (int k = 1; k <= k_harmonics; ++k) {
        double peak = -1.0;
        const double lo = (k - 0.3) * f0;
        const double hi = (k + 0.3) * f0;
        for (size_t i = static_cast<size_t>(std::max(0.0, std::ceil(lo / bin))); i < spectrum.size() && static_cast<double>(i) * bin < hi; ++i) {
            if (static_cast<double>(i) * bin > lo) {
                peak = std::max(peak, std::abs(spectrum[i]));
            }
        }
        if (peak >= 0.0) {
            out[static_cast<size_t>(k - 1)] = 20.0 * std::log10(peak + 1e-12);
        }
    }
    return out;
}

/** @brief How far harmonic n stands above every other harmonic from 4 up, dB. */
[[nodiscard]] inline double prominence(const Levels& levels, int n)
{
    double others = -std::numeric_limits<double>::infinity();
    for (int k = 4; k <= k_harmonics; ++k) {
        if (k != n) {
            others = std::max(others, levels[static_cast<size_t>(k - 1)]);
        }
    }
    return levels[static_cast<size_t>(n - 1)] - others;
}

struct Settings {
    double low_hz { 450.0 };
    double high_hz { 2900.0 };
    uint32_t max_steps { 14 };
    uint32_t candidates { 6 };
    /** dB of predicted lift given up per unit of mouth distance from the singer's vowel. */
    double closeness { 8.0 };
    /** dB of measured lift given up per unit of mouth movement between two steps. */
    double stay { 40.0 };
    double hold { 0.9 };
    double move { 0.15 };
    std::string glottis { "pressed" };
    double pressure { 10000.0 };
};

struct Step {
    int n {};
    size_t shape {};
    /** Lift predicted from the transfer function, and measured in its own short render, dB. */
    double predicted {}, checked {};
    /** Lift measured in the ladder as rendered, and where its hold starts in the ladder, s. */
    double heard {}, start {};
};

struct Design {
    formants::HeldNote note;
    size_t vowel {};
    std::string vowel_name;
    /** The harmonic nearest the singer's F2, where "your vowel → its overtone" goes. */
    int towards {};
    std::vector<Step> steps;
    /** VTL audio at vtl::k_rate: the vowel moving to its overtone, then the ladder. */
    std::vector<double> morph, ladder;
};

/** @brief A sustained drone job for one shape. */
[[nodiscard]] inline vtl::Job held(const vtl::Tract& shape, double seconds, double f0, const vtl::Glottis& glottis, double pressure)
{
    const size_t n = vtl::states(seconds);
    return { std::vector<vtl::Tract>(n, shape), vtl::drone(n, f0, glottis, pressure) };
}

/**
 * @brief Measure a sung vowel and design its overtone ladder.
 * @param x One channel of the singing at @p rate.
 * @throws std::invalid_argument When no held note is found.
 */
[[nodiscard]] inline Design design(std::span<const double> x, double rate, const Settings& settings,
    const Library& library, vtl::Choir& choir, const std::atomic<bool>* stop = nullptr)
{
    Design out;
    out.note = formants::held_note(x, rate);
    const double f0 = std::clamp(out.note.f0, 40.0, 600.0);
    out.vowel = library.match_vowel(out.note.formants, out.note.f0);
    out.vowel_name = library.nearest_vowel(library.shapes[out.vowel]);
    const vtl::Tract& near = library.shapes[out.vowel];
    const vtl::Glottis glottis = choir.glottis(settings.glottis);

    std::vector<int> hs;
    for (int n = 4; n <= k_harmonics && hs.size() < settings.max_steps; ++n) {
        if (n * f0 >= settings.low_hz && n * f0 <= settings.high_hz) {
            hs.push_back(n);
        }
    }
    if (hs.empty()) {
        throw std::invalid_argument("No harmonic of this note lies between the lowest and highest frequency set.");
    }

    // 1. The glottal source at this pitch: four vowels rendered, their transfer function taken off.
    const std::array<size_t, 4> calibration { 9, 0, 2, 3 }; // @ a i o
    std::vector<vtl::Job> jobs;
    for (size_t s : calibration) {
        jobs.push_back(held(library.shapes[s], 0.6, f0, glottis, settings.pressure));
    }
    auto rendered = choir.render(jobs, stop);
    const auto skip = static_cast<size_t>(0.15 * vtl::k_rate);
    Levels source {};
    for (int k = 1; k <= k_harmonics; ++k) {
        std::vector<double> est;
        for (size_t c = 0; c < calibration.size(); ++c) {
            const auto& a = rendered[c];
            const auto levels = measure(std::span(a).subspan(std::min(skip, a.size())), f0);
            est.push_back(levels[static_cast<size_t>(k - 1)] - library.tf_at(calibration[c], k * f0));
        }
        source[static_cast<size_t>(k - 1)] = formants::median(est);
    }

    // 2. Predicted levels of every shape, and the best few for each harmonic.
    const size_t count = library.shapes.size();
    const double top_frequency = library.df * static_cast<double>(library.tf.columns - 1);
    std::vector<Levels> predicted(count);
    std::vector<double> from_vowel(count);
    for (size_t s = 0; s < count; ++s) {
        for (int k = 1; k <= k_harmonics; ++k) {
            const double f = k * f0;
            predicted[s][static_cast<size_t>(k - 1)] = (f < top_frequency ? library.tf_at(s, f) : -200.0) + source[static_cast<size_t>(k - 1)];
        }
        from_vowel[s] = Library::distance(library.shapes[s], near);
    }
    std::vector<std::vector<size_t>> picks(hs.size());
    std::vector<size_t> order(count);
    for (size_t j = 0; j < hs.size(); ++j) {
        std::vector<double> score(count);
        for (size_t s = 0; s < count; ++s) {
            score[s] = prominence(predicted[s], hs[j]) - settings.closeness * from_vowel[s];
        }
        std::iota(order.begin(), order.end(), 0);
        const size_t top = std::min<size_t>(settings.candidates, count);
        std::partial_sort(order.begin(), order.begin() + static_cast<std::ptrdiff_t>(top), order.end(),
            [&](size_t a, size_t b) { return score[a] > score[b]; });
        picks[j].assign(order.begin(), order.begin() + static_cast<std::ptrdiff_t>(top));
    }

    // 3. Render every candidate and measure what it really lifts.
    jobs.clear();
    for (size_t j = 0; j < hs.size(); ++j) {
        for (size_t s : picks[j]) {
            jobs.push_back(held(library.shapes[s], 0.45, f0, glottis, settings.pressure));
        }
    }
    rendered = choir.render(jobs, stop);
    std::vector<std::vector<double>> checked(hs.size());
    for (size_t j = 0, r = 0; j < hs.size(); ++j) {
        for (size_t c = 0; c < picks[j].size(); ++c, ++r) {
            const auto& a = rendered[r];
            checked[j].push_back(prominence(measure(std::span(a).subspan(std::min(skip, a.size())), f0), hs[j]));
        }
    }

    // 4. One candidate per harmonic: high measured lift, little movement from step to step.
    std::vector<double> best = checked[0];
    std::vector<std::vector<size_t>> back(hs.size());
    for (size_t j = 1; j < hs.size(); ++j) {
        std::vector<double> next(picks[j].size());
        back[j].resize(picks[j].size());
        for (size_t c = 0; c < picks[j].size(); ++c) {
            double top = -std::numeric_limits<double>::infinity();
            for (size_t p = 0; p < picks[j - 1].size(); ++p) {
                const double t = best[p] - settings.stay * Library::distance(library.shapes[picks[j - 1][p]], library.shapes[picks[j][c]]);
                if (t > top) {
                    top = t;
                    back[j][c] = p;
                }
            }
            next[c] = top + checked[j][c];
        }
        best = std::move(next);
    }
    std::vector<size_t> path(hs.size());
    path.back() = static_cast<size_t>(std::ranges::max_element(best) - best.begin());
    for (size_t j = hs.size() - 1; j > 0; --j) {
        path[j - 1] = back[j][path[j]];
    }
    for (size_t j = 0; j < hs.size(); ++j) {
        const size_t s = picks[j][path[j]];
        out.steps.push_back(Step { .n = hs[j], .shape = s, .predicted = prominence(predicted[s], hs[j]),
            .checked = checked[j][path[j]], .heard = 0.0, .start = 0.0 });
    }

    // The harmonic nearest the singer's F2: the resonance overtone singers sharpen and steer.
    out.towards = *std::ranges::min_element(hs, {}, [&](int n) { return std::abs(n * f0 - out.note.formants[1]); });
    const auto lifted = std::ranges::find(out.steps, out.towards, &Step::n);

    // Renders: the vowel moving to its overtone, then the ladder.
    std::vector<size_t> middles;
    const std::array morph_shapes { near, library.shapes[lifted->shape] };
    vtl::Job morph { vtl::glide(morph_shapes, std::array { 1.2, 2.2 }, std::array { 0.6 }, &middles), {} };
    morph.glottis = vtl::drone(morph.tract.size(), f0, glottis, settings.pressure);
    out.morph = vtl::render_long(choir, morph, middles, 0.25, 0.03, stop);

    std::vector<vtl::Tract> shapes;
    for (const auto& step : out.steps) {
        shapes.push_back(library.shapes[step.shape]);
    }
    middles.clear();
    const std::vector<double> holds(shapes.size(), settings.hold);
    const std::vector<double> moves(shapes.size() - 1, settings.move);
    vtl::Job ladder { vtl::glide(shapes, holds, moves, &middles), {} };
    ladder.glottis = vtl::drone(ladder.tract.size(), f0, glottis, settings.pressure);
    out.ladder = vtl::render_long(choir, ladder, middles, 0.25, 0.03, stop);

    for (size_t j = 0; j < out.steps.size(); ++j) {
        auto& step = out.steps[j];
        step.start = static_cast<double>(middles[j]) / vtl::k_states_per_second - settings.hold / 2.0;
        const auto a = static_cast<size_t>(std::max(0.0, step.start + 0.2) * vtl::k_rate);
        const auto b = std::min(out.ladder.size(), static_cast<size_t>((step.start + settings.hold - 0.1) * vtl::k_rate));
        if (b > a) {
            step.heard = prominence(measure(std::span(out.ladder).subspan(a, b - a), f0), step.n);
        }
    }
    return out;
}

} // namespace picker
