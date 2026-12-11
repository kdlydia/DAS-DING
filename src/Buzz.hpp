// NOLINTBEGIN
#pragma once

#include "MayaFlux/MayaFlux.hpp"

#include "OscControl.hpp"

#include <atomic>
#include <cmath>
#include <numbers>

/**
 * @file Buzz.hpp
 * @brief An electrolarynx-like buzz for a bone conduction speaker held to the throat or jaw.
 *
 * A glottal pulse train (the derivative of Rosenberg's glottal flow: a soft opening, a sharp
 * closing) whose pitch and level come over OSC: /buzz/pitch in Hz, /buzz/level 0..1, and
 * /buzz/glide, the seconds pitch takes to follow, which smooths data that arrives in chunks.
 * Mouth words over it and the mouth makes them out of the buzz. Level 0 is silent.
 *
 * It runs as the default processor of its output buffer, which MayaFlux calls every cycle,
 * and marks the buffer as having no data while silent, so the channel's mix does not count it.
 */

namespace overtone {

class BuzzProcessor final : public MayaFlux::Buffers::BufferProcessor {
public:
    /** Loudest output, before the system volume. The speaker is against skin: keep it low. */
    static constexpr double k_most = 0.5;
    static constexpr double k_pitch = 160.0;
    static constexpr double k_glide = 0.05;

    BuzzProcessor(std::shared_ptr<const OscControl> osc, std::shared_ptr<std::atomic<bool>> sounding, double rate)
        : m_osc(std::move(osc))
        , m_sounding(std::move(sounding))
        , m_rate(rate)
        , m_level_step(1.0 - std::exp(-1.0 / (0.01 * rate)))
        , m_smooth(1.0 - std::exp(-2.0 * std::numbers::pi * 4000.0 / rate))
    {
    }

    void processing_function(const std::shared_ptr<MayaFlux::Buffers::Buffer>& buffer) override
    {
        const auto audio = std::dynamic_pointer_cast<MayaFlux::Buffers::AudioBuffer>(buffer);
        if (!audio) {
            return;
        }
        auto& data = audio->get_data();

        const auto read = [this](size_t i, double unset) {
            const double v = m_osc->value(i);
            return std::isnan(v) ? unset : v;
        };
        const double pitch = std::clamp(read(k_pitch_at, k_pitch), 50.0, 500.0);
        const double level = std::clamp(read(k_level_at, 0.0), 0.0, 1.0) * k_most;
        const double glide = std::clamp(read(k_glide_at, k_glide), 0.005, 2.0);
        const double target = std::log(pitch);

        if (level == 0.0 && m_level < 1e-5) {
            // Silent: the next onset starts at the pitch asked for, not gliding from the last.
            std::ranges::fill(data, 0.0);
            m_level = 0.0;
            m_log_pitch = target;
            audio->mark_for_processing(false);
            m_sounding->store(false, std::memory_order_relaxed);
            return;
        }

        const double pitch_step = 1.0 - std::exp(-1.0 / (glide * m_rate));
        for (double& out : data) {
            m_log_pitch += (target - m_log_pitch) * pitch_step;
            m_level += (level - m_level) * m_level_step;
            m_phase += std::exp(m_log_pitch) / m_rate;
            m_phase -= std::floor(m_phase);
            m_low += (pulse(m_phase) - m_low) * m_smooth;
            out = m_low * m_level;
        }
        audio->mark_for_processing(true);
        m_sounding->store(true, std::memory_order_relaxed);
    }

private:
    static constexpr size_t k_pitch_at = OscControl::index_of("buzz_pitch");
    static constexpr size_t k_level_at = OscControl::index_of("buzz_level");
    static constexpr size_t k_glide_at = OscControl::index_of("buzz_glide");

    /** Rosenberg's glottal flow, differentiated, over one period: closing peak -1, no DC. */
    static double pulse(double p)
    {
        constexpr double open = 0.4;
        constexpr double close = 0.16;
        if (p < open) {
            return (close / open) * std::sin(std::numbers::pi * p / open);
        }
        if (p < open + close) {
            return -std::sin(std::numbers::pi * (p - open) / (2.0 * close));
        }
        return 0.0;
    }

    std::shared_ptr<const OscControl> m_osc;
    std::shared_ptr<std::atomic<bool>> m_sounding;
    double m_rate;
    double m_level_step;
    double m_smooth;
    double m_log_pitch { std::log(k_pitch) };
    double m_level { 0.0 };
    double m_phase { 0.0 };
    double m_low { 0.0 };
};

} // namespace overtone
// NOLINTEND
