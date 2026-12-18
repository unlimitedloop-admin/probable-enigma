#include "pch.h"
#include "apps/systems/combat/IDamageable.h"

#include "ProjectileEntity.h"
#include "apps/scenes/IStageAssetProvider.h"

#include <cmath>

#include "apps/foundation/math/CoordinateTypes.h"
#include "apps/rendering/sprite/SpriteManager.h"
#include "apps/runtime/GameContext.h"
#include "apps/systems/physics/IDeflector.h"
#include "apps/systems/view/RenderContext.h"
#include "apps/systems/view/ViewState.h"
#include "apps/world/entity/common/SpawnProjectileCommand.h"
#include "core/save/StateIO.h"

namespace mm2hack::apps::world::entity::effects
{
    using systems::view::Layer;
    using systems::view::RenderContext;
    using systems::view::ViewState;

    namespace
    {
        // Render-only centering half-size, derived from the actual footprint each
        // visual draws (PLAYER_WEAPON_N0_ALL_PATTERN's tiles are 16x16px each) --
        // NOT the hit judgement box (see _hit_half_size/Bounds()). Getting this
        // wrong doesn't affect collision, only where the sprite is drawn relative
        // to pos: too large a half-size here shifts the visible sprite away from
        // its true (collision-accurate) position, making contact look like it
        // happens too early/too close for a shot travelling toward that side.
        // Tiles of the deflected ("bounced") graphic, relative to the shot's
        // base_texture (so the left-facing half of the sheet, +32, works too).
        constexpr int kDeflectedTileSmall = 2;  // normal shot, charge level 1
        constexpr int kDeflectedTileLarge = 3;  // charge level 2

        // The charge level 2 block is drawn 8px above where a plain centered
        // draw would put it (its visible center sits at pos.y - 8). The
        // deflected graphic keeps that same center so the shot doesn't jump
        // down by 8px at the moment it bounces.
        constexpr int kChargeLevel2CenterOffsetY = -8;

        foundation::math::Vec2 RenderHalfSizeForVisual(common::ProjectileVisual visual, bool deflected) noexcept
        {
            if (deflected)
            {
                return { 8.0, 8.0 };    // single 16x16 tile whatever the original shot was
            }

            switch (visual)
            {
            case common::ProjectileVisual::ChargeLevel1:
                return { 16.0, 8.0 };   // two 16x16 tiles side by side (32x16)
            case common::ProjectileVisual::ChargeLevel2:
                return { 16.0, 16.0 };  // 2x2 grid of 16x16 tiles (32x32)
            case common::ProjectileVisual::Normal:
            default:
                return { 8.0, 8.0 };    // single 16x16 tile
            }
        }
    }

    bool ProjectileEntityState::Save(core::save::StateWriter& writer) const
    {
        return IsValid() && kinematic.Save(writer) &&
            writer.WriteU8(static_cast<std::uint8_t>(draw_layer)) &&
            writer.WriteU16(static_cast<std::uint16_t>(appearance)) &&
            writer.WriteI32(base_texture) &&
            writer.WriteU8(static_cast<std::uint8_t>(visual)) &&
            writer.WriteI32(animation_frames) &&
            writer.WriteF64(animation_fps) &&
            writer.WriteF64(lifetime_seconds) &&
            writer.WriteF64(age_seconds) &&
            writer.WriteU32(elapsed_ticks) &&
            writer.WriteI32(power) &&
            writer.WriteF64(hit_half_size.x) &&
            writer.WriteF64(hit_half_size.y) &&
            writer.WriteU8(static_cast<std::uint8_t>(collision_layer)) &&
            writer.WriteU8(static_cast<std::uint8_t>(weapon)) &&
            writer.WriteBool(terrain_collision_enabled) &&
            writer.WriteBool(deflected) && writer.WriteF64(gravity);
    }

    bool ProjectileEntityState::Load(core::save::StateReader& reader, bool has_gravity)
    {
        ProjectileEntityState loaded{};
        std::uint16_t encoded_appearance{};
        std::uint8_t encoded_layer{};
        std::uint8_t encoded_visual{};
        std::uint8_t encoded_collision_layer{};
        std::uint8_t encoded_weapon{};
        if (!loaded.kinematic.Load(reader) ||
            !reader.ReadU8(encoded_layer) ||
            !reader.ReadU16(encoded_appearance) ||
            !reader.ReadI32(loaded.base_texture) ||
            !reader.ReadU8(encoded_visual) ||
            !reader.ReadI32(loaded.animation_frames) ||
            !reader.ReadF64(loaded.animation_fps) ||
            !reader.ReadF64(loaded.lifetime_seconds) ||
            !reader.ReadF64(loaded.age_seconds) ||
            !reader.ReadU32(loaded.elapsed_ticks) ||
            !reader.ReadI32(loaded.power) ||
            !reader.ReadF64(loaded.hit_half_size.x) ||
            !reader.ReadF64(loaded.hit_half_size.y) ||
            !reader.ReadU8(encoded_collision_layer) ||
            !reader.ReadU8(encoded_weapon) ||
            !reader.ReadBool(loaded.terrain_collision_enabled) ||
            !reader.ReadBool(loaded.deflected) ||
            (has_gravity && !reader.ReadF64(loaded.gravity)))
        {
            return false;
        }
        loaded.appearance = static_cast<common::ProjectileAppearance>(encoded_appearance);
        loaded.draw_layer = static_cast<systems::view::Layer>(encoded_layer);
        loaded.visual = static_cast<common::ProjectileVisual>(encoded_visual);
        loaded.collision_layer = static_cast<systems::physics::CollisionLayer>(encoded_collision_layer);
        loaded.weapon = static_cast<systems::physics::WeaponId>(encoded_weapon);
        if (!loaded.IsValid())
        {
            return false;
        }
        *this = loaded;
        return true;
    }

    bool ProjectileEntityState::IsValid() const noexcept
    {
        constexpr double kMaximumDurationSeconds = 3'600.0;
        constexpr double kMaximumHitHalfSize = 256.0;
        return kinematic.IsValid() && common::IsKnownProjectileAppearance(appearance) &&
            std::isfinite(gravity) && gravity >= 0.0 && gravity <= 36000.0 &&
            draw_layer >= systems::view::Layer::Background &&
            draw_layer <= systems::view::Layer::Overlay &&
            base_texture >= 0 && base_texture <= 65'535 &&
            visual >= common::ProjectileVisual::Normal &&
            visual <= common::ProjectileVisual::ChargeLevel2 &&
            animation_frames >= 1 && animation_frames <= 1'024 &&
            std::isfinite(animation_fps) && animation_fps >= 0.0 && animation_fps <= 1'000.0 &&
            std::isfinite(lifetime_seconds) && lifetime_seconds >= 0.0 &&
            lifetime_seconds <= kMaximumDurationSeconds &&
            std::isfinite(age_seconds) && age_seconds >= 0.0 &&
            age_seconds <= kMaximumDurationSeconds &&
            power >= 0 && power <= 1'000 &&
            std::isfinite(hit_half_size.x) && hit_half_size.x > 0.0 && hit_half_size.x <= kMaximumHitHalfSize &&
            std::isfinite(hit_half_size.y) && hit_half_size.y > 0.0 && hit_half_size.y <= kMaximumHitHalfSize &&
            collision_layer < systems::physics::CollisionLayer::Count &&
            weapon < systems::physics::WeaponId::Count;
    }

    ProjectileEntity::ProjectileEntity(const common::SpawnProjectileCommand& cmd, const scenes::IStageAssetProvider& assets)
        : _assets(assets)
    {
        pos = cmd.spawnPos;
        vel = cmd.velocity;
        _gravity = cmd.gravity;

        _appearance = cmd.appearance;
        _id = _assets.ProjectileSprite(_appearance);
        if (!common::IsKnownProjectileAppearance(_appearance) ||
            _id == static_cast<rendering::sprite::SpriteManager::Id>(-1)) Kill();
        _draw_layer = cmd.drawLayer;
        _base_texture = cmd.baseTexture;
        _visual = cmd.visual;
        _anim_frames = std::max<std::int32_t>(1, cmd.animFrames);
        _anim_fps = std::max(0.0, cmd.animFps);

        _life_sec = std::max(0.0, cmd.lifeSec);
        _age_sec = 0.0;

        _half = RenderHalfSizeForVisual(_visual, false);

        _power = cmd.power;
        _hit_half_size = cmd.hitHalfSize;
        _collision_layer = cmd.collisionLayer;
        _weapon = cmd.weapon;
        _terrain_collision_enabled = cmd.terrainCollisionEnabled;
    }

    ProjectileEntity::ProjectileEntity(
        const ProjectileEntityState& state,
        const scenes::IStageAssetProvider& assets)
        : _assets(assets)
    {
        if (!RestoreState(state)) Kill();
        _half = RenderHalfSizeForVisual(_visual, usesDeflectedGraphic_());
    }

    bool ProjectileEntity::SaveState(core::save::StateWriter& writer) const
    {
        return CaptureState().Save(writer);
    }

    ProjectileEntityState ProjectileEntity::CaptureState() const noexcept
    {
        return ProjectileEntityState{
            .kinematic = CaptureKinematicState(),
            .draw_layer = _draw_layer,
            .appearance = _appearance,
            .base_texture = _base_texture,
            .visual = _visual,
            .animation_frames = _anim_frames,
            .animation_fps = _anim_fps,
            .lifetime_seconds = _life_sec,
            .age_seconds = _age_sec,
            .elapsed_ticks = _elapsed_ticks,
            .power = _power,
            .hit_half_size = _hit_half_size,
            .collision_layer = _collision_layer,
            .weapon = _weapon,
            .terrain_collision_enabled = _terrain_collision_enabled,
            .deflected = _deflected,
            .gravity = _gravity,
        };
    }

    bool ProjectileEntity::RestoreState(const ProjectileEntityState& state) noexcept
    {
        const auto sprite = _assets.ProjectileSprite(state.appearance);
        if (!state.IsValid() || sprite == static_cast<rendering::sprite::SpriteManager::Id>(-1) ||
            !RestoreKinematicState(state.kinematic))
        {
            return false;
        }
        _id = sprite;
        _appearance = state.appearance;
        _draw_layer = state.draw_layer;
        _base_texture = state.base_texture;
        _visual = state.visual;
        _anim_frames = state.animation_frames;
        _anim_fps = state.animation_fps;
        _life_sec = state.lifetime_seconds;
        _age_sec = state.age_seconds;
        _elapsed_ticks = state.elapsed_ticks;
        _power = state.power;
        _hit_half_size = state.hit_half_size;
        _collision_layer = state.collision_layer;
        _weapon = state.weapon;
        _terrain_collision_enabled = state.terrain_collision_enabled;
        _deflected = state.deflected;
        _gravity = state.gravity;
        _pending_deflected = false;
        _half = RenderHalfSizeForVisual(_visual, usesDeflectedGraphic_());
        return true;
    }

    Layer ProjectileEntity::DrawLayer() const noexcept
    {
        return _draw_layer;
    }

    void ProjectileEntity::Update(const ViewState* view, double dt)
    {
        if (!IsAlive())
        {
            return;
        }

        // Integrate constant acceleration exactly to match the calculated arc.
        pos += vel * dt;
        pos.y += 0.5 * _gravity * dt * dt;
        vel.y += _gravity * dt;
        _age_sec += dt;
        ++_elapsed_ticks;

        // A non-positive lifetime is the existing sentinel for an entity that
        // remains alive until it leaves the active view.
        if (_life_sec > 0.0 && _age_sec >= _life_sec)
        {
            Kill();
            return;
        }

        if (checkTerrainCollision_())
        {
            Kill();
            return;
        }

        // An arc above the viewport can still descend back into play.
        constexpr double margin = 32.0;

        const double left = view->viewWorldX - margin;
        const double right = view->viewWorldX + view->viewW + margin;
        const double top = view->viewWorldY - margin;
        const double bottom = view->viewWorldY + view->viewH + margin;

        if (pos.x < left || pos.x > right || (_gravity == 0.0 && pos.y < top) || pos.y > bottom)
        {
            Kill();
        }
    }

    ProjectileEntity::RectF ProjectileEntity::Bounds() const
    {
        // Deliberately independent of _half (the sprite's draw footprint): the
        // attack hit judgement box is its own, generally smaller, concept.
        return { pos.x - _hit_half_size.x, pos.y - _hit_half_size.y,
                 _hit_half_size.x * 2.0, _hit_half_size.y * 2.0 };
    }

    void ProjectileEntity::OnTileCollision(const Vec2& normal, TileAttribute attr)
    {
        // Unused: nothing in this codebase drives entities through ICollider::
        // OnTileCollision yet (PlayerEntity/EnemyEntity resolve terrain directly
        // in their own Update() too). See checkTerrainCollision_() for the actual
        // wall/floor despawn logic.
        (void)normal;
        (void)attr;
    }

    bool ProjectileEntity::checkTerrainCollision_() const
    {
        if (!_terrain_collision_enabled || _terrain == nullptr)
        {
            return false;
        }

        // Point-sample the leading corner of the hit box in the direction of
        // travel. Good enough for the small, fast, mostly axis-aligned shots
        // this engine spawns; a stationary shot (vel == 0) samples its
        // bottom-right corner, which never matters since it can't be moving
        // into a wall in the first place.
        const double lead_x = pos.x + (vel.x >= 0.0 ? _hit_half_size.x : -_hit_half_size.x);
        const double lead_y = pos.y + (vel.y >= 0.0 ? _hit_half_size.y : -_hit_half_size.y);

        const TileAttribute attr = _terrain->AttributeAt(lead_x, lead_y);
        return systems::physics::Has(attr, TileAttribute::Solid) ||
            systems::physics::Has(attr, TileAttribute::Damage);
    }

    void ProjectileEntity::OnEntityCollision(IEntity& other)
    {
        // A deflector (Met hidden under its helmet) bounces the shot instead
        // of consuming it -- queried the same way a receiver queries
        // IAttackInfo. The deflector's own OnEntityCollision() independently
        // skips taking damage; this is purely this shot's own reaction.
        if (auto* deflector = dynamic_cast<systems::physics::IDeflector*>(&other);
            deflector != nullptr && deflector->DeflectsAttacks())
        {
            deflect_();
            return;
        }

        if (_collision_layer == CollisionLayer::ProjectilePlayer &&
            _weapon == systems::physics::WeaponId::Buster &&
            (_visual == common::ProjectileVisual::ChargeLevel1 || _visual == common::ProjectileVisual::ChargeLevel2))
        {
            const auto* target = dynamic_cast<const systems::combat::IDamageable*>(&other);
            if (target && target->CanPierce(*this)) return;
        }
        Kill();
    }

    void ProjectileEntity::deflect_() noexcept
    {
        // Fixed upward-back arc, same speed as before -- a glancing "clink"
        // off the helmet rather than an aimed reflection back at whoever
        // fired it (see the design discussion this landed from: a redirect
        // reads as clearly "no effect" without turning the player's own shot
        // into a threat against them).
        constexpr double kDeflectAngleRad = -0.6; // ~-34 degrees; screen Y grows down, so negative = up.
        const double speed = std::hypot(vel.x, vel.y);
        const double reversed_dir = (vel.x >= 0.0) ? -1.0 : 1.0;
        vel.x = speed * reversed_dir * std::cos(kDeflectAngleRad);
        vel.y = speed * std::sin(kDeflectAngleRad);
        _pending_deflected = true;

        // The shot is spent: no more collisions (see IsCollidable()). The
        // CollisionSystem re-checks that per pair, so it takes effect at once,
        // even within this same pass.
        _deflected = true;

        // A player shot turns into the small "bounced" graphic. Enemy shots
        // use another sheet (no such tiles there), so they keep their own look.
        _half = RenderHalfSizeForVisual(_visual, usesDeflectedGraphic_());

        // No position change -- deliberately. An earlier version nudged pos
        // to guarantee clearing the deflector's Bounds() the same frame, but
        // that read as a visible teleport/warp at the moment of impact. With
        // collision off, the shot needn't clear it at all: it just flies out
        // under its own (admittedly modest) redirected velocity like it looks
        // like it should.
    }

    bool ProjectileEntity::usesDeflectedGraphic_() const noexcept
    {
        return _deflected && _appearance == common::ProjectileAppearance::PlayerBuster;
    }

    void ProjectileEntity::Render(RenderContext& ctx)
    {
        if (!IsAlive() || ctx.view == nullptr)
        {
            return;
        }

        const auto& view = *ctx.view;
        const double worldX = pos.x;
        const double worldY = pos.y;

        const double screenX = worldX - view.viewWorldX - _half.x;
        const double screenY = worldY - view.viewWorldY - _half.y;

        auto& res = runtime::GameContext::GetInstance().GetResourceManager();
        auto& sprites = res.GetSpriteManager();
        const int x = static_cast<int>(screenX);
        const int y = static_cast<int>(screenY);

        if (usesDeflectedGraphic_())
        {
            const bool large = (_visual == common::ProjectileVisual::ChargeLevel2);
            const int tile = _base_texture + (large ? kDeflectedTileLarge : kDeflectedTileSmall);
            sprites.UseById(_id, tile, x, large ? y + kChargeLevel2CenterOffsetY : y);
            return;
        }

        if (_visual == common::ProjectileVisual::ChargeLevel1)
        {
            const int frame = static_cast<int>((_elapsed_ticks / 3u) % 2u);
            const int first_tile = _base_texture + 8 + frame * 2;
            sprites.UseById(_id, first_tile, x, y);
            sprites.UseById(_id, first_tile + 1, x + 16, y);
            return;
        }

        if (_visual == common::ProjectileVisual::ChargeLevel2)
        {
            const int frame = static_cast<int>((_elapsed_ticks / 3u) % 4u);
            const int top_left = _base_texture + 16 + frame * 2;
            const int centered_y = y + kChargeLevel2CenterOffsetY;
            sprites.UseById(_id, top_left, x, centered_y);
            sprites.UseById(_id, top_left + 1, x + 16, centered_y);
            sprites.UseById(_id, top_left + 8, x, centered_y + 16);
            sprites.UseById(_id, top_left + 9, x + 16, centered_y + 16);
            return;
        }

        int texture = _base_texture;
        if (_anim_frames > 1 && _anim_fps > 0.0)
        {
            const double frame_d = _age_sec * _anim_fps;
            const std::int32_t frame = static_cast<std::int32_t>(frame_d) % _anim_frames;
            texture += static_cast<int>(frame);
        }
        sprites.UseById(_id, texture, x, y);
    }
}
