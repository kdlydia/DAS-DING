// NOLINTBEGIN
#pragma once

#include "MayaFlux/MayaFlux.hpp"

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
 * @file Binaural.hpp
 * @brief Answers placed around the head for headphones: each is convolved with the left and right
 * ear responses of the KEMAR dummy head (Gardner & Martin, MIT Media Lab, 1994) for its direction.
 *
 * The direction comes over OSC: /space/azimuth in degrees (0 ahead, 90 right, -90 left, 180
 * behind) and /space/elevation (-40 below to 90 above). Without an azimuth sent, the hand's
 * drift in Tendencies sets it. It follows them with a 0.1 s lag, so
 * data that arrives in chunks moves smoothly, and the nearest of the 710 measured directions is
 * used, crossfaded over one block when it changes. data/hrtf holds the responses at 48 kHz.
 *
 * BinauralEngine mixes what plays and renders both ears once per cycle; a BinauralEar on each
 * output buffer takes its ear. The audio callback processes channel 0 then channel 1 every
 * cycle, so both ears come from the same render. No allocation or lock on the audio thread:
 * answers are handed over in preallocated slots, as PhraseCatcher hands over phrases.
 */

namespace overtone {

class BinauralEngine {
public:
    static constexpr size_t k_slots = 4;

    BinauralEngine(const std::filesystem::path& folder, std::shared_ptr<const OscControl> osc,
        std::shared_ptr<const Tendencies> tendencies, double rate, size_t block, size_t most_frames)
        : m_osc(std::move(osc))
        , m_tendencies(std::move(tendencies))
        , m_follow(1.0 - std::exp(-static_cast<double>(block) / (0.1 * rate)))
    {
        const auto hrir = npy::read(folder / "kemar_hrir.npy");
        const auto dirs = npy::read(folder / "kemar_dirs.npy");
        if (dirs.columns != 2 || hrir.rows != 2 * dirs.rows || hrir.columns == 0) {
            throw std::runtime_error("data/hrtf: kemar_hrir.npy should have two rows (left, right) for each row of kemar_dirs.npy");
        }
        m_taps = hrir.columns;
        m_hrir = hrir.values;
        for (size_t i = 0; i < dirs.rows; ++i) {
            m_dirs.push_back(unit(dirs.row(i)[1], dirs.row(i)[0]));
        }
        m_current = nearest(unit(0.0, 0.0));
        m_ext.assign(m_taps - 1 + block, 0.0);
        m_block = block;
        for (auto& ear : m_out) {
            ear.assign(block, 0.0);
            m_fade.assign(block, 0.0);
        }
        for (auto& slot : m_slots) {
            slot.samples.resize(most_frames);
        }
    }

    /** @brief Start playing @p samples, if a slot is free. Call from one thread only. */
    bool play(const std::vector<double>& samples)
    {
        for (auto& slot : m_slots) {
            if (slot.playing.load(std::memory_order_acquire)) {
                continue;
            }
            slot.length = std::min(samples.size(), slot.samples.size());
            std::copy_n(samples.begin(), slot.length, slot.samples.begin());
            slot.at = 0;
            slot.playing.store(true, std::memory_order_release);
            return true;
        }
        return false;
    }

    /**
     * @brief This cycle's block for one ear (0 left, 1 right). Audio thread.
     * @return Whether anything sounds.
     */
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
    struct Slot {
        std::vector<double> samples;
        size_t length {};
        size_t at {};
        std::atomic<bool> playing { false };
    };

    /** x ahead, y right, z up, from azimuth (right of ahead) and elevation in degrees. */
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

    /** Convolve the extended input with direction @p dir's ear @p ear into @p out. */
    void convolve(size_t dir, size_t ear, size_t n, std::vector<double>& out) const
    {
        const double* h = m_hrir.data() + (2 * dir + ear) * m_taps;
        for (size_t i = 0; i < n; ++i) {
            const double* x = m_ext.data() + i + m_taps - 1;
            double sum = 0.0;
            for (size_t k = 0; k < m_taps; ++k) {
                sum += h[k] * x[-static_cast<std::ptrdiff_t>(k)];
            }
            out[i] = sum;
        }
    }

    void render(size_t n)
    {
        double* mono = m_ext.data() + m_taps - 1;
        std::fill_n(mono, n, 0.0);
        bool any = false;
        for (auto& slot : m_slots) {
            if (!slot.playing.load(std::memory_order_acquire)) {
                continue;
            }
            any = true;
            const size_t take = std::min(n, slot.length - slot.at);
            for (size_t i = 0; i < take; ++i) {
                mono[i] += slot.samples[slot.at + i];
            }
            slot.at += take;
            if (slot.at >= slot.length) {
                slot.playing.store(false, std::memory_order_release);
            }
        }
        // After the last answer, the responses' tails still ring for one length of them.
        m_tail = any ? m_taps : (m_tail > n ? m_tail - n : 0);
        m_sounding = any || m_tail > 0;

        if (!m_sounding) {
            for (auto& ear : m_out) {
                std::fill_n(ear.begin(), n, 0.0);
            }
        } else {
            const auto read = [this](size_t i) {
                const double v = m_osc->value(i);
                return std::isnan(v) ? 0.0 : v;
            };
            // Azimuth turns the shorter way round the head, so left to right passes ahead or behind.
            double azimuth = m_osc->value(k_azimuth_at);
            if (std::isnan(azimuth) && m_tendencies) {
                azimuth = m_tendencies->azimuth();
            }
            azimuth = std::isnan(azimuth) ? 0.0 : azimuth;
            m_azimuth += std::remainder(azimuth - m_azimuth, 360.0) * m_follow;
            m_elevation += (std::clamp(read(k_elevation_at), -40.0, 90.0) - m_elevation) * m_follow;
            const size_t next = nearest(unit(m_azimuth, m_elevation));
            for (size_t ear = 0; ear < 2; ++ear) {
                convolve(m_current, ear, n, m_out[ear]);
                if (next != m_current) {
                    convolve(next, ear, n, m_fade);
                    for (size_t i = 0; i < n; ++i) {
                        const double t = (static_cast<double>(i) + 1.0) / static_cast<double>(n);
                        m_out[ear][i] += (m_fade[i] - m_out[ear][i]) * t;
                    }
                }
            }
            m_current = next;
        }
        // Keep the last taps - 1 inputs for the next block.
        std::copy(m_ext.begin() + static_cast<std::ptrdiff_t>(n), m_ext.begin() + static_cast<std::ptrdiff_t>(n + m_taps - 1), m_ext.begin());
    }

    static constexpr size_t k_azimuth_at = OscControl::index_of("space_azimuth");
    static constexpr size_t k_elevation_at = OscControl::index_of("space_elevation");

    std::shared_ptr<const OscControl> m_osc;
    std::shared_ptr<const Tendencies> m_tendencies;
    double m_follow;
    size_t m_taps {};
    size_t m_block {};
    std::vector<double> m_hrir;
    std::vector<Vec> m_dirs;
    double m_azimuth { 0.0 };
    double m_elevation { 0.0 };
    size_t m_current {};
    std::vector<double> m_ext;
    std::array<std::vector<double>, 2> m_out;
    std::vector<double> m_fade;
    std::array<bool, 2> m_taken { true, true };
    bool m_sounding { false };
    size_t m_tail { 0 };
    std::array<Slot, k_slots> m_slots;
};

/** @brief Default processor of one output buffer: takes one ear from the engine every cycle. */
class BinauralEar final : public MayaFlux::Buffers::BufferProcessor {
public:
    BinauralEar(std::shared_ptr<BinauralEngine> engine, size_t ear)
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
        // Marked empty while silent, so the channel's mix does not count it.
        audio->mark_for_processing(m_engine->ear(m_ear, audio->get_data()));
    }

private:
    std::shared_ptr<BinauralEngine> m_engine;
    size_t m_ear;
};

} // namespace overtone
// NOLINTEND
