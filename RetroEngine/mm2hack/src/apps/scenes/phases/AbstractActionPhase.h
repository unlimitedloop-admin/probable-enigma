//==============================================================================
// 
//  Project: mm2hack
//  AbstractActionPhase.h
// 
//  Abstract action stage module that manages runtime context and stage script.
// 
//==============================================================================
#pragma once

#include "IPhase.h"

#include <cstdint>
#include <memory>
#include <optional>
#include <string>

#include "apps/foundation/math/CoordinateTypes.h"
#include "apps/systems/scrolling/atomic/ScrollController.h"
#include "apps/ui/hud/HealthMeterUI.h"
#include "apps/ui/productions/StageIntroUI.h"
#include "apps/world/entity/avatar/PlayerFrameOutput.h"
#include "core/save/StateIO.h"
#include "EnemySpawnDirector.h"
#include "IPhaseHost.h"
#include "PhaseResult.h"
#include "StageRuntimeContext.h"

namespace mm2hack::apps::resources::parameters
{
    class Parameters;
}

namespace mm2hack::apps::world::entity::avatar
{
    class PlayerEntity;
}

namespace mm2hack::apps::world::entity
{
    struct EntityManagerState;
}

namespace mm2hack::apps::systems::audio
{
    struct SeTransportState;
}

namespace mm2hack::apps::scenes::phases
{
    class IStageScript;

    // States within the action phase
    enum class ActionPhaseState : std::uint8_t
    {
        Intro,  // avatar character warp animation, and more
        Active, // main gameplay state
        Miss    // player lost (0 HP / fell into a pit): bubbles scatter, then the stage restarts.
                // Never serialized -- CanCaptureState() refuses a capture for the whole window.
    };

    // What ended the player's life -- picks how long the miss sequence runs
    // before the restart's fade-out.
    enum class MissCause : std::uint8_t
    {
        OutOfVitality,  // HP reached 0
        FellIntoPit     // dropped out of the view with no room below
    };

    enum class ActionIntroStep : std::uint8_t
    {
        Standby,
        ReadyBlink,
        WarpIn,
        Done
    };

    struct AbstractActionPhaseState final
    {
        ActionPhaseState phase{ ActionPhaseState::Intro };
        ActionIntroStep intro_step{ ActionIntroStep::Standby };
        double intro_timer{};
        bool entered{};
        bool operate{};
        foundation::math::Vec2 player_previous_position{};
        ui::productions::StageIntroUIState ready_ui{};
        systems::scrolling::atomic::ScrollControllerState scroll{};
        // Shared across every EnemyEntity in the stage; incremented once per
        // AnimationTransition::increments_shared_counter firing (see
        // EnemyEntity::SetSharedAttackCounter()/ConsumeAttackCounterIncrementRequest()).
        // Saved so a parity-gated attack pattern (e.g. Met's jump/walk split)
        // stays deterministic across a save/load, same as everything else replay cares about.
        std::uint64_t enemy_attack_pattern_counter{ 0 };
        // Which placed enemies are out, defeated, or waiting to respawn.
        EnemySpawnDirectorState enemy_spawns{};

        bool Save(core::save::StateWriter& writer) const;
        bool Load(core::save::StateReader& reader);
        [[nodiscard]] bool IsValid() const noexcept;
    };

    // Abstract action phase that manages the runtime context and stage script
    class AbstractActionPhase final : public IPhase
    {
        using Vec2 = foundation::math::Vec2;

    public:
        AbstractActionPhase(std::unique_ptr<StageRuntimeContext> ctx, IStageScript* script, IPhaseHost& host) noexcept;
        ~AbstractActionPhase() override;

        AbstractActionPhase(const AbstractActionPhase&) = delete;
        AbstractActionPhase& operator=(const AbstractActionPhase&) = delete;

        // Sets up the phase with given parameters
        void Initialize(const resources::parameters::Parameters& params) override;
        // Updates the phase and returns the result
        PhaseResult Update() override;
        // Renders the world elements
        void RenderWorld() override;
        // Renders the overlay elements
        void RenderOverlay() override;
        // Enables or disables the operate phase
        void SetEnableOperatePhase(bool enable) override;
        // Gets whether the operate phase is enabled
        bool GetEnableOperatePhase() const override { return _operate; }
        [[nodiscard]] bool CanCaptureState() const noexcept;
        [[nodiscard]] bool CaptureState(AbstractActionPhaseState& state) const noexcept;
        bool CaptureEntityState(world::entity::EntityManagerState& state) const;
        bool RestoreScrollState(const AbstractActionPhaseState& state) noexcept;
        bool RestoreEntityState(
            const world::entity::EntityManagerState& state,
            const AbstractActionPhaseState& phase_state);
        bool RestoreRuntimeState(const AbstractActionPhaseState& state) noexcept;
        bool RestoreState(const AbstractActionPhaseState& state) noexcept;
        [[nodiscard]] bool IsScrollLocked() const noexcept { return _scroll_was_locked; }
        void RestoreChargePresentationState(
            const systems::audio::SeTransportState& se_state) noexcept;

    private:
        void updateIntro_();                                // Handles the intro state update
        void updateActive_();
        bool beginLayerTransition_(world::entity::avatar::PlayerEntity& player, Vec2 delta,
        systems::scrolling::atomic::PlayerScrollStep step);
        void updateLayerTransition_();
        void clearTransientEntities_();
        std::optional<LayerTransition> _layer_transition{};                               // Handles the active state update
        void updateMiss_();                                 // Handles the miss state update
        void updateHealthMeter_();                          // Feeds the player's HP to the meter and ticks it
        // Hands every enemy the position to track/attack and the shared attack
        // pattern counter for this tick (before UpdateAll()).
        void feedEnemies_(const Vec2& player_pos);
        // True once the player fell fully below the current page without a
        // page scroll taking over, i.e. into a pit with no room beneath it.
        [[nodiscard]] bool hasFallenOutOfStage_(const world::entity::avatar::PlayerEntity& player) const;
        // Enters ActionPhaseState::Miss: removes the player, scatters the
        // bubbles from its position (not for a pit miss), plays the miss SE
        // and drops the BGM's pulse voices.
        void beginMiss_(world::entity::avatar::PlayerEntity& player, MissCause cause);
        // Mutes/unmutes the BGM's pulse1/pulse2 voices (the ones the miss SE
        // takes over), leaving triangle, noise and DPCM playing.
        static void setBgmMissVoicesMuted_(bool muted);
        void consumePlayerOutput_(world::entity::avatar::PlayerEntity& player); // Handles player events and spawn commands
        void updateChargePresentation_(
            const world::entity::avatar::PlayerEntity& player,
            const world::entity::avatar::ChargeStatus& charge);
        /// Applies enemy outputs, resolves collisions, then updates placement lifetimes.
        void finishCombatTick_(const Vec2& player_pos);
        // Detects the scroll-lock rising/falling edge and, once per edge: clears
        // every transient effect entity and pauses SE (rising), or resumes SE
        // (falling). No-op mid-lock or mid-unlock.
        void handleScrollLockTransition_(bool locked_now);
        // Debug HUD: outlines every live collider's Bounds(), colored by
        // collision layer (grey while not collidable, e.g. invincibility).
        void renderHitboxes_() const;

    private:
        const std::wstring kClassName{ L"AbstractActionPhase" };

        struct IntroSequence
        {
            ActionIntroStep step{ ActionIntroStep::Standby };
            double    timer{ 0.0 };
        } _intro{};                                         // Intro sequence state

        std::unique_ptr<StageRuntimeContext> _ctx{};        // Runtime context for the stage
        std::wstring _bgm_key{};                            // Current BGM key
        IStageScript* _script{};                            // Optional stage script for custom behavior
        IPhaseHost* _host{};                                // Host for phase transitions
        bool _entered{ false };                             // Indicates if the phase has been entered
        bool _operate{ false };                             // Indicates if the operate phase is enabled (Disable at fade-in and fade-out)
        bool _charge_sound_playing{ false };                // Temporary B-hold charge sound playback state
        bool _scroll_was_locked{ false };                   // Previous frame's IsScrollLocked(), for edge detection
        world::entity::avatar::ChargePhase _charge_phase{ world::entity::avatar::ChargePhase::Idle };

        Vec2 _player_prev_pos{};                            // Previous player position, scrolling-player sync use
        std::uint64_t _enemy_attack_pattern_counter{ 0 };   // See AbstractActionPhaseState::enemy_attack_pattern_counter
        ActionPhaseState _state{ ActionPhaseState::Intro }; // Current state of the action phase
        int _miss_frames{ 0 };                              // Ticks elapsed in ActionPhaseState::Miss
        int _miss_fade_out_delay_frames{ 0 };               // Ticks this miss runs before the restart's fade-out (per MissCause)
        Vec2 _miss_origin{};                                // Where the player was lost; enemies keep targeting it during the miss
        bool _retry_requested{ false };                     // Restart already requested from the host this miss
        ui::productions::StageIntroUI _ready_ui{};          // UI for the intro sequence
        // Player vitality meter. Presentation only, never saved: it snaps to
        // the player's HP on Initialize() and on every save-state restore.
        ui::hud::HealthMeterUI _health_meter{};
        EnemySpawnDirector _enemy_spawner{};                // Spawns/removes the stage's placed enemies

        // ======== debug info ========
        int _page_index_debug{ 0 };
        double _player_pos_x_debug{ 0 };
        double _player_pos_y_debug{ 0 };
        int _player_hp_debug{ 0 };
        int _player_max_hp_debug{ 0 };
    };
}
