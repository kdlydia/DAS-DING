// NOLINTBEGIN
#pragma once

#include "MayaFlux/MayaFlux.hpp"
#include "MayaFlux/Transitive/Memory/SnapshotCell.hpp"

#include "Glyphs.hpp"
#include "Npy.hpp"
#include "OscControl.hpp"
#include "Tendencies.hpp"

#include <array>
#include <atomic>
#include <cmath>
#include <filesystem>
#include <numbers>
#include <span>

/**
 * @file Grains.hpp
 * @brief Painting with grains of your own voice, placed round the head.
 *
 * While the pen touches (the tablet's, or /glyph/pen over OSC), grains are sprayed from the
 * material: the last phrase you sang, at start the karaoke take. x scrubs through the phrase and
 * carries the grains from the left of the head to the right; height lifts their pitch (up to 7
 * semitones either way) and their place above or below; pressure makes them denser and louder.
 * The hand's tendencies change the spray: a settled hand gives long grains, close to a freeze;
 * surprise scatters where in the phrase they come from; spread scatters them wider round the head.
 * /grains/level 0 turns the spray off (1 until sent).
 *
 * Each grain is windowed (Hann), resampled for its pitch and convolved with the KEMAR responses
 * for its own direction, block by block, on the audio thread, with no allocation or lock:
 * the material is read through a MayaFlux SnapshotCell and copied into a preallocated grain.
 * Like BinauralEngine, one render per cycle serves both ears.
 */

namespace overtone {

class GrainCloud {
public:
    static constexpr size_t k_grains = 8;
    static constexpr double k_longest = 0.35;
    /** Pen speed (page widths a second) under which no grains start: holding still is silence. */
    static constexpr double k_still_speed = 0.03;
    /** Pen speed at which grains start at their full rate. */
    static constexpr double k_full_speed = 0.4;
    /** Seconds the pen's speed is smoothed over: a ring moves the pen in steps 11 times a second. */
    static constexpr double k_motion_seconds = 0.15;

    GrainCloud(const std::filesystem::path& hrtf, std::vector<std::shared_ptr<const GlyphPen>> pens,
        std::shared_ptr<const Tendencies> tendencies, std::shared_ptr<const OscControl> osc, double rate, size_t block)
        : m_pens(std::move(pens))
        , m_tendencies(std::move(tendencies))
        , m_osc(std::move(osc))
        , m_rate(rate)
        , m_block(block)
    {
        const auto hrir = npy::read(hrtf / "kemar_hrir.npy");
        const auto dirs = npy::read(hrtf / "kemar_dirs.npy");
        if (dirs.columns != 2 || hrir.rows != 2 * dirs.rows || hrir.columns == 0) {
            throw std::runtime_error("data/hrtf does not hold two responses per direction");
        }
        m_taps = hrir.columns;
        m_hrir = hrir.values;
        for (size_t i = 0; i < dirs.rows; ++i) {
            m_dirs.push_back(unit(dirs.row(i)[1], dirs.row(i)[0]));
        }
        for (auto& g : m_grains) {
            g.samples.assign(static_cast<size_t>(k_longest * rate) + 1, 0.0);
            g.ext.assign(m_taps - 1 + block, 0.0);
        }
        for (auto& ear : m_out) {
            ear.assign(block, 0.0);
        }
    }

    /** @brief New material to paint with, peaking at 0.8. Frame thread. */
    void set_material(std::vector<double> samples)
    {
        double peak = 0.0;
        for (const double v : samples) {
            peak = std::max(peak, std::abs(v));
        }
        if (peak > 0.0) {
            for (double& v : samples) {
                v *= 0.8 / peak;
            }
        }
        m_material.publish(std::move(samples));
    }

    [[nodiscard]] bool sounding() const { return m_sounding_flag.load(std::memory_order_relaxed); }

    /** @brief This cycle's block for one ear (0 left, 1 right). Audio thread. */
    bool ear(size_t which, std::span<double> out)
    {
        if (m_taken[which]) {
            render(std::min(out.size(), m_block));
            m_taken = { false, false };
        }
        m_taken[which] = true;
        const size_t n = std::min(out.size(), m_block);
        std::copy_n(m_out[which].begin(), n, out.begin());
        std::fill(out.begin() + static_cast<std::ptrdiff_t>(n), out.end(), 0.0);
        return m_sounding;
    }

private:
    struct Vec {
        double x {}, y {}, z {};
    };
    struct Grain {
        std::vector<double> samples;
        std::vector<double> ext;
        size_t length {};
        size_t at {};
        size_t dir {};
        bool active { false };
    };

    static Vec unit(double azimuth, double elevation)
    {
        const double a = azimuth * std::numbers::pi / 180.0;
        const double e = elevation * std::numbers::pi / 180.0;
        return { std::cos(e) * std::cos(a), std::cos(e) * std::sin(a), std::sin(e) };
    }

    [[nodiscard]] size_t nearest(const Vec& v) const
    {
        size_t best = 0;
        double most = -2.0;
        for (size_t i = 0; i < m_dirs.size(); ++i) {
            const double d = v.x * m_dirs[i].x + v.y * m_dirs[i].y + v.z * m_dirs[i].z;
            if (d > most) {
                most = d;
                best = i;
            }
        }
        return best;
    }

    /** A draw in [0, 1) from xorshift: no locks, no allocation. */
    double draw()
    {
        m_seed ^= m_seed << 13U;
        m_seed ^= m_seed >> 17U;
        m_seed ^= m_seed << 5U;
        return static_cast<double>(m_seed) / 4294967296.0;
    }

    void spawn(double x, double y, double pressure)
    {
        Grain* free = nullptr;
        for (auto& g : m_grains) {
            if (!g.active) {
                free = &g;
                break;
            }
        }
        const auto material = m_material.read();
        if (!free || !material || material->size() < 4096) {
            return;
        }
        const auto& m = *material;
        const bool tending = m_tendencies && !std::isnan(m_tendencies->azimuth());
        const double settled = tending ? m_tendencies->settled() : 0.0;
        const double surprise = tending ? m_tendencies->surprise() : 0.0;
        const double spread = tending ? m_tendencies->spread() : 0.0;

        const double seconds = std::min(k_longest, 0.06 + 0.25 * settled + 0.04 * draw());
        const size_t length = static_cast<size_t>(seconds * m_rate);
        const double ratio = std::exp2(((0.5 - y) * 14.0 + (draw() - 0.5) * 0.6) / 12.0);
        const double span = static_cast<double>(length) * ratio;
        const double room = std::max(0.0, static_cast<double>(m.size()) - span - 2.0);
        const double scatter = (draw() - 0.5) * 2.0 * (0.02 + 0.4 * surprise) * room;
        const double start = std::clamp(x * room + scatter, 0.0, room);
        const double gain = 0.25 * (0.3 + 0.7 * std::clamp(pressure, 0.0, 1.0));
        for (size_t i = 0; i < length; ++i) {
            const double pos = start + static_cast<double>(i) * ratio;
            const auto k = static_cast<size_t>(pos);
            const double f = pos - static_cast<double>(k);
            const double window = 0.5 - 0.5 * std::cos(2.0 * std::numbers::pi * static_cast<double>(i) / static_cast<double>(length - 1));
            free->samples[i] = (m[k] * (1.0 - f) + m[k + 1] * f) * window * gain;
        }
        const double azimuth = (x - 0.5) * 160.0 + (draw() - 0.5) * 2.0 * (10.0 + 60.0 * spread);
        const double elevation = std::clamp((0.5 - y) * 80.0 + (draw() - 0.5) * 20.0, -40.0, 90.0);
        free->dir = nearest(unit(azimuth, elevation));
        free->length = length;
        free->at = 0;
        std::fill(free->ext.begin(), free->ext.end(), 0.0);
        free->active = true;
    }

    void render(size_t n)
    {
        for (auto& ear : m_out) {
            std::fill_n(ear.begin(), n, 0.0);
        }

        // Which pen touches, if any.
        const GlyphPen::Now* touching = nullptr;
        std::array<GlyphPen::Now, 4> now {};
        for (size_t i = 0; i < m_pens.size() && i < now.size(); ++i) {
            now[i] = m_pens[i]->now();
            if (now[i].contact && !touching) {
                touching = &now[i];
            }
        }
        // Grains follow movement: their rate rises with how fast the pen moves, and none start while it holds still.
        const double dt = static_cast<double>(n) / m_rate;
        if (touching) {
            if (m_was_touching) {
                const double moved = std::hypot((touching->x - m_last_x) * k_tablet_aspect, touching->y - m_last_y) / dt;
                m_speed += (moved - m_speed) * (1.0 - std::exp(-dt / k_motion_seconds));
            } else {
                m_speed = 0.0;
            }
            m_last_x = touching->x;
            m_last_y = touching->y;
        }
        m_was_touching = touching != nullptr;
        const double motion = std::clamp((m_speed - k_still_speed) / (k_full_speed - k_still_speed), 0.0, 1.0);

        const double level = m_osc ? m_osc->value(OscControl::index_of("grains_level")) : NAN;
        if (touching && (std::isnan(level) || level > 0.0)) {
            m_phase += (8.0 + 22.0 * std::clamp(touching->pressure, 0.0, 1.0)) * motion * dt;
            for (int spawned = 0; m_phase >= 1.0 && spawned < 4; ++spawned) {
                spawn(touching->x, touching->y, touching->pressure);
                m_phase -= 1.0;
            }
            m_phase = std::min(m_phase, 1.0);
        }

        bool any = false;
        for (auto& g : m_grains) {
            if (!g.active) {
                continue;
            }
            any = true;
            double* in = g.ext.data() + m_taps - 1;
            for (size_t i = 0; i < n; ++i) {
                const size_t k = g.at + i;
                in[i] = k < g.length ? g.samples[k] : 0.0;
            }
            for (size_t ear = 0; ear < 2; ++ear) {
                const double* h = m_hrir.data() + (2 * g.dir + ear) * m_taps;
                auto& out = m_out[ear];
                for (size_t i = 0; i < n; ++i) {
                    const double* x = in + i;
                    double sum = 0.0;
                    for (size_t t = 0; t < m_taps; ++t) {
                        sum += h[t] * x[-static_cast<std::ptrdiff_t>(t)];
                    }
                    out[i] += sum;
                }
            }
            std::copy(g.ext.begin() + static_cast<std::ptrdiff_t>(n), g.ext.begin() + static_cast<std::ptrdiff_t>(n + m_taps - 1), g.ext.begin());
            g.at += n;
            if (g.at >= g.length + m_taps) {
                g.active = false;
            }
        }
        m_sounding = any;
        m_sounding_flag.store(any, std::memory_order_relaxed);
    }

    std::vector<std::shared_ptr<const GlyphPen>> m_pens;
    std::shared_ptr<const Tendencies> m_tendencies;
    std::shared_ptr<const OscControl> m_osc;
    double m_rate;
    size_t m_block;
    size_t m_taps {};
    std::vector<double> m_hrir;
    std::vector<Vec> m_dirs;
    MayaFlux::Memory::SnapshotCell<std::vector<double>> m_material { std::vector<double> {} };
    std::array<Grain, k_grains> m_grains;
    std::array<std::vector<double>, 2> m_out;
    std::array<bool, 2> m_taken { true, true };
    bool m_sounding { false };
    std::atomic<bool> m_sounding_flag { false };
    double m_phase { 0.0 };
    double m_speed { 0.0 };
    double m_last_x { 0.5 };
    double m_last_y { 0.5 };
    bool m_was_touching { false };
    uint32_t m_seed { 2463534242U };
};

/** @brief Default processor of one output buffer: takes one ear from an engine every cycle. */
template <typename Engine>
class StereoEar final : public MayaFlux::Buffers::BufferProcessor {
public:
    StereoEar(std::shared_ptr<Engine> engine, size_t ear)
        : m_engine(std::move(engine))
        , m_ear(ear)
    {
    }

    void processing_function(const std::shared_ptr<MayaFlux::Buffers::Buffer>& buffer) override
    {
        const auto audio = std::dynamic_pointer_cast<MayaFlux::Buffers::AudioBuffer>(buffer);
        if (!audio) {
            return;
        }
        audio->mark_for_processing(m_engine->ear(m_ear, audio->get_data()));
    }

private:
    std::shared_ptr<Engine> m_engine;
    size_t m_ear;
};

} // namespace overtone
// NOLINTEND
