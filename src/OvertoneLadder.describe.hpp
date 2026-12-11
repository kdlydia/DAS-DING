#pragma once

#include "MayaFlux/Transitive/Reflect/Describe.hpp"

#ifndef MAYAFLUX_REFLECT_SCAN

namespace MayaFlux::Reflect::Generated {

template <>
struct Description<::overtone::OvertoneLadderConfig> {
    static constexpr std::string_view name = "overtone::OvertoneLadderConfig";

    static constexpr auto members()
    {
        return std::tuple {
            Member<&::overtone::OvertoneLadderConfig::strategy> { "strategy" },
            Member<&::overtone::OvertoneLadderConfig::quality> { "quality" },
            Member<&::overtone::OvertoneLadderConfig::scope> { "scope" },
            Member<&::overtone::OvertoneLadderConfig::intensity> { "intensity" },
            Member<&::overtone::OvertoneLadderConfig::low_hz> { "low_hz" },
            Member<&::overtone::OvertoneLadderConfig::high_hz> { "high_hz" },
            Member<&::overtone::OvertoneLadderConfig::max_steps> { "max_steps" },
            Member<&::overtone::OvertoneLadderConfig::candidates> { "candidates" },
            Member<&::overtone::OvertoneLadderConfig::closeness> { "closeness" },
            Member<&::overtone::OvertoneLadderConfig::stay> { "stay" },
            Member<&::overtone::OvertoneLadderConfig::hold> { "hold" },
            Member<&::overtone::OvertoneLadderConfig::move> { "move" },
            Member<&::overtone::OvertoneLadderConfig::with_vowel> { "with_vowel" },
            Member<&::overtone::OvertoneLadderConfig::glottis> { "glottis" },
            Member<&::overtone::OvertoneLadderConfig::pressure> { "pressure" },
            Member<&::overtone::OvertoneLadderConfig::sample_rate> { "sample_rate" },
            Member<&::overtone::OvertoneLadderConfig::library> { "library" },
            Member<&::overtone::OvertoneLadderConfig::speaker> { "speaker" },
        };
    }
};

template <>
struct Description<::overtone::OvertoneLadderRecord> {
    static constexpr std::string_view name = "overtone::OvertoneLadderRecord";

    static constexpr auto members()
    {
        return std::tuple {
            Member<&::overtone::OvertoneLadderRecord::f0> { "f0" },
            Member<&::overtone::OvertoneLadderRecord::formants> { "formants" },
            Member<&::overtone::OvertoneLadderRecord::vowel_shape> { "vowel_shape" },
            Member<&::overtone::OvertoneLadderRecord::vowel> { "vowel" },
            Member<&::overtone::OvertoneLadderRecord::towards> { "towards" },
            Member<&::overtone::OvertoneLadderRecord::harmonics> { "harmonics" },
            Member<&::overtone::OvertoneLadderRecord::shapes> { "shapes" },
            Member<&::overtone::OvertoneLadderRecord::predicted_db> { "predicted_db" },
            Member<&::overtone::OvertoneLadderRecord::checked_db> { "checked_db" },
            Member<&::overtone::OvertoneLadderRecord::heard_db> { "heard_db" },
            Member<&::overtone::OvertoneLadderRecord::starts> { "starts" },
            Member<&::overtone::OvertoneLadderRecord::seconds> { "seconds" },
        };
    }
};

}

#endif
