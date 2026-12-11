#pragma once

#include <array>
#include <atomic>
#include <cmath>
#include <memory>
#include <numbers>
#include <span>
#include <string>
#include <vector>

/**
 * @file Vtl.hpp
 * @brief VocalTractLab (libVocalTractLabApi.so, speaker JD3) as tract and glottis states in,
 *        audio out, rendered on as many cores as there are.
 *
 * The VTL API keeps one vocal tract per process. Its classes do not: a Voice holds its
 * own speaker, tract, glottis, tube and synthesizer, so Voices render side by side.
 * vtl_voice.cpp is the only file that includes the backend headers.
 */

namespace vtl {

inline constexpr int k_tract_params = 19;
inline constexpr int k_glottis_params = 11;
inline constexpr uint32_t k_rate = 44100;
/** Samples between two states, as the trainer writes them: 2.494 ms. */
inline constexpr int k_step = 110;
inline constexpr double k_states_per_second = static_cast<double>(k_rate) / k_step;

using Tract = std::array<double, k_tract_params>;
using Glottis = std::array<double, k_glottis_params>;

/** @brief One sequence to render: a tract and a glottis state every k_step samples. */
struct Job {
    std::vector<Tract> tract;
    std::vector<Glottis> glottis;
};

/** @brief One synthesizer with a speaker of its own. Belongs to one thread at a time. */
class Voice {
public:
    /** @throws std::runtime_error When the speaker file does not load. */
    explicit Voice(const std::string& speaker_file);
    ~Voice();
    Voice(const Voice&) = delete;
    Voice& operator=(const Voice&) = delete;
    Voice(Voice&&) noexcept;
    Voice& operator=(Voice&&) noexcept;

    /** @brief A glottis shape of the speaker file, such as "modal" or "pressed". @throws std::invalid_argument */
    [[nodiscard]] Glottis glottis(const std::string& shape) const;

    /**
     * @brief Audio of a sequence, (states - 1) * k_step samples at k_rate, as vtlSynthBlock gives it.
     * @param stop Ends it early when set, returning what was made.
     */
    [[nodiscard]] std::vector<double> synthesize(const Job& job, const std::atomic<bool>* stop = nullptr);

private:
    struct Impl;
    std::unique_ptr<Impl> m;
};

/** @brief A Voice per worker, rendering jobs side by side. */
class Choir {
public:
    /** @param workers 0 for all cores but two. */
    explicit Choir(const std::string& speaker_file, unsigned workers = 0);

    /** @brief Every job's audio, in order. Blocks until all are done. */
    [[nodiscard]] std::vector<std::vector<double>> render(const std::vector<Job>& jobs, const std::atomic<bool>* stop = nullptr);

    [[nodiscard]] Glottis glottis(const std::string& shape) const { return m_voices.front().glottis(shape); }
    [[nodiscard]] size_t size() const { return m_voices.size(); }

private:
    std::vector<Voice> m_voices;
};

/** @brief Number of states for a stretch of seconds, at least two. */
[[nodiscard]] inline size_t states(double seconds)
{
    return std::max<size_t>(2, static_cast<size_t>(std::lround(seconds * k_states_per_second)));
}

/**
 * @brief Tract states through shapes: each held, then moved to the next with a cosine ease.
 * @param holds Seconds each shape is held.
 * @param moves Seconds of each move, one fewer than shapes.
 * @param middles If given, receives the state at the middle of each hold, where the tract is steady.
 */
[[nodiscard]] inline std::vector<Tract> glide(std::span<const Tract> shapes, std::span<const double> holds,
    std::span<const double> moves, std::vector<size_t>* middles = nullptr)
{
    std::vector<Tract> out;
    for (size_t i = 0; i < shapes.size(); ++i) {
        const size_t h = states(holds[i]);
        if (middles) {
            middles->push_back(out.size() + h / 2);
        }
        out.insert(out.end(), h, shapes[i]);
        if (i + 1 < shapes.size()) {
            const size_t m = states(moves[i]);
            for (size_t j = 1; j <= m; ++j) {
                const double u = 0.5 - 0.5 * std::cos(std::numbers::pi * static_cast<double>(j) / static_cast<double>(m + 1));
                Tract s {};
                for (int k = 0; k < k_tract_params; ++k) {
                    s[k] = shapes[i][k] * (1.0 - u) + shapes[i + 1][k] * u;
                }
                out.push_back(s);
            }
        }
    }
    return out;
}

/** @brief Glottis states for a steady sung note at @p f0 with a short onset and release. */
[[nodiscard]] inline std::vector<Glottis> drone(size_t count, double f0, Glottis base,
    double pressure = 10000.0, double onset = 0.08, double release = 0.12)
{
    base[0] = f0;
    std::vector<Glottis> out(count, base);
    const size_t a = std::min(count, states(onset));
    const size_t r = std::min(count, states(release));
    for (size_t i = 0; i < count; ++i) {
        double env = 1.0;
        if (i < a) {
            env = static_cast<double>(i) / static_cast<double>(a);
        }
        if (i + r >= count) {
            env = std::min(env, static_cast<double>(count - 1 - i) / static_cast<double>(r));
        }
        out[i][1] = pressure * env;
    }
    return out;
}

/**
 * @brief Render one long sequence as pieces on the choir and join them.
 *
 * Cuts fall at @p cuts, states where tract and glottis are steady. Every piece after the
 * first starts with @p preroll seconds of its first state, runs a little past its cut, is
 * shifted by up to one period so its waveform lines up with the piece before, and is
 * crossfaded in over @p xfade seconds.
 */
[[nodiscard]] std::vector<double> render_long(Choir& choir, const Job& job, std::vector<size_t> cuts,
    double preroll = 0.25, double xfade = 0.03, const std::atomic<bool>* stop = nullptr);

} // namespace vtl
