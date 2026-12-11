#pragma once

#include "MayaFlux/Transitive/Reflect/Describe.hpp"

#ifndef MAYAFLUX_REFLECT_SCAN

namespace MayaFlux::Reflect::Generated {

template <>
struct Description<::overtone::NonsenseConfig> {
    static constexpr std::string_view name = "overtone::NonsenseConfig";

    static constexpr auto members()
    {
        return std::tuple {
            Member<&::overtone::NonsenseConfig::strategy> { "strategy" },
            Member<&::overtone::NonsenseConfig::quality> { "quality" },
            Member<&::overtone::NonsenseConfig::scope> { "scope" },
            Member<&::overtone::NonsenseConfig::intensity> { "intensity" },
            Member<&::overtone::NonsenseConfig::rate> { "rate" },
            Member<&::overtone::NonsenseConfig::rate_end> { "rate_end" },
            Member<&::overtone::NonsenseConfig::jump> { "jump" },
            Member<&::overtone::NonsenseConfig::hold> { "hold" },
            Member<&::overtone::NonsenseConfig::vowels_only> { "vowels_only" },
            Member<&::overtone::NonsenseConfig::pitch_ratio> { "pitch_ratio" },
            Member<&::overtone::NonsenseConfig::glottis> { "glottis" },
            Member<&::overtone::NonsenseConfig::pressure> { "pressure" },
            Member<&::overtone::NonsenseConfig::range_db> { "range_db" },
            Member<&::overtone::NonsenseConfig::min_pitched> { "min_pitched" },
            Member<&::overtone::NonsenseConfig::seed> { "seed" },
            Member<&::overtone::NonsenseConfig::sample_rate> { "sample_rate" },
            Member<&::overtone::NonsenseConfig::library> { "library" },
            Member<&::overtone::NonsenseConfig::speaker> { "speaker" },
        };
    }
};

template <>
struct Description<::overtone::NonsenseRecord> {
    static constexpr std::string_view name = "overtone::NonsenseRecord";

    static constexpr auto members()
    {
        return std::tuple {
            Member<&::overtone::NonsenseRecord::syllables_per_second> { "syllables_per_second" },
            Member<&::overtone::NonsenseRecord::rate_start> { "rate_start" },
            Member<&::overtone::NonsenseRecord::rate_end> { "rate_end" },
            Member<&::overtone::NonsenseRecord::median_f0> { "median_f0" },
            Member<&::overtone::NonsenseRecord::pitched_share> { "pitched_share" },
            Member<&::overtone::NonsenseRecord::targets> { "targets" },
            Member<&::overtone::NonsenseRecord::spelled> { "spelled" },
            Member<&::overtone::NonsenseRecord::seconds> { "seconds" },
        };
    }
};

}

#endif
