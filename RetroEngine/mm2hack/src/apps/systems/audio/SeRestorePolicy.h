//==============================================================================
//
//  Project: mm2hack
//  SeRestorePolicy.h
//
//  Playback policies for sound effects.
//
//==============================================================================
#pragma once

#include <cstdint>

namespace mm2hack::apps::systems::audio
{
    enum class SePageScrollPolicy : std::uint8_t
    {
        Finish, // Play through the current pass without wrapping.
        Stop
    };

    /// Controls whether an active SE is discarded or reconstructed on load.
    enum class SeRestorePolicy : std::uint8_t
    {
        Transient,
        Continuous
    };
}
