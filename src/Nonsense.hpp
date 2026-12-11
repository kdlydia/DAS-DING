#pragma once

#include "MayaFlux/Kinesis/Discrete/Analysis.hpp"
#include "MayaFlux/Kinesis/Discrete/Resample.hpp"
#include "MayaFlux/Transitive/Reflect/Describe.hpp"
#include "MayaFlux/Yantra/Transformers/Transformer.hpp"

#include "ShapePicker.hpp"

#include <chrono>
#include <random>
#include <thread>

/**
 * @file Nonsense.hpp
 * @brief A Yantra transformer in the manner of NKOAPP: the melody and loudness of what it is
 *        given, sung by VocalTractLab through a mouth that wanders between shapes at random.
 *
 * As NKOAPP does, it follows the pitch and loudness of the take every 2.5 ms, holds the last
 * pitch where nothing is pitched, turns loudness into lung pressure, and moves the tract
 * between random targets. The targets are drawn from the overtone trainer's library of 5689
 * open JD3 shapes (or JD3's 15 vowels), so the mouth never closes and fast rates do not clip
 * as NKOAPP's random targets did. With no rate given, it moves about twice per syllable it
 * hears, so the answer keeps the take's rhythm as well as its melody.
 */

namespace overtone {

struct NonsenseConfig : MayaFlux::Yantra::TransformerConfig {
    /** Mouth targets per second at the start. 0 follows the take: about two per syllable heard. */
    double rate { 0.0 };
    /** Targets per second at the end. 0 keeps the start's rate; higher makes an accelerando. */
    double rate_end { 0.0 };
    /** 0: each target is one of the shapes nearest the last, a drift. 1: anywhere in the library, a babble. */
    double jump { 0.8 };
    /** Share of each target's time the mouth holds still; for the rest it moves to the next. */
    double hold { 0.35 };
    /** Only JD3's 15 vowels as targets, instead of every shape of the library. */
    bool vowels_only { false };
    /** Pitch of the answer over the pitch heard. */
    double pitch_ratio { 1.0 };
    /** JD3 glottis shape: modal, pressed, breathy, hoarse or hoarse2. */
    std::string glottis { "modal" };
    /** Lung pressure at the loudest moment, dPa. NKOAPP's speech gives about 10000 to 16000. */
    double pressure { 12000.0 };
    /** dB below the loudest moment at which the lungs stop pushing. */
    double range_db { 30.0 };
    /** Share of the loud stretch that must be pitched for an answer; below it the answer is empty. 0 answers anything. */
    double min_pitched { 0.0 };
    /** Seed of the targets. 0 draws new ones each run. */
    uint32_t seed { 0 };
    /** Rate of the input, Hz. 0 is the engine's. */
    double sample_rate { 0.0 };
    /** Folder of params.npy, tf.npy and df.npy. */
    std::string library { MAYAFLUX_PROJECT_ROOT "/data/vtl" };
    /** VTL speaker file. */
    std::string speaker { VTL_SPEAKER };
};

MF_DESCRIBE(NonsenseConfig)

/** @brief What one Nonsense run heard and sang. */
struct NonsenseRecord {
    /** Syllables a second heard, from peaks of loudness. */
    double syllables_per_second {};
    /** Targets a second at the start and at the end. */
    double rate_start {};
    double rate_end {};
    /** Median pitch heard, Hz. */
    double median_f0 {};
    /** Share of the loud stretch that was pitched. */
    double pitched_share {};
    /** Mouth targets sung. */
    uint32_t targets {};
    /** The nearest JD3 vowel to each target, in SAMPA: the nonsense spelled out (the first 80). */
    std::string spelled;
    /** Seconds the run took. */
    double seconds {};
};

MF_DESCRIBE(NonsenseRecord)

template <MayaFlux::Yantra::ComputeData InputType = std::vector<MayaFlux::Kakshya::DataVariant>>
class Nonsense final : public MayaFlux::Yantra::Transformer<InputType, InputType> {
public:
    using input_type = MayaFlux::Yantra::Datum<InputType>;
    using output_type = MayaFlux::Yantra::Datum<InputType>;
    using supports = MayaFlux::Yantra::Supports<NonsenseConfig>;
    using records = MayaFlux::Yantra::Supports<NonsenseRecord>;

    explicit Nonsense(NonsenseConfig config = {})
    {
        this->set_config(std::move(config));
    }

    [[nodiscard]] MayaFlux::Yantra::TransformationType get_transformation_type() const override
    {
        return MayaFlux::Yantra::TransformationType::GENERATIVE;
    }

    [[nodiscard]] MayaFlux::Yantra::ConfigRefs configs() const override
    {
        return this->stored_configs(supports {});
    }

    /** @brief What the last run found, empty before one. */
    [[nodiscard]] const NonsenseRecord& last_record() const { return m_last; }

protected:
    [[nodiscard]] std::string get_transformer_name() const override { return "Nonsense"; }

    output_type transform_implementation(input_type& input) override
    {
        using namespace MayaFlux;
        namespace D = Kinesis::Discrete;
        const auto started = std::chrono::steady_clock::now();
        const auto& cfg = this->template config<NonsenseConfig>();
        auto [channels, structure] = Yantra::OperationHelper::extract_structured_double(input);
        if (channels.empty() || channels.front().size() < 2048) {
            Journal::error<std::invalid_argument>(Journal::Component::USER, Journal::Context::UserCode,
                std::source_location::current(), "Nonsense was given less than a moment of sound");
        }
        const double rate = cfg.sample_rate > 0.0 ? cfg.sample_rate : static_cast<double>(Config::get_sample_rate());
        const std::span<const double> heard(channels.front().data(), channels.front().size());
        const double duration = static_cast<double>(heard.size()) / rate;

        if (!m_library || m_library_path != cfg.library) {
            m_library = std::make_shared<picker::Library>(cfg.library);
            m_library_path = cfg.library;
        }
        if (!m_choir || m_speaker_path != cfg.speaker) {
            // Cores enough are left for the frames, so Earshot keeps hearing while it sings.
            const unsigned cores = std::max(4U, std::thread::hardware_concurrency());
            m_choir = std::make_shared<vtl::Choir>(cfg.speaker, cores > 10 ? cores - 6 : cores / 2);
            m_speaker_path = cfg.speaker;
        }

        // Pitch and loudness every 10 ms.
        const auto window = static_cast<uint32_t>(0.04 * rate);
        const auto hop = static_cast<uint32_t>(0.01 * rate);
        const size_t windows = std::max<size_t>(1, D::num_windows(heard.size(), window, hop));
        const auto level = D::rms(heard, windows, hop, window);
        const auto [strength, lag] = D::periodicity(heard, windows, hop, window,
            static_cast<uint32_t>(rate / 700.0), static_cast<uint32_t>(rate / 60.0));

        std::vector<double> db(windows);
        double loudest = -300.0;
        for (size_t i = 0; i < windows; ++i) {
            db[i] = 20.0 * std::log10(level[i] + 1e-12);
            loudest = std::max(loudest, db[i]);
        }
        const double floor = loudest - cfg.range_db;

        std::vector<double> f0(windows, std::numeric_limits<double>::quiet_NaN());
        for (size_t i = 0; i < windows; ++i) {
            if (lag[i] > 0 && strength[i] >= 0.45 && db[i] > floor) {
                const double estimate = rate / static_cast<double>(lag[i]);
                f0[i] = D::refine_fundamental(heard, i * hop + window / 2, estimate, rate);
            }
        }
        // A median over each pitched window's pitched neighbours takes out octave slips.
        std::vector<double> smooth = f0;
        for (size_t i = 0; i < windows; ++i) {
            if (std::isnan(f0[i])) {
                continue;
            }
            std::vector<double> near;
            for (size_t j = i > 2 ? i - 2 : 0; j < std::min(windows, i + 3); ++j) {
                if (!std::isnan(f0[j])) {
                    near.push_back(f0[j]);
                }
            }
            smooth[i] = formants::median(near);
        }
        std::vector<double> pitched;
        size_t loud_windows = 0;
        for (size_t i = 0; i < windows; ++i) {
            loud_windows += db[i] > floor ? 1 : 0;
            if (!std::isnan(smooth[i])) {
                pitched.push_back(smooth[i]);
            }
        }
        const double median_f0 = pitched.empty() ? 130.0 : formants::median(pitched);
        const double pitched_share = static_cast<double>(pitched.size()) / static_cast<double>(std::max<size_t>(1, loud_windows));
        if (cfg.min_pitched > 0.0 && pitched_share < cfg.min_pitched) {
            NonsenseRecord record;
            record.median_f0 = median_f0;
            record.pitched_share = pitched_share;
            record.seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count();
            m_last = record;
            output_type output = Yantra::OperationHelper::reconstruct_from_double<input_type>(
                std::vector<std::vector<double>> { std::vector<double> {} }, structure);
            output.facets.set(std::move(record));
            return output;
        }
        // Where nothing is pitched the last pitch holds, as NKOAPP does; before the first, the first.
        double last = median_f0;
        for (double v : smooth) {
            if (!std::isnan(v)) {
                last = v;
                break;
            }
        }
        for (double& v : smooth) {
            if (std::isnan(v)) {
                v = last;
            } else {
                last = v;
            }
            v = std::clamp(v * cfg.pitch_ratio, 50.0, 600.0);
        }

        // Syllables: peaks of loudness at least 60 ms apart, 6 dB above where the lungs stop.
        size_t peaks = 0;
        size_t active = 0;
        for (size_t i = 0; i < windows; ++i) {
            if (db[i] > floor) {
                ++active;
            }
            if (db[i] < floor + 6.0) {
                continue;
            }
            bool top = true;
            for (size_t j = i > 6 ? i - 6 : 0; j < std::min(windows, i + 7) && top; ++j) {
                top = j == i || db[j] < db[i] || (db[j] == db[i] && j > i);
            }
            peaks += top ? 1 : 0;
        }
        const double syllables = static_cast<double>(peaks) / std::max(0.3, static_cast<double>(active) * 0.01);
        const double rate_start = cfg.rate > 0.0 ? cfg.rate : std::clamp(2.0 * syllables, 2.0, 30.0);
        const double rate_end = cfg.rate_end > 0.0 ? cfg.rate_end : rate_start;

        // The targets: where each begins, and its shape.
        std::mt19937 dice(cfg.seed != 0 ? cfg.seed : std::random_device {}());
        std::uniform_real_distribution<double> unit(0.0, 1.0);
        const auto& shapes = m_library->shapes;
        const size_t pool = cfg.vowels_only ? std::min(picker::k_vowels.size(), shapes.size()) : shapes.size();
        std::uniform_int_distribution<size_t> any(0, pool - 1);

        std::vector<double> begins;
        std::vector<size_t> picked;
        size_t current = any(dice);
        for (double t = 0.0; t < duration;) {
            begins.push_back(t);
            picked.push_back(current);
            const double r = rate_start + (rate_end - rate_start) * std::min(1.0, t / duration);
            t += 1.0 / std::max(0.1, r);

            size_t next = current;
            if (unit(dice) < cfg.jump) {
                while (next == current && pool > 1) {
                    next = any(dice);
                }
            } else {
                std::vector<std::pair<double, size_t>> by_distance;
                by_distance.reserve(pool);
                for (size_t s = 0; s < pool; ++s) {
                    if (s != current) {
                        by_distance.emplace_back(picker::Library::distance(shapes[current], shapes[s]), s);
                    }
                }
                const size_t k = std::min<size_t>(24, by_distance.size());
                std::partial_sort(by_distance.begin(), by_distance.begin() + static_cast<std::ptrdiff_t>(k), by_distance.end());
                next = by_distance[std::uniform_int_distribution<size_t>(0, k - 1)(dice)].second;
            }
            current = next;
        }
        begins.push_back(duration);

        // A tract and a glottis state every 2.494 ms, timed exactly so fast rates do not drift.
        const size_t count = vtl::states(duration) + 1;
        const vtl::Glottis base = m_choir->glottis(cfg.glottis);
        vtl::Job job;
        job.tract.resize(count);
        job.glottis.resize(count, base);
        std::vector<size_t> cuts;
        size_t target = 0;
        double lungs = 0.0;
        for (size_t s = 0; s < count; ++s) {
            const double t = static_cast<double>(s) / vtl::k_states_per_second;
            while (target + 2 < begins.size() && t >= begins[target + 1]) {
                ++target;
            }
            const double length = begins[target + 1] - begins[target];
            const double u = length > 0.0 ? (t - begins[target]) / length : 0.0;
            const auto& from = shapes[picked[target]];
            if (u < cfg.hold || target + 1 >= picked.size()) {
                job.tract[s] = from;
            } else {
                const auto& to = shapes[picked[target + 1]];
                const double v = std::clamp((u - cfg.hold) / std::max(1e-6, 1.0 - cfg.hold), 0.0, 1.0);
                const double e = 0.5 - 0.5 * std::cos(std::numbers::pi * v);
                for (int k = 0; k < vtl::k_tract_params; ++k) {
                    job.tract[s][k] = from[k] * (1.0 - e) + to[k] * e;
                }
            }

            const double x = std::clamp((t - 0.02) / 0.01, 0.0, static_cast<double>(windows - 1));
            const auto i = static_cast<size_t>(x);
            const size_t j = std::min(windows - 1, i + 1);
            const double w = x - static_cast<double>(i);
            const double loud = db[i] * (1.0 - w) + db[j] * w;
            const double push = loud > floor ? cfg.pressure * std::min(1.0, (loud - floor) / cfg.range_db) : 0.0;
            lungs += (push - lungs) * 0.3;
            job.glottis[s][0] = smooth[i] * (1.0 - w) + smooth[j] * w;
            job.glottis[s][1] = lungs;
        }
        // Cut where the mouth holds still, and at most 0.4 s apart, so the cores share the work.
        for (size_t k = 0; k + 1 < begins.size(); ++k) {
            cuts.push_back(vtl::states(begins[k] + (begins[k + 1] - begins[k]) * cfg.hold * 0.5));
        }
        std::ranges::sort(cuts);
        const size_t most = vtl::states(0.4);
        std::vector<size_t> spaced;
        size_t at = 0;
        for (size_t c : cuts) {
            while (c > at + most) {
                at += most;
                spaced.push_back(at);
            }
            if (c > at + 4) {
                spaced.push_back(c);
                at = c;
            }
        }
        while (count > at + most + 4) {
            at += most;
            spaced.push_back(at);
        }

        auto sung = vtl::render_long(*m_choir, job, std::move(spaced));
        auto answer = D::resample(sung, vtl::k_rate, static_cast<uint32_t>(rate));
        answer.resize(heard.size(), 0.0);

        double peak_in = 0.0;
        double peak_out = 0.0;
        for (double v : heard) {
            peak_in = std::max(peak_in, std::abs(v));
        }
        for (double v : answer) {
            peak_out = std::max(peak_out, std::abs(v));
        }
        if (peak_out > 0.0) {
            const double gain = (peak_in > 0.0 ? peak_in : 0.8) / peak_out;
            for (double& v : answer) {
                v *= gain;
            }
        }

        NonsenseRecord record;
        record.syllables_per_second = syllables;
        record.rate_start = rate_start;
        record.rate_end = rate_end;
        record.median_f0 = median_f0;
        record.pitched_share = pitched_share;
        record.targets = static_cast<uint32_t>(picked.size());
        for (size_t k = 0; k < picked.size() && k < 80; ++k) {
            record.spelled += (k > 0 ? " " : "") + m_library->nearest_vowel(shapes[picked[k]]);
        }
        record.seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count();
        m_last = record;

        output_type output = Yantra::OperationHelper::reconstruct_from_double<input_type>(
            std::vector<std::vector<double>> { std::move(answer) }, structure);
        output.facets.set(std::move(record));
        return output;
    }

private:
    std::shared_ptr<picker::Library> m_library;
    std::string m_library_path;
    std::shared_ptr<vtl::Choir> m_choir;
    std::string m_speaker_path;
    NonsenseRecord m_last;
};

} // namespace overtone

#include "Nonsense.describe.hpp"
