#include "pch.h"

#include "EntityStateFactory.h"

#include <string_view>

#include "apps/rendering/bg/BGTileManager.h"
#include "apps/rendering/sprite/SpriteManager.h"
#include "apps/resources/ResourceManager.h"
#include "apps/runtime/GameContext.h"
#include "apps/scenes/IStageAssetProvider.h"
#include "apps/world/entity/avatar/PlayerEntity.h"
#include "apps/world/entity/avatar/PlayerEntityState.h"
#include "apps/world/entity/effects/ChargeEffectEntity.h"
#include "apps/world/entity/effects/ProjectileEntity.h"
#include "apps/world/entity/effects/SlidingDustEffectEntity.h"
#include "apps/world/entity/effects/SmallExplosionEffectEntity.h"
#include "apps/world/entity/effects/SplashEffectEntity.h"
#include "apps/world/entity/enemy/EnemyEntity.h"
#include "apps/world/entity/hazards/BreakableBlockEntity.h"
#include "core/save/StateIO.h"
#include "EntityBase.h"
#include "EntityManager.h"
#include "IEntity.h"

namespace mm2hack::apps::world::entity
{
    namespace
    {
        std::string ToBinaryString(const std::vector<std::uint8_t>& payload)
        {
            std::string bytes{};
            bytes.reserve(payload.size());
            for (const std::uint8_t value : payload)
            {
                bytes.push_back(static_cast<char>(value));
            }
            return bytes;
        }

        template <typename State, typename Loader>
        bool ParseState(const EntityStateRecord& record, State& state, Loader&& loader)
        {
            std::istringstream payload(ToBinaryString(record.payload), std::ios::in | std::ios::binary);
            core::save::StateReader reader(payload);
            return loader(state, reader) &&
                payload.peek() == std::char_traits<char>::eof();
        }

        bool ParseProjectile(const EntityStateRecord& record, effects::ProjectileEntityState& state)
        {
            const bool legacy = record.component_version == 5; // Straight shots without gravity.
            if (!legacy && record.component_version != 6 && record.component_version != effects::ProjectileEntity::kStateVersion)
            {
                return false;
            }
            const bool loaded = ParseState(record, state,
                [legacy](effects::ProjectileEntityState& value, core::save::StateReader& reader)
                {
                    return value.Load(reader, !legacy) &&
                        (!legacy || value.appearance != common::ProjectileAppearance::EnemyShell);
                });
            // Versions 5 and 6 stored the old Level 1 damage as 2 whole HP.
            if (loaded && record.component_version < 7 &&
                state.collision_layer == systems::physics::CollisionLayer::ProjectilePlayer &&
                state.weapon == systems::physics::WeaponId::Buster &&
                state.visual == common::ProjectileVisual::ChargeLevel1 && state.power == 2)
            {
                state.power = 1;
            }
            return loaded;
        }

        bool ParsePlayer(const EntityStateRecord& record, avatar::PlayerEntityState& state)
        {
            if (record.component_version != avatar::PlayerEntity::kStateVersion)
            {
                return false;
            }
            return ParseState(record, state,
                [](avatar::PlayerEntityState& value, core::save::StateReader& reader)
                {
                    return value.Load(reader);
                });
        }

        bool ParseTimedEffect(
            const EntityStateRecord& record,
            std::uint16_t expected_version,
            std::int32_t maximum_ticks,
            TimedEffectEntityState& state)
        {
            if (record.component_version != expected_version)
            {
                return false;
            }
            return ParseState(record, state,
                [maximum_ticks](TimedEffectEntityState& value, core::save::StateReader& reader)
                {
                    return value.Load(reader, maximum_ticks);
                });
        }

        bool IsValidSpriteId(rendering::sprite::SpriteManager::Id id) noexcept
        {
            return id != static_cast<rendering::sprite::SpriteManager::Id>(-1);
        }

        bool IsValidTilesetId(rendering::bg::BGTileManager::Id id) noexcept
        {
            return id != static_cast<rendering::bg::BGTileManager::Id>(-1);
        }

        bool ParseBreakableBlock(const EntityStateRecord& record, hazards::BreakableBlockEntityState& state)
        {
            if (record.component_version != hazards::BreakableBlockEntity::kStateVersion)
            {
                return false;
            }
            return ParseState(record, state,
                [](hazards::BreakableBlockEntityState& value, core::save::StateReader& reader)
                {
                    return value.Load(reader);
                });
        }

        bool ParseEnemy(const EntityStateRecord& record, enemy::EnemyEntityState& state)
        {
            if (record.component_version != enemy::EnemyEntity::kStateVersion)
            {
                return false;
            }
            return ParseState(record, state,
                [](enemy::EnemyEntityState& value, core::save::StateReader& reader)
                {
                    return value.Load(reader);
                });
        }
    }

    bool EntityStateFactory::ValidateRecord(const EntityStateRecord& record)
    {
        switch (record.type)
        {
        case EntityTypeId::Player:
        {
            avatar::PlayerEntityState state{};
            return ParsePlayer(record, state);
        }
        case EntityTypeId::Projectile:
        {
            effects::ProjectileEntityState state{};
            return ParseProjectile(record, state);
        }
        case EntityTypeId::ChargeEffect:
        {
            TimedEffectEntityState state{};
            return ParseTimedEffect(
                record,
                effects::ChargeEffectEntity::kStateVersion,
                effects::ChargeEffectEntity::kTotalTicks,
                state);
        }
        case EntityTypeId::SlidingDustEffect:
        {
            TimedEffectEntityState state{};
            return ParseTimedEffect(
                record,
                effects::SlidingDustEffectEntity::kStateVersion,
                effects::SlidingDustEffectEntity::kTotalTicks,
                state);
        }
        case EntityTypeId::SplashEffect:
        {
            TimedEffectEntityState state{};
            return ParseTimedEffect(
                record,
                effects::SplashEffectEntity::kStateVersion,
                effects::SplashEffectEntity::kTotalTicks,
                state);
        }
        case EntityTypeId::BreakableBlock:
        {
            hazards::BreakableBlockEntityState state{};
            return ParseBreakableBlock(record, state);
        }
        case EntityTypeId::Enemy:
        {
            enemy::EnemyEntityState state{};
            return ParseEnemy(record, state);
        }
        case EntityTypeId::SmallExplosionEffect:
        {
            TimedEffectEntityState state{};
            return ParseTimedEffect(
                record,
                effects::SmallExplosionEffectEntity::kStateVersion,
                effects::SmallExplosionEffectEntity::kTotalTicks,
                state);
        }
        default:
            return false;
        }
    }

    std::unique_ptr<IEntity> EntityStateFactory::Create(
        const EntityStateRecord& record) const
    {
        switch (record.type)
        {
        case EntityTypeId::Player:
        {
            avatar::PlayerEntityState state{};
            const auto player_sprite = _assets.PlayerSprite();
            const auto weapon_sprite = _assets.PlayerAttackSprite();
            const auto effects_sprite = _assets.EffectsSprite();
            const auto charge_level1_sprite = _assets.PlayerChargeLevel1Sprite();
            const auto charge_level2_sprite = _assets.PlayerChargeLevel2Sprite();
            if (!ParsePlayer(record, state) ||
                !IsValidSpriteId(player_sprite) ||
                !IsValidSpriteId(weapon_sprite) ||
                !IsValidSpriteId(effects_sprite) ||
                !IsValidSpriteId(charge_level1_sprite) ||
                !IsValidSpriteId(charge_level2_sprite))
            {
                return nullptr;
            }

            auto player = std::make_unique<avatar::PlayerEntity>(
                player_sprite,
                weapon_sprite,
                effects_sprite,
                charge_level1_sprite,
                charge_level2_sprite);
            if (!player->RestoreState(state))
            {
                return nullptr;
            }
            return player;
        }
        case EntityTypeId::Projectile:
        {
            effects::ProjectileEntityState state{};
            if (!ParseProjectile(record, state) ||
                !IsValidSpriteId(_assets.ProjectileSprite(state.appearance)))
            {
                return nullptr;
            }
            return std::make_unique<effects::ProjectileEntity>(state, _assets);
        }
        case EntityTypeId::ChargeEffect:
        {
            TimedEffectEntityState state{};
            const auto sprite_id = _assets.ChargeEffectSprite();
            if (!ParseTimedEffect(
                    record,
                    effects::ChargeEffectEntity::kStateVersion,
                    effects::ChargeEffectEntity::kTotalTicks,
                    state) ||
                !IsValidSpriteId(sprite_id))
            {
                return nullptr;
            }
            return std::make_unique<effects::ChargeEffectEntity>(state, sprite_id);
        }
        case EntityTypeId::SlidingDustEffect:
        {
            TimedEffectEntityState state{};
            const auto sprite_id = _assets.SlidingDustEffectSprite();
            if (!ParseTimedEffect(
                    record,
                    effects::SlidingDustEffectEntity::kStateVersion,
                    effects::SlidingDustEffectEntity::kTotalTicks,
                    state) ||
                !IsValidSpriteId(sprite_id))
            {
                return nullptr;
            }
            return std::make_unique<effects::SlidingDustEffectEntity>(state, sprite_id);
        }
        case EntityTypeId::SplashEffect:
        {
            TimedEffectEntityState state{};
            const auto sprite_id = _assets.EffectsSprite();
            if (!ParseTimedEffect(
                    record,
                    effects::SplashEffectEntity::kStateVersion,
                    effects::SplashEffectEntity::kTotalTicks,
                    state) ||
                !IsValidSpriteId(sprite_id))
            {
                return nullptr;
            }
            return std::make_unique<effects::SplashEffectEntity>(state, sprite_id);
        }
        case EntityTypeId::BreakableBlock:
        {
            hazards::BreakableBlockEntityState state{};
            // Draws from the stage's own BG tileset so the block matches the
            // surrounding level art.
            const auto tileset_id = _assets.BgTilesetId();
            if (!ParseBreakableBlock(record, state) || !IsValidTilesetId(tileset_id))
            {
                return nullptr;
            }
            return std::make_unique<hazards::BreakableBlockEntity>(state, tileset_id);
        }
        case EntityTypeId::Enemy:
        {
            enemy::EnemyEntityState state{};
            if (!ParseEnemy(record, state))
            {
                return nullptr;
            }
            rendering::sprite::SpriteManager::Id sprite_id{};
            if (!_assets.TryEnemySprite(state.kind, state.palette_preset_index, sprite_id) ||
                !IsValidSpriteId(sprite_id))
            {
                return nullptr;
            }
            // The animation state graph isn't part of the saved bytes (like a
            // sprite id, it's re-resolved by kind), so a missing/failed-to-load
            // definition simply fails the restore rather than corrupting state.
            const auto* enemy_def =
                runtime::GameContext::GetInstance().GetResourceManager().GetEnemyDefinitionCatalog().Find(state.kind);
            if (enemy_def == nullptr)
            {
                return nullptr;
            }
            auto restored = std::make_unique<enemy::EnemyEntity>(
                state, sprite_id, enemy_def, _assets.EnemyProjectileSprite());
            if (!restored->IsAlive()) return nullptr;
            return restored;
        }
        case EntityTypeId::SmallExplosionEffect:
        {
            TimedEffectEntityState state{};
            const auto sprite_id = _assets.SmallExplosionEffectSprite();
            if (!ParseTimedEffect(
                    record,
                    effects::SmallExplosionEffectEntity::kStateVersion,
                    effects::SmallExplosionEffectEntity::kTotalTicks,
                    state) ||
                !IsValidSpriteId(sprite_id))
            {
                return nullptr;
            }
            return std::make_unique<effects::SmallExplosionEffectEntity>(state, sprite_id);
        }
        default:
            return nullptr;
        }
    }
}
