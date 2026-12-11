// NOLINTBEGIN
#pragma once

#include "MayaFlux/MayaFlux.hpp"

#include "GlottalSource.hpp"
#include "OscControl.hpp"
#include "VocalTract.hpp"

#include <atomic>
#include <cmath>

/**
 * @file Tract.hpp
 * @brief A live vocal tract, Pink Trombone style: a glottal pulse train through a 44-section tube.
 *
 * mf_follow's GlottalSource excites mf_follow's VocalTract (Kelly-Lochbaum, 16 cm). The shape comes
 * over OSC, each 0..1: /tract/tongue (0 back, 1 front), /tract/open (0 closed, 1 open),
 * /tract/lips (0 spread, 1 round); /tract/level 0..1 (0 silent) and /tract/pitch in Hz.
 * Routes in data/osc.json can drive them from a ring (data/presets/tract.json).
 *
 * The tract moves toward a new shape over 30 ms and the pitch glides, so values that arrive in
 * steps (a ring sends 11 a second) do not click. One engine renders a block per cycle and both
 * output channels take it; a channel is marked empty while silent so the mix does not count it.
 */

namespace overtone {

class TractEngine {
public:
    /** Loudest output, before the system volume. */
    static constexpr double k_most = 0.5;
    static constexpr double k_pitch = 180.0;
    /** Output gain on the tube's pressure at the lips: an open vowel at level 0.8 peaks near 0.35, a rounded one about 4 times quieter. */
    static constexpr double k_gain = 3.0;
    static constexpr double k_glide = 0.06;

    TractEngine(std::shared_ptr<const OscControl> osc, double rate, size_t block)
        : m_osc(std::move(osc))
        , m_rate(rate)
        , m_block(block)
        , m_source(std::make_shared<MayaFlux::Nodes::Generator::GlottalSource>(static_cast<float>(k_pitch), 0.97, 1.0))
        , m_tract(std::make_shared<MayaFlux::Nodes::Network::VocalTract>(44, rate))
        , m_level_step(1.0 - std::exp(-1.0 / (0.01 * rate)))
        , m_out(block, 0.0)
    {
        m_tract->set_exciter(m_source);
        m_tract->set_movement(0.03);
    }

    /** @brief Whether the tract sounds now. Any thread. */
    [[nodiscard]] bool sounding() const { return m_sounding_flag.load(std::memory_order_relaxed); }

    /**
     * @brief This cycle's block for one output channel (0 or 1). Audio thread.
     * @return Whether anything sounds.
     */
    bool channel(size_t which, std::span<double> out)
    {
        if (m_taken[which]) {
            render(std::min(out.size(), m_block));
            m_taken = { false, false };
        }
        m_taken[which] = true;
        const size_t n = std::min(out.size(), m_block);
        std::copy_n(m_out.begin(), n, out.begin());
        std::fill(out.begin() + static_cast<std::ptrdiff_t>(n), out.end(), 0.0);
        return m_sounding;
    }

private:
    static constexpr size_t k_tongue_at = OscControl::index_of("tract_tongue");
    static constexpr size_t k_open_at = OscControl::index_of("tract_open");
    static constexpr size_t k_lips_at = OscControl::index_of("tract_lips");
    static constexpr size_t k_level_at = OscControl::index_of("tract_level");
    static constexpr size_t k_pitch_at = OscControl::index_of("tract_pitch");

    void render(size_t n)
    {
        const auto read = [this](size_t i, double unset) {
            const double v = m_osc->value(i);
            return std::isnan(v) ? unset : v;
        };
        const double level = std::clamp(read(k_level_at, 0.0), 0.0, 1.0);
        const double target_pitch = std::log(std::clamp(read(k_pitch_at, k_pitch), 50.0, 600.0));

        if (level == 0.0 && m_level < 1e-5) {
            std::fill_n(m_out.begin(), n, 0.0);
            m_level = 0.0;
            m_log_pitch = target_pitch;
            m_sounding = false;
            m_sounding_flag.store(false, std::memory_order_relaxed);
            return;
        }

        // A new shape only when it changed: computing the diameters allocates.
        const MayaFlux::Kinesis::TractShape shape {
            .front = std::clamp(read(k_tongue_at, 0.5), 0.0, 1.0),
            .height = 1.0 - std::clamp(read(k_open_at, 0.5), 0.0, 1.0),
            .rounding = std::clamp(read(k_lips_at, 0.0), 0.0, 1.0),
        };
        if (std::abs(shape.front - m_shape.front) + std::abs(shape.height - m_shape.height) + std::abs(shape.rounding - m_shape.rounding) > 1e-4) {
            m_shape = shape;
            m_tract->set_shape(shape);
        }

        // The pitch glides once per block, which is fine grain at 48 kHz.
        const double block_seconds = static_cast<double>(n) / m_rate;
        m_log_pitch += (target_pitch - m_log_pitch) * (1.0 - std::exp(-block_seconds / k_glide));
        m_source->set_frequency(static_cast<float>(std::exp(m_log_pitch)));

        m_tract->process_batch(static_cast<unsigned int>(n));
        const auto lips = m_tract->get_audio_buffer();
        for (size_t i = 0; i < n; ++i) {
            m_level += (level - m_level) * m_level_step;
            const double x = lips && i < lips->size() ? (*lips)[i] * k_gain * m_level : 0.0;
            // Soft cap at k_most: the speaker may be against skin.
            m_out[i] = k_most * std::tanh(x / k_most);
        }
        m_sounding = true;
        m_sounding_flag.store(true, std::memory_order_relaxed);
    }

    std::shared_ptr<const OscControl> m_osc;
    double m_rate;
    size_t m_block;
    std::shared_ptr<MayaFlux::Nodes::Generator::GlottalSource> m_source;
    std::shared_ptr<MayaFlux::Nodes::Network::VocalTract> m_tract;
    double m_level_step;
    std::vector<double> m_out;
    MayaFlux::Kinesis::TractShape m_shape { .front = -1.0, .height = -1.0, .rounding = -1.0 };
    double m_log_pitch { std::log(k_pitch) };
    double m_level { 0.0 };
    bool m_sounding { false };
    std::atomic<bool> m_sounding_flag { false };
    std::array<bool, 2> m_taken { true, true };
};

/** @brief Default processor of one output buffer: takes the tract's block every cycle. */
class TractChannel final : public MayaFlux::Buffers::BufferProcessor {
public:
    TractChannel(std::shared_ptr<TractEngine> engine, size_t which)
        : m_engine(std::move(engine))
        , m_which(which)
    {
    }

    void processing_function(const std::shared_ptr<MayaFlux::Buffers::Buffer>& buffer) override
    {
        const auto audio = std::dynamic_pointer_cast<MayaFlux::Buffers::AudioBuffer>(buffer);
        if (!audio) {
            return;
        }
        audio->mark_for_processing(m_engine->channel(m_which, audio->get_data()));
    }

private:
    std::shared_ptr<TractEngine> m_engine;
    size_t m_which;
};

} // namespace overtone
// NOLINTEND
