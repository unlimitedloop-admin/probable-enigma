#pragma once

#include <algorithm>
#include <cmath>
#include <optional>
#include "apps/systems/physics/ITileMapProvider.h"
#include "apps/world/entity/avatar/PlayerParams.h"
#include "config/SystemConfig.h"
#include <string>
#include "apps/systems/physics/PageGridIndex.h"
#include "apps/systems/scrolling/atomic/IScrollRuleProvider.h"

namespace mm2hack::apps::scenes::phases
{
    struct LayerFadeTiming final
    {
        int fade_out_frames{ 24 };
        int blackout_frames{ 16 };
        int fade_in_frames{ 24 };

        [[nodiscard]] int FadeInStart() const noexcept { return fade_out_frames + blackout_frames; }
        [[nodiscard]] int Duration() const noexcept { return FadeInStart() + fade_in_frames; }
        bool Load(const std::string& path);
    };

    struct LayerTransition final
    {
        using Dir = systems::scrolling::atomic::PageScroll::Dir;
        using Vec2 = foundation::math::Vec2;
        int destination{};
        Dir direction{ Dir::None };
        int elapsed{};
        double source_y{};
        Vec2 arrival{};

        [[nodiscard]] Vec2 Arrival(double width) const noexcept
        {
            if (direction == Dir::Down) return { width / 2.0, 0.0 };
            return { direction == Dir::Left ? width - 16.0 : 16.0, source_y };
        }

        // Probe destination tiles directly, without changing the active room
        // during fade-out. A foot touching the floor is not an overlap.
        [[nodiscard]] std::optional<Vec2> FindArrival(
            const systems::physics::ITileMapProvider& map, int width, int height,
            const world::entity::avatar::PlayerProbes& probes) const
        {
            using namespace systems::physics;
            constexpr int tile = config::SystemConfig::kTileSize;
            const auto clear = [&](Vec2 center) {
                const double left = center.x - probes.frontLineOffsetX;
                const double right = center.x + probes.frontLineOffsetX;
                const double bottom = center.y + probes.groundLineOffsetY;
                if (left < 0 || right > width || center.y < 0 || bottom > height) return false;
                const int top = static_cast<int>(std::max(0.0, center.y + probes.overheadLineOffsetY));
                for (int y = top / tile; y * tile < bottom; ++y)
                {
                    for (int x = static_cast<int>(left) / tile; x * tile < right; ++x)
                    {
                        const auto attr = map.SampleTileAttributeOnPage(destination, x, y);
                        if (Has(attr, TileAttribute::Solid) || Has(attr, TileAttribute::InstantDeath))
                            return false;
                    }
                }
                return true;
            };
            const auto preferred = Arrival(width);
            if (clear(preferred)) return preferred;
            // Keep the entry close to its edge. Prefer lifting the player
            // above a raised floor; a drop must still enter from the top.
            for (int offset = 1; offset <= 2 * tile; ++offset)
            {
                if (direction == Dir::Down)
                {
                    for (int sign : { -1, 1 })
                    {
                        const Vec2 candidate{ preferred.x + sign * offset, preferred.y };
                        if (clear(candidate)) return candidate;
                    }
                }
                else
                {
                    const Vec2 higher{ preferred.x, preferred.y - offset };
                    if (clear(higher)) return higher;
                    const Vec2 inward{ preferred.x + (direction == Dir::Left ? -offset : offset), preferred.y };
                    if (clear(inward)) return inward;
                    const Vec2 lower{ preferred.x, preferred.y + offset };
                    if (clear(lower)) return lower;
                }
            }
            return std::nullopt;
        }

        [[nodiscard]] static std::optional<LayerTransition> Detect(
            const systems::scrolling::atomic::IScrollRuleProvider& rules,
            const systems::physics::PageGridIndex& grid, int page,
            const Vec2& local, const Vec2& delta, double width, double height)
        {
            using systems::scrolling::atomic::ScrollKind;
            const auto z = grid.PageZ(page);
            if (!z) return std::nullopt;
            // Horizontal triggers sit just inside the wall clamp. The vertical
            // trigger uses the foot probe, before the pit-miss threshold.
            if (delta.y > 0 && local.y + 9 >= height && rules.DownType(page) == ScrollKind::EventDriven)
            {
                const int next = rules.DownRoom(page);
                if (const auto to = grid.PageZ(next); to && *to != *z)
                    return LayerTransition{ next, Dir::Down, 0, local.y };
            }
            if (delta.x < 0 && local.x <= 12 && rules.LeftType(page) == ScrollKind::EventDriven)
            {
                const int next = rules.LeftRoom(page);
                if (const auto to = grid.PageZ(next); to && *to != *z)
                    return LayerTransition{ next, Dir::Left, 0, local.y };
            }
            if (delta.x > 0 && local.x >= width - 12 && rules.RightType(page) == ScrollKind::EventDriven)
            {
                const int next = rules.RightRoom(page);
                if (const auto to = grid.PageZ(next); to && *to != *z)
                    return LayerTransition{ next, Dir::Right, 0, local.y };
            }
            return std::nullopt;
        }
    };
}
