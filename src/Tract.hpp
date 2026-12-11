// NOLINTBEGIN
#pragma once

#include "MayaFlux/MayaFlux.hpp"

#include "GlottalSource.hpp"
#include "OscControl.hpp"
#include "VocalTract.hpp"

#include <atomic>
#include <cmath>
#include <numbers>

/**
 * @file Tract.hpp
 * @brief A live vocal tract, Pink Trombone style: a glottal pulse train through a 44-section tube.
 *
 * mf_follow's GlottalSource excites mf_follow's VocalTract (Kelly-Lochbaum, 16 cm). The shape comes
 * over OSC, each 0..1: /tract/tongue (0 back, 1 front), /tract/open (0 closed, 1 open),
 * /tract/lips (0 spread, 1 round); /tract/level 0..1 (0 silent) and /tract/pitch in Hz.
 * Routes in data/osc.json can drive them from a ring (data/presets/tract.json).
 *
 * Pink Trombone's other hand: /tract/place (0 throat, 1 lips) and /tract/narrow (0 open, 1 closed)
 * narrow the tube around one place, over the vowel. Narrow but still open, air hisses there, as in
 * a fricative; closed, the sound stops. A voicing shorter than k_tap with a place set is a tap: the
 * voice goes on a little, across a short closure and its release, as in a plosive (b, d, g by place).
 *
 * The tract moves toward a new shape over 30 ms and the pitch glides, so values that arrive in
 * steps (a ring sends 11 a second) do not click. One engine renders a block per cycle and both
 * output channels take it; a channel is marked empty while silent so the mix does not count it.
 * The tube runs while silent too, so its shape follows the settings and the mouth window shows it.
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
    static constexpr size_t k_sections = 44;
    /** Seconds the tube takes to cover 1 - 1/e of a change of shape; during a tap's closure and release, k_snap. */
    static constexpr double k_movement = 0.03;
    static constexpr double k_snap = 0.008;
    /** A voicing shorter than this, with a place set, is a tap, as the air pen's taps are. */
    static constexpr double k_tap = 0.35;
    /** After a tap: the closure, then the voice going on past the release. */
    static constexpr double k_closure = 0.08;
    static constexpr double k_tail = 0.2;
    /** Hiss at a narrowing, against the voice's k_gain: about as loud as the vowel around it. */
    static constexpr double k_hiss = 0.25;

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
        m_tract->set_movement(k_movement);
    }

    /** @brief Whether the tract sounds now. Any thread. */
    [[nodiscard]] bool sounding() const { return m_sounding_flag.load(std::memory_order_relaxed); }

    /** @brief Whether any tract setting has had a value. Any thread. */
    [[nodiscard]] bool asked() const
    {
        return std::ranges::any_of(std::array { k_tongue_at, k_open_at, k_lips_at, k_level_at, k_pitch_at, k_place_at, k_narrow_at },
            [this](size_t i) { return !std::isnan(m_osc->value(i)); });
    }

    /**
     * @brief The tube's diameters now, cm, glottis first. Any thread: VocalTract keeps each in an
     *        atomic, stored once per block on the audio thread, so a reader takes no lock.
     */
    [[nodiscard]] std::vector<double> diameters() const { return m_tract->diameters(); }

    /** @brief How loud the voice is now, 0..1, as it sounds. Any thread. */
    [[nodiscard]] double level() const { return m_level_shown.load(std::memory_order_relaxed); }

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
    static constexpr size_t k_place_at = OscControl::index_of("tract_place");
    static constexpr size_t k_narrow_at = OscControl::index_of("tract_narrow");

    /** mf_follow's rest diameter, cm: narrow 0 leaves the tube as wide as this. */
    static constexpr double k_rest_cm = 2.4;
    static constexpr double k_length_cm = 16.0;
    /** The first section a place can narrow: just past the larynx. */
    static constexpr double k_place_from = 4.0;
    /** Narrowest wider than this means no narrowing: no hiss. */
    static constexpr double k_no_narrowing = 10.0;
    static constexpr double k_hiss_q = 1.2;

    void render(size_t n)
    {
        const auto read = [this](size_t i, double unset) {
            const double v = m_osc->value(i);
            return std::isnan(v) ? unset : v;
        };
        const double block_seconds = static_cast<double>(n) / m_rate;
        const double place = read(k_place_at, NAN);
        const double level = voicing(std::clamp(read(k_level_at, 0.0), 0.0, 1.0), block_seconds, !std::isnan(place));
        const double target_pitch = std::log(std::clamp(read(k_pitch_at, k_pitch), 50.0, 600.0));
        const bool silent = level == 0.0 && m_level < 1e-5;

        // A new target only when the shape or the narrowing changed: computing the diameters allocates.
        const MayaFlux::Kinesis::TractShape shape {
            .front = std::clamp(read(k_tongue_at, 0.5), 0.0, 1.0),
            .height = 1.0 - std::clamp(read(k_open_at, 0.5), 0.0, 1.0),
            .rounding = std::clamp(read(k_lips_at, 0.0), 0.0, 1.0),
        };
        const double at = std::isnan(place) ? -1.0 : k_place_from + std::clamp(place, 0.0, 1.0) * (static_cast<double>(k_sections - 1) - k_place_from);
        const double to = k_rest_cm * (1.0 - (closing() ? 1.0 : std::clamp(read(k_narrow_at, 0.0), 0.0, 1.0)));
        if (std::abs(shape.front - m_shape.front) + std::abs(shape.height - m_shape.height) + std::abs(shape.rounding - m_shape.rounding)
                + std::abs(at - m_at) + std::abs(to - m_to)
            > 1e-4) {
            m_shape = shape;
            m_at = at;
            m_to = to;
            auto d = MayaFlux::Kinesis::tract_diameters(shape, k_sections);
            m_narrowest_target = k_no_narrowing;
            if (at >= 0.0) {
                narrow_at(d, at, to);
                m_narrowest_target = d[static_cast<size_t>(std::lround(at))];
                set_hiss_band(at);
            }
            m_tract->set_target(d);
        }

        // A tap's closure and release are quick, as lips and tongue tip are.
        const double movement = m_since_tap >= 0.0 ? k_snap : k_movement;
        if (movement != m_movement) {
            m_movement = movement;
            m_tract->set_movement(movement);
        }

        // The pitch glides once per block, which is fine grain at 48 kHz.
        m_log_pitch = silent ? target_pitch : m_log_pitch + (target_pitch - m_log_pitch) * (1.0 - std::exp(-block_seconds / k_glide));
        m_source->set_frequency(static_cast<float>(std::exp(m_log_pitch)));

        // The tube runs while silent too, so its shape follows the settings.
        m_tract->process_batch(static_cast<unsigned int>(n));
        m_narrowest += (m_narrowest_target - m_narrowest) * (1.0 - std::exp(-block_seconds / movement));

        if (silent) {
            std::fill_n(m_out.begin(), n, 0.0);
            m_level = 0.0;
            m_sounding = false;
            m_sounding_flag.store(false, std::memory_order_relaxed);
            m_level_shown.store(0.0, std::memory_order_relaxed);
            return;
        }

        // Turbulence where the narrowing is narrow but open: Pink Trombone's limits, 0.3 and 0.7 of
        // its rest diameter 1.5, taken to this tube's 2.4 cm.
        const double hiss = k_hiss * std::clamp((1.12 - m_narrowest) / 0.2, 0.0, 1.0) * std::clamp((m_narrowest - 0.48) / 0.05, 0.0, 1.0);
        // VocalTract keeps every section at least 0.05 cm wide, and through so short and narrow a
        // section the lowest harmonics still pass (7 dB down, measured), so a closure would not stop
        // the sound. Narrower than the hiss's range, the voice goes down with it, to a voice bar 20 dB down.
        const double open = 0.1 + 0.9 * std::clamp((m_narrowest - 0.1) / (0.48 - 0.1), 0.0, 1.0);

        const auto lips = m_tract->get_audio_buffer();
        for (size_t i = 0; i < n; ++i) {
            m_level += (level - m_level) * m_level_step;
            const double through = m_open + (open - m_open) * static_cast<double>(i + 1) / static_cast<double>(n);
            const double voice = lips && i < lips->size() ? (*lips)[i] * k_gain * through : 0.0;
            const double x = (voice + (hiss > 0.0 ? hiss * band(noise()) : 0.0)) * m_level;
            // Soft cap at k_most: the speaker may be against skin.
            m_out[i] = k_most * std::tanh(x / k_most);
        }
        m_open = open;
        m_sounding = true;
        m_sounding_flag.store(true, std::memory_order_relaxed);
        m_level_shown.store(m_level, std::memory_order_relaxed);
    }

    /**
     * @brief The level to sound at: the one asked for, and after a tap with a place set, the tap's
     *        level a little longer, across the closure and its release.
     */
    double voicing(double asked, double dt, bool placed)
    {
        if (asked > 0.0) {
            m_voiced_for += dt;
            m_tap_level = asked;
            m_since_tap = -1.0;
            return asked;
        }
        if (placed && m_voiced_for > 0.0 && m_voiced_for < k_tap) {
            m_since_tap = 0.0;
        }
        m_voiced_for = 0.0;
        if (m_since_tap < 0.0) {
            return 0.0;
        }
        m_since_tap += dt;
        if (m_since_tap >= k_closure + k_tail) {
            m_since_tap = -1.0;
            return 0.0;
        }
        return m_tap_level;
    }

    /** @brief Whether a tap's closure holds now. */
    [[nodiscard]] bool closing() const { return m_since_tap >= 0.0 && m_since_tap < k_closure; }

    /**
     * @brief Narrow @p d to @p to cm around section @p at, as Pink Trombone's touch does: over 10
     *        sections at the back, 5 from the tongue tip on, with a raised-cosine edge.
     */
    static void narrow_at(std::span<double> d, double at, double to)
    {
        constexpr double back = 25.0;
        constexpr double tip = 32.0;
        const double width = at < back ? 10.0 : at >= tip ? 5.0 : 10.0 - 5.0 * (at - back) / (tip - back);
        for (size_t i = 0; i < d.size(); ++i) {
            const double from = std::abs(static_cast<double>(i) - at) - 0.5;
            const double keep = from <= 0.0 ? 0.0 : from >= width ? 1.0 : 0.5 * (1.0 - std::cos(std::numbers::pi * from / width));
            if (to < d[i]) {
                d[i] = to + (d[i] - to) * keep;
            }
        }
    }

    /**
     * @brief Tune the hiss to the cavity in front of the narrowing, which rings at a quarter wave:
     *        short (s, at the teeth) is high, long (h, in the throat) is low. A band-pass biquad.
     */
    void set_hiss_band(double at)
    {
        const double front_cm = std::max(0.5, k_length_cm * (static_cast<double>(k_sections - 1) - at) / static_cast<double>(k_sections - 1));
        const double hz = std::clamp(35000.0 / (4.0 * front_cm), 500.0, 7000.0);
        const double w = 2.0 * std::numbers::pi * hz / m_rate;
        const double alpha = std::sin(w) / (2.0 * k_hiss_q);
        m_b0 = alpha / (1.0 + alpha);
        m_a1 = -2.0 * std::cos(w) / (1.0 + alpha);
        m_a2 = (1.0 - alpha) / (1.0 + alpha);
    }

    double band(double x)
    {
        const double y = m_b0 * (x - m_x2) - m_a1 * m_y1 - m_a2 * m_y2;
        m_x2 = m_x1;
        m_x1 = x;
        m_y2 = m_y1;
        m_y1 = y;
        return y;
    }

    /** White noise in -1..1 (xorshift). */
    double noise()
    {
        m_seed ^= m_seed << 13;
        m_seed ^= m_seed >> 17;
        m_seed ^= m_seed << 5;
        return static_cast<double>(m_seed) / 2147483648.0 - 1.0;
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
    std::atomic<double> m_level_shown { 0.0 };

    /** The narrowing as last set: its section (-1 none) and diameter. */
    double m_at { -2.0 };
    double m_to { -1.0 };
    /** The narrowest diameter at the place, aimed for and as the tube has it now (moved as it moves). */
    double m_narrowest_target { k_no_narrowing };
    double m_narrowest { k_no_narrowing };
    /** How much of the voice the narrowing lets through, as at the end of the last block. */
    double m_open { 1.0 };
    double m_movement { k_movement };
    double m_voiced_for { 0.0 };
    double m_tap_level { 0.0 };
    double m_since_tap { -1.0 };
    double m_b0 { 0.0 };
    double m_a1 { 0.0 };
    double m_a2 { 0.0 };
    double m_x1 { 0.0 };
    double m_x2 { 0.0 };
    double m_y1 { 0.0 };
    double m_y2 { 0.0 };
    uint32_t m_seed { 0x9e3779b9U };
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
