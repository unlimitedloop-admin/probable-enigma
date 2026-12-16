#include "pch.h"

#include "SpriteTestPhase.h"

#include <algorithm>
#include <cstdint>
#include <optional>
#include <fstream>
#include <iterator>

#include <nlohmann/json.hpp>

#include "apps/resources/ResourceManager.h"
#include "apps/systems/physics/ITerrainProbe.h"
#include "apps/scenes/PhaseFadeController.h"
#include "apps/systems/view/RenderContext.h"
#include "apps/systems/view/ViewState.h"
#include "apps/world/entity/enemy/EnemyEntity.h"
#include "apps/world/entity/enemy/animation/EnemyDefinitionLoader.h"
#include "apps/world/entity/enemy/lists/EnemyLists.h"
#include "BackdoorMenuCatalog.h"
#include "BackdoorMenuPhase.h"
#include "config/GameAssets.h"
#include "core/assembly/StateProvider.h"
#include "input/Jpbtn.h"
#include "utils/string_converter.h"

using json = nlohmann::json;

namespace mm2hack::apps::scenes
{
    namespace BackdoorMenu_
    {
        using world::entity::enemy::animation::AnimationClip;
        using world::entity::enemy::animation::AnimationFrame;

        namespace
        {
            bool TryParseFrame(const json& source, AnimationFrame& out)
            {
                if (!source.is_object()) return false;

                const auto tile = source.find("tile");
                if (tile == source.end() || !tile->is_number_integer()) return false;
                out.tile = tile->get<int>();

                const auto wait = source.find("wait");
                if (wait == source.end()) return false;
                if (wait->is_string())
                {
                    if (wait->get<std::string>() != "hold") return false;
                    out.wait_frames = AnimationFrame::kHoldFrames;
                    return true;
                }
                if (!wait->is_number_integer()) return false;
                const std::int64_t parsed = wait->get<std::int64_t>();
                if (parsed < 1 || parsed > 3'600) return false;
                out.wait_frames = static_cast<int>(parsed);
                return true;
            }

            bool TryParsePattern(const json& source, SpriteTestPattern& out)
            {
                if (!source.is_object()) return false;

                const auto label = source.find("label");
                if (label == source.end() || !label->is_string()) return false;
                out.label = utils::utf8_to_wstring(label->get<std::string>());

                out.clip.loop = false;
                const auto loop = source.find("loop");
                if (loop != source.end())
                {
                    if (!loop->is_boolean()) return false;
                    out.clip.loop = loop->get<bool>();
                }

                const auto frames = source.find("frames");
                if (frames == source.end() || !frames->is_array() || frames->empty()) return false;
                for (const auto& frame_json : *frames)
                {
                    AnimationFrame frame{};
                    if (!TryParseFrame(frame_json, frame)) return false;
                    out.clip.frames.push_back(frame);
                }
                return true;
            }

            // Loads SPRITE TEST's own lightweight pattern-list JSON (distinct
            // from EnemyDefinitionLoader's game-logic animation state graph --
            // see SpriteTestPhase.h's header comment). Returns an empty list
            // (not a hard failure) so the screen still opens, just with
            // nothing to preview, if the file is missing/malformed -- this is
            // a debug tool, not gameplay-critical.
            std::vector<SpriteTestPattern> LoadPatterns(const std::wstring& filepath)
            {
                std::vector<SpriteTestPattern> result;
                try
                {
                    std::ifstream stream(utils::wstring_to_utf8(filepath), std::ios::binary);
                    if (!stream.is_open()) return result;

                    const std::string source{
                        std::istreambuf_iterator<char>(stream),
                        std::istreambuf_iterator<char>()
                    };
                    if (stream.bad()) return result;

                    const json document = json::parse(source.begin(), source.end());
                    const auto patterns = document.find("patterns");
                    if (patterns == document.end() || !patterns->is_array()) return result;

                    for (const auto& pattern_json : *patterns)
                    {
                        SpriteTestPattern pattern{};
                        if (TryParsePattern(pattern_json, pattern))
                        {
                            result.push_back(std::move(pattern));
                        }
                    }
                }
                catch (const std::exception&)
                {
                    return {};
                }
                return result;
            }

            std::wstring LabelFor(SpriteTestCharacterId character)
            {
                switch (character)
                {
                case SpriteTestCharacterId::Rockman: return L"ROCKMAN";
                case SpriteTestCharacterId::Metall:  return L"METALL";
                case SpriteTestCharacterId::Tatebo:  return L"TATEBO";
                }
                return L"";
            }
        }

        // Drive a real enemy with a stationary target. No stage, collision or audio side effects.
        struct SpriteTestPhase::EnemyPreview
        {
            using Shot = world::entity::common::SpawnProjectileCommand;
            using Vec2 = foundation::math::Vec2;
            using EnemyKind = world::entity::enemy::EnemyKind;

            // SimpleGravityBody samples the tile under the feet to complete a jump.
            struct Floor final : systems::physics::ITerrainProbe
            {
                using Tile = systems::physics::TileAttribute;
                using Probes = systems::physics::Probes;
                static constexpr double top = 128.0;
                Tile AttributeAt(double, double y) const override { return y >= top ? Tile::Solid : Tile::Empty; }
                Tile AttributeAt(Vec2 p) const override { return AttributeAt(p.x, p.y); }
                void SetCurrentPage(std::size_t) noexcept override {}
                systems::physics::SweepHHit SweepHorizontal(const Probes&, double, bool) const override { return {}; }
                systems::physics::SweepVHit SweepVertical(const Probes&, Vec2) const override { return {}; }
                systems::physics::OverlapXFix ResolveOverlapX(const Probes&, double) const override { return {}; }
                bool IsGroundLike(systems::physics::AvatarDirection, const Probes&, double) const override { return false; }
            } floor;

            explicit EnemyPreview(EnemyKind enemyKind) : kind(enemyKind) {}
            EnemyKind kind;
            world::entity::enemy::animation::EnemyDefinition definition;
            std::optional<world::entity::enemy::EnemyEntity> enemy;
            std::vector<Shot> shots;
            SpriteId energy{}, shell{};
            systems::view::ViewState view{};
            bool attacking{};
            bool finished{};

            void Restart(SpriteId sprite, int pattern)
            {
                shots.clear();
                attacking = finished = false;
                const auto half = definition.abilities.sprite_half_size;
                Vec2 origin{ 170 + half.x, 100 + half.y };
                if (kind == EnemyKind::Met)
                {
                    // Match EnemyEntity's one-pixel floor sink without shifting the preview on START.
                    const double groundedY = Floor::top + 1.0 - half.y;
                    view.viewWorldY = groundedY - origin.y;
                    origin.y = groundedY;
                }
                enemy.emplace(kind, origin, sprite, 0, &definition, energy);
                if (kind == EnemyKind::Met)
                {
                    enemy->SetTerrainProbe(&floor);
                    // METALL.json selects RISE on even counters and WALK on odd ones.
                    enemy->SetSharedAttackCounter(pattern == 1 ? 1 : 0);
                }
                double distance = 72.0;
                const auto& graph = definition.animation;
                const auto& idle = graph.states[graph.FindStateIndex(graph.initial_state)];
                for (const auto& transition : idle.transitions)
                {
                    if (transition.condition == world::entity::enemy::animation::AnimationCondition::PlayerNear)
                        distance = std::min(distance, transition.param_x);
                }
                enemy->SetFacing(-1);
                enemy->SetPlayerPosition({ origin.x - distance, origin.y });
            }

            void Tick()
            {
                constexpr double dt = 1.0 / 60.0;
                for (auto& shot : shots)
                {
                    shot.spawnPos += shot.velocity * dt;
                    shot.spawnPos.y += 0.5 * shot.gravity * dt * dt;
                    shot.velocity.y += shot.gravity * dt;
                }
                std::erase_if(shots, [this](const Shot& shot) {
                    const auto& p = shot.spawnPos;
                    return p.x < -8 || p.x > view.viewW + 8 || p.y > view.viewWorldY + view.viewH + 8 ||
                        (shot.gravity == 0 && p.y < view.viewWorldY - 8);
                });

                // Hold the first guarded frame after the volley. Let existing shots fly out.
                if (finished) return;
                enemy->Update(&view, dt);
                auto fired = enemy->ConsumePendingProjectileSpawns();
                shots.insert(shots.end(), fired.begin(), fired.end());
                if (!enemy->DeflectsAttacks()) attacking = true;
                else if (attacking) finished = true;
            }

            void Draw(rendering::sprite::SpriteManager& sprites)
            {
                systems::view::RenderContext ctx{ &view };
                enemy->Render(ctx);
                for (const auto& shot : shots)
                {
                    const bool arc = shot.appearance == world::entity::common::ProjectileAppearance::EnemyShell;
                    sprites.UseById(arc ? shell : energy, shot.baseTexture,
                        static_cast<int>(shot.spawnPos.x) - 8, static_cast<int>(shot.spawnPos.y - view.viewWorldY) - 8);
                }
            }
        };

        SpriteTestPhase::~SpriteTestPhase() = default;

        SpriteTestPhase::SpriteTestPhase(BackdoorMenu& owner, SpriteTestCharacterId character)
            : owner(owner), character_(character), characterLabel_(LabelFor(character)),
              cursorAnim_(owner.Cursor())
        {
            auto& sprites = owner.Resource()->GetSpriteManager();
            switch (character_)
            {
            case SpriteTestCharacterId::Rockman:
                spriteId_ = sprites.Load(L"Player", MM2H_GRAPHICS(Player), MM2H_GRAPHPROPS(Player));
                patterns_ = LoadPatterns(L"assets/data/sprite_test/ROCKMAN.json");
                break;
            case SpriteTestCharacterId::Metall:
                spriteId_ = sprites.Load(L"MetallArmy", MM2H_GRAPHICS(MetallArmy), MM2H_GRAPHPROPS(MetallArmy));
                enemyPreview_ = std::make_unique<EnemyPreview>(EnemyPreview::EnemyKind::Met);
                break;
            case SpriteTestCharacterId::Tatebo:
                spriteId_ = sprites.Load(L"Tatebo", MM2H_GRAPHICS(Tatebo), MM2H_GRAPHPROPS(Tatebo));
                enemyPreview_ = std::make_unique<EnemyPreview>(EnemyPreview::EnemyKind::Tatebo);
                break;
            }

            if (enemyPreview_)
            {
                if (world::entity::enemy::animation::EnemyDefinitionLoader::LoadFromFile(
                    L"assets/data/enemies/" + characterLabel_ + L".json", enemyPreview_->definition))
                {
                    enemyPreview_->energy = sprites.Load(L"EnemyProjectiles", MM2H_GRAPHICS(EnemyProjectiles),
                        MM2H_GRAPHPROPS(EnemyProjectiles));
                    enemyPreview_->shell = sprites.Load(L"EnemyShell", MM2H_GRAPHICS(EnemyShell), MM2H_GRAPHPROPS(EnemyShell));
                    if (character_ == SpriteTestCharacterId::Metall)
                    {
                        patterns_.push_back({ L"1: RISE", {} });
                        patterns_.push_back({ L"2: WALK", {} });
                    }
                    else
                    {
                        patterns_.push_back({ L"1: RAISE", {} });
                    }
                }
            }

            frameCount_ = sprites.FrameCountById(spriteId_);

            buildRows_();
        }

        void SpriteTestPhase::buildRows_()
        {
            rows_.clear();
            int y = 16;

            rows_.push_back({ L"PALETTE TABLE", RowKind::PaletteTable, -1, true, y }); y += 10;
            rows_.push_back({ L"ORIGINAL SHEET", RowKind::OriginalSheet, -1, true, y }); y += 10;
            y += 10; // Blank line, matches the target layout's gap before the pattern list.

            for (int i = 0; i < static_cast<int>(patterns_.size()); ++i)
            {
                rows_.push_back({ patterns_[static_cast<std::size_t>(i)].label, RowKind::Pattern, i, true, y });
                y += 10;
            }
            rows_.push_back({ L"BACK", RowKind::Back, -1, true, y });

            selectableRows_.clear();
            for (int i = 0; i < static_cast<int>(rows_.size()); ++i)
            {
                if (rows_[static_cast<std::size_t>(i)].selectable) selectableRows_.push_back(i);
            }

            cursorCtl_.SetItemCount(static_cast<int>(selectableRows_.size()));
            cursorCtl_.SetIndex(0);
        }

        void SpriteTestPhase::Update()
        {
            owner.StarField().UpdateStars();
            owner.Cursor().Update();

            if (!owner.Fader().InputEnabled()) return;

            auto& input = owner.Input();
            const bool verified = input->JustPressed(JPBTN::START) || input->JustPressed(JPBTN::A);
            const bool cancelled = input->JustPressed(JPBTN::B) || input->JustPressed(JPBTN::BACK);

            if (subState_ == SubState::Preview)
            {
                tickClip_();
                if (verified) { restartClip_(); }
                if (cancelled)
                {
                    owner.Resource()->GetAudioManager().PlaySe(L"plink_ring");
                    subState_ = SubState::PatternSelect;
                }
                return;
            }

            if (subState_ == SubState::TileBrowse)
            {
                // Reel-counter style: wraps at both ends instead of clamping.
                if (frameCount_ > 0)
                {
                    if (input->JustPressed(JPBTN::DOWN)) { tileBrowseIndex_ = (tileBrowseIndex_ + 1) % frameCount_; }
                    if (input->JustPressed(JPBTN::UP)) { tileBrowseIndex_ = (tileBrowseIndex_ - 1 + frameCount_) % frameCount_; }
                }
                if (cancelled)
                {
                    owner.Resource()->GetAudioManager().PlaySe(L"plink_ring");
                    subState_ = SubState::PatternSelect;
                }
                return;
            }

            if (subState_ == SubState::PaletteTable)
            {
                const int count = static_cast<int>(paletteLabels_.size());
                if (count > 0)
                {
                    if (input->JustPressed(JPBTN::RIGHT)) { paletteCursor_ = (paletteCursor_ + 1) % count; }
                    if (input->JustPressed(JPBTN::LEFT)) { paletteCursor_ = (paletteCursor_ - 1 + count) % count; }
                }
                if (verified && count > 0)
                {
                    // Commit: this palette becomes the sprite every other
                    // mode (ORIGINAL SHEET, pattern preview) draws from.
                    owner.Resource()->GetAudioManager().PlaySe(L"plink_ring");
                    spriteId_ = paletteSpriteIds_[static_cast<std::size_t>(paletteCursor_)];
                    subState_ = SubState::PatternSelect;
                    return;
                }
                if (cancelled)
                {
                    owner.Resource()->GetAudioManager().PlaySe(L"plink_ring");
                    subState_ = SubState::PatternSelect;
                }
                return;
            }

            // SubState::PatternSelect
            if (input->JustPressed(JPBTN::DOWN)) { cursorCtl_.Move(+1); }
            if (input->JustPressed(JPBTN::UP)) { cursorCtl_.Move(-1); }

            if (verified)
            {
                owner.Resource()->GetAudioManager().PlaySe(L"plink_ring");
                activateRow_(rows_[static_cast<std::size_t>(selectableRows_[static_cast<std::size_t>(cursorCtl_.Index())])]);
                return;
            }
            if (cancelled)
            {
                owner.Resource()->GetAudioManager().PlaySe(L"plink_ring");
                goBackToCharacterSelect_();
            }
        }

        void SpriteTestPhase::activateRow_(const MenuRow& row) noexcept
        {
            switch (row.kind)
            {
            case RowKind::PaletteTable:
                enterPaletteTable_();
                break;
            case RowKind::OriginalSheet:
                enterTileBrowse_();
                break;
            case RowKind::Pattern:
                startPreview_(row.patternIndex);
                break;
            case RowKind::Back:
                goBackToCharacterSelect_();
                break;
            }
        }

        void SpriteTestPhase::RenderWorld()
        {
            owner.StarField().DrawStars();

            auto& fonts = owner.Resource()->GetFontTileManager();
            for (const auto& row : rows_)
            {
                fonts.DrawTextImage(row.label.c_str(), 30, row.y);
            }

            if (subState_ == SubState::PatternSelect)
            {
                const int row = selectableRows_[static_cast<std::size_t>(cursorCtl_.Index())];
                owner.Cursor().DrawAt(16, rows_[static_cast<std::size_t>(row)].y);
            }

            SpriteId drawSpriteId = spriteId_;
            int tile = idleTile_();
            if (subState_ == SubState::Preview)
            {
                if (const auto* pattern = currentPattern_(); pattern != nullptr && !pattern->clip.frames.empty())
                {
                    tile = pattern->clip.frames[static_cast<std::size_t>(frameIndex_)].tile;
                }
            }
            else if (subState_ == SubState::TileBrowse)
            {
                tile = tileBrowseIndex_;
                std::wstring number = std::to_wstring(tileBrowseIndex_);
                if (number.size() < 2) { number = L"0" + number; }
                fonts.DrawTextImage(number.c_str(), 170, 80);
            }
            else if (subState_ == SubState::PaletteTable)
            {
                constexpr int kPaletteY = 110;
                constexpr int kPaletteStartX = 30;
                constexpr int kPaletteSpacingX = 20;
                for (std::size_t i = 0; i < paletteLabels_.size(); ++i)
                {
                    fonts.DrawTextImage(
                        paletteLabels_[i].c_str(), kPaletteStartX + static_cast<int>(i) * kPaletteSpacingX, kPaletteY);
                }
                if (!paletteSpriteIds_.empty())
                {
                    owner.Cursor().DrawAt(kPaletteStartX + paletteCursor_ * kPaletteSpacingX - 14, kPaletteY);
                    drawSpriteId = paletteSpriteIds_[static_cast<std::size_t>(paletteCursor_)];
                }
            }

            auto& sprites = owner.Resource()->GetSpriteManager();
            if (enemyPreview_ && subState_ == SubState::Preview)
            {
                enemyPreview_->Draw(sprites);
                return;
            }
            sprites.UseById(drawSpriteId, tile, 170, 100);
        }

        void SpriteTestPhase::RenderOverlay() { /* nothing */ }

        bool SpriteTestPhase::Save(core::save::StateWriter& writer) const
        {
            (void)writer;
            return false; // Debug-only screen; see the class comment in SpriteTestPhase.h.
        }

        bool SpriteTestPhase::Load(core::save::StateReader& reader)
        {
            (void)reader;
            return false; // Never reconstructed from a save (BackdoorMenu.cpp's Load() switch has no case for it).
        }

        void SpriteTestPhase::goBackToCharacterSelect_() noexcept
        {
            PhaseFadePlan next(
                5,   // preBlackHold
                20,  // fadeInFrames
                0,   // preFadeOutHold
                20,  // fadeOutFrames
                0,   // postBlackHold
                FadeLayerMask::All
            );
            constexpr int kSpriteTestTopItemIndex = 6;
            owner.QueuePhase(
                std::make_unique<InsideMenuPhase>(
                    owner,
                    MenuCursor{ {16, 16, 10}, static_cast<int>(kTopMenuTitles.size()) },
                    kSpriteTestTopItemIndex),
                next);
        }

        void SpriteTestPhase::startPreview_(int patternIndex) noexcept
        {
            previewingPatternIndex_ = patternIndex;
            subState_ = SubState::Preview;
            restartClip_();
        }

        void SpriteTestPhase::enterTileBrowse_() noexcept
        {
            subState_ = SubState::TileBrowse;
            tileBrowseIndex_ = 0;
        }

        void SpriteTestPhase::enterPaletteTable_() noexcept
        {
            if (!palettePresetsLoaded_)
            {
                loadPalettePresets_();
                palettePresetsLoaded_ = true;
            }
            subState_ = SubState::PaletteTable;
            paletteCursor_ = 0;
        }

        void SpriteTestPhase::loadPalettePresets_()
        {
            paletteLabels_.clear();
            paletteSpriteIds_.clear();

            auto& sprites = owner.Resource()->GetSpriteManager();

            if (enemyPreview_)
            {
                const auto* def = &enemyPreview_->definition;
                if (!def->palette_presets.empty())
                {
                    for (std::size_t i = 0; i < def->palette_presets.size(); ++i)
                    {
                        const auto& preset = def->palette_presets[i];
                        paletteLabels_.push_back(std::to_wstring(i + 1));

                        if (preset.mappings.empty())
                        {
                            paletteSpriteIds_.push_back(spriteId_); // Preset 0: the sheet's original colors, no recolor needed.
                            continue;
                        }

                        bool created = false;
                        const std::wstring variantName =
                            characterLabel_ + L"_SpriteTest_" + utils::utf8_to_wstring(preset.id);
                        const SpriteId variantId = character_ == SpriteTestCharacterId::Tatebo
                            ? sprites.Load(variantName, MM2H_GRAPHICS(Tatebo), MM2H_GRAPHPROPS(Tatebo), &created)
                            : sprites.Load(variantName, MM2H_GRAPHICS(MetallArmy), MM2H_GRAPHPROPS(MetallArmy), &created);

                        if (created)
                        {
                            // Only recolor a freshly-loaded copy -- Load() is
                            // idempotent by name, so re-entering this screen
                            // returns the already-baked Id instead, and
                            // re-applying the mapping on top of itself would
                            // recolor an already-recolored image.
                            std::vector<rendering::sprite::SpriteAtlas::PaletteColorMapping> mappings;
                            mappings.reserve(preset.mappings.size());
                            for (const auto& mapping : preset.mappings)
                            {
                                mappings.push_back({ mapping.source_index, mapping.target_index });
                            }
                            sprites.ReplacePixelColorsById(variantId, mappings);
                        }

                        paletteSpriteIds_.push_back(variantId);
                    }
                    return;
                }
            }

            // No presets defined yet for this character (e.g. ROCKMAN --
            // weapon-swap recoloring is planned but not built). Falls back to
            // a single "1" entry pointing at the plain sheet so PALETTE TABLE
            // still works instead of being a dead end, and starts behaving
            // like METALL's the moment real presets are added for it.
            paletteLabels_.push_back(L"1");
            paletteSpriteIds_.push_back(spriteId_);
        }

        void SpriteTestPhase::restartClip_() noexcept
        {
            if (enemyPreview_) enemyPreview_->Restart(spriteId_, previewingPatternIndex_);
            frameIndex_ = 0;
            frameElapsed_ = 0;
        }

        void SpriteTestPhase::tickClip_() noexcept
        {
            if (enemyPreview_) return enemyPreview_->Tick();
            const auto* pattern = currentPattern_();
            if (pattern == nullptr || pattern->clip.frames.empty()) return;

            const auto& frames = pattern->clip.frames;
            const auto& frame = frames[static_cast<std::size_t>(frameIndex_)];
            if (frame.wait_frames == AnimationFrame::kHoldFrames) return; // Sits here until a manual restart.

            ++frameElapsed_;
            if (frameElapsed_ < frame.wait_frames) return;
            frameElapsed_ = 0;

            const bool is_last_frame = frameIndex_ == static_cast<int>(frames.size()) - 1;
            if (!is_last_frame)
            {
                ++frameIndex_;
            }
            else if (pattern->clip.loop)
            {
                frameIndex_ = 0;
            }
            // Non-looping clip: stays on the last frame (matches AnimationStatePlayer's own behavior).
        }

        const SpriteTestPattern* SpriteTestPhase::currentPattern_() const noexcept
        {
            if (previewingPatternIndex_ < 0 || previewingPatternIndex_ >= static_cast<int>(patterns_.size()))
            {
                return nullptr;
            }
            return &patterns_[static_cast<std::size_t>(previewingPatternIndex_)];
        }

        int SpriteTestPhase::idleTile_() const noexcept
        {
            if (enemyPreview_)
            {
                const auto& def = enemyPreview_->definition;
                const int idle = def.animation.FindStateIndex(def.animation.initial_state);
                if (idle < 0) return 0;
                return def.animation.states[idle].clip.frames.front().tile + def.abilities.facing_texture_offset_left;
            }
            if (patterns_.empty() || patterns_.front().clip.frames.empty()) return 0;
            return patterns_.front().clip.frames.front().tile;
        }
    }
}
