#pragma once

#include "MayaFlux/Transitive/Reflect/Describe.hpp"

#ifndef MAYAFLUX_REFLECT_SCAN

namespace MayaFlux::Reflect::Generated {

template <>
struct Description<::takes::SavedStep> {
    static constexpr std::string_view name = "takes::SavedStep";

    static constexpr auto members()
    {
        return std::tuple {
            Member<&::takes::SavedStep::n> { "n" },
            Member<&::takes::SavedStep::index> { "index" },
            Member<&::takes::SavedStep::rendered> { "rendered" },
        };
    }
};

template <>
struct Description<::takes::SavedTake> {
    static constexpr std::string_view name = "takes::SavedTake";

    static constexpr auto members()
    {
        return std::tuple {
            Member<&::takes::SavedTake::id> { "id" },
            Member<&::takes::SavedTake::f0> { "f0" },
            Member<&::takes::SavedTake::note> { "note" },
            Member<&::takes::SavedTake::formants> { "formants" },
            Member<&::takes::SavedTake::vowel> { "vowel" },
            Member<&::takes::SavedTake::n0> { "n0" },
            Member<&::takes::SavedTake::steps> { "steps" },
        };
    }
};

}

#endif
