//==============================================================================
//
//  Project: mm2hack
//  DamageTable.h
//
//  Per-weapon resistance table: how much of an attack's power actually gets
//  through to a damageable object's HP. Mirrors the classic per-weapon
//  damage tables enemies carry, but expressed as a percentage of the
//  attacker's own power rather than a fixed HP value, so charge levels
//  (which change IAttackInfo::AttackPower()) still scale naturally.
//
//==============================================================================
#pragma once

#include <algorithm>
#include <array>
#include <cstdint>

#include "apps/systems/physics/WeaponId.h"

namespace mm2hack::apps::systems::combat
{
    using physics::WeaponId;

    // Resistance table indexed by WeaponId. Every entry defaults to 100
    // (full damage) unless explicitly tuned. 0 means immune to that weapon;
    // values above 100 express a weak point (extra damage).
    class DamageTable
    {
    public:
        static constexpr int kImmunePercent{ 0 };
        static constexpr int kNormalPercent{ 100 };
        static constexpr int kMaxPercent{ 800 };

        constexpr DamageTable() noexcept
        {
            _percent.fill(kNormalPercent);
        }

        // Sets the resistance percentage for a single weapon.
        constexpr void SetPercent(WeaponId weapon, int percent) noexcept
        {
            _percent[Index(weapon)] = std::clamp(percent, kImmunePercent, kMaxPercent);
        }

        // Convenience: this weapon deals no damage at all.
        constexpr void SetImmune(WeaponId weapon) noexcept
        {
            SetPercent(weapon, kImmunePercent);
        }

        [[nodiscard]] constexpr int PercentFor(WeaponId weapon) const noexcept
        {
            return _percent[Index(weapon)];
        }

        // Units of 1/1000 HP: 11 tenths at 100 percent gives 1100.
        [[nodiscard]] constexpr int DamageMilliHP(WeaponId weapon, int power_tenths) const noexcept
        {
            return std::max(0, power_tenths) * PercentFor(weapon);
        }

        [[nodiscard]] constexpr int ComputeDamage(WeaponId weapon, int attack_power) const noexcept
        {
            return WholeDamage(DamageMilliHP(weapon, attack_power * 10));
        }

        // Non-immune hits always deal at least one HP.
        [[nodiscard]] static constexpr int WholeDamage(int milli_hp) noexcept
        {
            return milli_hp > 0 ? std::max(1, milli_hp / 1000) : 0;
        }

        // A table where every weapon deals full, unscaled damage -- the
        // default for objects that have no special resistances yet.
        [[nodiscard]] static constexpr DamageTable Neutral() noexcept
        {
            return DamageTable{};
        }

        // A table where every weapon is immune -- HP can never move, i.e. the
        // object is effectively invincible regardless of its own max HP.
        [[nodiscard]] static constexpr DamageTable Invincible() noexcept
        {
            DamageTable table{};
            for (std::size_t i = 0; i < table._percent.size(); ++i)
            {
                table._percent[i] = kImmunePercent;
            }
            return table;
        }

    private:
        [[nodiscard]] static constexpr std::size_t Index(WeaponId weapon) noexcept
        {
            return static_cast<std::size_t>(weapon);
        }

        std::array<int, static_cast<std::size_t>(WeaponId::Count)> _percent{};
    };
}
