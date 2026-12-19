#include "pch.h"

#include "DemoStage2.h"

#include <filesystem>
#include <istream>
#include <ostream>
#include <span>
#include <string_view>

#include "apps/foundation/math/CoordinateTypes.h"
#include "apps/foundation/NES/NESPalette.h"
#include "apps/rendering/bg/BGTileAnimator.h"
#include "apps/rendering/bg/BGTileManager.h"
#include "apps/rendering/sprite/SpriteAtlas.h"
#include "apps/rendering/sprite/SpriteManager.h"
#include "apps/resources/stages/StageTileAnimations.h"
#include "apps/resources/stages/StageTileAttributes.h"
#include "apps/runtime/GameContext.h"
#include "apps/scenes/IBaseScene.h"
#include "apps/scenes/PhaseFadeController.h"
#include "apps/scenes/phases/AbstractActionPhase.h"
#include "apps/scenes/phases/ActionStageRuntimeBuilder.h"
#include "apps/scenes/phases/IPhase.h"
#include "apps/scenes/phases/PhaseResult.h"
#include "apps/scenes/phases/StageDefinition.h"
#include "apps/scenes/SceneChangeMediator.h"
#include "apps/systems/audio/AudioManager.h"
#include "apps/systems/audio/BgmTransportState.h"
#include "apps/systems/audio/SeTransportState.h"
#include "apps/systems/physics/TileAttribute.h"
#include "apps/world/entity/avatar/PlayerParams.h"
#include "apps/world/entity/enemy/lists/EnemyLists.h"
#include "apps/world/entity/EntityManager.h"
#include "apps/world/entity/EntityStateFactory.h"
#include "apps/world/entity/IEntity.h"
#include "apps/world/session/PlayerSession.h"
#include "apps/world/stage/StageDefinitionLoader.h"
#include "config/GameAssets.h"
#include "config/PathDefsJsonProps.h"
#include "core/assembly/FilteredJoystickInputProvider.h"
#include "core/save/StateIO.h"
#include "exceptions/CoreException.h"
#include "utils/output_debug.h"
#include "utils/string_converter.h"

namespace mm2hack::apps::scenes
{
    namespace
    {
        constexpr std::uint32_t kDemoStage2StateVersion = 5; // 5: + player session (lives)

        enum class DemoStage2PhaseType : std::uint8_t
        {
            AbstractAction = 1
        };

        struct DemoStage2State final
        {
            DemoStage2PhaseType phase_type{ DemoStage2PhaseType::AbstractAction };
            std::uint32_t page_index{};
            rendering::bg::BGTileAnimatorState background_animation{};
            phases::AbstractActionPhaseState phase{};
            world::entity::EntityManagerState entities{};
            systems::audio::BgmTransportState bgm{};
            systems::audio::SeTransportState se{};
            world::session::PlayerSessionState session{};

            [[nodiscard]] bool IsValid() const
            {
                if (phase_type != DemoStage2PhaseType::AbstractAction ||
                    page_index != phase.scroll.page_index ||
                    !phase.IsValid() || !entities.IsValid() ||
                    !bgm.IsValid() || !se.IsValid() || !session.IsValid())
                {
                    return false;
                }

                std::size_t player_count{};
                for (const auto& record : entities.records)
                {
                    if (!world::entity::EntityStateFactory::ValidateRecord(record))
                    {
                        return false;
                    }
                    if (record.type == world::entity::EntityTypeId::Player)
                    {
                        ++player_count;
                    }
                }
                return player_count == 1;
            }

            bool Save(core::save::StateWriter& writer) const
            {
                return IsValid() &&
                    writer.WriteU32(kDemoStage2StateVersion) &&
                    writer.WriteU8(static_cast<std::uint8_t>(phase_type)) &&
                    writer.WriteU32(page_index) &&
                    background_animation.Save(writer) &&
                    phase.Save(writer) && entities.Save(writer) &&
                    bgm.Save(writer) && se.Save(writer) && session.Save(writer);
            }

            bool Load(core::save::StateReader& reader)
            {
                DemoStage2State loaded{};
                std::uint32_t version{};
                std::uint8_t phase_type_value{};
                if (!reader.ReadU32(version) || version != kDemoStage2StateVersion ||
                    !reader.ReadU8(phase_type_value) ||
                    !reader.ReadU32(loaded.page_index) ||
                    !loaded.background_animation.Load(reader) ||
                    !loaded.phase.Load(reader) || !loaded.entities.Load(reader) ||
                    !loaded.bgm.Load(reader) || !loaded.se.Load(reader) ||
                    !loaded.session.Load(reader))
                {
                    return false;
                }

                loaded.phase_type = static_cast<DemoStage2PhaseType>(phase_type_value);
                if (!loaded.IsValid())
                {
                    return false;
                }
                *this = std::move(loaded);
                return true;
            }
        };
    }

    DemoStage2::DemoStage2(SceneChangeMediator* mediator, SceneID scene)
        : _sceneId(scene)
        , kMapName(scene == SceneID::ScrollTest8Way ? L"8way scrolling test" : L"SAMPLESTAGE2")
        , kStageMapBinary((scene == SceneID::ScrollTest8Way ? L"assets/BGs/stages/demo3/" : L"assets/BGs/stages/demo2/") + kMapName + L".bin")
        , kStageObjectDefine(std::filesystem::path(kStageMapBinary).replace_extension(L".def").wstring())
        , _mediator(mediator)
    {
        utils::debug_log(kClassName + L" constructor called.");
    }

    DemoStage2::~DemoStage2()
    {
        // Clean up resources, finalize the demo stage, etc.
        utils::debug_log(kClassName + L" destructor called.");
    }

    void DemoStage2::Update()
    {
        using namespace apps::runtime;

        auto& res = GameContext::GetInstance().GetResourceManager();

        _fader.Update(res);
        res.UpdateEffects();

        // 1) First, handle fade switch (if ready, switch here)
        applyPendingPhaseIfReady_();

        auto& gc = apps::runtime::GameContext::GetInstance();
        // Sound update.
        auto* audio = &gc.GetResourceManager().GetAudioManager();
        audio->Update();

        if (!_phase->GetEnableOperatePhase())
        {
            // Once the fade-in is complete, enable phase operation.
            _phase->SetEnableOperatePhase(_fader.InputEnabled());
        }

        // 2) Always update the phase (even during fade)
        if (_phase)
        {
            gc.FilteredJoystickInput().SetEnabled(_fader.InputEnabled());

            const phases::PhaseResult r = _phase->Update();
            if (r.HasRequest())
            {
                PhaseFadePlan defaultPlan(
                    5,   // preBlackHold
                    20,  // fadeInFrames
                    0,   // preFadeOutHold
                    20,  // fadeOutFrames
                    0,   // postBlackHold
                    FadeLayerMask::All // layers
                );

                Parameters empty;
                const auto* payload = (r.params != nullptr) ? r.params : &empty;

                dispatchTransition_(r.next_key, defaultPlan, *payload);
            }
        }
        else
        {
            // If there is no phase, proceed to the next scene.
            if (_nextScene != SceneID::None && _mediator)
            {
                SceneID scene = _nextScene;
                Parameters params = std::move(_nextParams);
                _nextScene = SceneID::None;
                _nextParams = {};
                _mediator->RequestChange(scene, params);
            }
        }
    }

    void DemoStage2::RenderWorld()
    {
        if (_phase) { _phase->RenderWorld(); }
    }

    void DemoStage2::RenderOverlay()
    {
        if (_phase) { _phase->RenderOverlay(); }
    }

    void DemoStage2::RequestTransition(const std::wstring& next_key, const PhaseFadePlan& plan, const Parameters& params)
    {
        // Phase asked for a transition; Scene decides what to build/queue.
        dispatchTransition_(next_key, plan, params);
    }

    bool DemoStage2::TryEnemySprite(world::entity::enemy::EnemyKind kind, SpriteManagerId& out) const noexcept
    {
        const auto it = _spriteBank.enemies.find(kind);
        if (it == _spriteBank.enemies.end())
        {
            return false;
        }
        out = it->second;
        return true;
    }

    bool DemoStage2::TryEnemySprite(
        world::entity::enemy::EnemyKind kind, int palette_preset_index, SpriteManagerId& out) const noexcept
    {
        const auto kind_it = _spriteBank.enemy_palette_variants.find(kind);
        if (kind_it == _spriteBank.enemy_palette_variants.end())
        {
            return false;
        }
        const auto preset_it = kind_it->second.find(palette_preset_index);
        if (preset_it == kind_it->second.end())
        {
            return false;
        }
        out = preset_it->second;
        return true;
    }

    void DemoStage2::QueuePhase(std::unique_ptr<phases::IPhase> next, PhaseFadePlan nextPlan)
    {
        _pendingPhase = std::move(next);
        _pendingPlan = nextPlan;

        if (_fader.Current() == PhaseFadeController::State::Interactive)
        {
            auto& res = apps::runtime::GameContext::GetInstance().GetResourceManager();
            _fader.RequestFadeOut(res);
        }
    }

    bool DemoStage2::CanSaveState() const noexcept
    {
        const auto* phase = dynamic_cast<const phases::AbstractActionPhase*>(_phase.get());
        return phase != nullptr && phase->CanCaptureState() &&
            _pendingPhase == nullptr && !_pendingRestart && _nextScene == SceneID::None &&
            _stageScript == nullptr && _resource != nullptr &&
            _fader.Current() == PhaseFadeController::State::Interactive;
    }

    bool DemoStage2::Save(std::ostream& out) const
    {
        if (!CanSaveState())
        {
            return false;
        }

        const auto* phase = dynamic_cast<const phases::AbstractActionPhase*>(_phase.get());
        DemoStage2State state{};
        if (phase == nullptr ||
            !phase->CaptureState(state.phase) ||
            !phase->CaptureEntityState(state.entities) ||
            !_resource->GetAudioManager().CaptureBgmState(state.bgm) ||
            !_resource->GetAudioManager().CaptureSeState(state.se))
        {
            return false;
        }

        state.page_index = state.phase.scroll.page_index;
        state.session = _session.CaptureState();
        state.background_animation = _resource->GetBGTileManager().CaptureAnimationState();
        core::save::StateWriter writer(out);
        return state.Save(writer);
    }

    bool DemoStage2::ValidateState(std::istream& in)
    {
        DemoStage2State state{};
        core::save::StateReader reader(in);
        return state.Load(reader);
    }

    bool DemoStage2::Load(std::istream& in)
    {
        DemoStage2State state{};
        core::save::StateReader reader(in);
        if (!state.Load(reader) || _resource == nullptr ||
            _stageScript != nullptr || _pendingPhase != nullptr ||
            _pendingRestart || _nextScene != SceneID::None)
        {
            return false;
        }

        auto* phase = dynamic_cast<phases::AbstractActionPhase*>(_phase.get());
        if (phase == nullptr)
        {
            return false;
        }

        auto& audio = _resource->GetAudioManager();
        if (!audio.ValidateBgmState(state.bgm) ||
            !audio.ValidateSeState(state.se))
        {
            return false;
        }

        auto& background = _resource->GetBGTileManager();
        background.RestoreAnimationState(state.background_animation);
        if (!phase->RestoreScrollState(state.phase) ||
            !phase->RestoreEntityState(state.entities, state.phase) ||
            !phase->RestoreRuntimeState(state.phase))
        {
            return false;
        }
        phase->RestoreChargePresentationState(state.se);

        _roomState.pageIndex = static_cast<int>(state.page_index);
        _session.RestoreState(state.session);
        _pendingPhase.reset();
        _pendingPlan = {};
        _nextScene = SceneID::None;
        _nextParams = {};
        _fader.RestoreInteractive(*_resource);
        if (!audio.RestoreSeState(state.se, false)) return false;
        // Older saves can contain a paused charge loop during a page scroll.
        if (phase->IsScrollLocked()) audio.ApplySePageScrollPolicy();
        return audio.RestoreBgmState(state.bgm);
    }

    void DemoStage2::onEnter_(const Parameters& params)
    {
        using namespace apps::runtime;
        auto& gc = GameContext::GetInstance();
        auto& resource = gc.GetResourceManager();
        _resource = &resource;
        auto& font = resource.GetFontTileManager();
        font.SetUp();

        // Initialize the demo stage
        if (!initializeResources_(params))
        {
            THROW_EXCEPTION(L"Failed to initialize resources", kClassName);
        }

        _startPageIndex = _roomState.pageIndex;
        _enterParams = params;
        _session.Reset();

        // Create filtered joystick input provider.
        _input = &gc.Input();
        // Create the initial phase.
        _phase = buildActionPhase_();

        // Start with a fade-in.
        _fader.BeginPhase(stageEntryPlan_(), resource);

        _phase->Initialize(params);

        utils::debug_log(kClassName + L" initialized.");
    }

    void DemoStage2::onExit_()
    {
        using namespace runtime;
        GameContext::GetInstance().GetResourceManager().GetFontTileManager().ShutDown();
        GameContext::GetInstance().GetResourceManager().GetAudioManager().Release();
        if (_phase) _phase.reset();
        _resource = nullptr;

        utils::debug_log(kClassName + L" finalized.");
    }

    bool DemoStage2::initializeResources_(const Parameters& params)
    {
        using namespace config;
        using namespace runtime;
        auto& resource = GameContext::GetInstance().GetResourceManager();

        auto& audio = resource.GetAudioManager();
        if (!audio.Initialize(MM2H_PROPERTY(DemoStage2SoundProperty)))
        {
            return false;
        }

        foundation::NES::NESPalette::SetBackgroundFor(13U); // Innocent black

        // Load the background tile graph.
        auto& bgTileManager = resource.GetBGTileManager();
        auto& bgRoomBank = resource.GetBGRoomBank();
        _bgTileId = bgTileManager.LoadTileset(kMapName, MM2H_GRAPHICS(SampleStage), MM2H_GRAPHPROPS(SampleStage));
        if (_bgTileId == BGTileManagerId(-1))
        {
            return false;
        }
        bgTileManager.SetMapSize(SystemConfig::kTileCountX, SystemConfig::kTileCountY);     // 16x15 tiles
        // Load map data.
        bgRoomBank.Load(kStageMapBinary);

        // Stage logic data (BD-006 .def): player start and enemy placements.
        std::string def_error;
        if (!world::stage::StageDefinitionLoader::LoadFromFile(std::wstring(kStageObjectDefine), _stageData, def_error) ||
            !world::stage::StageDefinitionLoader::BindRooms(bgRoomBank, _stageData, def_error))
        {
            utils::debug_log(kClassName + L": failed to load stage definition: " + utils::utf8_to_wstring(def_error));
            return false;
        }

        if (!_layerFade.Load("assets/data/stages/DemoStage2.json"))
        {
            utils::debug_log(kClassName + L": invalid layer_transition in assets/data/stages/DemoStage2.json");
            return false;
        }

        // An explicit RoomNo (e.g. picked from the backdoor menu) wins over
        // the .def's own start room.
        auto roomNo = params.Get<int>(L"RoomNo");
        if (roomNo == std::nullopt)
        {
            roomNo = _stageData.start ? _stageData.start->room_id : 0;
        }
        if (auto idx = bgRoomBank.FindIndexByRoomId(static_cast<uint8_t>(*roomNo)); idx)
        {
            _roomState.pageIndex = static_cast<int>(*idx);
        }
        else
        {
            _roomState.pageIndex = 0; // Default to first page if not found.
        }
        if (!loadStage_(bgTileManager)) return false;

        const int bvmax = bgTileManager.VariantCountById(_bgTileId);
        bgTileManager.SetGlobalVariant(bvmax);
        resource.FadeInBG(_fadeDurationFrames);

        // Load the graph from the resource manager.
        if (!loadAssets_()) return false;

        return true;
    }

    bool DemoStage2::loadStage_(BGTileManager& bgTileManager)
    {
        using namespace systems::physics;
        using namespace resources::stages;
        
        ApplyTileAttributeRanges(bgTileManager, STAGE2_TILEATTRIBUTES);
        bgTileManager.SetTileAnimations(STAGE2_TILEANIMATIONS);

        if (!initializeAnimationBG_(bgTileManager))
        {
            return false;
        }

        return true;
    }

    bool DemoStage2::loadAssets_()
    {
        auto& resource = runtime::GameContext::GetInstance().GetResourceManager();
        auto& spriteLoader = resource.GetSpriteManager();

        _spriteBank.player = spriteLoader.Load(L"Player", MM2H_GRAPHICS(Player), MM2H_GRAPHPROPS(Player));
        if (_spriteBank.player == SpriteManagerId(-1)) return false;

        _spriteBank.player_charge_level1 = spriteLoader.Load(
            L"PlayerChargeLevel1", MM2H_GRAPHICS(Player), MM2H_GRAPHPROPS(Player));
        if (_spriteBank.player_charge_level1 == SpriteManagerId(-1)) return false;
        constexpr std::array level1_palette{
            rendering::sprite::SpriteAtlas::PaletteColorMapping{ 13, 34 }
        };
        if (!spriteLoader.ReplacePixelColorsById(_spriteBank.player_charge_level1, level1_palette)) return false;

        _spriteBank.player_charge_level2 = spriteLoader.Load(
            L"PlayerChargeLevel2", MM2H_GRAPHICS(Player), MM2H_GRAPHPROPS(Player));
        if (_spriteBank.player_charge_level2 == SpriteManagerId(-1)) return false;
        constexpr std::array level2_palette{
            rendering::sprite::SpriteAtlas::PaletteColorMapping{ 13, 42 },
            rendering::sprite::SpriteAtlas::PaletteColorMapping{ 17, 26 },
            rendering::sprite::SpriteAtlas::PaletteColorMapping{ 44, 58 }
        };
        if (!spriteLoader.ReplacePixelColorsById(_spriteBank.player_charge_level2, level2_palette)) return false;

        _spriteBank.player_attack = spriteLoader.Load(L"PlayerAttack", MM2H_GRAPHICS(PlayerEquip), MM2H_GRAPHPROPS(PlayerEquip));
        if (_spriteBank.player_attack == SpriteManagerId(-1)) return false;

        _spriteBank.effects = spriteLoader.Load(L"SplashEffect", MM2H_GRAPHICS(SplashEffect), MM2H_GRAPHPROPS(SplashEffect));
        if (_spriteBank.effects == SpriteManagerId(-1)) return false;

        _spriteBank.sliding_dust_effect = spriteLoader.Load(
            L"SlidingDustEffect",
            MM2H_GRAPHICS(SlidingDustEffect),
            MM2H_GRAPHPROPS(SlidingDustEffect));
        if (_spriteBank.sliding_dust_effect == SpriteManagerId(-1)) return false;

        _spriteBank.charge_effect = spriteLoader.Load(
            L"ChargeEffect",
            MM2H_GRAPHICS(ChargeEffect),
            MM2H_GRAPHPROPS(ChargeEffect));
        if (_spriteBank.charge_effect == SpriteManagerId(-1)) return false;

        _spriteBank.small_explosion_effect = spriteLoader.Load(
            L"SmallExplosionEffect",
            MM2H_GRAPHICS(SmallExplosion),
            MM2H_GRAPHPROPS(SmallExplosion));
        if (_spriteBank.small_explosion_effect == SpriteManagerId(-1)) return false;

        _spriteBank.miss_bubble_effect = spriteLoader.Load(
            L"MissBubbleEffect",
            MM2H_GRAPHICS(MissBubble),
            MM2H_GRAPHPROPS(MissBubble));
        if (_spriteBank.miss_bubble_effect == SpriteManagerId(-1)) return false;

        _spriteBank.health_meter = spriteLoader.Load(
            L"HealthMeter",
            MM2H_GRAPHICS(HealthMeter),
            MM2H_GRAPHPROPS(HealthMeter));
        if (_spriteBank.health_meter == SpriteManagerId(-1)) return false;

        using world::entity::enemy::EnemyKind;
        auto load_enemy = [&](EnemyKind kind, const std::wstring& name, std::wstring_view png,
                              std::wstring_view props, const std::wstring& definition)
        {
            const auto sprite = spriteLoader.Load(name, png, props);
            if (sprite == SpriteManagerId(-1)) return false;
            _spriteBank.enemies[kind] = sprite;

            auto& enemyDefs = resource.GetEnemyDefinitionCatalog();
            if (!enemyDefs.LoadForKind(kind, definition)) return false;
            const auto* def = enemyDefs.Find(kind);
            if (def == nullptr) return false;

            auto& variants = _spriteBank.enemy_palette_variants[kind];
            for (std::size_t i = 0; i < def->palette_presets.size(); ++i)
            {
                const auto& preset = def->palette_presets[i];
                if (preset.mappings.empty())
                {
                    variants[static_cast<int>(i)] = sprite;
                    continue;
                }

                const std::wstring variant_name = name + L"_" + utils::utf8_to_wstring(preset.id);
                const auto variant_id = spriteLoader.Load(
                    variant_name, png, props);
                if (variant_id == SpriteManagerId(-1)) return false;

                std::vector<rendering::sprite::SpriteAtlas::PaletteColorMapping> mappings;
                mappings.reserve(preset.mappings.size());
                for (const auto& mapping : preset.mappings)
                {
                    mappings.push_back({ mapping.source_index, mapping.target_index });
                }
                if (!spriteLoader.ReplacePixelColorsById(variant_id, mappings)) return false;

                variants[static_cast<int>(i)] = variant_id;
            }
            return true;
        };

        if (!load_enemy(EnemyKind::Met, L"MetallArmy", MM2H_GRAPHICS(MetallArmy),
                MM2H_GRAPHPROPS(MetallArmy), L"assets/data/enemies/METALL.json") ||
            !load_enemy(EnemyKind::FlyBoy, L"FlyBoy", MM2H_GRAPHICS(FlyBoy),
                MM2H_GRAPHPROPS(FlyBoy), L"assets/data/enemies/FLYBOY.json") ||
            !load_enemy(EnemyKind::Tatebo, L"Tatebo", MM2H_GRAPHICS(Tatebo),
                MM2H_GRAPHPROPS(Tatebo), L"assets/data/enemies/TATEBO.json")) return false;

        _spriteBank.enemy_shell = spriteLoader.Load(
            L"EnemyShell", MM2H_GRAPHICS(EnemyShell), MM2H_GRAPHPROPS(EnemyShell));
        if (_spriteBank.enemy_shell == SpriteManagerId(-1)) return false;

        _spriteBank.enemy_projectile = spriteLoader.Load(
            L"EnemyProjectiles",
            MM2H_GRAPHICS(EnemyProjectiles),
            MM2H_GRAPHPROPS(EnemyProjectiles));
        if (_spriteBank.enemy_projectile == SpriteManagerId(-1)) return false;

        const int sprvmax = spriteLoader.VariantCountById(_spriteBank.player);
        spriteLoader.SetGlobalVariant(sprvmax);
        resource.FadeInSprite(_fadeDurationFrames);
        return true;
    }

    bool DemoStage2::initializeAnimationBG_(BGTileManager& bgTileManager)
    {
        using namespace resources::stages;
        using namespace rendering::bg;

        constexpr std::uint8_t kGlowTileFirst = 160;
        constexpr std::uint8_t kGlowTileLast = 167;
        constexpr std::size_t kGlowTileCount = static_cast<std::size_t>(kGlowTileLast - kGlowTileFirst + 1);

        for (std::size_t i = 0; i < kGlowTileCount; ++i)
        {
            const auto tile_id =
                static_cast<std::uint8_t>(kGlowTileFirst + static_cast<std::uint8_t>(i));

            const int variant_a =
                bgTileManager.CreateTilePaletteVariantByName(
                    kMapName,
                    tile_id,
                    kGlowPaletteA);

            const int variant_b =
                bgTileManager.CreateTilePaletteVariantByName(
                    kMapName,
                    tile_id,
                    kGlowPaletteB);

            const int variant_c =
                bgTileManager.CreateTilePaletteVariantByName(
                    kMapName,
                    tile_id,
                    kGlowPaletteC);

            if (variant_a < 0 ||
                variant_b < 0 ||
                variant_c < 0)
            {
                return false;
            }

            _glow_animation_frames[i] =
            {
                BGPaletteAnimationFrame{ variant_a, 8 },
                BGPaletteAnimationFrame{ variant_b, 8 },
                BGPaletteAnimationFrame{ variant_c, 8 }
            };

            _palette_animations[i] =
            {
                tile_id,
                std::span<const BGPaletteAnimationFrame>{
                    _glow_animation_frames[i]
                }
            };
        }

        bgTileManager.SetTilePaletteAnimations(
            _palette_animations);

        return true;
    }

    std::unique_ptr<phases::IPhase> DemoStage2::buildActionPhase_()
    {
        auto& resource = runtime::GameContext::GetInstance().GetResourceManager();

        // Construct the Action Stage Runtime Context.
        // Create definition.
        phases::StageDefinition def{};
        def.map_binary_path = std::wstring(kStageMapBinary);
        def.start_page_index = _startPageIndex;
        // .def points are feet-center. Align the ground probe, rather than the
        // sprite's bottom edge (which includes transparent padding), to that point.
        // Keep it 1px above the editor point to avoid embedding side probes in the floor.
        const double ground_offset = world::entity::avatar::PlayerTuning{}.probeOffsets.groundLineOffsetY;
        def.start_local_pos = _stageData.start
            ? foundation::math::Vec2{ _stageData.start->local_pos.x, _stageData.start->local_pos.y - ground_offset - 1.0 }
            : foundation::math::Vec2{ 128.0, 183.0 };
        def.layer_fade = _layerFade;
        def.page_nodes = _stageData.nodes;
        def.enemy_placements = _stageData.enemies;

        // Create build config.
        phases::ActionStageBuildConfig build{};
        build.map_name = std::wstring(kMapName);
        build.tile_px = config::SystemConfig::kTileSize;
        build.asset_provider = this;

        // Build the context using the builder.
        auto ctx = _actionBuilder.Build(resource, *_input, def, build, L"AreaA");
        return std::make_unique<phases::AbstractActionPhase>(std::move(ctx), _stageScript.get(), *this);
    }

    PhaseFadePlan DemoStage2::stageEntryPlan_() const noexcept
    {
        return PhaseFadePlan(
            20,     // preBlackHold
            20,     // fadeInFrames
            0,      // preFadeOutHold
            12,     // fadeOutFrames
            20,     // postFadeOutHold
            FadeLayerMask::All  // layers
        );
    }

    void DemoStage2::requestRestart_(const PhaseFadePlan& plan)
    {
        _pendingRestart = true;
        _pendingPlan = plan;

        if (_fader.Current() == PhaseFadeController::State::Interactive)
        {
            auto& res = apps::runtime::GameContext::GetInstance().GetResourceManager();
            _fader.RequestFadeOut(res);
        }
    }

    void DemoStage2::applyPendingPhaseIfReady_()
    {
        using namespace apps::runtime;
        auto& res = GameContext::GetInstance().GetResourceManager();

        if (!_fader.ReadyToSwitchPhase())
        {
            return;
        }

        if (_pendingRestart)
        {
            _pendingRestart = false;

            // Tear the old stage down first (its entities, scroll and page
            // cache) so the rebuild starts from a clean slate -- enemies
            // included, just like entering the stage anew.
            _phase.reset();
            _roomState.pageIndex = _startPageIndex;
            _phase = buildActionPhase_();

            _fader.BeginPhase(_pendingPlan, res);
            _pendingPlan = {};

            // Replays bgm_key, so the BGM restarts from the top with every voice back.
            _phase->Initialize(_enterParams);
            return;
        }

        if (_pendingPhase)
        {
            _phase = std::move(_pendingPhase);
            _pendingPhase.reset();

            _fader.BeginPhase(_pendingPlan, res);
            _pendingPlan = {};

            // Phase Initialize after swap (optional).
            Parameters empty;
            _phase->Initialize(empty);
        }
        else
        {
            _phase.reset();
        }
    }

    void DemoStage2::dispatchTransition_(const std::wstring& next_key, const PhaseFadePlan& plan, const Parameters& params)
    {
        // NOTE: Dispatch the transition request based on the next_key.
        if (next_key == L"Retry")
        {
            // Player missed: costs a life, then the stage starts over from its
            // beginning. TODO(game over): LoseLife() returns false when that was
            // the last life -- the GAME OVER screen doesn't exist yet, so for now
            // the stage still restarts (with the count held at 0).
            _session.LoseLife();
            requestRestart_(plan);
            return;
        }

        //if (next_key == L"Intro")
        //{
            // QueuePhase(std::make_unique<TopMenuPhase>(*this /* host */), plan);
            // ^ TopMenuPhase should take IPhaseHost& instead of DemoStage1&
        //    return;
        //}

        // Other known keys...

        // Unknown key -> ignore or log
        (void)params;
    }
}
