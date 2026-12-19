//==============================================================================
//
//  Project: mm2hack
//  StageDefinitionLoader.h
//
//  Reads the placement-related parts of a stage's .def file (BD-006):
//  "stage.start", room coordinates, "enemyRespawn" defaults, and "entities"
//  of type "enemy". Everything else in the file (tileAttributes, events,
//  triggers, scripts, other entity types) is left for later readers.
//
//==============================================================================
#pragma once

#include <string>
#include <string_view>

#include "StagePlacement.h"

namespace mm2hack::apps::resources::bg { class BGRoomBank; }

namespace mm2hack::apps::world::stage
{
    class StageDefinitionLoader final
    {
    public:
        // Match the layout to binary page order by room ID. Empty layouts
        // retain graph-derived coordinates for legacy maps.
        static bool BindRooms(const resources::bg::BGRoomBank& bank, StageDefinitionData& data, std::string& error);

        // Returns false (with a human-readable reason in `error`) on a
        // malformed file; `out` is only written on success.
        static bool LoadFromFile(const std::wstring& filepath, StageDefinitionData& out, std::string& error);
        static bool LoadFromJson(std::string_view source, StageDefinitionData& out, std::string& error);
    };
}
