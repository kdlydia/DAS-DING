// NOLINTBEGIN
#pragma once

#include "MayaFlux/MayaFlux.hpp"

#include "Nonsense.hpp"
#include "OscControl.hpp"

#include <array>
#include <atomic>
#include <cmath>

/**
 * @file Tendencies.hpp
 * @brief The hand's habits, not its position, steer the answers.
 *
 * Where the hand is (a pen on the tablet, or /hand/x and /hand/y over OSC, both 0..1, which
 * routes can feed from a ring or the cube) falls in a 4 x 4 grid. The grid remembers, and
 * slowly forgets (2 minutes), how long the hand stayed in each cell and how often it came back.
 * Nothing maps one to one:
 *
 * - surprise: entering a cell the hand has not been in lately. Its answer jumps anywhere in the
 *   library, and the surprise fades over 10 s.
 * - settled: staying in one cell. The mouth moves between neighbours and holds its shapes longer.
 * - spread: how many cells the hand has wandered through. A wide spread speeds the answer up
 *   towards its end.
 * - drift: holding the hand high or low pushes slowly; after 30 s held high the answers have
 *   moved round to the right of the head, and they take minutes to come back. Held left or right,
 *   the voice turns pressed or breathy the same slow way.
 *
 * These nudge the character's settings; a setting sent outright over OSC still wins.
 * update() runs on the frame; the answers read the results from a worker, so they are atomics.
 */

namespace overtone {

class Tendencies {
public:
    static constexpr size_t k_side = 4;

    /** @brief A pen frame, from the input thread: position 0..1, and whether the pen is near. */
    void pen(double x, double y, bool near)
    {
        m_pen_x.store(x, std::memory_order_relaxed);
        m_pen_y.store(y, std::memory_order_relaxed);
        m_pen_near.store(near, std::memory_order_relaxed);
    }

    /**
     * @brief A shake of the hand, 0 to 1: surprise jumps to at least that and decays as any surprise does.
     *        On the frame, as update() is.
     */
    void jolt(double amount)
    {
        m_surprise = std::max(m_surprise, std::clamp(amount, 0.0, 1.0));
        m_out_surprise.store(m_surprise, std::memory_order_relaxed);
    }

    /** @brief On the frame, every @p dt seconds. */
    void update(const OscControl& osc, double dt)
    {
        double x = NAN;
        double y = NAN;
        if (m_pen_near.load(std::memory_order_relaxed)) {
            x = m_pen_x.load(std::memory_order_relaxed);
            y = 1.0 - m_pen_y.load(std::memory_order_relaxed); // tablet y runs downwards
        } else {
            x = osc.value(OscControl::index_of("hand_x"));
            y = osc.value(OscControl::index_of("hand_y"));
        }
        const bool here = !std::isnan(x) && !std::isnan(y);
        if (here) {
            m_seen = true;
        }
        if (!m_seen) {
            return;
        }

        const double forget = std::exp(-dt / 120.0);
        for (size_t i = 0; i < m_dwell.size(); ++i) {
            m_dwell[i] *= forget;
            m_visits[i] *= forget;
        }
        m_surprise *= std::exp(-dt / 10.0);
        m_drift_x *= std::exp(-dt / 120.0);
        m_drift_y *= std::exp(-dt / 120.0);

        if (here) {
            x = std::clamp(x, 0.0, 1.0);
            y = std::clamp(y, 0.0, 1.0);
            const auto column = std::min(static_cast<size_t>(x * k_side), k_side - 1);
            const auto row = std::min(static_cast<size_t>(y * k_side), k_side - 1);
            const size_t cell = row * k_side + column;
            if (cell != m_cell) {
                // Unfamiliar is surprising: a cell never or long ago entered gives nearly 1.
                m_surprise = std::max(m_surprise, std::exp(-m_visits[cell]));
                m_visits[cell] += 1.0;
                m_cell = cell;
                m_in_cell = 0.0;
            }
            m_in_cell += dt;
            m_dwell[cell] += dt;
            m_drift_y += (y - 0.5) * 2.0 * dt / 30.0;
            m_drift_x += (x - 0.5) * 2.0 * dt / 30.0;
        }

        size_t wandered = 0;
        for (const double d : m_dwell) {
            wandered += d > 1.0 ? 1 : 0;
        }
        m_out_surprise.store(m_surprise, std::memory_order_relaxed);
        m_out_settled.store(here ? 1.0 - std::exp(-m_in_cell / 8.0) : 0.0, std::memory_order_relaxed);
        m_out_spread.store(static_cast<double>(wandered) / static_cast<double>(m_dwell.size()), std::memory_order_relaxed);
        m_out_drift_x.store(std::tanh(m_drift_x), std::memory_order_relaxed);
        m_out_drift_y.store(std::tanh(m_drift_y), std::memory_order_relaxed);
        m_active.store(true, std::memory_order_relaxed);
    }

    /** @brief Nudge a character's settings. Returns what changed, as text; empty before any hand. */
    std::string apply(NonsenseConfig& config) const
    {
        if (!m_active.load(std::memory_order_relaxed)) {
            return {};
        }
        const double surprise = m_out_surprise.load(std::memory_order_relaxed);
        const double settled = m_out_settled.load(std::memory_order_relaxed);
        const double spread = m_out_spread.load(std::memory_order_relaxed);
        const double drift_x = m_out_drift_x.load(std::memory_order_relaxed);

        config.jump = std::clamp(config.jump + (1.0 - config.jump) * surprise - config.jump * 0.7 * settled, 0.0, 1.0);
        config.hold = std::clamp(config.hold + (0.9 - config.hold) * 0.6 * settled, 0.0, 0.95);
        if (spread > 0.25) {
            const double start = config.rate > 0.0 ? config.rate : 6.0;
            config.rate_end = std::max(config.rate_end, start * (1.0 + 4.0 * spread));
        }
        if (drift_x < -0.5) {
            config.glottis = "pressed";
        } else if (drift_x > 0.5) {
            config.glottis = "breathy";
        }
        return std::format(" jump {:.2f} hold {:.2f} rate_end {:.0f} glottis {}", config.jump, config.hold, config.rate_end, config.glottis);
    }

    [[nodiscard]] double surprise() const { return m_out_surprise.load(std::memory_order_relaxed); }
    [[nodiscard]] double settled() const { return m_out_settled.load(std::memory_order_relaxed); }
    [[nodiscard]] double spread() const { return m_out_spread.load(std::memory_order_relaxed); }

    /** @brief Where answers sound round the head, in degrees: NaN before any hand. */
    [[nodiscard]] double azimuth() const
    {
        return m_active.load(std::memory_order_relaxed) ? 90.0 * m_out_drift_y.load(std::memory_order_relaxed) : NAN;
    }

    /** @brief The grid, darker where the hand stayed, with the current cell in brackets. Frame thread. */
    [[nodiscard]] std::string picture() const
    {
        if (!m_active.load(std::memory_order_relaxed)) {
            return {};
        }
        constexpr std::string_view shades { " .:-=+*#%@" };
        double most = 1e-9;
        for (const double d : m_dwell) {
            most = std::max(most, d);
        }
        std::string out = "Tendencies (top row = hand high):";
        for (size_t r = k_side; r-- > 0;) {
            out += "\n    ";
            for (size_t c = 0; c < k_side; ++c) {
                const size_t i = r * k_side + c;
                const auto shade = shades[static_cast<size_t>(std::round(m_dwell[i] / most * 9.0))];
                out += i == m_cell ? std::format("[{}]", shade) : std::format(" {} ", shade);
            }
        }
        out += std::format("\n    surprise {:.2f} settled {:.2f} spread {:.2f} drift x {:+.2f} y {:+.2f} → azimuth {:+.0f}°",
            m_out_surprise.load(), m_out_settled.load(), m_out_spread.load(), m_out_drift_x.load(), m_out_drift_y.load(), azimuth());
        return out;
    }

private:
    std::atomic<double> m_pen_x { 0.5 };
    std::atomic<double> m_pen_y { 0.5 };
    std::atomic<bool> m_pen_near { false };

    // Frame thread only.
    bool m_seen { false };
    std::array<double, k_side * k_side> m_dwell {};
    std::array<double, k_side * k_side> m_visits {};
    size_t m_cell { k_side * k_side };
    double m_in_cell { 0.0 };
    double m_surprise { 0.0 };
    double m_drift_x { 0.0 };
    double m_drift_y { 0.0 };

    // Read by the answers' worker and the audio thread.
    std::atomic<bool> m_active { false };
    std::atomic<double> m_out_surprise { 0.0 };
    std::atomic<double> m_out_settled { 0.0 };
    std::atomic<double> m_out_spread { 0.0 };
    std::atomic<double> m_out_drift_x { 0.0 };
    std::atomic<double> m_out_drift_y { 0.0 };
};

} // namespace overtone
// NOLINTEND
