//==============================================================================
// 
//  Project: mm2hack
//  StageDefinition.h
// 
//  Properties container for stage definition data.
// 
//==============================================================================
#pragma once

#include <string>
#include <vector>

#include "apps/foundation/math/CoordinateTypes.h"
#include "apps/world/stage/StagePlacement.h"
#include "LayerTransition.h"

namespace mm2hack::apps::scenes::phases
{
    // Definition of a stage property
    struct StageDefinition final
    {
        std::wstring map_binary_path{};
        int start_page_index{};
        std::vector<world::stage::RoomNode> page_nodes{}; // Indexed by binary page order.
        foundation::math::Vec2 start_local_pos{};
        // Enemies placed by the stage's .def (see EnemySpawnDirector).
        LayerFadeTiming layer_fade{};
        std::vector<world::stage::EnemyPlacement> enemy_placements{};
    };
}