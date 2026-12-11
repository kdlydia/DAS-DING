#pragma once

#include "MayaFlux/Kinesis/Discrete/Resample.hpp"
#include "MayaFlux/Transitive/Reflect/Describe.hpp"
#include "MayaFlux/Yantra/Transformers/Transformer.hpp"

#include "ShapePicker.hpp"

#include <chrono>

/**
 * @file OvertoneLadder.hpp
 * @brief A Yantra transformer: a sung vowel in, VocalTractLab singing its overtones out.
 *
 * Registered with Voiced (VoicedOptions::operations), it is listed under Transformer as
 * OvertoneLadder. Applied to a selection, or a whole stream, it finds the held note, its
 * pitch and vowel, picks the shapes that lift each harmonic in turn, and answers one channel:
 * the matched vowel moving to its overtone, a short gap, then the ladder, all at the
 * singer's pitch. What it found and measured travels as an OvertoneLadderRecord.
 */

namespace overtone {

struct OvertoneLadderConfig : MayaFlux::Yantra::TransformerConfig {
    /** Lowest and highest harmonic frequency on the ladder, Hz. */
    double low_hz { 450.0 };
    double high_hz { 2900.0 };
    /** Most steps on the ladder. */
    uint32_t max_steps { 14 };
    /** Shapes rendered and measured for each harmonic before one is chosen. */
    uint32_t candidates { 6 };
    /** dB of predicted lift given up per unit of mouth distance from the singer's vowel. */
    double closeness { 8.0 };
    /** dB of measured lift given up per unit of mouth movement between two steps. */
    double stay { 40.0 };
    /** Seconds each step is held, and the move between two. */
    double hold { 0.9 };
    double move { 0.15 };
    /** Begin with the vowel moving to its overtone. */
    bool with_vowel { true };
    /** JD3 glottis shape and lung pressure (dPa) of the drone. */
    std::string glottis { "pressed" };
    double pressure { 10000.0 };
    /** Rate of the input, Hz. 0 is the engine's. */
    double sample_rate { 0.0 };
    /** Folder of params.npy, tf.npy and df.npy. */
    std::string library { MAYAFLUX_PROJECT_ROOT "/data/vtl" };
    /** VTL speaker file. */
    std::string speaker { VTL_SPEAKER };
};

MF_DESCRIBE(OvertoneLadderConfig)

/** @brief What one OvertoneLadder run found and measured. */
struct OvertoneLadderRecord {
    /** Pitch of the held note, Hz. */
    double f0 {};
    /** F1, F2, F3 of the sung vowel, Hz. */
    std::vector<double> formants;
    /** Library shape matched to the vowel, and the nearest JD3 vowel to it. */
    uint32_t vowel_shape {};
    std::string vowel;
    /** Harmonic the vowel moves to: the one nearest F2. */
    uint32_t towards {};
    /** Per step: the harmonic, the library shape, the lift predicted, measured alone, and heard in the ladder (dB). */
    std::vector<uint32_t> harmonics;
    std::vector<uint32_t> shapes;
    std::vector<double> predicted_db;
    std::vector<double> checked_db;
    std::vector<double> heard_db;
    /** Where each step's hold starts in the answer, s. */
    std::vector<double> starts;
    /** Seconds the run took. */
    double seconds {};
};

MF_DESCRIBE(OvertoneLadderRecord)

template <MayaFlux::Yantra::ComputeData InputType = std::vector<MayaFlux::Kakshya::DataVariant>>
class OvertoneLadder final : public MayaFlux::Yantra::Transformer<InputType, InputType> {
public:
    using input_type = MayaFlux::Yantra::Datum<InputType>;
    using output_type = MayaFlux::Yantra::Datum<InputType>;
    using supports = MayaFlux::Yantra::Supports<OvertoneLadderConfig>;
    using records = MayaFlux::Yantra::Supports<OvertoneLadderRecord>;

    explicit OvertoneLadder(OvertoneLadderConfig config = {})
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
    [[nodiscard]] const OvertoneLadderRecord& last_record() const { return m_last; }

protected:
    [[nodiscard]] std::string get_transformer_name() const override { return "OvertoneLadder"; }

    output_type transform_implementation(input_type& input) override
    {
        using namespace MayaFlux;
        const auto started = std::chrono::steady_clock::now();
        const auto& cfg = this->template config<OvertoneLadderConfig>();
        auto [channels, structure] = Yantra::OperationHelper::extract_structured_double(input);
        if (channels.empty() || channels.front().empty()) {
            Journal::error<std::invalid_argument>(Journal::Component::USER, Journal::Context::UserCode,
                std::source_location::current(), "OvertoneLadder was given no samples");
        }
        const double rate = cfg.sample_rate > 0.0 ? cfg.sample_rate : static_cast<double>(Config::get_sample_rate());

        if (!m_library || m_library_path != cfg.library) {
            m_library = std::make_shared<picker::Library>(cfg.library);
            m_library_path = cfg.library;
        }
        if (!m_choir || m_speaker_path != cfg.speaker) {
            m_choir = std::make_shared<vtl::Choir>(cfg.speaker);
            m_speaker_path = cfg.speaker;
        }

        const picker::Settings settings {
            .low_hz = cfg.low_hz, .high_hz = cfg.high_hz, .max_steps = cfg.max_steps, .candidates = cfg.candidates,
            .closeness = cfg.closeness, .stay = cfg.stay, .hold = cfg.hold, .move = cfg.move,
            .glottis = cfg.glottis, .pressure = cfg.pressure
        };
        const std::span<const double> sung(channels.front().data(), channels.front().size());
        const auto design = picker::design(sung, rate, settings, *m_library, *m_choir);

        // One channel at the input's rate: [vowel → overtone] [gap] [ladder], as loud as the singing.
        const auto to_rate = [&](const std::vector<double>& a) {
            return Kinesis::Discrete::resample(a, vtl::k_rate, static_cast<uint32_t>(rate));
        };
        std::vector<double> answer;
        double ladder_at = 0.0;
        if (cfg.with_vowel) {
            answer = to_rate(design.morph);
            answer.resize(answer.size() + static_cast<size_t>(0.25 * rate), 0.0);
            ladder_at = static_cast<double>(answer.size()) / rate;
        }
        const auto ladder = to_rate(design.ladder);
        answer.insert(answer.end(), ladder.begin(), ladder.end());

        double peak_in = 0.0;
        double peak_out = 0.0;
        for (double v : sung) {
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

        OvertoneLadderRecord record;
        record.f0 = design.note.f0;
        record.formants.assign(design.note.formants.begin(), design.note.formants.end());
        record.vowel_shape = static_cast<uint32_t>(design.vowel);
        record.vowel = design.vowel_name;
        record.towards = static_cast<uint32_t>(design.towards);
        for (const auto& step : design.steps) {
            record.harmonics.push_back(static_cast<uint32_t>(step.n));
            record.shapes.push_back(static_cast<uint32_t>(step.shape));
            record.predicted_db.push_back(step.predicted);
            record.checked_db.push_back(step.checked);
            record.heard_db.push_back(step.heard);
            record.starts.push_back(ladder_at + step.start);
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
    OvertoneLadderRecord m_last;
};

} // namespace overtone

#include "OvertoneLadder.describe.hpp"
