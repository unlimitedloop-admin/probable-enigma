//==============================================================================
// 
//  Project: mm2hack
//  ScraperScrollRuleProvider.h
// 
//  Provides scroll rules using AddressScraper.
// 
//==============================================================================
#pragma once

#include "IScrollRuleProvider.h"

#include <cstdint>
#include <memory>
#include <string>
#include <unordered_map>
#include <utility>

#include "apps/foundation/math/CoordinateTypes.h"
#include "apps/resources/bg/IMapPageSource.h"
#include "ScrollTypes.h"

namespace mm2hack::apps::systems::physics { class PageGridIndex; }

namespace mm2hack::apps::systems::scrolling::atomic
{
    using foundation::math::Vec2;

    // A thin wrapper around AddressScraper to provide scroll rules
    class ScraperScrollRuleProvider final : public IScrollRuleProvider
    {
        using IMapPageSource = apps::resources::bg::IMapPageSource;

    public:
        explicit ScraperScrollRuleProvider(std::shared_ptr<IMapPageSource> pageSrc,
            const physics::PageGridIndex* layout = nullptr)
            : _pageSrc(std::move(pageSrc)), _layout(layout)
        {
        }

        // Indirect calls to IMapPageSource
        ScrollKind RightType(std::size_t p) const override;
        // Indirect calls to IMapPageSource
        ScrollKind LeftType(std::size_t p) const override;
        // Indirect calls to IMapPageSource
        ScrollKind UpType(std::size_t p) const override;
        // Indirect calls to IMapPageSource
        ScrollKind DownType(std::size_t p) const override;

        // Get neighboring page index.
        // NOTE: Method name is retained for IScrollRuleProvider compatibility.
        int16_t RightRoom(std::size_t p) const override;
        // Get neighboring page index.
        // NOTE: Method name is retained for IScrollRuleProvider compatibility.
        int16_t LeftRoom(std::size_t p) const override;
        // Get neighboring page index.
        // NOTE: Method name is retained for IScrollRuleProvider compatibility.
        int16_t UpRoom(std::size_t p) const override;
        // Get neighboring page index.
        // NOTE: Method name is retained for IScrollRuleProvider compatibility.
        int16_t DownRoom(std::size_t p) const override;

        // Indirect calls to IMapPageSource
        int ToPageIndex(uint8_t room) const override;
        // Calculate page origin in pixels based on grid layout
        Vec2 PageOriginPx(std::size_t page_index, int page_w, int page_h) const override;

    private:
        void ensureGridCacheBuilt_() const;
        void tryAssignNeighbor_(std::unordered_map<std::size_t, std::pair<int, int>>& grid, std::size_t from, std::size_t to, int dx, int dy) const;

    private:
        const std::wstring kClassName{ L"ScraperScrollRuleProvider" };
        std::shared_ptr<IMapPageSource> _pageSrc;   // IMapPageSource instance

        // page_index -> (gridX, gridY)
        const physics::PageGridIndex* _layout{}; // Owned by StageRuntimeContext
        ScrollKind effectiveKind_(std::size_t page, int next, ScrollKind kind, int dx, int dy) const noexcept;
        mutable bool _gridBuilt{ false };
        mutable std::unordered_map<std::size_t, std::pair<int, int>> _grid;
    };
}