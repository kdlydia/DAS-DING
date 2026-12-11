// NOLINTBEGIN
#pragma once

#include "MayaFlux/MayaFlux.hpp"

#include "ShapePicker.hpp"
#include "Vtl.hpp"

#include <array>
#include <atomic>
#include <cmath>
#include <deque>
#include <mutex>
#include <numbers>
#include <optional>

/**
 * @file Glyphs.hpp
 * @brief Painting glyphs: each pen stroke snaps to one of seven calligraphy strokes and is sung
 * as one syllable through VocalTractLab.
 *
 * The seven are the Eight Principles of Yong with its two left-falling strokes as one: dot,
 * horizontal, vertical, rising, hook, left-falling, right-falling. The stroke's kind gives the
 * melody (rising goes up, the falling strokes come down, the hook ends up like a question),
 * where it is painted gives the vowel (the tablet is a vowel chart: front to back left to right,
 * close at the top, open at the bottom, and the vowel glides as the stroke crosses it), its
 * length gives the syllable's length, and the pen's pressure its loudness.
 *
 * GlyphPen collects strokes on the input thread and hands finished ones over; classify() and
 * GlyphVoice::sing() run elsewhere (the frame, a worker).
 */

namespace overtone {

/** @brief A finished stroke: tablet x, y (y down) and pressure per frame. */
struct Stroke {
    std::vector<std::array<double, 3>> points;
};

struct Glyph {
    std::string name;
    std::string mark;
    /** Semitones over the stroke, start to end: three or four points of a melody. */
    std::vector<double> melody;
    /** Where the stroke started, passed its middle and ended, on the tablet (0..1, y down). */
    std::array<std::array<double, 2>, 3> places {};
    double seconds {};
    double pressure {};
};

/** @brief Collects pen strokes from tablet frames, and keeps where the pen is now. */
class GlyphPen {
public:
    struct Now {
        double x { 0.5 };
        double y { 0.5 };
        double pressure {};
        bool contact {};
    };

    /** @brief One tablet frame. One thread per pen. */
    void frame(double x, double y, double pressure, bool contact)
    {
        m_x.store(x, std::memory_order_relaxed);
        m_y.store(y, std::memory_order_relaxed);
        m_pressure.store(pressure, std::memory_order_relaxed);
        m_contact.store(contact, std::memory_order_relaxed);
        if (contact) {
            if (m_points.size() < 4096) {
                m_points.push_back({ x, y, pressure });
            }
            return;
        }
        if (m_points.empty()) {
            return;
        }
        const std::scoped_lock lock(m_mutex);
        if (m_done.size() < 8) {
            m_done.push_back(Stroke { std::move(m_points) });
        }
        m_points.clear();
    }

    /** @brief Where the pen is now. Any thread. */
    [[nodiscard]] Now now() const
    {
        return { m_x.load(std::memory_order_relaxed), m_y.load(std::memory_order_relaxed), m_pressure.load(std::memory_order_relaxed),
            m_contact.load(std::memory_order_relaxed) };
    }

    /** @brief A finished stroke, if one waits. */
    std::optional<Stroke> take()
    {
        const std::scoped_lock lock(m_mutex);
        if (m_done.empty()) {
            return std::nullopt;
        }
        auto out = std::move(m_done.front());
        m_done.pop_front();
        return out;
    }

private:
    std::atomic<double> m_x { 0.5 };
    std::atomic<double> m_y { 0.5 };
    std::atomic<double> m_pressure { 0.0 };
    std::atomic<bool> m_contact { false };
    std::vector<std::array<double, 3>> m_points;
    std::mutex m_mutex;
    std::deque<Stroke> m_done;
};

/** Tablets are wider than tall; angles are taken with x stretched by this. */
inline constexpr double k_tablet_aspect = 1.6;

/** @brief Snap a stroke to the nearest of the seven. */
inline Glyph classify(const Stroke& stroke)
{
    Glyph g;
    // Points where the pen rested before lifting (an air pen lifts only after holding still)
    // carry no direction: drop them.
    auto p = stroke.points;
    const auto rest = p.empty() ? std::array<double, 3> {} : p.back();
    size_t keep = p.size();
    while (keep > 2 && std::hypot((p[keep - 2][0] - rest[0]) * k_tablet_aspect, p[keep - 2][1] - rest[1]) < 0.03) {
        --keep;
    }
    p.resize(keep);
    const auto at = [&](size_t i) { return std::array<double, 2> { p[i][0] * k_tablet_aspect, p[i][1] }; };
    double length = 0.0;
    double pressure = 0.0;
    for (size_t i = 0; i < p.size(); ++i) {
        pressure += p[i][2];
        if (i > 0) {
            const auto a = at(i - 1);
            const auto b = at(i);
            length += std::hypot(b[0] - a[0], b[1] - a[1]);
        }
    }
    g.pressure = p.empty() ? 0.5 : pressure / static_cast<double>(p.size());
    if (!p.empty()) {
        g.places = { { { p.front()[0], p.front()[1] }, { p[p.size() / 2][0], p[p.size() / 2][1] }, { p.back()[0], p.back()[1] } } };
    }
    g.seconds = std::clamp(0.25 + 1.2 * length, 0.25, 1.3);

    const auto angle = [&](size_t from, size_t to) {
        const auto a = at(from);
        const auto b = at(to);
        return std::atan2(b[1] - a[1], b[0] - a[0]) * 180.0 / std::numbers::pi; // y down: 90 is downwards
    };

    if (p.size() < 4 || length < 0.02) {
        g = { .name = "dot", .mark = "丶", .melody = { 1.0, 0.0 }, .places = g.places, .seconds = 0.2, .pressure = g.pressure };
        return g;
    }

    // A hook: the last 30% of the path turns sharply away from the body of the stroke.
    size_t bend = 0;
    for (double walked = 0.0; bend + 1 < p.size() && walked < 0.7 * length; ++bend) {
        walked += std::hypot(at(bend + 1)[0] - at(bend)[0], at(bend + 1)[1] - at(bend)[1]);
    }
    bend = std::clamp<size_t>(bend, 1, p.size() - 2);
    double turn = std::abs(std::remainder(angle(bend, p.size() - 1) - angle(0, bend), 360.0));
    double tail = 0.0;
    for (size_t i = bend + 1; i < p.size(); ++i) {
        tail += std::hypot(at(i)[0] - at(i - 1)[0], at(i)[1] - at(i - 1)[1]);
    }
    // The flick of a hook goes up; smoothing (a ring's) rounds the corner, so a gentler turn
    // counts when it does.
    const bool upward = p.back()[1] < p[bend][1];
    if (tail > 0.08 * length && (turn > 110.0 || (turn > 75.0 && upward))) {
        g.name = "hook";
        g.mark = "亅";
        g.melody = { 0.0, 0.0, 0.0, 7.0 };
        return g;
    }

    struct Kind {
        double centre;
        const char* name;
        const char* mark;
        std::vector<double> melody;
    };
    static const std::array<Kind, 9> kinds { {
        { 0.0, "horizontal", "一", { 0.0, 0.5, 0.0 } },
        { 180.0, "horizontal", "一", { 0.0, 0.5, 0.0 } },
        { 45.0, "right-falling", "㇏", { 0.0, 4.0, -4.0 } },
        { 90.0, "vertical", "丨", { 2.0, -1.0, -5.0 } },
        { -90.0, "vertical", "丨", { 2.0, -1.0, -5.0 } },
        { 135.0, "left-falling", "丿", { 3.0, 0.0, -3.0 } },
        { -135.0, "left-falling", "丿", { 3.0, 0.0, -3.0 } },
        { -40.0, "rising", "㇀", { 0.0, 2.0, 5.0 } },
        { -180.0, "horizontal", "一", { 0.0, 0.5, 0.0 } },
    } };
    const double a = angle(0, p.size() - 1);
    const Kind* best = kinds.data();
    for (const auto& k : kinds) {
        if (std::abs(std::remainder(a - k.centre, 360.0)) < std::abs(std::remainder(a - best->centre, 360.0))) {
            best = &k;
        }
    }
    g.name = best->name;
    g.mark = best->mark;
    g.melody = best->melody;
    return g;
}

/** @brief Sings glyphs through VocalTractLab. One worker at a time. */
class GlyphVoice {
public:
    GlyphVoice(const std::string& library, const std::string& speaker)
        : m_library(library)
        , m_choir(speaker, 2)
    {
    }

    /** @brief The nearest of JD3's vowels to a place on the tablet, as an index into the library. */
    [[nodiscard]] size_t vowel_at(double x, double y) const
    {
        // Where each of picker::k_vowels sits on a vowel chart: front 0 .. back 1, close 0 .. open 1.
        static const std::array<std::array<double, 2>, 15> chart { {
            { 0.45, 1.0 }, // a
            { 0.05, 0.33 }, // e
            { 0.0, 0.0 }, // i
            { 1.0, 0.33 }, // o
            { 1.0, 0.0 }, // u
            { 0.12, 0.0 }, // y
            { 0.17, 0.33 }, // 2
            { 0.12, 0.66 }, // E
            { 1.0, 0.66 }, // O
            { 0.55, 0.5 }, // @
            { 0.8, 0.15 }, // U
            { 0.22, 0.15 }, // I
            { 0.3, 0.15 }, // Y
            { 0.24, 0.66 }, // 9
            { 0.1, 0.7 }, // E:
        } };
        size_t best = 0;
        double nearest = 1e9;
        const size_t pool = std::min(chart.size(), m_library.shapes.size());
        for (size_t v = 0; v < pool; ++v) {
            // Schwa (@) sits in the middle of the chart; weighted so it wins only near the centre.
            const double d = std::hypot((x - chart[v][0]) * k_tablet_aspect, y - chart[v][1]) * (picker::k_vowels[v] == "@" ? 2.5 : 1.0);
            if (d < nearest) {
                nearest = d;
                best = v;
            }
        }
        return best;
    }

    /** @brief The vowels a glyph glides through, spelled. */
    [[nodiscard]] std::string spelled(const Glyph& g) const
    {
        std::string out;
        for (const auto& place : g.places) {
            out += (out.empty() ? "" : "→") + picker::k_vowels[vowel_at(place[0], place[1])];
        }
        return out;
    }

    /** @brief One syllable at @p rate, peaking at 0.5 times the pen's pressure (and at least 0.2). */
    std::vector<double> sing(const Glyph& g, double rate, double f0)
    {
        namespace D = MayaFlux::Kinesis::Discrete;
        const size_t count = vtl::states(g.seconds) + 1;
        vtl::Job job;
        job.tract.resize(count);
        job.glottis.resize(count, m_choir.glottis("modal"));
        const std::array<size_t, 3> vowels { vowel_at(g.places[0][0], g.places[0][1]), vowel_at(g.places[1][0], g.places[1][1]),
            vowel_at(g.places[2][0], g.places[2][1]) };
        const double lungs = 7000.0 + 8000.0 * std::clamp(g.pressure, 0.0, 1.0);
        for (size_t s = 0; s < count; ++s) {
            const double t = static_cast<double>(s) / static_cast<double>(count - 1);
            // The mouth glides start → middle → end with eased moves.
            const double half = t < 0.5 ? t * 2.0 : (t - 0.5) * 2.0;
            const auto& from = m_library.shapes[vowels[t < 0.5 ? 0 : 1]];
            const auto& to = m_library.shapes[vowels[t < 0.5 ? 1 : 2]];
            const double e = 0.5 - 0.5 * std::cos(std::numbers::pi * half);
            for (int k = 0; k < vtl::k_tract_params; ++k) {
                job.tract[s][k] = from[k] * (1.0 - e) + to[k] * e;
            }
            // The melody: piecewise, eased between its points.
            const double m = t * static_cast<double>(g.melody.size() - 1);
            const auto i = std::min(static_cast<size_t>(m), g.melody.size() - 2);
            const double u = 0.5 - 0.5 * std::cos(std::numbers::pi * (m - static_cast<double>(i)));
            const double semitones = g.melody[i] * (1.0 - u) + g.melody[i + 1] * u;
            job.glottis[s][0] = f0 * std::exp2(semitones / 12.0);
            // Breath in over 30 ms and out over the last 60 ms.
            const double seconds = t * g.seconds;
            const double envelope = std::min({ 1.0, seconds / 0.03, (g.seconds - seconds) / 0.06 });
            job.glottis[s][1] = lungs * std::max(0.0, envelope);
        }
        auto sung = vtl::render_long(m_choir, job, {});
        auto out = D::resample(sung, vtl::k_rate, static_cast<uint32_t>(rate));
        double peak = 0.0;
        for (const double v : out) {
            peak = std::max(peak, std::abs(v));
        }
        const double want = 0.5 * std::max(0.2, std::clamp(g.pressure, 0.0, 1.0));
        if (peak > 0.0) {
            for (double& v : out) {
                v *= want / peak;
            }
        }
        return out;
    }

private:
    picker::Library m_library;
    vtl::Choir m_choir;
};

} // namespace overtone
// NOLINTEND
