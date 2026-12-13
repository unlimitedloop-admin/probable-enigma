#include "pch.h"

#include "ChannelManager.h"

#include "ISoundChannel.h"

namespace mm2hack::apps::systems::audio
{
    ChannelManager::ChannelManager(int defaultChannels)
    {
        for (int i = 0; i < defaultChannels; ++i)
        {
            AddChannel();
        }
    }

    int ChannelManager::AddChannel(std::unique_ptr<ISoundChannel> channel)
    {
        _channels.push_back(std::move(channel));
        int index = static_cast<int>(_channels.size() - 1);
        int total = static_cast<int>(_channels.size());
        //utils::debug_log(L"[ChannelManager] AddChannel: index={}, total={}", index, total);
        return index;
    }

    void ChannelManager::Play(int channelIndex, bool loop)
    {
        if (channelIndex < 0 || channelIndex >= GetChannelCount()) return;
        _channels[channelIndex]->Play(loop);
    }

    void ChannelManager::ReplaceChannel(int channelIndex, std::unique_ptr<ISoundChannel> channel)
    {
        _channels.at(channelIndex) = std::move(channel);
    }

    void ChannelManager::Stop(int channelIndex)
    {
        if (channelIndex < 0 || channelIndex >= GetChannelCount()) return;
        _channels[channelIndex]->Stop();
    }

    void ChannelManager::Pause(int channelIndex)
    {
        if (channelIndex < 0 || channelIndex >= GetChannelCount()) return;
        _channels[channelIndex]->Pause();
    }

    void ChannelManager::PreparePaused(int channelIndex, std::int64_t position)
    {
        if (channelIndex < 0 || channelIndex >= GetChannelCount()) return;
        _channels[channelIndex]->PreparePaused(position);
    }

    void ChannelManager::Resume(int channelIndex, bool loop)
    {
        if (channelIndex < 0 || channelIndex >= GetChannelCount()) return;
        _channels[channelIndex]->Resume(loop);
    }

    void ChannelManager::SetVolume(int channelIndex, int volume)
    {
        if (channelIndex < 0 || channelIndex >= GetChannelCount()) return;
        _channels[channelIndex]->SetVolume(volume);
    }

    int ChannelManager::GetVolume(int channelIndex) const
    {
        if (channelIndex < 0 || channelIndex >= GetChannelCount()) return 0;
        return _channels[channelIndex]->GetVolume();
    }

    bool ChannelManager::IsPlaying(int channelIndex) const
    {
        if (channelIndex < 0 || channelIndex >= GetChannelCount()) return false;
        return _channels[channelIndex]->IsPlaying();
    }

    std::int64_t ChannelManager::GetPositionMilliseconds(int channelIndex) const
    {
        if (channelIndex < 0 || channelIndex >= GetChannelCount()) return 0;
        return _channels[channelIndex]->GetPositionMilliseconds();
    }

    void ChannelManager::SetPositionMilliseconds(int channelIndex, std::int64_t position)
    {
        if (channelIndex < 0 || channelIndex >= GetChannelCount() || position < 0) return;
        _channels[channelIndex]->SetPositionMilliseconds(position);
    }

    void ChannelManager::StartFade(int channelIndex, int targetVolume, int durationFrames)
    {
        if (channelIndex < 0 || channelIndex >= GetChannelCount()) return;
        _channels[channelIndex]->StartFade(targetVolume, durationFrames);
    }

    std::int64_t ChannelManager::GetPositionSamples(int channelIndex, int sampleRate) const
    {
        return _channels.at(channelIndex)->GetPositionSamples(sampleRate);
    }

    void ChannelManager::PreparePausedSamples(int channelIndex, std::int64_t position, int sampleRate)
    {
        _channels.at(channelIndex)->PreparePausedSamples(position, sampleRate);
    }

    void ChannelManager::StopAll()
    {
        for (auto& ch : _channels)
        {
            ch->Stop();
        }
    }

    void ChannelManager::PauseAll()
    {
        for (auto& ch : _channels)
        {
            ch->Pause();
        }
    }

    void ChannelManager::ResumeAll(bool loop)
    {
        for (auto& ch : _channels)
        {
            ch->Resume(loop);
        }
    }

    void ChannelManager::SetAllVolumes(int volume)
    {
        for (auto& ch : _channels)
        {
            ch->SetVolume(volume);
        }
    }

    void ChannelManager::Update()
    {
        for (auto& ch : _channels)
        {
            ch->Update();
        }
    }

    void ChannelManager::EnsureChannelCount(int count)
    {
        while (GetChannelCount() < count)
        {
            AddChannel();
        }
    }

    int ChannelManager::GetHandle(int channelIndex) const
    {
        if (channelIndex < 0 || channelIndex >= GetChannelCount()) return -1;
        return _channels[channelIndex]->GetNativeHandle();
    }

    void ChannelManager::Clear()
    {
        for (auto& ch : _channels)
        {
            ch.reset();     // Stop any playing sound before clearing
        }
        _channels.clear();
    }
}
