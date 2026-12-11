#pragma once

#include "MayaFlux/Transitive/Reflect/Describe.hpp"

#ifndef MAYAFLUX_REFLECT_SCAN

namespace MayaFlux::Reflect::Generated {

template <>
struct Description<::overtone::OscFile> {
    static constexpr std::string_view name = "overtone::OscFile";

    static constexpr auto members()
    {
        return std::tuple {
            Member<&::overtone::OscFile::port> { "port" },
            Member<&::overtone::OscFile::routes> { "routes" },
        };
    }
};

template <>
struct Description<::overtone::OscRoute> {
    static constexpr std::string_view name = "overtone::OscRoute";

    static constexpr auto members()
    {
        return std::tuple {
            Member<&::overtone::OscRoute::address> { "address" },
            Member<&::overtone::OscRoute::arg> { "arg" },
            Member<&::overtone::OscRoute::setting> { "setting" },
            Member<&::overtone::OscRoute::in_lo> { "in_lo" },
            Member<&::overtone::OscRoute::in_hi> { "in_hi" },
            Member<&::overtone::OscRoute::out_lo> { "out_lo" },
            Member<&::overtone::OscRoute::out_hi> { "out_hi" },
        };
    }
};

}

#endif
