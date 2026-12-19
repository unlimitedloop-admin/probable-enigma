#include "pch.h"

#include "SaveStateTests.h"
#include "apps/scenes/phases/LayerTransition.h"
#include "apps/resources/bg/MapPageCache.h"
#include "apps/resources/bg/BGRoomBank.h"
#include "apps/systems/physics/PageGridIndex.h"
#include "apps/systems/scrolling/atomic/ScrollController.h"
#include "apps/systems/scrolling/atomic/Camera.h"
#include "apps/systems/scrolling/atomic/FreeScrollDriver.h"
#include "apps/systems/physics/TileQueryService.h"
#include "apps/systems/scrolling/atomic/ScraperScrollRuleProvider.h"
#include "apps/world/stage/StageDefinitionLoader.h"
#include "apps/systems/physics/CollisionSystem.h"
#include "apps/world/entity/avatar/states/AttackActionState.h"
#include "apps/world/entity/hazards/BreakableBlockEntity.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#ifdef _DEBUG
#include <crtdbg.h>
#endif
#include <exception>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <optional>
#include <ratio>
#include <span>
#include <sstream>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#include <Windows.h>
#include <DxLib.h>

#include "apps/foundation/math/CoordinateTypes.h"
#include "apps/rendering/bg/BGTileAnimator.h"
#include "apps/scenes/IBaseScene.h"
#include "apps/scenes/IStageAssetProvider.h"
#include "apps/scenes/phases/AbstractActionPhase.h"
#include "apps/scenes/SceneManager.h"
#include "apps/systems/audio/ApuVoice.h"
#include "apps/systems/audio/ApuVoiceArbiter.h"
#include "apps/systems/audio/AudioConfigLoader.h"
#include "apps/systems/audio/AudioInitializer.h"
#include "apps/systems/audio/AudioManager.h"
#include "apps/systems/audio/BgmTransportState.h"
#include "apps/systems/audio/FamiStudioApuTrack.h"
#include "apps/systems/audio/ISoundChannel.h"
#include "apps/systems/audio/SeManager.h"
#include "apps/systems/audio/SePriority.h"
#include "apps/systems/audio/SeRestorePolicy.h"
#include "apps/systems/audio/SeTransportState.h"
#include "apps/systems/audio/SoundChannel.h"
#include "apps/systems/physics/CollisionLayer.h"
#include "apps/systems/physics/ILadderService.h"
#include "apps/systems/physics/ITerrainProbe.h"
#include "apps/systems/physics/Probes.h"
#include "apps/systems/physics/TileAttribute.h"
#include "apps/systems/scrolling/atomic/IScrollRuleProvider.h"
#include "apps/systems/scrolling/atomic/ScrollTypes.h"
#include "apps/world/entity/avatar/AvatarStatus.h"
#include "apps/world/entity/avatar/PlayerEntity.h"
#include "apps/world/entity/avatar/PlayerEntityState.h"
#include "apps/world/entity/avatar/PlayerFrameOutput.h"
#include "apps/world/entity/common/SpawnProjectileCommand.h"
#include "apps/world/entity/effects/ProjectileEntity.h"
#include "apps/world/entity/enemy/animation/AnimationStatePlayer.h"
#include "apps/world/entity/enemy/animation/EnemyDefinitionLoader.h"
#include "apps/systems/view/ViewState.h"
#include "apps/world/entity/enemy/animation/AnimationTypes.h"
#include "apps/world/entity/enemy/EnemyEntity.h"
#include "apps/world/entity/enemy/lists/EnemyLists.h"
#include "apps/world/entity/EntityManager.h"
#include "apps/world/entity/EntityStateFactory.h"
#include "apps/world/entity/IEntity.h"
#include "apps/world/session/PlayerSession.h"
#include "config/SoundConfig.h"
#include "core/assembly/InputTypes.h"
#include "core/assembly/StateProvider.h"
#include "core/save/SaveData.h"
#include "core/save/SaveSystem.h"
#include "core/save/StateIO.h"
#include "input/Jpbtn.h"

namespace mm2hack::test
{
    namespace
    {
        using apps::foundation::math::Vec2;
        using apps::scenes::BGTileManagerId;
        using apps::scenes::SceneID;
        using apps::scenes::SpriteManagerId;
        using apps::systems::audio::ApuVoice;
        using apps::systems::audio::ApuVoiceArbiter;
        using apps::systems::audio::ApuVoiceClaim;
        using apps::systems::audio::AudioConfigLoader;
        using apps::systems::audio::BgmPlaybackStatus;
        using apps::systems::audio::BgmTransportState;
        using apps::systems::audio::ContinuousSeTransportState;
        using apps::systems::audio::ISoundChannel;
        using apps::systems::audio::SeManager;
        using apps::systems::audio::SePlaybackStatus;
        using apps::systems::audio::SePriority;
        using apps::systems::audio::SeRestorePolicy;
        using apps::systems::audio::SePageScrollPolicy;
        using apps::systems::audio::SeTransportState;
        using apps::systems::physics::AvatarDirection;
        using apps::systems::physics::ILadderService;
        using apps::systems::physics::ITerrainProbe;
        using apps::systems::physics::LadderEntryKind;
        using apps::systems::physics::OverlapXFix;
        using apps::systems::physics::Probes;
        using apps::systems::physics::SweepHHit;
        using apps::systems::physics::SweepVHit;
        using apps::systems::physics::TileAttribute;
        using apps::systems::scrolling::atomic::IScrollRuleProvider;
        using apps::systems::scrolling::atomic::ScrollKind;
        using apps::world::entity::EntityManager;
        using apps::world::entity::EntityManagerState;
        using apps::world::entity::EntityStateFactory;
        using apps::world::entity::avatar::PlayerEntity;
        using apps::world::entity::avatar::PlayerEntityState;
        using core::assembly::InputSnapshot;
        using core::assembly::Key16;
        using core::assembly::KeyFrameState;
        using core::assembly::LogicalBinding;
        using core::assembly::StateProvider;
        using core::save::LoadResult;
        using core::save::SaveData;
        using core::save::SaveSystem;
        using core::save::StateReader;
        using core::save::StateWriter;

        constexpr std::uint32_t kDemoStage2StateVersion = 5;
        constexpr std::uint8_t kAbstractActionPhaseType = 1;

        class TestRunner final
        {
        public:
            void Check(bool passed, std::wstring_view name) noexcept
            {
                ++_total;
                if (passed)
                {
                    return;
                }

                ++_failed;
                std::fwprintf(stderr, L"[FAIL] %.*s\n",
                    static_cast<int>(name.size()), name.data());
            }

            [[nodiscard]] int Result() const noexcept
            {
                std::fwprintf(stderr, L"Save-state tests: %d passed, %d failed.\n",
                    _total - _failed, _failed);
                return _failed == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
            }

        private:
            int _total{};
            int _failed{};
        };

        class EmptyInput final : public StateProvider
        {
        public:
            void BeginTick(std::uint64_t tick) noexcept override { _snapshot.tick = tick; }
            void EndTick() noexcept override {}
            bool UpdateJoystick() noexcept override { return true; }
            [[nodiscard]] InputSnapshot GetSnapshot() const override { return _snapshot; }
            [[nodiscard]] const KeyFrameState& Get(Key16 key) const noexcept override
            {
                return _snapshot.keys[static_cast<std::size_t>(key)];
            }
            [[nodiscard]] bool IsPressed(Key16 key) const noexcept override { return Get(key).pressed; }
            [[nodiscard]] std::int32_t Frames(Key16 key) const noexcept override { return Get(key).frames; }
            void SetBindings(const std::vector<LogicalBinding>& bindings) override { (void)bindings; }
            void SetKey(Key16 key, bool pressed, bool changed = false) noexcept
            {
                auto& state = _snapshot.keys[static_cast<std::size_t>(key)];
                state.pressed = pressed;
                state.frames = pressed ? 1 : -1;
                state.changed = changed;
            }

        private:
            InputSnapshot _snapshot{};
        };

        class FakeSoundChannel final : public ISoundChannel
        {
        public:
            bool LoadPcm(std::span<const std::int16_t> samples, int) override
            {
                _loaded = !samples.empty() && samples.front() != 0;
                _playing = false;
                _paused = false;
                _position_milliseconds = 0;
                return _loaded;
            }
            bool looping{};
            int resumeCount{};
            bool SetLoopStartSample(std::int64_t) override { return _loaded; }
            void Play(bool loop) override
            {
                looping = loop;
                if (!_loaded) return;
                _position_milliseconds = 0;
                _playing = true;
                _paused = false;
            }
            void Stop() override
            {
                _playing = false;
                _paused = false;
                _position_milliseconds = 0;
            }
            void Pause() override
            {
                if (!_playing) return;
                _playing = false;
                _paused = true;
            }
            void PreparePaused(std::int64_t position) override
            {
                if (!_loaded) return;
                _position_milliseconds = position;
                _playing = false;
                _paused = true;
            }
            void Resume(bool loop) override
            {
                if (!_paused) return;
                looping = loop;
                ++resumeCount;
                _playing = true;
                _paused = false;
            }
            void SetVolume(int volume) override { _volume = volume; }
            int GetVolume() const override { return _volume; }
            bool IsPlaying() const override { return _playing; }
            std::int64_t GetPositionMilliseconds() const override
            {
                return _position_milliseconds;
            }
            void SetPositionMilliseconds(std::int64_t position) override
            {
                _position_milliseconds = position;
            }
            void StartFade(int targetVolume, int durationFrames) override
            {
                (void)durationFrames;
                _volume = targetVolume;
            }
            void Update() override {}
            int GetNativeHandle() const override { return -1; }

        private:
            bool _loaded = false;
            bool _playing = false;
            bool _paused = false;
            int _volume = 0;
            std::int64_t _position_milliseconds = 0;
        };

        class TemporarySaveFile final
        {
        public:
            TemporarySaveFile()
            {
                std::error_code error;
                const std::filesystem::path temporary_root =
                    std::filesystem::temp_directory_path(error);
                if (error) return;

                const auto nonce = std::chrono::steady_clock::now()
                    .time_since_epoch().count();
                const std::wstring prefix = L"mm2hack_save_state_tests_" +
                    std::to_wstring(nonce) + L"_";
                for (int attempt = 0; attempt < 100; ++attempt)
                {
                    _directory = temporary_root / (prefix + std::to_wstring(attempt));
                    if (std::filesystem::create_directory(_directory, error))
                    {
                        _path = _directory / L"state.sav";
                        _ready = true;
                        return;
                    }
                    if (error)
                    {
                        error.clear();
                    }
                }
            }

            ~TemporarySaveFile()
            {
                if (!_ready) return;
                std::error_code ignored;
                std::filesystem::remove(_path, ignored);
                std::filesystem::path temporary_path = _path;
                temporary_path += L".tmp";
                std::filesystem::remove(temporary_path, ignored);
                std::filesystem::remove(_directory, ignored);
            }

            [[nodiscard]] bool IsReady() const noexcept { return _ready; }
            [[nodiscard]] std::wstring Path() const { return _path.wstring(); }

        private:
            std::filesystem::path _directory{};
            std::filesystem::path _path{};
            bool _ready = false;
        };

        class EmptyTerrain : public ITerrainProbe
        {
        public:
            void SetCurrentPage(std::size_t page_index) noexcept override { _page_index = page_index; }
            SweepHHit SweepHorizontal(const Probes& probes, double dx, bool air_flag) const override
            {
                (void)probes;
                (void)dx;
                (void)air_flag;
                return {};
            }
            SweepVHit SweepVertical(const Probes& probes, Vec2 velocity) const override
            {
                (void)probes;
                (void)velocity;
                return {};
            }
            bool IsGroundLike(AvatarDirection direction, const Probes& probes, double dy) const override
            {
                (void)direction;
                (void)probes;
                (void)dy;
                return false;
            }
            OverlapXFix ResolveOverlapX(const Probes& probes, double parity) const override
            {
                (void)probes;
                (void)parity;
                return {};
            }
            TileAttribute AttributeAt(Vec2 position) const override
            {
                (void)position;
                return TileAttribute::None;
            }
            TileAttribute AttributeAt(double world_x, double world_y) const override
            {
                (void)world_x;
                (void)world_y;
                return TileAttribute::None;
            }

        private:
            std::size_t _page_index{};
        };

        class EmptyLadder final : public ILadderService
        {
        public:
            bool CanGrabAt(const Vec2& world_position) const override
            {
                (void)world_position;
                return false;
            }
            std::optional<Vec2> TryGetCenterXAt(const Vec2& world_position) const override
            {
                (void)world_position;
                return std::nullopt;
            }
            void setEntryKind(LadderEntryKind value) noexcept override { _entry_kind = value; }
            LadderEntryKind getEntryKind() const noexcept override { return _entry_kind; }

        private:
            LadderEntryKind _entry_kind{ LadderEntryKind::None };
        };

        class EmptyScrollRules final : public IScrollRuleProvider
        {
        public:
            ScrollKind RightType(std::size_t page_index) const override { return Type(page_index); }
            ScrollKind LeftType(std::size_t page_index) const override { return Type(page_index); }
            ScrollKind UpType(std::size_t page_index) const override { return Type(page_index); }
            ScrollKind DownType(std::size_t page_index) const override { return Type(page_index); }
            std::int16_t RightRoom(std::size_t page_index) const override { return Room(page_index); }
            std::int16_t LeftRoom(std::size_t page_index) const override { return Room(page_index); }
            std::int16_t UpRoom(std::size_t page_index) const override { return Room(page_index); }
            std::int16_t DownRoom(std::size_t page_index) const override { return Room(page_index); }
            int ToPageIndex(std::uint8_t room) const override
            {
                (void)room;
                return -1;
            }
            Vec2 PageOriginPx(std::size_t page_index, int page_width, int page_height) const override
            {
                (void)page_index;
                (void)page_width;
                (void)page_height;
                return {};
            }

        private:
            static ScrollKind Type(std::size_t page_index) noexcept
            {
                (void)page_index;
                return ScrollKind::None;
            }
            static std::int16_t Room(std::size_t page_index) noexcept
            {
                (void)page_index;
                return -1;
            }
        };

        class TestAssets : public apps::scenes::IStageAssetProvider
        {
        public:
            SpriteManagerId PlayerSprite() const noexcept override { return 1; }
            SpriteManagerId PlayerChargeLevel1Sprite() const noexcept override { return 2; }
            SpriteManagerId PlayerChargeLevel2Sprite() const noexcept override { return 3; }
            SpriteManagerId PlayerAttackSprite() const noexcept override { return 4; }
            SpriteManagerId EffectsSprite() const noexcept override { return 5; }
            SpriteManagerId SlidingDustEffectSprite() const noexcept override { return 6; }
            SpriteManagerId ChargeEffectSprite() const noexcept override { return 7; }
            SpriteManagerId SmallExplosionEffectSprite() const noexcept override { return 9; }
            SpriteManagerId MissBubbleEffectSprite() const noexcept override { return 11; }
            SpriteManagerId HealthMeterSprite() const noexcept override { return 12; }
            SpriteManagerId EnemyProjectileSprite() const noexcept override { return 10; }
            SpriteManagerId EnemyShellSprite() const noexcept override { return 11; }
            BGTileManagerId BgTilesetId() const noexcept override { return 8; }
            bool TryEnemySprite(
                apps::world::entity::enemy::EnemyKind kind,
                SpriteManagerId& out) const noexcept override
            {
                (void)kind;
                (void)out;
                return false;
            }
            bool TryEnemySprite(
                apps::world::entity::enemy::EnemyKind kind,
                int palette_preset_index,
                SpriteManagerId& out) const noexcept override
            {
                (void)kind;
                (void)palette_preset_index;
                (void)out;
                return false;
            }
        };

        std::vector<std::uint8_t> ToBytes(const std::string& value)
        {
            std::vector<std::uint8_t> bytes{};
            bytes.reserve(value.size());
            for (const char byte : value)
            {
                bytes.emplace_back(static_cast<std::uint8_t>(byte));
            }
            return bytes;
        }

        std::string ToString(const std::vector<std::uint8_t>& bytes)
        {
            std::string value{};
            value.reserve(bytes.size());
            for (const std::uint8_t byte : bytes)
            {
                value.push_back(static_cast<char>(byte));
            }
            return value;
        }

        bool EqualSaveData(const SaveData& left, const SaveData& right)
        {
            return left.sequenceID == right.sequenceID &&
                left.sceneID == right.sceneID &&
                left.scenePayload == right.scenePayload &&
                left.gameContentCompatibilityId == right.gameContentCompatibilityId;
        }

        bool ReadFileBytes(const std::wstring& path, std::vector<std::uint8_t>& bytes)
        {
            std::ifstream stream(path, std::ios::in | std::ios::binary);
            if (!stream) return false;

            const std::string source{
                std::istreambuf_iterator<char>(stream),
                std::istreambuf_iterator<char>()
            };
            if (stream.bad()) return false;
            bytes = ToBytes(source);
            return true;
        }

        bool WriteFileBytes(const std::wstring& path, const std::vector<std::uint8_t>& bytes)
        {
            std::ofstream stream(path, std::ios::out | std::ios::binary | std::ios::trunc);
            if (!stream) return false;
            if (!bytes.empty())
            {
                stream.write(
                    reinterpret_cast<const char*>(bytes.data()),
                    static_cast<std::streamsize>(bytes.size()));
            }
            stream.flush();
            return stream.good();
        }

        void TestSaveFileEnvelope(TestRunner& runner)
        {
            TemporarySaveFile file{};
            SaveData untouched{ 99, 88, { 0x11, 0x22, 0x33 } };
            const SaveData before_missing_load = untouched;
            runner.Check(
                file.IsReady() &&
                SaveSystem::Load(file.Path(), untouched) == LoadResult::FileNotFound &&
                EqualSaveData(before_missing_load, untouched),
                L"classify missing save file without mutating destination");

            const std::wstring directory_path =
                std::filesystem::path(file.Path()).parent_path().wstring();
            const SaveData before_io_error = untouched;
            runner.Check(
                file.IsReady() &&
                SaveSystem::Load(directory_path, untouched) == LoadResult::IoError &&
                EqualSaveData(before_io_error, untouched),
                L"classify save-file I/O error without mutating destination");

            const SaveData expected{
                7,
                static_cast<std::int32_t>(SceneID::DemoStage2),
                { 0x00, 0x01, 0x7F, 0x80, 0xFF }
            };
            SaveData loaded{};
            const bool round_trip = file.IsReady() &&
                SaveSystem::Save(file.Path(), expected) &&
                SaveSystem::Load(file.Path(), loaded) == LoadResult::Success &&
                EqualSaveData(expected, loaded);
            runner.Check(round_trip, L"round-trip outer save-file envelope");
            if (!round_trip) return;

            std::vector<std::uint8_t> canonical{};
            if (!ReadFileBytes(file.Path(), canonical))
            {
                runner.Check(false, L"read canonical save-file bytes");
                return;
            }

            const auto rejects_without_mutation = [&file](
                const std::vector<std::uint8_t>& candidate,
                LoadResult expected_result)
            {
                SaveData destination{ 99, 88, { 0x11, 0x22, 0x33 } };
                const SaveData before = destination;
                return WriteFileBytes(file.Path(), candidate) &&
                    SaveSystem::Load(file.Path(), destination) == expected_result &&
                    EqualSaveData(before, destination);
            };

            SaveData incompatible = expected;
            ++incompatible.gameContentCompatibilityId;
            SaveData destination{ 99, 88, { 0x11, 0x22, 0x33 } };
            const SaveData before_incompatible_load = destination;
            runner.Check(
                SaveSystem::Save(file.Path(), incompatible) &&
                SaveSystem::Load(file.Path(), destination) ==
                    LoadResult::IncompatibleContent &&
                EqualSaveData(before_incompatible_load, destination),
                L"reject incompatible game content without mutating destination");

            std::vector<std::uint8_t> corrupted_compatibility_id = canonical;
            constexpr std::size_t kCompatibilityIdOffset = 12;
            corrupted_compatibility_id[kCompatibilityIdOffset] ^= 0x01;
            runner.Check(
                rejects_without_mutation(
                    corrupted_compatibility_id,
                    LoadResult::Corrupt),
                L"classify unchecked compatibility-ID edits as corruption");

            std::vector<std::uint8_t> bad_magic = canonical;
            bad_magic.front() ^= 0xFF;
            runner.Check(
                rejects_without_mutation(bad_magic, LoadResult::Corrupt),
                L"reject bad save-file magic without mutating destination");

            std::vector<std::uint8_t> bad_version = canonical;
            constexpr std::size_t kVersionOffset = 8;
            bad_version[kVersionOffset] ^= 0x01;
            runner.Check(
                rejects_without_mutation(bad_version, LoadResult::UnsupportedVersion),
                L"reject unsupported save-file version without mutating destination");

            std::vector<std::uint8_t> oversized = canonical;
            constexpr std::size_t kPayloadSizeOffset = 28;
            for (std::size_t index = 0; index < sizeof(std::uint32_t); ++index)
            {
                oversized[kPayloadSizeOffset + index] = 0xFF;
            }
            runner.Check(
                rejects_without_mutation(oversized, LoadResult::Corrupt),
                L"reject oversized save-file payload without allocation");

            std::vector<std::uint8_t> corrupted_metadata = canonical;
            constexpr std::size_t kSequenceIdOffset = 20;
            corrupted_metadata[kSequenceIdOffset] ^= 0x01;
            runner.Check(
                rejects_without_mutation(corrupted_metadata, LoadResult::Corrupt),
                L"reject save-file metadata checksum mismatch");

            std::vector<std::uint8_t> corrupted_checksum = canonical;
            constexpr std::size_t kChecksumOffset = 32;
            corrupted_checksum[kChecksumOffset] ^= 0x01;
            runner.Check(
                rejects_without_mutation(corrupted_checksum, LoadResult::Corrupt),
                L"reject save-file checksum corruption");

            std::vector<std::uint8_t> corrupted_payload = canonical;
            corrupted_payload.back() ^= 0x01;
            runner.Check(
                rejects_without_mutation(corrupted_payload, LoadResult::Corrupt),
                L"reject save-file payload checksum mismatch");

            std::vector<std::uint8_t> trailing = canonical;
            trailing.push_back(0xA5);
            runner.Check(
                rejects_without_mutation(trailing, LoadResult::Corrupt),
                L"reject trailing save-file bytes without mutating destination");

            bool rejected_all_truncations = true;
            for (std::size_t size = 0; size < canonical.size(); ++size)
            {
                std::vector<std::uint8_t> truncated = canonical;
                truncated.resize(size);
                if (!rejects_without_mutation(truncated, LoadResult::Corrupt))
                {
                    rejected_all_truncations = false;
                    break;
                }
            }
            runner.Check(
                rejected_all_truncations,
                L"reject every truncated save-file envelope");
        }

        bool SerializePlayerState(const PlayerEntityState& state, std::vector<std::uint8_t>& bytes)
        {
            std::ostringstream stream(std::ios::out | std::ios::binary);
            StateWriter writer(stream);
            if (!state.Save(writer) || !stream.good())
            {
                return false;
            }
            bytes = ToBytes(stream.str());
            return true;
        }

        bool DeserializePlayerState(const std::vector<std::uint8_t>& bytes, PlayerEntityState& state)
        {
            std::istringstream stream(ToString(bytes), std::ios::in | std::ios::binary);
            StateReader reader(stream);
            return state.Load(reader) && stream.peek() == std::char_traits<char>::eof();
        }

        bool MakeEntityState(EntityManagerState& state)
        {
            EntityManager manager{};
            manager.Spawn<PlayerEntity>(1, 4, 5, 2, 3);
            return manager.CaptureState(state);
        }

        bool EncodeDemoStage2State(const EntityManagerState& entities, std::vector<std::uint8_t>& bytes)
        {
            apps::scenes::phases::AbstractActionPhaseState phase{};
            phase.ready_ui = { 3.0, 0.0, false };
            BgmTransportState bgm{};
            bgm.track_name = L"demo_stage_2_bgm";
            bgm.playback_status = BgmPlaybackStatus::Paused;
            bgm.voices = {
                { ApuVoice::Pulse1, 12'345, 255 },
                { ApuVoice::Noise, 12'360, 192 }
            };
            bgm.master_volume = 255;
            bgm.loop_start_seconds = 11.77;
            bgm.loop_end_seconds = 58.49;
            bgm.fade_target = 255;
            SeTransportState se{};
            se.master_volume = 255;
            se.continuous_instances = {
                {
                    L"rock_buster_charge",
                    SePlaybackStatus::Paused,
                    { { ApuVoice::Pulse2, 3'900, 255 } }
                }
            };

            const apps::rendering::bg::BGTileAnimatorState background_animation{};
            const apps::world::session::PlayerSessionState session{};
            std::ostringstream stream(std::ios::out | std::ios::binary);
            StateWriter writer(stream);
            if (!writer.WriteU32(kDemoStage2StateVersion) ||
                !writer.WriteU8(kAbstractActionPhaseType) ||
                !writer.WriteU32(phase.scroll.page_index) ||
                !background_animation.Save(writer) ||
                !phase.Save(writer) || !entities.Save(writer) ||
                !bgm.Save(writer) || !se.Save(writer) || !session.Save(writer) || !stream.good())
            {
                return false;
            }
            bytes = ToBytes(stream.str());
            return true;
        }

        bool IsValidDemoStage2Payload(const std::vector<std::uint8_t>& payload)
        {
            SaveData data{};
            data.sceneID = static_cast<std::int32_t>(SceneID::DemoStage2);
            data.scenePayload = payload;
            return apps::scenes::SceneManager::ValidateState(data);
        }

        std::uint64_t Checksum(const std::vector<std::uint8_t>& bytes) noexcept
        {
            constexpr std::uint64_t kOffsetBasis = 14695981039346656037ULL;
            constexpr std::uint64_t kPrime = 1099511628211ULL;
            std::uint64_t checksum = kOffsetBasis;
            for (const std::uint8_t byte : bytes)
            {
                checksum ^= byte;
                checksum *= kPrime;
            }
            return checksum;
        }

        void InjectPlayerServices(
            PlayerEntity& player,
            EmptyInput& input,
            EmptyTerrain& terrain,
            EmptyLadder& ladder,
            EmptyScrollRules& scroll_rules)
        {
            player.SetInput(&input);
            player.SetTerrainProbe(&terrain);
            player.SetLadderService(&ladder);
            player.SetScrollContext(&scroll_rules, 0);
            player.SetViewBounds({ -10'000.0, 10'000.0, -10'000.0, 10'000.0 });
        }

        void TestEnemyRestoreBoundaries(TestRunner& runner)
        {
            using namespace apps::world::entity::enemy;
            animation::EnemyDefinition definition;
            definition.animation.initial_state = "idle";
            animation::AnimationState idle;
            idle.id = "idle";
            idle.clip.frames.push_back({0, animation::AnimationFrame::kHoldFrames});
            definition.animation.states.push_back(idle);
            animation::AnimationStatePlayer animator(definition.animation);
            for (int i = 0; i < 100'000; ++i) animator.Tick({});
            EnemyEntity source(EnemyKind::Met, {0,0}, 1, 0, &definition, 2);
            auto state = source.CaptureState();
            state.anim_state_elapsed = animator.StateElapsed();
            std::ostringstream bytes;
            core::save::StateWriter writer(bytes);
            runner.Check(state.Save(writer), L"long enemy idle remains serializable");
            EnemyEntity restored(state, 1, &definition, 2);
            runner.Check(restored.IsAlive() && restored.CaptureState().anim_state_elapsed == 36'000,
                L"long enemy idle restores");
            state.anim_state_index = 123;
            EnemyEntity invalid_state(state, 1, &definition, 2);
            runner.Check(!invalid_state.IsAlive(), L"reject missing animation state");
            state.anim_state_index = 0;
            state.anim_frame_index = 123;
            EnemyEntity invalid_frame(state, 1, &definition, 2);
            runner.Check(!invalid_frame.IsAlive(), L"reject missing animation frame");
            EnemyEntity missing_definition(source.CaptureState(), 1, nullptr, 2);
            runner.Check(!missing_definition.IsAlive(), L"reject missing enemy definition");
        }

        void TestFreeScrollRooms(TestRunner& runner)
        {
            using namespace apps::systems::physics;
            using namespace apps::systems::scrolling::atomic;
            using namespace apps::world::stage;
            using namespace apps::resources::bg;
            RoomNode pages[9]{};
            std::vector<std::uint8_t> bytes(9 * 256, 0xff);
            for (int i = 0; i < 9; ++i)
            {
                pages[i] = {10 + i, i % 3 - 1, i / 3 - 1, 0};
                auto* h = bytes.data() + i * 256;
                h[0] = 0xa5;
                h[1] = static_cast<std::uint8_t>(10 + i);
                h[12] = 0;
                h[15] = 0x5a;
                const int adjacent[]{ i % 3 ? i - 1 : -1, i % 3 < 2 ? i + 1 : -1,
                    i >= 3 ? i - 3 : -1, i < 6 ? i + 3 : -1 };
                for (int j = 0; j < 4; ++j)
                {
                    h[8 + j] = adjacent[j] >= 0 ? 1 : 0;
                    if (h[8 + j]) h[2 + j] = static_cast<std::uint8_t>(10 + adjacent[j]);
                }
            }
            PageGridIndex grid(256, 240);
            grid.BuildLayout(pages);
            auto makeRules = [&]() {
                auto scraper = std::make_shared<AddressScraper>(std::vector<std::uint8_t>(bytes));
                return ScraperScrollRuleProvider(std::make_shared<MapPageCache>(scraper), &grid);
            };
            struct Map final : ITileMapProvider
            {
                mutable int sampled{-1};
                TileAttribute SampleTileAttributeOnPage(std::size_t page, int x, int) const override
                {
                    sampled = static_cast<int>(page);
                    if (x == 2) return TileAttribute::Ladder;
                    return page < 3 ? TileAttribute::Solid : TileAttribute::Empty;
                }
            } map;
            auto rules = makeRules();
            ScrollNeighborResolver neighbors(rules);
            TileQueryService terrain(map, rules, grid, 16);
            for (int i = 0; i < 9; ++i)
            {
                terrain.SetCurrentPage(i);
                for (int j = 0; j < 9; ++j)
                {
                    const int dx = pages[j].x - pages[i].x;
                    const int dy = pages[j].y - pages[i].y;
                    if (std::abs(dx) > 1 || std::abs(dy) > 1) continue;
                    map.sampled = -1;
                    (void)terrain.AttributeAt(pages[j].x * 256 + 128, pages[j].y * 240 + 120);
                    runner.Check(neighbors.ResolveFreeOffset(i, dx, dy) == j && map.sampled == j,
                        L"Free neighbors and terrain agree across every 2x2 seam");
                }
            }

            // A negative tile coordinate rounds down, including fractional positions.
            struct EdgeMap final : ITileMapProvider
            {
                TileAttribute SampleTileAttributeOnPage(std::size_t page, int x, int y) const override
                {
                    return (page == 1 && y == 13) || (page == 3 && x == 15)
                        ? TileAttribute::Solid : TileAttribute::Empty;
                }
            } edgesMap;
            TileQueryService negative(edgesMap, rules, grid, 16);
            Probes edgeProbe({8, 16});
            negative.SetCurrentPage(1);
            edgeProbe.topLine.middlePoint = {80, -15};
            const auto ceiling = negative.SweepVertical(edgeProbe, {0, -1.5});
            runner.Check(ceiling.hit && ceiling.maxDistanceY == -1, L"negative Y ceiling stops at -16");
            negative.SetCurrentPage(3);
            edgeProbe.frontLine.middlePoint = {-17, 80};
            const auto wall = negative.SweepHorizontal(edgeProbe, 1.5, true);
            runner.Check(wall.hit && wall.maxDistanceX == 1, L"negative X wall stops at -16");

            FreeScrollDriver driver(rules, neighbors, {16, 16, 15});
            for (int i = 0; i < 9; ++i)
            {
                std::size_t page = 4;
                Camera camera{};
                apps::foundation::math::Vec2 view{};
                const apps::foundation::math::Vec2 delta{pages[i].x * 2.0, pages[i].y * 2.0};
                for (int frame = 0; frame < 128; ++frame)
                {
                    const auto step = frame < 120 ? delta : apps::foundation::math::Vec2{delta.x, 0};
                    driver.Update(step, {128, 120}, {view.x + 128 + step.x, view.y + 120 + step.y},
                        page, view, camera);
                }
                runner.Check(page == static_cast<std::size_t>(i) && camera.x == 0 && camera.y == 0 &&
                    view.x == pages[i].x * 256 && view.y == pages[i].y * 240,
                    L"camera reaches exact page origin in all eight directions");
            }

            bytes[5 * 256 + 10] = 0;
            auto alternate = makeRules();
            runner.Check(ScrollNeighborResolver(alternate).ResolveFreeOffset(4, 1, -1) == 2,
                L"draw upper right via up then right");
            bytes[1 * 256 + 9] = 0;
            auto closed = makeRules();
            runner.Check(ScrollNeighborResolver(closed).ResolveFreeOffset(4, 1, -1) < 0,
                L"no diagonal through two closed paths");
            ScrollNeighborResolver edges(closed);
            FreeScrollDriver corner(closed, edges, {16, 16, 15});
            std::size_t start = 4;
            Camera cam{};
            apps::foundation::math::Vec2 origin{};
            corner.Update({2, -2}, {128, 120}, {130, 118}, start, origin, cam);
            runner.Check(origin.x == 2 && origin.y == 0, L"camera avoids missing corner");
            bytes[4 * 256 + 10] = 2;
            auto mixed = makeRules();
            TileQueryService seam(map, mixed, grid, 16);
            seam.SetCurrentPage(4);
            runner.Check(seam.AttributeAt(255, -1) == TileAttribute::Empty &&
                seam.AttributeAt(256, -1) == TileAttribute::Empty &&
                seam.AttributeAt(40, -1) == TileAttribute::Ladder,
                L"05 to 06 jump ignores upper Page walls but keeps ladder");
            Probes probes({8, 16});
            probes.frontLine.topPoint = {255, -4};
            probes.frontLine.middlePoint = {255, 8};
            probes.frontLine.bottomPoint2 = {255, 17};
            runner.Check(seam.SweepHorizontal(probes, 2, true).maxDistanceX == 2,
                L"airborne player crosses 05 to 06 without hitting an invisible wall");
            seam.SetCurrentPage(5);
            runner.Check(seam.AttributeAt(255, -1) == TileAttribute::Empty,
                L"06 to 05 jump ignores upper corner");
            bytes[4 * 256 + 3] = 12;
            auto misplaced = makeRules();
            runner.Check(ScrollNeighborResolver(misplaced).ResolveFreeOffset(4, 1, 0) < 0,
                L"Free destination must match the adjacent grid cell");
        }

        void TestClosedRoomEdges(TestRunner& runner)
        {
            using namespace apps::systems::physics;
            using namespace apps::systems::scrolling::atomic;
            using namespace apps::world::stage;
            // Lower left room 0 has a free right exit and a closed roof.
            // Even if the coordinates resolve to a room above, it must be empty.
            const RoomNode pages[]{ {0, 0, 0, 0}, {1, 1, 0, 0}, {2, 0, -1, 0},
                {3, 1, -1, 0}, {4, -1, 0, 0}, {5, 0, 1, 0}, {6, -1, -1, 0} };
            PageGridIndex grid(256, 240);
            grid.BuildLayout(pages);
            std::vector<std::uint8_t> bytes(std::size(pages) * 256, 0xff);
            for (std::size_t i = 0; i < std::size(pages); ++i)
            {
                auto* h = bytes.data() + i * 256;
                h[0] = 0xa5;
                h[1] = static_cast<std::uint8_t>(i);
                h[12] = 0;
                h[15] = 0x5a;
            }
            bytes[2] = 4; bytes[8] = 0;
            bytes[3] = 1; bytes[9] = 1;
            bytes[4] = 2; bytes[10] = 0;
            bytes[5] = 5; bytes[11] = 0;
            bytes[256 + 3] = 0; bytes[256 + 9] = 0;
            auto scraper = std::make_shared<apps::resources::bg::AddressScraper>(std::move(bytes));
            ScraperScrollRuleProvider rules(std::make_shared<apps::resources::bg::MapPageCache>(scraper), &grid);
            struct Map final : ITileMapProvider
            {
                TileAttribute SampleTileAttributeOnPage(std::size_t page, int, int) const override
                {
                    return page == 2 || page == 3 || page == 6 ? TileAttribute::Solid : TileAttribute::Water;
                }
            } map;
            TileQueryService terrain(map, rules, grid, 16);
            terrain.SetCurrentPage(0);
            runner.Check(terrain.AttributeAt(80, -1) == TileAttribute::Empty &&
                terrain.AttributeAt(260, -10) == TileAttribute::Empty &&
                terrain.AttributeAt(-1, -10) == TileAttribute::Empty, L"closed roof ignores upper and diagonal tiles");
            runner.Check(terrain.AttributeAt(-1, 40) == TileAttribute::Solid &&
                terrain.AttributeAt(10, 240) == TileAttribute::InstantDeath &&
                terrain.AttributeAt(256, 40) == TileAttribute::Water, L"closed sides and pit respect directed edges");
            terrain.SetCurrentPage(1);
            runner.Check(terrain.AttributeAt(512, 40) == TileAttribute::Solid, L"right boundary is solid");

            apps::systems::view::ViewState view{};
            view.viewWorldX = 64;
            const auto above = PlayerScrollStep::Evaluate(view, {252, -8}, {260, -8}, 16);
            runner.Check(!above.visible && !above.Allows(PageScroll::Dir::Right) &&
                !above.Allows(PageScroll::Dir::Down) && !PlayerScrollStep::Inside(view, {260, -8}),
                L"partial jump cannot trigger page or event exits");
            runner.Check(above.FreeDelta({8, -2}).x == 8 && above.FreeDelta({8, -2}).y == 0 &&
                PlayerScrollStep::Evaluate(view, {252, 1}, {260, -1}, 16).FreeDelta({8, -2}).x == 8 &&
                PlayerScrollStep::Evaluate(view, {260, -1}, {262, 1}, 16).FreeDelta({2, 2}).x == 2,
                L"free horizontal tracking continues through a partial jump");
            view.viewWorldY = 480;
            runner.Check(PlayerScrollStep::Evaluate(view, {252, 465}, {260, 464}, 16).FreeDelta({8, -1}).x == 0 &&
                PlayerScrollStep::Evaluate(view, {260, 464}, {262, 465}, 16).FreeDelta({2, 1}).x == 2,
                L"freeze only while the entire sprite is above the view");
            view.viewWorldY = 0;
            const auto bottom = PlayerScrollStep::Evaluate(view, {100, 233}, {102, 241}, 16);
            runner.Check(bottom.Allows(PageScroll::Dir::Down) && !bottom.Allows(PageScroll::Dir::Right),
                L"fast bottom crossing permits only downward exit");
        }

        void TestLayerTransitions(TestRunner& runner)
        {
            using namespace apps::systems::physics;
            using namespace apps::systems::scrolling::atomic;
            using namespace apps::world::stage;
            using namespace apps::resources::bg;
            using apps::scenes::phases::LayerTransition;
            using apps::scenes::phases::LayerFadeTiming;
            LayerFadeTiming timing;
            runner.Check(timing.Load("assets/data/stages/DemoStage2.json"), L"load layer transition timing");
            const LayerFadeTiming defaults{};
            runner.Check(defaults.FadeInStart() == 40 && defaults.Duration() == 64, L"default 24 + 16 + 24 fade");

            const RoomNode pages[]{ {0x13, 8, -1, 0}, {0x14, 7, -1, 1}, {0x1b, 0, -1, 1}, {0, 0, 0, 0} };
            PageGridIndex grid(256, 240);
            grid.BuildLayout(pages);
            std::vector<std::uint8_t> bytes(4 * 256, 0xff);
            for (int i = 0; i < 4; ++i)
            {
                auto* h = bytes.data() + i * 256;
                h[0] = 0xa5;
                h[1] = static_cast<std::uint8_t>(pages[i].room_id);
                h[12] = static_cast<std::uint8_t>(pages[i].z);
                h[15] = 0x5a;
            }
            bytes[2] = 0x14; bytes[8] = 5;
            bytes[256 + 3] = 0x13; bytes[256 + 9] = 0;
            bytes[512 + 5] = 0; bytes[512 + 11] = 5;
            bytes[768 + 4] = 0x1b; bytes[768 + 10] = 0;
            auto scraper = std::make_shared<AddressScraper>(std::move(bytes));
            ScraperScrollRuleProvider rules(std::make_shared<MapPageCache>(scraper), &grid);
            const auto left = LayerTransition::Detect(rules, grid, 0, {11, 87}, {-1, 0}, 256, 240);
            const auto drop = LayerTransition::Detect(rules, grid, 2, {48, 232}, {0, 9}, 256, 240);
            runner.Check(left && left->destination == 1 && left->Arrival(256).x == 240 &&
                left->Arrival(256).y == 87, L"13 left to 14 preserves room Y");
            runner.Check(drop && drop->destination == 3 && drop->Arrival(256).x == 128 &&
                drop->Arrival(256).y == 0, L"1B pit to 00 top center");
            runner.Check(!LayerTransition::Detect(rules, grid, 1, {248, 80}, {1, 0}, 256, 240) &&
                !LayerTransition::Detect(rules, grid, 3, {128, 0}, {0, -1}, 256, 240) &&
                !LayerTransition::Detect(rules, grid, 2, {48, 228}, {0, 9}, 256, 240) &&
                !LayerTransition::Detect(rules, grid, 0, {11, 87}, {1, 0}, 256, 240),
                L"reject reverse, early and inward movement");
            if (!left || !drop) return;
            struct EntryMap final : ITileMapProvider
            {
                bool blocked = false;
                TileAttribute SampleTileAttributeOnPage(std::size_t page, int x, int y) const override
                {
                    if (blocked || (page == 1 && y >= 5) || (page == 3 && x == 8 && y == 0))
                        return TileAttribute::Solid;
                    return TileAttribute::Empty;
                }
            } entryMap;
            struct EmptyArrivalMap final : ITileMapProvider
            {
                TileAttribute SampleTileAttributeOnPage(std::size_t, int, int) const override { return TileAttribute::Empty; }
            };
            const auto unchanged = left->FindArrival(EmptyArrivalMap{}, 256, 240, {});
            runner.Check(unchanged && unchanged->x == 240 && unchanged->y == 87,
                L"clear arrival keeps original height");
            const auto raised = left->FindArrival(entryMap, 256, 240, {});
            runner.Check(raised && raised->x == 240 && raised->y == 71, L"lift entry to raised floor");
            const auto shifted = drop->FindArrival(entryMap, 256, 240, {});
            runner.Check(shifted && shifted->x == 120 && shifted->y == 0, L"avoid obstructed drop entry");
            entryMap.blocked = true;
            runner.Check(!left->FindArrival(entryMap, 256, 240, {}) &&
                !drop->FindArrival(entryMap, 256, 240, {}), L"reject fully blocked entry");

            struct Map final : ITileMapProvider
            {
                TileAttribute SampleTileAttributeOnPage(std::size_t page, int, int ty) const override
                {
                    return page == 3 && ty >= 4 ? TileAttribute::Solid : TileAttribute::Empty;
                }
            } map;
            TileQueryService terrain(map, rules, grid, 16);
            EmptyInput input{};
            PlayerEntity player(1, 4, 5, 2, 3);
            auto state = player.CaptureState();
            state.hp = 7;
            state.attack.charging = true;
            state.attack.charge_frames = 25;
            state.charge = { apps::world::entity::avatar::ChargePhase::Level1, 25, 5 };
            runner.Check(player.RestoreState(state), L"prepare charged layer crossing");
            player.SetInput(&input);
            player.SetTerrainProbe(&terrain);
            terrain.SetCurrentPage(1);
            player.vel = {-2, 3};
            player.EnterLayer({2032, -153}, left->direction);
            runner.Check(player.vel.x == 0 && player.vel.y == 0 &&
                player.CaptureState().facing == AvatarDirection::Left, L"horizontal entry clears momentum");
            terrain.SetCurrentPage(3);
            player.EnterLayer(drop->Arrival(256), drop->direction);
            player.TickLayerDrop();
            runner.Check(player.pos.y > 0 && player.pos.x == 128, L"drop starts during fade-in");
            for (int i = 1; i < defaults.fade_in_frames; ++i) player.TickLayerDrop();
            const auto landed = player.CaptureState();
            runner.Check(landed.on_ground && player.pos.y < 64 && landed.hp == 7 &&
                landed.attack.charging && landed.attack.charge_frames == 25 && landed.IsValid(),
                L"entry hits floor and retains HP and charge");
        }

        void TestRoomLayers(TestRunner& runner)
        {
            using namespace apps::systems::physics;
            using namespace apps::systems::scrolling::atomic;
            using namespace apps::world::stage;
            using namespace apps::resources::bg;
            StageDefinitionData data;
            std::string error;
            const bool parsed = StageDefinitionLoader::LoadFromJson(R"({"nodes":[
                {"roomId":12,"x":0,"y":-1,"z":0},
                {"roomId":34,"x":0,"y":-1,"z":1},
                {"roomId":56,"x":1,"y":-1,"z":1}]})", data, error);
            runner.Check(parsed && data.nodes.size() == 3, L"load overlapping XY on different layers");
            if (!parsed || data.nodes.size() != 3) return;
            PageGridIndex grid(256, 240);
            grid.BuildLayout(data.nodes);
            runner.Check(grid.ResolvePageIndexFromWorldPos({12, -1}, 0) == 0 &&
                grid.ResolvePageIndexFromWorldPos({12, -1}, 1) == 1 &&
                !grid.ResolvePageIndexFromWorldPos({256, -240}, 0) &&
                grid.ResolvePageIndexFromWorldPos({256, -240}, 1) == 2 &&
                !grid.ResolvePageIndexFromWorldPos({12, -1}, 99), L"resolve XY only within reference layer");

            std::vector<std::uint8_t> bytes(3 * 256, 0xff);
            for (std::size_t i = 0; i < data.nodes.size(); ++i)
            {
                auto* header = bytes.data() + 256 * i;
                header[0] = 0xa5;
                header[1] = static_cast<std::uint8_t>(data.nodes[i].room_id);
                header[12] = static_cast<std::uint8_t>(data.nodes[i].z);
                header[15] = 0x5a;
            }
            bytes[3] = 56; bytes[9] = 5; // EventDriven to another Z
            bytes[2] = 56; bytes[8] = 1; // Invalid free scroll across Z
            bytes[256 + 3] = 56; bytes[256 + 9] = 1;
            bytes[512 + 2] = 12; bytes[512 + 8] = 0;
            auto scraper = std::make_shared<AddressScraper>(std::move(bytes));
            ScraperScrollRuleProvider rules(std::make_shared<MapPageCache>(scraper), &grid);
            runner.Check(rules.RightType(0) == ScrollKind::EventDriven && rules.RightRoom(0) == 2 &&
                rules.LeftType(2) == ScrollKind::None && rules.LeftType(0) == ScrollKind::None &&
                rules.RightType(1) == ScrollKind::Free, L"only explicit events cross layers");
            const auto origin = rules.PageOriginPx(2, 256, 240);
            runner.Check(origin.x == 256 && origin.y == -240, L"camera uses authored coordinates");
            struct Map final : ITileMapProvider
            {
                TileAttribute SampleTileAttributeOnPage(std::size_t page, int, int) const override
                {
                    return page == 0 ? TileAttribute::Empty : TileAttribute::Solid;
                }
            } map;
            TileQueryService terrain(map, rules, grid, 16);
            terrain.SetCurrentPage(0);
            runner.Check(terrain.AttributeAt(16, -100) == TileAttribute::Empty, L"lower layer terrain");
            terrain.SetCurrentPage(1);
            runner.Check(terrain.AttributeAt(16, -100) == TileAttribute::Solid, L"upper layer terrain");
            runner.Check(!StageDefinitionLoader::LoadFromJson(R"({"nodes":[
                {"roomId":1,"x":0,"y":0,"z":0},{"roomId":2,"x":0,"y":0,"z":0}]})", data, error),
                L"reject duplicate XYZ");

            BGRoomBank scrollTest;
            scrollTest.Load(L"assets/BGs/stages/demo3/8way scrolling test.bin");
            runner.Check(StageDefinitionLoader::LoadFromFile(
                L"assets/BGs/stages/demo3/8way scrolling test.def", data, error) &&
                StageDefinitionLoader::BindRooms(scrollTest, data, error) &&
                data.nodes.size() == 4 && data.start && data.start->room_id == 0,
                L"bind 8way scrolling test rooms and start");

            BGRoomBank bank;
            bank.Load(L"assets/BGs/stages/demo2/SAMPLESTAGE2.bin");
            const bool loaded = StageDefinitionLoader::LoadFromFile(
                L"assets/BGs/stages/demo2/SAMPLESTAGE2.def", data, error);
            runner.Check(loaded && !data.nodes.empty(), L"load Demo Stage 2 layout");
            if (!loaded || data.nodes.empty()) return;
            std::reverse(data.nodes.begin(), data.nodes.end());
            const bool bound = StageDefinitionLoader::BindRooms(bank, data, error);
            runner.Check(bound, L"match shuffled room IDs to binary pages");
            if (!bound) return;
            grid.BuildLayout(data.nodes);
            for (std::size_t i = 0; i < bank.PageCount(); ++i)
            {
                const auto& header = bank.GetByIndex(i).hdr;
                const int page = static_cast<int>(i);
                const auto center = grid.ToWorldPosOnPage(page, {128, 120});
                runner.Check(data.nodes[i].room_id == header.roomId && grid.PageZ(page) == header.z &&
                    center && grid.ResolvePageIndexFromWorldPos(*center, page) == page,
                    L"Demo Stage 2 page round-trip");
            }
            data.nodes.front().z ^= 1;
            runner.Check(!StageDefinitionLoader::BindRooms(bank, data, error), L"reject mismatched Z");

        }

        void TestBusterPiercing(TestRunner& runner)
        {
            using namespace apps::world::entity;
            using namespace enemy;
            using common::ProjectileVisual;
            using apps::systems::physics::ICollider;
            apps::systems::physics::CollisionSystem collisions;
            TestAssets assets;
            const avatar::states::AttackTuning tuning{};
            animation::EnemyDefinition def;
            if (!animation::EnemyDefinitionLoader::LoadFromJson(R"({
                "id":"target","name":"target","enemy_type":"minion","initial_state":"idle",
                "abilities":{"move_speed_px_per_sec":0,"contact_power":1},
                "states":[{"id":"idle","frames":[{"tile":0,"wait":"hold"}]}]})", def))
            {
                runner.Check(false, L"load piercing target");
                return;
            }
            const auto target = [&](int hp) {
                def.abilities.hp = hp;
                return EnemyEntity(EnemyKind::Met, {}, 1, 0, &def);
            };
            const auto shot = [&](ProjectileVisual visual) {
                common::SpawnProjectileCommand cmd;
                cmd.appearance = common::ProjectileAppearance::PlayerBuster;
                cmd.visual = visual;
                cmd.power = visual == ProjectileVisual::Normal ? tuning.normalPower :
                    visual == ProjectileVisual::ChargeLevel1 ? tuning.chargeLevel1Power : tuning.chargeLevel2Power;
                return effects::ProjectileEntity(cmd, assets);
            };
            apps::systems::combat::DamageTable resistance;
            const auto buster = apps::systems::physics::WeaponId::Buster;
            resistance.SetPercent(buster, 90);
            const auto partialPower = shot(ProjectileVisual::ChargeLevel1).AttackPowerTenths();
            const int resisted = resistance.DamageMilliHP(buster, partialPower);
            runner.Check(resisted == 990 && resistance.WholeDamage(resisted) == 1,
                L"resistance preserves fractional power before minimum HP damage");
            for (bool reverse : { false, true })
            {
                const auto hit = [&](ICollider& bullet, ICollider& victim) {
                    ICollider* pair[]{ &bullet, &victim };
                    if (reverse) std::swap(pair[0], pair[1]);
                    collisions.ResolveEntities(pair);
                };
                auto enemy = target(2);
                auto partial = shot(ProjectileVisual::ChargeLevel1);
                hit(partial, enemy);
                runner.Check(!partial.IsAlive() && enemy.CurrentHP() == 1, L"partial charge removes one HP");
                auto next = shot(ProjectileVisual::ChargeLevel1);
                hit(next, enemy);
                runner.Check(next.IsAlive() && enemy.IsDead(), L"partial charge pierces at one remaining HP");
                auto normal = shot(ProjectileVisual::Normal);
                auto weak = target(1);
                hit(normal, weak);
                runner.Check(!normal.IsAlive() && weak.IsDead(), L"normal shot stops on kill");

                auto full = shot(ProjectileVisual::ChargeLevel2);
                auto first = target(1);
                auto second = target(2);
                auto third = target(3);
                ICollider* chain[]{ &first, &full, &second, &third };
                collisions.ResolveEntities(chain);
                runner.Check(first.IsDead() && second.IsDead() && third.IsDead() && !full.IsAlive(),
                    L"full charge retains power and stops at equal HP");

                auto immune = target(0);
                auto stopped = shot(ProjectileVisual::ChargeLevel2);
                hit(stopped, immune);
                runner.Check(!stopped.IsAlive() && !immune.IsDead(), L"immune enemy stops charge");
                hazards::BreakableBlockEntity block({}, 1, 0, 1, {8, 8});
                auto breaker = shot(ProjectileVisual::ChargeLevel2);
                hit(breaker, block);
                runner.Check(block.IsDead() && !breaker.IsAlive(), L"broken block consumes charge");
                def.animation.states.front().deflects_attacks = true;
                auto shield = target(1);
                auto bounced = shot(ProjectileVisual::ChargeLevel2);
                hit(bounced, shield);
                runner.Check(bounced.IsAlive() && !bounced.IsCollidable() && shield.CurrentHP() == 1,
                    L"shield deflects charge before penetration");
                def.animation.states.front().deflects_attacks = false;
            }
        }

        void TestFlyBoy(TestRunner& runner)
        {
            using namespace apps::world::entity::enemy;
            class Floor final : public EmptyTerrain
            {
            public:
                bool ceiling = false;
                bool wall = false;
                using EmptyTerrain::AttributeAt;
                TileAttribute AttributeAt(double x, double y) const override
                {
                    if (wall && x >= 96) return TileAttribute::Solid;
                    return (y >= 192 || (ceiling && y >= 112 && y < 128)) ? TileAttribute::Solid : TileAttribute::None;
                }
            } floorProbe;
            animation::EnemyDefinition def;
            const bool loaded = animation::EnemyDefinitionLoader::LoadFromFile(
                L"assets/data/enemies/FLYBOY.json", def);
            runner.Check(loaded, L"load FlyBoy");
            if (!loaded) return;
            // Exercise the measured timing independently of gameplay tuning.
            for (auto& state : def.animation.states)
            {
                if (state.transitions.empty()) continue;
                if (state.id == "land") state.transitions.front().param_frames = 45;
                if (state.id == "float") state.transitions.front().param_frames = 70;
            }
            EnemyEntity fly(EnemyKind::FlyBoy, {68, -19}, 1, 0, &def, 2);
            fly.SetTerrainProbe(&floorProbe);
            fly.SetPlayerPosition({98, 160});
            const auto tick = [&] { fly.Update(nullptr, 1.0 / 60.0); };
            tick();
            runner.Check(fly.pos.y == -19 + 163.0 / 256, L"FlyBoy initial drop");
            for (int i = 0; i < 60 && fly.vel.y != 0; ++i) tick();
            runner.Check(fly.pos.y == 169 && fly.ConsumeLandingSound() && !fly.ConsumeLandingSound(),
                L"FlyBoy lands once");
            for (int i = 0; i < 44 + 70; ++i) tick();
            runner.Check(fly.pos.y == 169 - 70 * 229.0 / 256 && !fly.ConsumeLandingSound(),
                L"FlyBoy rises after waiting");
            tick();
            fly.SetPlayerPosition({32, 160});
            for (int i = 1; i < 32; ++i) tick();
            runner.Check(fly.pos.x == 98 && fly.vel.x == 30.0 / 32, L"FlyBoy locks launch target");
            for (int i = 0; i < 20 && fly.vel.y != 0; ++i) tick();
            runner.Check(fly.pos.y == 169 && fly.vel.x == 0 && fly.ConsumeLandingSound(),
                L"FlyBoy lands again");

            floorProbe.ceiling = true;
            for (int i = 0; i < 44 + 70; ++i) tick();
            runner.Check(fly.pos.y == 144 && fly.vel.y == 0 && !fly.ConsumeLandingSound(),
                L"FlyBoy holds at ceiling without landing");
            tick();
            runner.Check(fly.pos.y == 144 && fly.vel.y > 0 && fly.vel.x < 0,
                L"FlyBoy starts dive under ceiling without penetrating");
            for (int i = 0; i < 30 && fly.vel.y != 0; ++i) tick();
            runner.Check(fly.pos.y == 169 && fly.ConsumeLandingSound(),
                L"FlyBoy lands after ceiling contact");

            floorProbe.ceiling = false;
            floorProbe.wall = true;
            fly.pos.x = 85;
            fly.SetPlayerPosition({213, 160});
            for (int i = 0; i < 45 + 70; ++i) tick();
            runner.Check(fly.pos.x == 86 && fly.vel.y < 0 && !fly.ConsumeLandingSound(),
                L"FlyBoy resolves a wall before probing the ceiling on dive entry");
            for (int i = 0; i < 50 && fly.vel.y != 0; ++i) tick();
            runner.Check(fly.pos.x == 86 && fly.pos.y == 169 && fly.ConsumeLandingSound(),
                L"FlyBoy lands beside a wall");
        }

        void TestEnemyShotSequence(TestRunner& runner)
        {
            using namespace apps::world::entity;
            using namespace enemy;
            // Keep tuning in the game JSON independent of this regression fixture.
            animation::EnemyDefinition def;
            const bool loaded = animation::EnemyDefinitionLoader::LoadFromJson(R"({
                "id":"test","name":"test","enemy_type":"minion","initial_state":"idle",
                "abilities":{"move_speed_px_per_sec":0,"contact_power":4,"contact_while_deflecting":true},
                "states":[
                    {"id":"idle","deflects_attacks":true,"frames":[{"tile":0,"wait":"hold"}],"transitions":[
                        {"when":"player_near","x":72,"y":160,"to":"guard","projectile_spawns":[
                            {"motion":"ballistic","appearance":"enemy_projectile_n1","power":3,
                             "hit_half_size":{"x":1.5,"y":1.5}}
                        ]}]},
                    {"id":"guard","frames":[{"tile":1,"wait":"hold"}],
                     "transitions":[{"when":"timer","frames":2,"to":"burst"}]},
                    {"id":"burst","track_player_facing":false,"frames":[{"tile":2,"wait":"hold"}],
                     "burst":{"count":5,"interval_frames":6,"speed_px_per_frame":4,"play_fire_sound":false},
                     "transitions":[{"when":"timer","after_burst_frames":12,"to":"idle"}]}
                ]})", def);
            runner.Check(loaded, L"load targeted shell and burst");
            if (!loaded) return;
            constexpr double dt = 1.0 / 60.0;
            TestAssets assets;
            apps::systems::view::ViewState view{};
            for (int dy : { -64, 0, 64 })
            {
                EnemyEntity shooter(EnemyKind::Tatebo, {128, 96}, 1, 0, &def, 2);
                runner.Check(shooter.DeflectsAttacks() && shooter.AttackPower() == 4, L"contact stays active behind shield");
                shooter.SetPlayerPosition({56, 96.0 + dy});
                shooter.Update(nullptr, dt);
                auto shots = shooter.ConsumePendingProjectileSpawns();
                runner.Check(shots.size() == 1, L"launch at horizontal range limit");
                if (shots.empty()) continue;
                runner.Check(shots.front().playFireSound && shots.front().hitHalfSize.x == 1.5 &&
                    shots.front().hitHalfSize.y == 1.5, L"shell overrides collision size and keeps firing sound");
                effects::ProjectileEntity shell(shots.front(), assets);
                const int ticks = dy == 0 ? 48 : 64;
                for (int i = 0; i < ticks; ++i) shell.Update(&view, dt);
                runner.Check(shell.IsAlive() && std::abs(shell.pos.x - 56) < 1e-6 &&
                    std::abs(shell.pos.y - (96 + dy)) < 1e-6 && shell.vel.y > 0,
                    L"arc crosses launch-time target while descending");
                for (int i = 1; i <= 38; ++i)
                {
                    if (i == 3) shooter.SetPlayerPosition({200, 96});
                    shooter.Update(nullptr, dt);
                    shots = shooter.ConsumePendingProjectileSpawns();
                    const bool fire = i >= 2 && i <= 26 && (i - 2) % 6 == 0;
                    runner.Check(shots.size() == (fire ? 1u : 0u) &&
                        (!fire || (shots.front().velocity.x == -240 && shots.front().velocity.y == 0 &&
                            !shots.front().playFireSound && shots.front().hitHalfSize.x == 2.0 &&
                            shots.front().hitHalfSize.y == 2.0)),
                        L"fixed facing and six-frame spacing through burst");
                }
                runner.Check(shooter.CaptureState().anim_state_index == 0, L"recover after final shot");
            }
        }

        void TestProjectileAppearanceRestoration(TestRunner& runner)
        {
            using namespace apps::world::entity;
            using common::ProjectileAppearance;
            using common::ProjectileVisual;
            using apps::systems::physics::CollisionLayer;
            TestAssets assets;
            struct ReloadedAssets : TestAssets
            {
                SpriteManagerId PlayerAttackSprite() const noexcept override { return 104; }
                SpriteManagerId EnemyProjectileSprite() const noexcept override { return 110; }
                SpriteManagerId EnemyShellSprite() const noexcept override { return 111; }
            } reloaded;
            struct MissingAssets : TestAssets
            {
                SpriteManagerId EnemyProjectileSprite() const noexcept override { return static_cast<SpriteManagerId>(-1); }
                SpriteManagerId EnemyShellSprite() const noexcept override { return static_cast<SpriteManagerId>(-1); }
            } missing;
            EntityStateFactory factory(reloaded);
            for (auto appearance : { ProjectileAppearance::PlayerBuster, ProjectileAppearance::EnemyEnergy, ProjectileAppearance::EnemyShell })
            for (auto visual : { ProjectileVisual::Normal, ProjectileVisual::ChargeLevel1, ProjectileVisual::ChargeLevel2 })
            for (bool deflected : { false, true })
            {
                if (appearance != ProjectileAppearance::PlayerBuster && visual != ProjectileVisual::Normal) continue;
                common::SpawnProjectileCommand cmd;
                cmd.appearance = appearance;
                cmd.gravity = appearance == ProjectileAppearance::EnemyShell ? 450.0 : 0.0;
                cmd.visual = visual;
                if (visual == ProjectileVisual::ChargeLevel1) cmd.power = 2;
                cmd.baseTexture = appearance == ProjectileAppearance::PlayerBuster ? 32 : 0;
                cmd.collisionLayer = appearance == ProjectileAppearance::PlayerBuster
                    ? CollisionLayer::ProjectilePlayer : CollisionLayer::ProjectileEnemy;
                effects::ProjectileEntity source(cmd, assets);
                auto state = source.CaptureState();
                state.deflected = deflected;
                state.elapsed_ticks = 17;
                state.age_seconds = 0.25;
                runner.Check(source.RestoreState(state), L"prepare projectile presentation state");
                std::ostringstream bytes(std::ios::out | std::ios::binary);
                core::save::StateWriter writer(bytes);
                runner.Check(source.SaveState(writer), L"save projectile appearance");
                EntityStateRecord record;
                record.type = EntityTypeId::Projectile;
                record.instance_id = 1;
                record.component_version = effects::ProjectileEntity::kStateVersion;
                const auto payload = bytes.str();
                record.payload.assign(payload.begin(), payload.end());
                for (std::size_t size = 0; size < record.payload.size(); ++size)
                {
                    EntityStateRecord truncated = record;
                    truncated.payload.resize(size);
                    runner.Check(!EntityStateFactory::ValidateRecord(truncated) && !factory.Create(truncated),
                        L"truncated projectile record rejected");
                }
                EntityStateRecord unknown = record;
                // Four F64 kinematic values and one draw-layer byte precede the U16 appearance.
                unknown.payload[33] = 0xff;
                unknown.payload[34] = 0xff;
                runner.Check(!EntityStateFactory::ValidateRecord(unknown) && !factory.Create(unknown),
                    L"unknown serialized appearance rejected");
                if (visual == ProjectileVisual::ChargeLevel1)
                {
                    auto old = record;
                    old.component_version = 6;
                    auto migrated = factory.Create(old);
                    auto* shot = dynamic_cast<effects::ProjectileEntity*>(migrated.get());
                    runner.Check(shot && shot->AttackPowerTenths() == 11,
                        L"restore pre-piercing Level 1 shots at 1.1 power");
                }
                auto restored = factory.Create(record);
                auto* projectile = dynamic_cast<effects::ProjectileEntity*>(restored.get());
                runner.Check(projectile && projectile->SpriteId() == reloaded.ProjectileSprite(appearance) &&
                    projectile->SpriteId() != source.SpriteId(), L"restore logical appearance with newly allocated sprite IDs");
                if (projectile)
                {
                    std::ostringstream after(std::ios::out | std::ios::binary);
                    core::save::StateWriter after_writer(after);
                    runner.Check(projectile->SaveState(after_writer) && after.str() == payload,
                        L"projectile tiles animation direction and deflection round-trip");
                    // Collision ownership is deliberately independent of appearance.
                    auto changed = projectile->CaptureState();
                    changed.collision_layer = CollisionLayer::ProjectileEnemy;
                    runner.Check(projectile->RestoreState(changed) &&
                        projectile->SpriteId() == reloaded.ProjectileSprite(appearance),
                        L"collision ownership cannot change projectile appearance");
                    changed.appearance = static_cast<ProjectileAppearance>(65535);
                    runner.Check(!projectile->RestoreState(changed) &&
                        projectile->SpriteId() == reloaded.ProjectileSprite(appearance),
                        L"unknown appearance rejected without replacing live sprite");
                }
                auto legacy = record;
                legacy.component_version = 5;
                legacy.payload.resize(legacy.payload.size() - sizeof(double));
                runner.Check(bool(factory.Create(legacy)) == (appearance != ProjectileAppearance::EnemyShell),
                    L"v5 records restore only pre-gravity appearances");
                if (appearance != ProjectileAppearance::PlayerBuster)
                    runner.Check(!EntityStateFactory(missing).Create(record), L"missing projectile asset rejects restore");
                record.component_version = 4;
                runner.Check(!EntityStateFactory::ValidateRecord(record) && !factory.Create(record),
                    L"legacy projectile records rejected explicitly");
            }
            common::SpawnProjectileCommand invalid;
            effects::ProjectileEntity invalid_spawn(invalid, assets);
            runner.Check(!invalid_spawn.IsAlive(), L"unregistered spawn appearance never falls back");
        }

        void TestRestoredChargeInputReconciliation(TestRunner& runner)
        {
            PlayerEntity source(1, 4, 5, 2, 3);
            PlayerEntityState charged_state = source.CaptureState();
            charged_state.attack.charging = true;
            charged_state.attack.charge_frames = 25;
            charged_state.charge = {
                apps::world::entity::avatar::ChargePhase::Level1,
                25,
                5
            };
            runner.Check(charged_state.IsValid(), L"prepare restored charge input state");

            EmptyInput released_input{};
            EmptyTerrain released_terrain{};
            EmptyLadder released_ladder{};
            EmptyScrollRules released_scroll{};
            PlayerEntity released_player(1, 4, 5, 2, 3);
            const bool released_ready = released_player.RestoreState(charged_state);
            InjectPlayerServices(
                released_player,
                released_input,
                released_terrain,
                released_ladder,
                released_scroll);
            released_player.Update(nullptr, 1.0 / 60.0);
            const auto released_output = released_player.TakeFrameOutput();
            const auto released_state = released_player.CaptureState();
            runner.Check(
                released_ready && !released_state.attack.charging &&
                released_state.attack.charge_frames == 0 &&
                released_state.charge.phase ==
                    apps::world::entity::avatar::ChargePhase::Idle &&
                released_output.projectile.has_value() &&
                released_output.projectile->visual ==
                    apps::world::entity::common::ProjectileVisual::ChargeLevel1,
                L"release restored charged shot when B is released");

            EmptyInput held_input{};
            held_input.SetKey(JPBTN::B, true, true);
            EmptyTerrain held_terrain{};
            EmptyLadder held_ladder{};
            EmptyScrollRules held_scroll{};
            PlayerEntity held_player(1, 4, 5, 2, 3);
            const bool held_ready = held_player.RestoreState(charged_state);
            InjectPlayerServices(
                held_player,
                held_input,
                held_terrain,
                held_ladder,
                held_scroll);
            held_player.Update(nullptr, 1.0 / 60.0);
            const auto held_state = held_player.CaptureState();
            runner.Check(
                held_ready && held_state.attack.charging &&
                held_state.attack.charge_frames == 26 &&
                held_state.charge.phase ==
                    apps::world::entity::avatar::ChargePhase::Level1,
                L"continue restored charge without resetting on held B edge");

            // Page scroll skips player updates, including the B release edge.
            (void)held_player.TakeFrameOutput();
            held_input.SetKey(JPBTN::B, false, true);
            held_input = EmptyInput{};
            runner.Check(!held_input.IsPressed(JPBTN::B) && !held_input.JustReleased(JPBTN::B),
                L"page scroll has already consumed the release edge");
            held_player.Update(nullptr, 1.0 / 60.0);
            const auto after_scroll = held_player.TakeFrameOutput();
            const auto cleared = held_player.CaptureState();
            runner.Check(!cleared.attack.charging && cleared.attack.charge_frames == 0 &&
                cleared.charge.phase == apps::world::entity::avatar::ChargePhase::Idle &&
                after_scroll.projectile && after_scroll.projectile->visual ==
                    apps::world::entity::common::ProjectileVisual::ChargeLevel1,
                L"release held charge on first update after page scroll");
            held_player.Update(nullptr, 1.0 / 60.0);
            runner.Check(!held_player.TakeFrameOutput().projectile,
                L"missed release fires only once");
        }

        bool IsVoiceOwner(
            const ApuVoiceArbiter& arbiter,
            ApuVoice voice,
            std::wstring_view expected_owner)
        {
            const auto* owner = arbiter.GetOwner(voice);
            return owner != nullptr && owner->name == expected_owner;
        }

        void TestBgmRecoveryAtNextNote(TestRunner& runner)
        {
            namespace nes = apps::systems::audio::nes;
            using apps::systems::audio::ToIndex;
            nes::Song song{};
            song.slots = 1;
            song.slotFrames = {136};
            song.loop = 0;
            song.instruments.try_emplace("Test");
            auto& pulse1 = song.channels[ToIndex(ApuVoice::Pulse1)];
            pulse1.instances.emplace(0, "background");
            pulse1.patterns["background"] = {
                {{"Time", "0"}, {"Value", "C4"}, {"Instrument", "Test"}, {"Duration", "136"},
                    {"Volume", "9"}, {"DutyCycle", "2"}}
            };
            auto& pulse2 = song.channels[ToIndex(ApuVoice::Pulse2)];
            pulse2.instances.emplace(0, "interrupted");
            pulse2.patterns["interrupted"] = {
                {{"Time", "0"}, {"Value", "E4"}, {"Instrument", "Test"}, {"Duration", "116"},
                    {"Volume", "12"}, {"DutyCycle", "2"}},
                {{"Time", "116"}, {"Value", "G4"}, {"Instrument", "Test"}, {"Duration", "12"}},
                {{"Time", "124"}, {"Volume", "5"}},
                {{"Time", "128"}, {"Value", "A4"}, {"Instrument", "Test"}, {"Duration", "8"}}
            };

            nes::ApuMix actual(song);
            nes::ApuMix expected(song);
            nes::ApuMix uninterrupted(song);
            std::array<bool, apps::systems::audio::kApuVoiceCount> owned{}, muted{};
            const auto claim = nes::sampleAt(112);
            const auto release = nes::sampleAt(120);
            const auto next_note = nes::sampleAt(128);
            constexpr auto pulse2_index = ToIndex(ApuVoice::Pulse2);
            bool matched = true;
            bool mute_was_audible = false;
            for (std::int64_t sample = 0; sample < nes::sampleAt(136); ++sample)
            {
                owned[pulse2_index] = sample >= claim && sample < release;
                muted[pulse2_index] = sample >= claim && sample < next_note;
                const auto actual_pcm = actual.nextSample({}, owned);
                const auto expected_pcm = expected.nextSample(muted);
                const auto uninterrupted_pcm = uninterrupted.nextSample({});
                matched &= actual_pcm == expected_pcm;
                mute_was_audible |= sample >= release && sample < next_note &&
                    expected_pcm != uninterrupted_pcm;
            }
            runner.Check(matched && mute_was_audible,
                L"SQ2 stays muted after SE release and volume-only rows until its next note; SQ1 keeps playing");
        }

        void TestApuVoiceArbitration(TestRunner& runner)
        {
            ApuVoiceArbiter arbiter{};
            const auto splash = arbiter.Acquire(L"splash", {
                ApuVoiceClaim{ ApuVoice::Pulse2, SePriority::Normal },
                ApuVoiceClaim{ ApuVoice::Noise, SePriority::Normal }
                });
            runner.Check(
                splash.accepted &&
                IsVoiceOwner(arbiter, ApuVoice::Pulse2, L"splash") &&
                IsVoiceOwner(arbiter, ApuVoice::Noise, L"splash"),
                L"acquire all voices for a multi-stem SE");

            const auto rejected = arbiter.Acquire(L"low_priority", {
                ApuVoiceClaim{ ApuVoice::Pulse1, SePriority::High },
                ApuVoiceClaim{ ApuVoice::Noise, SePriority::Low }
                });
            runner.Check(
                !rejected.accepted &&
                !arbiter.IsOwned(ApuVoice::Pulse1) &&
                IsVoiceOwner(arbiter, ApuVoice::Pulse2, L"splash") &&
                IsVoiceOwner(arbiter, ApuVoice::Noise, L"splash"),
                L"reject multi-stem acquisition atomically");

            const auto replacement = arbiter.Acquire(L"buster", {
                ApuVoiceClaim{ ApuVoice::Pulse2, SePriority::Normal }
                });
            runner.Check(
                replacement.accepted && replacement.displacedOwners.size() == 1 &&
                replacement.displacedOwners.front() == L"splash" &&
                IsVoiceOwner(arbiter, ApuVoice::Pulse2, L"buster") &&
                !arbiter.IsOwned(ApuVoice::Noise),
                L"equal priority replaces the prior complete SE");

            const auto independent = arbiter.Acquire(L"ladder", {
                ApuVoiceClaim{ ApuVoice::Triangle, SePriority::Low }
                });
            runner.Check(
                independent.accepted && independent.displacedOwners.empty() &&
                IsVoiceOwner(arbiter, ApuVoice::Pulse2, L"buster") &&
                IsVoiceOwner(arbiter, ApuVoice::Triangle, L"ladder"),
                L"independent APU voices coexist");

            const auto higher_priority = arbiter.Acquire(L"high_priority", {
                ApuVoiceClaim{ ApuVoice::Triangle, SePriority::High }
                });
            runner.Check(
                higher_priority.accepted && higher_priority.displacedOwners.size() == 1 &&
                higher_priority.displacedOwners.front() == L"ladder" &&
                IsVoiceOwner(arbiter, ApuVoice::Triangle, L"high_priority"),
                L"higher priority replaces the prior voice owner");

            const auto duplicate = arbiter.Acquire(L"invalid", {
                ApuVoiceClaim{ ApuVoice::Dpcm, SePriority::High },
                ApuVoiceClaim{ ApuVoice::Dpcm, SePriority::High }
                });
            runner.Check(
                !duplicate.accepted && !arbiter.IsOwned(ApuVoice::Dpcm),
                L"reject duplicate voice claims");
        }

        void TestAudioConfiguration(TestRunner& runner)
        {
            AudioConfigLoader loader{};
            constexpr std::string_view valid = R"json(
                {
                    "bgm": {
                        "track": {
                            "source": "famistudio_txt",
                            "file": "bgm.txt",
                            "song": "Track"
                        }
                    },
                    "se": {
                        "effect": {
                            "source": "famistudio_txt",
                            "file": "effect.txt",
                            "song": "Effect",
                            "channels": [
                                { "voice": "pulse2", "priority": 0 },
                                { "voice": "dpcm", "priority": 2 }
                            ]
                        },
                        "continuous": {
                            "source": "famistudio_txt",
                            "file": "loop.txt",
                            "song": "Loop",
                            "channels": [{ "voice": "triangle" }],
                            "restore_policy": "continuous",
                            "page_scroll_policy": "stop"
                        }
                    }
                }
                )json";

            const bool loaded = loader.LoadFromJson(valid);
            const auto bgm = loader.GetBgmConfigs().find(L"track");
            const auto se = loader.GetSeConfigs().find(L"effect");
            runner.Check(
                loaded && bgm != loader.GetBgmConfigs().end() &&
                bgm->second.famiStudio.song == "Track" &&
                se != loader.GetSeConfigs().end() && se->second.channels.size() == 2 &&
                se->second.channels[0].priority == SePriority::Low &&
                se->second.channels[1].priority == SePriority::High &&
                se->second.restorePolicy == SeRestorePolicy::Transient &&
                se->second.pageScrollPolicy == SePageScrollPolicy::Finish &&
                loader.GetSeConfigs().at(L"continuous").pageScrollPolicy == SePageScrollPolicy::Stop &&
                loader.GetSeConfigs().at(L"continuous").restorePolicy ==
                    SeRestorePolicy::Continuous,
                L"parse valid explicit APU voice configuration");

            const auto preserved = [&loader]()
            {
                return loader.GetBgmConfigs().size() == 1 &&
                    loader.GetBgmConfigs().contains(L"track") &&
                    loader.GetSeConfigs().size() == 2 &&
                    loader.GetSeConfigs().contains(L"effect") &&
                    loader.GetSeConfigs().contains(L"continuous");
            };
            const auto rejects_without_mutation = [&loader, &preserved](
                std::string_view source)
            {
                return !loader.LoadFromJson(source) && preserved();
            };

            runner.Check(
                rejects_without_mutation(
                    R"json({"se":{"bad":{"source":"famistudio_txt","file":"x.txt","song":"Test","channels":[{"voice":"saw"}]}}})json"),
                L"reject unknown APU voice without mutating configuration");
            runner.Check(
                rejects_without_mutation(
                    R"json({"se":{"bad":{"source":"famistudio_txt","file":"x.txt","song":"Test","channels":[{"voice":"noise"},{"voice":"noise"}]}}})json"),
                L"reject duplicate APU voices without mutating configuration");
            runner.Check(
                rejects_without_mutation(
                    R"json({"se":{"bad":{"source":"famistudio_txt","file":"x.txt","song":"Test","channels":[{"voice":"pulse1","priority":3}]}}})json"),
                L"reject out-of-range SE priority without mutating configuration");
            runner.Check(
                rejects_without_mutation(
                    R"json({"se":{"bad":{"source":"famistudio_txt","file":"x.txt","song":"Test","channels":[{"voice":"pulse1","volume":256}]}}})json"),
                L"reject out-of-range volume without mutating configuration");
            runner.Check(
                rejects_without_mutation(
                    R"json({"se":{"bad":{"source":"famistudio_txt","file":"x.txt","song":"Test","channels":[{}]}}})json"),
                L"reject missing APU voice without mutating configuration");
            runner.Check(
                rejects_without_mutation(R"json({"se":)json"),
                L"reject malformed audio JSON without mutating configuration");
            runner.Check(
                rejects_without_mutation(
                    R"json({"se":{"bad":{"source":"famistudio_txt","file":"x.txt","song":"Test","channels":[{"voice":"pulse1"}],"restore_policy":"forever"}}})json"),
                L"reject unknown SE restore policy without mutating configuration");
            runner.Check(rejects_without_mutation(
                R"json({"se":{"bad":{"source":"famistudio_txt","file":"x.txt","song":"Test","channels":[{"voice":"pulse1"}],"page_scroll_policy":"pause"}}})json"),
                L"reject unknown page scroll policy without mutating configuration");
            runner.Check(
                rejects_without_mutation(
                    R"json({"se":{"bad":{"file":"x.wav","voice":"pulse1","restore_policy":"continuous"}}})json"),
                L"reject legacy file-based SE configuration");
            runner.Check(
                rejects_without_mutation(
                    R"json({"se":{"bad":{"source":"famistudio_txt","file":"x.txt","song":"Test","channels":[{"voice":"pulse1"}],"loop_start":1.0,"loop_end":2.0}}})json"),
                L"reject JSON loop overrides for TXT SE");
        }

        bool EqualBgmTransport(
            const BgmTransportState& left,
            const BgmTransportState& right)
        {
            if (left.track_name != right.track_name ||
                left.playback_status != right.playback_status ||
                left.master_volume != right.master_volume ||
                left.loop_start_seconds != right.loop_start_seconds ||
                left.loop_end_seconds != right.loop_end_seconds ||
                left.is_fading != right.is_fading ||
                left.fade_target != right.fade_target ||
                left.fade_step != right.fade_step ||
                left.fade_frames_remaining != right.fade_frames_remaining ||
                left.fami_studio_sample != right.fami_studio_sample ||
                left.fami_studio_fade_total != right.fami_studio_fade_total ||
                left.voices.size() != right.voices.size())
            {
                return false;
            }
            for (std::size_t index = 0; index < left.voices.size(); ++index)
            {
                const auto& left_voice = left.voices[index];
                const auto& right_voice = right.voices[index];
                if (left_voice.voice != right_voice.voice ||
                    left_voice.position_milliseconds != right_voice.position_milliseconds ||
                    left_voice.logical_volume != right_voice.logical_volume)
                {
                    return false;
                }
            }
            return true;
        }

        void TestBgmTransportState(TestRunner& runner)
        {
            BgmTransportState snapshot{};
            snapshot.track_name = L"track";
            snapshot.playback_status = BgmPlaybackStatus::Paused;
            snapshot.voices = {{ ApuVoice::Noise, 1234, 128 }, { ApuVoice::Pulse1, 1250, 255 }};
            snapshot.master_volume = 200;
            snapshot.loop_start_seconds = 1.5;
            snapshot.loop_end_seconds = 2.5;
            snapshot.is_fading = true;
            snapshot.fade_frames_remaining = 10;

            std::ostringstream encoded_stream(std::ios::out | std::ios::binary);
            StateWriter encoded_writer(encoded_stream);
            const bool encoded = snapshot.Save(encoded_writer);
            std::istringstream decoded_stream(
                encoded_stream.str(), std::ios::in | std::ios::binary);
            StateReader decoded_reader(decoded_stream);
            BgmTransportState decoded{};
            runner.Check(
                encoded && decoded.Load(decoded_reader) &&
                decoded_stream.peek() == std::char_traits<char>::eof() &&
                EqualBgmTransport(snapshot, decoded),
                L"round-trip versioned BGM transport codec");

            const BgmTransportState before_decode_failure = decoded;
            std::string bad_version = encoded_stream.str();
            bad_version.front() ^= 0x01;
            std::istringstream invalid_stream(
                bad_version, std::ios::in | std::ios::binary);
            StateReader invalid_reader(invalid_stream);
            runner.Check(
                !decoded.Load(invalid_reader) &&
                EqualBgmTransport(before_decode_failure, decoded),
                L"invalid BGM codec input preserves destination state");

            BgmTransportState oversized_position = snapshot;
            oversized_position.voices.front().position_milliseconds =
                apps::systems::audio::BgmVoiceTransportState::kMaxPositionMilliseconds + 1;
            runner.Check(
                !oversized_position.IsValid(),
                L"BGM state validation rejects oversized transport positions");
        }

        bool EqualSeTransport(const SeTransportState& left, const SeTransportState& right)
        {
            if (left.master_volume != right.master_volume ||
                left.continuous_instances.size() != right.continuous_instances.size())
            {
                return false;
            }
            for (std::size_t instance_index = 0;
                instance_index < left.continuous_instances.size(); ++instance_index)
            {
                const ContinuousSeTransportState& left_instance =
                    left.continuous_instances[instance_index];
                const ContinuousSeTransportState& right_instance =
                    right.continuous_instances[instance_index];
                if (left_instance.name != right_instance.name ||
                    left_instance.playback_status != right_instance.playback_status ||
                    left_instance.voices.size() != right_instance.voices.size())
                {
                    return false;
                }
                for (std::size_t voice_index = 0;
                    voice_index < left_instance.voices.size(); ++voice_index)
                {
                    const auto& left_voice = left_instance.voices[voice_index];
                    const auto& right_voice = right_instance.voices[voice_index];
                    if (left_voice.voice != right_voice.voice ||
                        left_voice.position_milliseconds != right_voice.position_milliseconds ||
                        left_voice.logical_volume != right_voice.logical_volume)
                    {
                        return false;
                    }
                }
            }
            return true;
        }

        void TestSePcmLoadFailure(TestRunner& runner)
        {
            SeManager se{ []() { return std::make_unique<FakeSoundChannel>(); } };
            const bool ready = se.LoadSe(L"existing", {}, { ApuVoice::Pulse2, ApuVoice::Triangle },
                {}, {{1}, {1}}, 44100) &&
                se.LoadSe(L"replacement", {}, { ApuVoice::Pulse2, ApuVoice::Noise },
                    { SePriority::High, SePriority::High }, {{1}, {0}}, 44100);
            se.PlaySe(L"existing");
            se.PlaySe(L"replacement");
            se.Update();
            runner.Check(ready && se.IsVoiceOwnedBySe(ApuVoice::Pulse2) &&
                se.IsVoiceOwnedBySe(ApuVoice::Triangle) && !se.IsVoiceOwnedBySe(ApuVoice::Noise),
                L"Failed second PCM load preserves the existing SE and its voices");
        }

        void TestSePcmRestoreBounds(TestRunner& runner)
        {
            SeManager se{ []() { return std::make_unique<FakeSoundChannel>(); } };
            const bool registered = se.LoadSe(L"charge", {}, { ApuVoice::Pulse2 },
                {}, {std::vector<std::int16_t>(1001, 1)}, 1000, SeRestorePolicy::Continuous, 500);

            SeTransportState saved{};
            saved.master_volume = 200;
            saved.continuous_instances = {
                { L"charge", SePlaybackStatus::Playing, {{ ApuVoice::Pulse2, 1000, 180 }} }
            };
            SeTransportState captured{};
            runner.Check(registered && se.RestoreState(saved) && se.CaptureState(captured) &&
                EqualSeTransport(saved, captured),
                L"restore the last addressable PCM sample");

            SeTransportState out_of_range = saved;
            out_of_range.master_volume = 100;
            out_of_range.continuous_instances.front().voices.front().position_milliseconds = 1001;
            runner.Check(!se.RestoreState(out_of_range) && se.IsVoiceOwnedBySe(ApuVoice::Pulse2) &&
                se.CaptureState(captured) && EqualSeTransport(saved, captured),
                L"reject the PCM end position without changing active playback");
        }

        void TestPageScrollSe(TestRunner& runner)
        {
            FakeSoundChannel* latest = nullptr;
            SeManager se([&] {
                auto channel = std::make_unique<FakeSoundChannel>();
                latest = channel.get();
                return channel;
            });
            const auto voice = ApuVoice::Pulse2;
            runner.Check(se.LoadSe(L"loop", {255}, {voice}, {}, {{10, 20, 30}}, 48000,
                SeRestorePolicy::Continuous, 1) &&
                se.LoadSe(L"shot", {255}, {ApuVoice::Pulse1}, {}, {{11, 22}}, 48000),
                L"load page scroll SE");
            se.PlaySe(L"shot");
            auto* shot = latest;
            se.PlaySe(L"loop");
            auto* loop = latest;
            if (!shot || !loop || shot == loop)
            {
                runner.Check(false, L"page scroll SE coexist");
                return;
            }
            loop->SetPositionMilliseconds(1);
            se.ApplyPageScrollPolicy();
            se.ApplyPageScrollPolicy();
            runner.Check(shot->IsPlaying() && shot->resumeCount == 0 &&
                loop->IsPlaying() && !loop->looping && loop->resumeCount == 1 &&
                loop->GetPositionMilliseconds() == 1 && se.IsVoiceOwnedBySe(voice),
                L"page scroll leaves one-shots untouched and preserves loop position");
            SeTransportState state{};
            runner.Check(se.CaptureState(state) && state.continuous_instances.empty(),
                L"outgoing SE cannot restart from a save");
            se.Pause();
            se.Resume();
            runner.Check(!loop->looping, L"pausing does not revive an outgoing loop");
            loop->Stop();
            se.Update();
            runner.Check(!se.IsVoiceOwnedBySe(voice), L"finished SE releases its BGM voice");
            runner.Check(se.LoadSe(L"charge", {255}, {voice}, {}, {{10, 20, 30}}, 48000,
                SeRestorePolicy::Continuous, 1, SePageScrollPolicy::Stop), L"load immediate stop charge");
            se.PlaySe(L"charge");
            runner.Check(latest->IsPlaying() && latest->looping, L"charge is playing before page scroll");
            const int resumesBeforeScroll = shot->resumeCount;
            se.ApplyPageScrollPolicy();
            runner.Check(!latest->IsPlaying() && !se.IsVoiceOwnedBySe(voice) &&
                shot->IsPlaying() && shot->resumeCount == resumesBeforeScroll &&
                se.CaptureState(state) && state.continuous_instances.empty(),
                L"page scroll stops charge immediately while the other SE continues");
            se.StopAll();
            se.PlaySe(L"loop");
            runner.Check(latest->looping, L"a new charge loops normally");
            se.BeginFramePause();
            std::array<SeManager::FrameSample, 4> samples{};
            se.MixPausedFrame(samples, 48000);
            se.ApplyPageScrollPolicy();
            samples = {};
            se.MixPausedFrame(samples, 48000);
            runner.Check(samples[0].pcm == 30 && samples[1].voiceMask == 0 &&
                !se.IsVoiceOwnedBySe(voice), L"last loop ends exactly at the wrap point");
        }

        void TestPausedSeFrame(TestRunner& runner)
        {
            SeManager se([] { return std::make_unique<FakeSoundChannel>(); });
            const auto voice = ApuVoice::Pulse2;
            runner.Check(se.LoadSe(L"short", {255}, {voice}, {}, {{10, 20, 30}}, 48000),
                L"load frame-step one-shot");
            runner.Check(se.LoadSe(L"loop", {255}, {voice}, {}, {{10, 20, 30}}, 48000,
                SeRestorePolicy::Continuous, 1), L"load frame-step loop");

            se.BeginFramePause();
            se.PlaySe(L"short");
            se.Update();
            std::array<SeManager::FrameSample, 4> samples{};
            se.MixPausedFrame(samples, 48000);
            const unsigned mask = 1u << static_cast<unsigned>(voice);
            runner.Check(samples[0].pcm == 10 && samples[2].pcm == 30 &&
                samples[2].voiceMask == mask && samples[3].pcm == 0 &&
                samples[3].voiceMask == 0 && !se.IsVoiceOwnedBySe(voice),
                L"one-shot releases its voice on the first sample after its end");

            se.PlaySe(L"loop");
            samples = {};
            se.MixPausedFrame(samples, 48000);
            runner.Check(samples[3].pcm == 20 && samples[3].voiceMask == mask,
                L"frame-step SE wraps to its configured loop point");
            se.Pause();
            samples = {};
            se.MixPausedFrame(samples, 48000);
            runner.Check(samples[0].pcm == 0 && !se.IsVoiceOwnedBySe(voice),
                L"SE-only pause also freezes a frame-stepped loop");
            se.Resume();
            se.MixPausedFrame(samples, 48000);
            runner.Check(samples[0].pcm == 30 && samples[0].voiceMask == mask,
                L"SE-only resume continues at the stepped sample");
        }

        void TestSeVoiceMute(TestRunner& runner)
        {
            SeManager se([] { return std::make_unique<FakeSoundChannel>(); });
            constexpr auto pulse = ApuVoice::Pulse2;
            constexpr auto noise = ApuVoice::Noise;
            constexpr auto pulseIndex = apps::systems::audio::ToIndex(pulse);
            runner.Check(se.LoadSe(L"two voices", {255, 255}, {pulse, noise}, {},
                {{10, 20, 30}, {50, 60, 70}}, 48000, SeRestorePolicy::Continuous, 0),
                L"load multi-voice SE for channel mute");

            se.PlaySe(L"two voices");
            se.Pause();
            auto muted = std::array<bool, apps::systems::audio::kApuVoiceCount>{};
            muted[pulseIndex] = true;
            se.SetMutedVoices(muted);
            se.BeginFramePause();
            se.Resume();

            std::array<SeManager::FrameSample, 1> samples{};
            se.MixPausedFrame(samples, 48000);
            runner.Check(samples[0].pcm == 50 && se.IsVoiceOwnedBySe(pulse) && se.IsVoiceOwnedBySe(noise),
                L"muted SE voice still advances and owns its channel while the other voice plays");

            muted[pulseIndex] = false;
            se.SetMutedVoices(muted);
            samples = {};
            se.MixPausedFrame(samples, 48000);
            runner.Check(samples[0].pcm == 80, L"enabling a stepped SE voice resumes at its current sample");
        }

        void TestSeTransportState(TestRunner& runner)
        {
            const auto channel_factory = []()
            {
                return std::make_unique<FakeSoundChannel>();
            };
            const std::vector<int> continuous_volumes{ 180 };
            const std::vector<ApuVoice> continuous_voices{ ApuVoice::Pulse2 };
            const std::vector<SePriority> continuous_priorities{ SePriority::High };
            const std::vector<int> transient_volumes{ 255 };
            const std::vector<ApuVoice> transient_voices{ ApuVoice::Noise };

            SeManager source{ channel_factory };
            const bool source_ready = source.LoadSe(
                L"charge",
                continuous_volumes,
                continuous_voices,
                continuous_priorities,
                {std::vector<std::int16_t>(2000, 1)}, 1000, SeRestorePolicy::Continuous, 1000) &&
                source.LoadSe(
                    L"splash",
                    transient_volumes,
                    transient_voices, {}, {{1}}, 1000);
            source.SetMasterVolume(200);
            source.PlaySe(L"charge");
            source.PlaySe(L"splash");
            source.Pause();
            source.Update();

            SeTransportState snapshot{};
            const bool captured = source.CaptureState(snapshot);
            const bool capture_matches =
                source_ready && captured && snapshot.IsValid() &&
                snapshot.master_volume == 200 &&
                snapshot.continuous_instances.size() == 1 &&
                snapshot.continuous_instances.front().voices.size() == 1 &&
                snapshot.continuous_instances.front().name == L"charge" &&
                snapshot.continuous_instances.front().playback_status ==
                    SePlaybackStatus::Paused &&
                snapshot.continuous_instances.front().voices.front().logical_volume == 180;
            runner.Check(capture_matches, L"capture only configured continuous SE");
            if (!capture_matches)
            {
                return;
            }

            snapshot.continuous_instances.front().voices.front().position_milliseconds = 1234;
            std::ostringstream encoded_stream(std::ios::out | std::ios::binary);
            StateWriter encoded_writer(encoded_stream);
            const bool encoded = snapshot.Save(encoded_writer);
            std::istringstream decoded_stream(
                encoded_stream.str(), std::ios::in | std::ios::binary);
            StateReader decoded_reader(decoded_stream);
            SeTransportState decoded{};
            runner.Check(
                encoded && decoded.Load(decoded_reader) &&
                decoded_stream.peek() == std::char_traits<char>::eof() &&
                EqualSeTransport(snapshot, decoded),
                L"round-trip versioned continuous SE transport codec");

            const SeTransportState before_decode_failure = decoded;
            std::string bad_version = encoded_stream.str();
            bad_version.front() ^= 0x01;
            std::istringstream invalid_stream(
                bad_version, std::ios::in | std::ios::binary);
            StateReader invalid_reader(invalid_stream);
            runner.Check(
                !decoded.Load(invalid_reader) &&
                EqualSeTransport(before_decode_failure, decoded),
                L"invalid continuous SE codec input preserves destination state");

            SeManager restored{ channel_factory };
            const bool target_ready = restored.LoadSe(
                L"charge",
                continuous_volumes,
                continuous_voices,
                continuous_priorities,
                {std::vector<std::int16_t>(2000, 1)}, 1000, SeRestorePolicy::Continuous, 1000) &&
                restored.LoadSe(
                    L"splash",
                    transient_volumes,
                    transient_voices, {}, {{1}}, 1000);
            restored.PlaySe(L"splash");
            const bool restored_ok = restored.RestoreState(snapshot);
            SeTransportState round_trip{};
            const bool recaptured = restored.CaptureState(round_trip);
            runner.Check(
                target_ready && restored_ok && recaptured &&
                EqualSeTransport(snapshot, round_trip) &&
                !restored.IsVoiceOwnedBySe(ApuVoice::Pulse2) &&
                !restored.IsVoiceOwnedBySe(ApuVoice::Noise),
                L"restore continuous SE and discard transient ownership");

            const SeTransportState before_rejection = round_trip;
            SeTransportState invalid = snapshot;
            invalid.continuous_instances.front().name = L"missing";
            const bool rejected = !restored.ValidateState(invalid) &&
                !restored.RestoreState(invalid);
            SeTransportState after_rejection{};
            runner.Check(
                rejected && restored.CaptureState(after_rejection) &&
                EqualSeTransport(before_rejection, after_rejection),
                L"invalid continuous SE state does not mutate live audio");
        }

        void TestCorruptionValidation(TestRunner& runner)
        {
            EntityManagerState entities{};
            std::vector<std::uint8_t> valid{};
            const bool built = MakeEntityState(entities) && EncodeDemoStage2State(entities, valid);
            runner.Check(built, L"build canonical DemoStage2 payload");
            if (!built)
            {
                return;
            }

            runner.Check(IsValidDemoStage2Payload(valid), L"accept canonical DemoStage2 payload");

            bool rejected_all_truncations = true;
            for (std::size_t size = 0; size < valid.size(); ++size)
            {
                std::vector<std::uint8_t> truncated = valid;
                truncated.resize(size);
                if (IsValidDemoStage2Payload(truncated))
                {
                    rejected_all_truncations = false;
                    break;
                }
            }
            runner.Check(rejected_all_truncations, L"reject every truncated payload");

            std::vector<std::uint8_t> trailing = valid;
            trailing.push_back(0xA5);
            runner.Check(!IsValidDemoStage2Payload(trailing), L"reject trailing payload bytes");

            std::vector<std::uint8_t> bad_version = valid;
            bad_version[0] ^= 0x01;
            runner.Check(!IsValidDemoStage2Payload(bad_version), L"reject unknown scene version");

            std::vector<std::uint8_t> obsolete_version = valid;
            obsolete_version[0] = 1;
            obsolete_version[1] = 0;
            obsolete_version[2] = 0;
            obsolete_version[3] = 0;
            runner.Check(
                !IsValidDemoStage2Payload(obsolete_version),
                L"reject obsolete DemoStage2 version without BGM state");

            std::vector<std::uint8_t> bgm_only_version = valid;
            bgm_only_version[0] = 2;
            runner.Check(
                !IsValidDemoStage2Payload(bgm_only_version),
                L"reject obsolete DemoStage2 version without SE state");

            std::vector<std::uint8_t> bad_phase = valid;
            bad_phase[4] = 0xFF;
            runner.Check(!IsValidDemoStage2Payload(bad_phase), L"reject unknown phase type");

            std::vector<std::uint8_t> bad_page = valid;
            bad_page[5] = 0x01;
            runner.Check(!IsValidDemoStage2Payload(bad_page), L"reject inconsistent page identity");

            EntityManagerState bad_component = entities;
            bad_component.records.front().component_version = 0xFFFF;
            std::vector<std::uint8_t> bad_component_payload{};
            runner.Check(
                EncodeDemoStage2State(bad_component, bad_component_payload) &&
                !IsValidDemoStage2Payload(bad_component_payload),
                L"reject unknown entity component version");

            EntityManagerState duplicate_player = entities;
            apps::world::entity::EntityStateRecord duplicate_record = duplicate_player.records.front();
            duplicate_record.instance_id = duplicate_player.next_instance_id;
            ++duplicate_player.next_instance_id;
            duplicate_player.records.emplace_back(std::move(duplicate_record));
            std::vector<std::uint8_t> duplicate_payload{};
            runner.Check(
                EncodeDemoStage2State(duplicate_player, duplicate_payload) &&
                !IsValidDemoStage2Payload(duplicate_payload),
                L"reject duplicate Player records");
        }

        void TestInvalidRestoreIsNonDestructive(TestRunner& runner)
        {
            EntityManager manager{};
            manager.Spawn<PlayerEntity>(1, 4, 5, 2, 3);

            EntityManagerState before{};
            std::vector<std::uint8_t> before_bytes{};
            const bool prepared = manager.CaptureState(before) &&
                EncodeDemoStage2State(before, before_bytes);
            runner.Check(prepared, L"capture entity state before rejected restore");
            if (!prepared)
            {
                return;
            }

            EntityManagerState invalid = before;
            invalid.records.front().component_version = 0xFFFF;
            const TestAssets assets{};
            const EntityStateFactory factory(assets);
            runner.Check(!manager.RestoreState(invalid, factory), L"reject invalid entity restore");

            EntityManagerState after{};
            std::vector<std::uint8_t> after_bytes{};
            runner.Check(
                manager.CaptureState(after) &&
                EncodeDemoStage2State(after, after_bytes) &&
                before_bytes == after_bytes,
                L"rejected entity restore preserves current state");
        }

        void TestDeterministicContinuation(TestRunner& runner)
        {
            PlayerEntity original(1, 4, 5, 2, 3);
            original.pos = { 128.0, 64.0 };
            original.vel = { 0.25, 0.0 };

            EmptyInput input{};
            EmptyTerrain original_terrain{};
            EmptyTerrain restored_terrain{};
            EmptyLadder original_ladder{};
            EmptyLadder restored_ladder{};
            EmptyScrollRules scroll_rules{};
            InjectPlayerServices(original, input, original_terrain, original_ladder, scroll_rules);

            std::vector<std::uint8_t> snapshot{};
            const bool captured = SerializePlayerState(original.CaptureState(), snapshot);
            runner.Check(captured, L"serialize deterministic continuation origin");
            if (!captured)
            {
                return;
            }

            PlayerEntityState restored_state{};
            PlayerEntity restored(1, 4, 5, 2, 3);
            const bool restored_ok = DeserializePlayerState(snapshot, restored_state) &&
                restored.RestoreState(restored_state);
            runner.Check(restored_ok, L"restore deterministic continuation origin");
            if (!restored_ok)
            {
                return;
            }
            InjectPlayerServices(restored, input, restored_terrain, restored_ladder, scroll_rules);

            bool checksums_match = true;
            constexpr std::uint64_t kFramesToVerify = 240;
            for (std::uint64_t frame = 1; frame <= kFramesToVerify; ++frame)
            {
                input.BeginTick(frame);
                original.Update(nullptr, 1.0 / 60.0);
                restored.Update(nullptr, 1.0 / 60.0);
                (void)original.TakeFrameOutput();
                (void)restored.TakeFrameOutput();
                (void)original.ConsumeScrollRequest();
                (void)restored.ConsumeScrollRequest();

                std::vector<std::uint8_t> original_bytes{};
                std::vector<std::uint8_t> restored_bytes{};
                const auto original_state = original.CaptureState();
                const auto restored_frame_state = restored.CaptureState();
                if (!SerializePlayerState(original_state, original_bytes) ||
                    !SerializePlayerState(restored_frame_state, restored_bytes) ||
                    original_bytes != restored_bytes ||
                    Checksum(original_bytes) != Checksum(restored_bytes))
                {
                    const std::size_t shared_size = (std::min)(original_bytes.size(), restored_bytes.size());
                    std::size_t first_difference = shared_size;
                    for (std::size_t index = 0; index < shared_size; ++index)
                    {
                        if (original_bytes[index] != restored_bytes[index])
                        {
                            first_difference = index;
                            break;
                        }
                    }
                    std::fwprintf(stderr,
                        L"Continuation mismatch at frame %llu, byte %zu, checksums %llu/%llu.\n",
                        static_cast<unsigned long long>(frame), first_difference,
                        static_cast<unsigned long long>(Checksum(original_bytes)),
                        static_cast<unsigned long long>(Checksum(restored_bytes)));
                    std::fwprintf(stderr,
                        L"State valid %d/%d, pos %.3f/%.3f, vel %.3f/%.3f, "
                        L"status %d/%d, animation %d:%d:%d.\n",
                        original_state.IsValid(), restored_frame_state.IsValid(),
                        original_state.kinematic.position.x, original_state.kinematic.position.y,
                        original_state.kinematic.velocity.x, original_state.kinematic.velocity.y,
                        static_cast<int>(original_state.locomotion.status),
                        static_cast<int>(original_state.locomotion.next_status),
                        original_state.animation.tick, original_state.animation.frame,
                        original_state.animation.loops);
                    std::fwprintf(stderr,
                        L"Nested valid kinematic=%d locomotion=%d attack=%d environment=%d "
                        L"animation=%d; texture=%d/%d rock=%d charge=%u:%u:%u attack-charge=%u.\n",
                        original_state.kinematic.IsValid(), original_state.locomotion.IsValid(),
                        original_state.attack.IsValid(), original_state.environment.IsValid(),
                        original_state.animation.IsValid(), original_state.base_texture,
                        original_state.attack_texture, original_state.rock_buster.armTexture,
                        static_cast<unsigned>(original_state.charge.phase),
                        original_state.charge.frames, original_state.charge.phaseFrames,
                        original_state.attack.charge_frames);
                    std::fwprintf(stderr,
                        L"Facing=%d pose=%.3f charging=%d rock-offset=%.3f/%.3f; "
                        L"intro=%d:%d:%.3f:%.3f; bounds=%.3f/%.3f/%.3f/%.3f; "
                        L"origin=%.3f/%.3f page=%u pending=%d.\n",
                        static_cast<int>(original_state.facing),
                        original_state.attack.pose_time_seconds,
                        original_state.attack.charging,
                        original_state.rock_buster.offset.x,
                        original_state.rock_buster.offset.y,
                        original_state.intro.active,
                        static_cast<int>(original_state.intro.phase),
                        original_state.intro.timer,
                        original_state.intro.dropDuration,
                        original_state.view_bounds.leftX,
                        original_state.view_bounds.rightX,
                        original_state.view_bounds.topY,
                        original_state.view_bounds.bottomY,
                        original_state.page_origin.x,
                        original_state.page_origin.y,
                        original_state.scroll_page_index,
                        original_state.pending_scroll.has_value());
                    checksums_match = false;
                    break;
                }
                input.EndTick();
            }
            runner.Check(checksums_match, L"240 post-load simulation checksums match");
        }
    }

    namespace
    {
        bool InitializeTestAudioBackend()
        {
            DxLib::SetWindowVisibleFlag(FALSE);
            DxLib::SetNotDrawFlag(TRUE);
            DxLib::SetAlwaysRunFlag(TRUE);
            DxLib::ChangeWindowMode(TRUE);
            DxLib::SetOutApplicationLogValidFlag(FALSE);
            return DxLib::DxLib_Init() >= 0;
        }

        int TestAudioVolumesAndRelease()
        {
            using apps::systems::audio::AudioManager;
            AudioManager audio;
            const std::wstring path = L"assets/sounds/properties/DemoStage2SoundProperty.json";
            if (!audio.Initialize(path)) return 39;

            audio.PlayBgm(L"demo_stage_2_bgm");
            std::array<float, 480> pcm{};
            const auto hasSignal = [&] {
                return std::ranges::any_of(pcm, [](float x) { return x != 0.0f; });
            };
            const auto bgmVolumeIs = [&audio](int expected) {
                BgmTransportState state{};
                return audio.CaptureBgmState(state) && state.fami_studio_sample.has_value() &&
                    state.master_volume == expected;
            };
            if (!bgmVolumeIs(255)) return 40;
            audio.SetBgmVolume(50);
            if (!bgmVolumeIs(128)) return 40;
            audio.SetMasterVolume(50);
            if (!bgmVolumeIs(64)) return 40;

            audio.SetEnabled(false);
            for (int i = 0; i < 15; ++i)
            {
                ::Sleep(10);
                DxLib::ProcessMessage();
                audio.Update();
            }
            audio.CopyBgmWaveform(pcm);
            if (!bgmVolumeIs(0) || hasSignal()) return 41;
            audio.SetEnabled(true);
            audio.SetMasterVolume(100);
            audio.SetSeVolume(0);
            audio.PlaySe(L"rock_buster_charge");
            if (!audio.CopySeWaveform(L"rock_buster_charge", pcm) || hasSignal()) return 42;

            audio.SetSeVolume(100);
            const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
            bool audible = false;
            do
            {
                DxLib::ProcessMessage();
                audio.Update();
                audible = audio.CopySeWaveform(L"rock_buster_charge", pcm) && hasSignal();
                if (!audible) ::Sleep(10);
            } while (!audible && std::chrono::steady_clock::now() < deadline);
            if (!audible) return 43;
            audio.SetEnabled(false);
            if (!audio.CopySeWaveform(L"rock_buster_charge", pcm) || hasSignal()) return 44;

            audio.Release();
            audio.CopyBgmWaveform(pcm);
            if (audio.IsFamiStudioBgmActive() || audio.GetBgmBufferedSamples() >= 0 || hasSignal() ||
                audio.CopySeWaveform(L"rock_buster_charge", pcm))
                return 45;

            audio.SetEnabled(true);
            const std::wstring menu = L"assets/sounds/properties/BackdoorMenuSoundProperty.json";
            if (!audio.Initialize(menu)) return 46;
            audio.PlayBgm(L"demo_stage_2_bgm");
            audio.PlaySe(L"rock_buster_charge");
            if (audio.IsFamiStudioBgmActive() || audio.CopySeWaveform(L"rock_buster_charge", pcm)) return 47;
            audio.PlaySe(L"enter_ring");
            return audio.CopySeWaveform(L"enter_ring", pcm) ? 0 : 48;
        }

        int TestAudioFrameStep()
        {
            apps::systems::audio::AudioManager audio;
            if (!audio.Initialize(std::wstring(L"assets/sounds/properties/DemoStage2SoundProperty.json")))
                return 49;
            audio.Pause();
            audio.PlayBgm(L"demo_stage_2_bgm");
            audio.PlaySe(L"rock_buster_charge");
            BgmTransportState bgm{};
            SeTransportState se{};
            if (audio.GetBgmBufferedSamples() != 0 || !audio.CaptureBgmState(bgm) ||
                bgm.fami_studio_sample != 0)
                return 50;
            if (!audio.CaptureSeState(se) || se.continuous_instances.size() != 1)
                return 55;

            SeTransportState legacy = se;
            legacy.continuous_instances.front().playback_status = SePlaybackStatus::Paused;
            if (!audio.RestoreSeState(legacy, true) || !audio.CaptureSeState(se) ||
                !EqualSeTransport(se, legacy))
                return 57;
            if (!audio.RestoreSeState(legacy, false) || !audio.CaptureSeState(se) ||
                se.continuous_instances.size() != 1 ||
                se.continuous_instances.front().playback_status != SePlaybackStatus::Playing)
                return 58;

            if (audio.PlayPausedFrame(1.0 / 60.0) != 800 ||
                audio.PlayPausedFrame(1.0 / 59.0) != 813 ||
                audio.PlayPausedFrame(1.0 / 59.0) != 814)
                return 51;
            ::Sleep(50);
            DxLib::ProcessMessage();
            audio.Update();
            if (!audio.CaptureBgmState(bgm) || bgm.fami_studio_sample != 2427 ||
                bgm.playback_status != BgmPlaybackStatus::Paused ||
                !audio.CaptureSeState(se) || se.continuous_instances.size() != 1 ||
                se.continuous_instances.front().voices.front().position_milliseconds != 50)
                return 52;

            audio.Resume();
            const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
            while (!audio.UpdateFrameOutput())
            {
                if (std::chrono::steady_clock::now() >= deadline) return 53;
                ::Sleep(5);
                DxLib::ProcessMessage();
            }
            if (!audio.CaptureBgmState(bgm) || bgm.playback_status != BgmPlaybackStatus::Playing)
                return 54;
            if (!bgm.fami_studio_sample || *bgm.fami_studio_sample < 2427)
                return 56;
            return 0;
        }

        int TestBgmVoiceMute()
        {
            using apps::systems::audio::AudioManager;
            using apps::systems::audio::SoundChip;
            AudioManager audio;
            const std::wstring path = L"assets/sounds/properties/DemoStage2SoundProperty.json";
            if (!audio.Initialize(path)) return 59;

            config::SoundConfig settings;
            settings.voiceEnabled.fill(false);
            audio.ApplyConfig(settings);
            audio.Release();
            if (!audio.Initialize(path)) return 59;
            audio.PlayBgm(L"demo_stage_2_bgm");
            std::array<float, 480> wave{};
            audio.CopyBgmWaveform(wave);
            const auto hasSignal = [&] {
                return std::ranges::any_of(wave, [](float sample) { return sample != 0.0f; });
            };
            if (!audio.IsFamiStudioBgmActive() || hasSignal()) return 60;

            for (std::size_t index = 0; index < settings.voiceEnabled.size(); ++index)
                audio.MuteChannel(SoundChip::APU, static_cast<int>(index), true);
            settings.voiceEnabled.fill(true);
            audio.ApplyConfig(settings);
            audio.PlayBgm(L"demo_stage_2_bgm");
            audio.CopyBgmWaveform(wave);
            if (hasSignal()) return 61;

            for (std::size_t index = 0; index < settings.voiceEnabled.size(); ++index)
                audio.MuteChannel(SoundChip::APU, static_cast<int>(index), false);
            const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
            do
            {
                ::Sleep(10);
                DxLib::ProcessMessage();
                audio.Update();
                audio.CopyBgmWaveform(wave);
                if (hasSignal()) return 0;
            } while (std::chrono::steady_clock::now() < deadline);
            return 62;
        }
    }

    int RunBgmBackendTests()
    {
        if (!InitializeTestAudioBackend()) return 2;
        int result = 0;
        if (result == 0)
        {
            using apps::systems::audio::AudioInitializer;
            AudioConfigLoader config;
            SeManager se;
            if (!config.LoadFromFile(L"assets/_exams/audio/json/audio_config.json") ||
                !AudioInitializer::InitializeAudio(config, se))
                result = 9;
            else
            {
                se.PlaySe(L"hit_attack");
                se.PlaySe(L"plink_ring");
                if (!se.IsVoiceOwnedBySe(ApuVoice::Pulse2) || !se.IsVoiceOwnedBySe(ApuVoice::Noise))
                    result = 10;
                se.StopSe(L"hit_attack");
                if (se.IsVoiceOwnedBySe(ApuVoice::Pulse2) || se.IsVoiceOwnedBySe(ApuVoice::Noise))
                    result = 11;
                se.PlaySe(L"plink_ring");
                if (!se.IsVoiceOwnedBySe(ApuVoice::Pulse2))
                    result = 12;
                for (int i = 0; i < 100 && se.IsVoiceOwnedBySe(ApuVoice::Pulse2); ++i)
                {
                    DxLib::ProcessMessage();
                    ::Sleep(10);
                    se.Update();
                }
                if (se.IsVoiceOwnedBySe(ApuVoice::Pulse2))
                    result = 13;
                if (result == 0)
                {
                    se.PlaySe(L"rock_buster_charge");
                    // The source lasts about 5.3 seconds before its first wrap.
                    for (int i = 0; i < 600 && se.IsVoiceOwnedBySe(ApuVoice::Pulse2); ++i)
                    {
                        DxLib::ProcessMessage();
                        ::Sleep(10);
                        se.Update();
                    }
                    se.Pause();
                    SeTransportState captured{};
                    if (!se.CaptureState(captured) || captured.continuous_instances.size() != 1 ||
                        captured.continuous_instances.front().voices.front().position_milliseconds < 4200)
                        result = 14;
                    else
                    {
                        se.StopAll();
                        SeTransportState restored{};
                        if (!se.RestoreState(captured) || !se.CaptureState(restored) ||
                            !EqualSeTransport(captured, restored))
                            result = 15;
                        se.Resume();
                        se.Update();
                        if (result == 0 && !se.IsVoiceOwnedBySe(ApuVoice::Pulse2))
                            result = 16;
                    }
                }
            }
        }
        if (result == 0)
        {
            using apps::systems::audio::AudioInitializer;
            AudioConfigLoader config;
            SeManager se;
            if (!config.LoadFromFile(L"assets/sounds/properties/DemoStage2SoundProperty.json") ||
                !AudioInitializer::InitializeAudio(config, se))
                result = 17;
            else
            {
                for (const auto& [name, effect] : config.GetSeConfigs())
                {
                    se.PlaySe(name);
                    if (std::ranges::any_of(effect.channels, [&se](const auto& channel) {
                        return !se.IsVoiceOwnedBySe(channel.voice);
                    }))
                    {
                        result = 18;
                        break;
                    }
                    se.StopSe(name);
                }
                if (result == 0)
                {
                    // A position within the original WAV charge loop (3680–4350 ms).
                    SeTransportState old_charge{};
                    old_charge.master_volume = 255;
                    old_charge.continuous_instances = {
                        { L"rock_buster_charge", SePlaybackStatus::Paused, {{ ApuVoice::Pulse2, 4300, 255 }} }
                    };
                    SeTransportState restored{};
                    if (!se.RestoreState(old_charge) || !se.CaptureState(restored) ||
                        !EqualSeTransport(old_charge, restored))
                        result = 19;
                    else
                    {
                        se.Resume();
                        se.PlaySe(L"rock_buster_bang");
                        se.Update();
                        if (!se.IsVoiceOwnedBySe(ApuVoice::Pulse2) || se.IsVoiceOwnedBySe(ApuVoice::Noise))
                            result = 20;
                        se.PlaySe(L"be_damaged");
                        if (!se.IsVoiceOwnedBySe(ApuVoice::Pulse2) || !se.IsVoiceOwnedBySe(ApuVoice::Noise) ||
                            !se.CaptureState(restored) || !restored.continuous_instances.empty())
                            result = 21;
                    }
                }
            }
        }
        if (result == 0)
        {
            apps::systems::audio::AudioManager audio;
            const std::wstring config_path = L"assets/sounds/properties/DemoStage2SoundProperty.json";
            if (!audio.Initialize(config_path))
                result = 22;
            else
            {
                audio.PlayBgm(L"demo_stage_2_bgm");
                for (int i = 0; i < 20; ++i)
                {
                    DxLib::ProcessMessage();
                    ::Sleep(10);
                    audio.Update();
                }
                audio.Pause();
                audio.FadeOutBgm(60);
                BgmTransportState captured{};
                if (!audio.CaptureBgmState(captured) ||
                    captured.playback_status != BgmPlaybackStatus::Paused ||
                    !captured.fami_studio_sample || *captured.fami_studio_sample <= 0)
                    result = 23;
                else
                {
                    std::stringstream stream;
                    core::save::StateWriter writer(stream);
                    core::save::StateReader reader(stream);
                    BgmTransportState decoded{}, restored{};
                    if (!captured.Save(writer) || !decoded.Load(reader) ||
                        !audio.RestoreBgmState(decoded) || !audio.CaptureBgmState(restored) ||
                        !EqualBgmTransport(captured, restored))
                        result = 24;
                    else
                    {
                        for (int attempt = 0; attempt < 3 && result == 0; ++attempt)
                        {
                            audio.Resume();
                            audio.Pause();
                            if (!audio.RestoreBgmState(decoded) || !audio.CaptureBgmState(restored) ||
                                !EqualBgmTransport(captured, restored))
                                result = 24;
                        }
                        audio.Resume();
                        for (int i = 0; i < 10; ++i)
                        {
                            DxLib::ProcessMessage();
                            ::Sleep(10);
                            audio.Update();
                        }
                        if (result == 0 && (!audio.CaptureBgmState(restored) ||
                            restored.playback_status != BgmPlaybackStatus::Playing ||
                            restored.fami_studio_sample <= captured.fami_studio_sample ||
                            restored.fade_frames_remaining != 50))
                            result = 25;
                    }
                }
                if (result == 0)
                {
                    BgmTransportState legacy{};
                    legacy.track_name = L"demo_stage_2_bgm";
                    legacy.playback_status = BgmPlaybackStatus::Paused;
                    legacy.master_volume = 255;
                    legacy.loop_start_seconds = 11.77;
                    legacy.loop_end_seconds = 58.49;
                    legacy.voices = {{ ApuVoice::Pulse1, 1234, 255 }, { ApuVoice::Pulse2, 1240, 255 }};
                    BgmTransportState migrated{};
                    if (!audio.ValidateBgmState(legacy) || !audio.RestoreBgmState(legacy) ||
                        !audio.CaptureBgmState(migrated) || migrated.fami_studio_sample != 59232 ||
                        migrated.playback_status != BgmPlaybackStatus::Paused)
                        result = 26;
                    else
                    {
                        BgmTransportState invalid = migrated;
                        invalid.fami_studio_sample = 1'000'000'000;
                        BgmTransportState unknown = migrated;
                        unknown.track_name = L"missing";
                        BgmTransportState unchanged{};
                        if (audio.ValidateBgmState(unknown) || audio.RestoreBgmState(invalid) ||
                            !audio.CaptureBgmState(unchanged) ||
                            !EqualBgmTransport(migrated, unchanged))
                            result = 27;
                    }
                }
            }
        }
        if (result == 0)
        {
            using apps::systems::audio::AudioInitializer;
            AudioConfigLoader config;
            SeManager se;
            if (!config.LoadFromFile(L"assets/sounds/properties/BackdoorMenuSoundProperty.json") ||
                !AudioInitializer::InitializeAudio(config, se))
                result = 28;
            else
            {
                se.PlaySe(L"enter_ring");
                if (!se.IsVoiceOwnedBySe(ApuVoice::Pulse1) || !se.IsVoiceOwnedBySe(ApuVoice::Pulse2) ||
                    se.IsVoiceOwnedBySe(ApuVoice::Noise))
                    result = 29;
                se.PlaySe(L"plink_ring");
                se.StopSe(L"enter_ring");
                if (result == 0 && (se.IsVoiceOwnedBySe(ApuVoice::Pulse1) ||
                    !se.IsVoiceOwnedBySe(ApuVoice::Pulse2)))
                    result = 30;
                se.StopSe(L"plink_ring");
                if (result == 0 && se.IsVoiceOwnedBySe(ApuVoice::Pulse2))
                    result = 31;
            }
        }
        if (result == 0)
        {
            apps::systems::audio::AudioManager audio;
            const std::wstring menu_path = L"assets/sounds/properties/BackdoorMenuSoundProperty.json";
            AudioConfigLoader bank, menu;
            if (!bank.LoadFromFile(L"assets/sounds/properties/DemoStage2SoundProperty.json") ||
                !menu.LoadFromFile(menu_path) || !audio.Initialize(menu_path))
                result = 32;
            else
            {
                bank.Include(menu);
                if (!audio.BeginPreviewBank(std::move(bank)))
                    result = 33;
                else
                {
                    audio.PlayBgm(L"demo_stage_2_bgm");
                    audio.PlaySe(L"terrible_scatter");
                    std::array<float, 480> bgm{}, se{};
                    const auto hasSignal = [](const auto& samples) {
                        return std::ranges::any_of(samples, [](float sample) { return sample != 0.0f; });
                    };
                    using Clock = std::chrono::steady_clock;
                    const auto deadline = Clock::now() + std::chrono::seconds(2);
                    bool sawBgm = false, sawSe = false;
                    do
                    {
                        DxLib::ProcessMessage();
                        audio.Update();
                        audio.CopyBgmWaveform(bgm);
                        sawBgm |= hasSignal(bgm);
                        sawSe |= audio.CopySeWaveform(L"terrible_scatter", se) && hasSignal(se);
                        if (sawBgm && sawSe) break;
                        ::Sleep(10);
                    } while (Clock::now() < deadline);
                    if (!audio.IsFamiStudioBgmActive() || !sawBgm || !sawSe)
                        result = 34;
                    audio.StopSe(L"terrible_scatter");
                    if (result == 0 && (!audio.IsFamiStudioBgmActive() ||
                        audio.CopySeWaveform(L"terrible_scatter", se) || hasSignal(se)))
                        result = 35;
                    audio.StopBgm();
                    audio.CopyBgmWaveform(bgm);
                    if (result == 0 && hasSignal(bgm)) result = 36;
                    audio.PlayBgm(L"demo_stage_2_bgm");
                    audio.PlaySe(L"terrible_scatter");
                    audio.EndPreviewBank();
                    audio.PlayBgm(L"demo_stage_2_bgm");
                    audio.PlaySe(L"terrible_scatter");
                    if (result == 0 && (audio.IsFamiStudioBgmActive() ||
                        audio.CopySeWaveform(L"terrible_scatter", se)))
                        result = 37;
                    audio.PlaySe(L"enter_ring");
                    if (result == 0 && !audio.CopySeWaveform(L"enter_ring", se))
                        result = 38;
                }
            }
        }
        if (result == 0) result = TestAudioVolumesAndRelease();
        if (result == 0) result = TestAudioFrameStep();
        if (result == 0) result = TestBgmVoiceMute();
        DxLib::DxLib_End();
        return result;
    }

    int RunApuLoadCheck()
    {
        if (!InitializeTestAudioBackend()) return 2;
        int result = 0;
        {
            using Clock = std::chrono::steady_clock;
            apps::systems::audio::AudioManager audio;
            const std::wstring path = L"assets/sounds/properties/DemoStage2SoundProperty.json";
            if (!audio.Initialize(path))
                result = 3;
            else
            {
                audio.PlayBgm(L"demo_stage_2_bgm");
                constexpr std::array effects{
                    L"rock_buster_charge", L"rock_buster_bang", L"be_damaged", L"landing_thump"
                };
                int minPending = audio.GetBgmBufferedSamples();
                int emptyChecks = 0, tick = 0;
                auto longestGap = Clock::duration::zero();
                auto lastUpdate = Clock::now();
                const auto start = lastUpdate;
                const auto deadline = start + std::chrono::seconds(12);
                while (Clock::now() < deadline && minPending >= 0)
                {
                    ::Sleep(tick % 60 == 59 ? 35 : 16);
                    DxLib::ProcessMessage();
                    if (tick % 12 == 0) audio.PlaySe(effects[(tick / 12) % effects.size()]);
                    const auto now = Clock::now();
                    longestGap = std::max(longestGap, now - lastUpdate);
                    lastUpdate = now;
                    const int pending = audio.GetBgmBufferedSamples();
                    minPending = std::min(minPending, pending);
                    emptyChecks += pending == 0;
                    audio.Update();
                    ++tick;
                }
                std::ofstream report("apu-load-check.txt");
                report << "checks=" << tick << '\n'
                    << "elapsed_ms=" << std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - start).count() << '\n'
                    << "longest_update_gap_ms=" << std::chrono::duration<double, std::milli>(longestGap).count() << '\n'
                    << "min_buffered_samples=" << minPending << '\n'
                    << "empty_queue_checks=" << emptyChecks << '\n';
                report.flush();
                if (!report) result = 4;
                else if (minPending < 0 || !audio.IsFamiStudioBgmActive()) result = 5;
                else if (emptyChecks > 0) result = 6;
            }
        }
        DxLib::DxLib_End();
        return result;
    }

    int RunSaveStateTests() noexcept
    {
        const bool attached_to_parent_console =
            ::AttachConsole(ATTACH_PARENT_PROCESS) != FALSE;
        if (attached_to_parent_console)
        {
            FILE* console_error{};
            (void)freopen_s(&console_error, "CONOUT$", "w", stderr);
        }

#ifdef _DEBUG
        // Send CRT assertions to stderr so unattended runs cannot wait on a dialog.
        _CrtSetReportMode(_CRT_ASSERT, _CRTDBG_MODE_FILE);
        _CrtSetReportFile(_CRT_ASSERT, _CRTDBG_FILE_STDERR);
#endif

        TestRunner runner{};
        try
        {
            TestApuVoiceArbitration(runner);
            TestBgmRecoveryAtNextNote(runner);
            TestAudioConfiguration(runner);
            TestBgmTransportState(runner);
            TestSePcmLoadFailure(runner);
            TestPageScrollSe(runner);
            TestPausedSeFrame(runner);
            TestSeVoiceMute(runner);
            TestSePcmRestoreBounds(runner);
            TestSeTransportState(runner);
            TestSaveFileEnvelope(runner);
            TestEnemyRestoreBoundaries(runner);
            TestFreeScrollRooms(runner);
            TestClosedRoomEdges(runner);
            TestLayerTransitions(runner);
            TestRoomLayers(runner);
            TestBusterPiercing(runner);
            TestFlyBoy(runner);
            TestEnemyShotSequence(runner);
            TestProjectileAppearanceRestoration(runner);
            TestRestoredChargeInputReconciliation(runner);
            TestCorruptionValidation(runner);
            TestInvalidRestoreIsNonDestructive(runner);
            TestDeterministicContinuation(runner);
        }
        catch (const std::exception& exception)
        {
            (void)exception;
            runner.Check(false, L"unexpected standard exception");
        }
        catch (...)
        {
            runner.Check(false, L"unexpected non-standard exception");
        }
        const int result = runner.Result();
        std::fflush(stderr);
        if (attached_to_parent_console)
        {
            ::FreeConsole();
        }
        return result;
    }
}
