//==============================================================================
// 
//  Project: mm2hack
//  SoundSettingsUI.h
// 
//  The layout of the sound settings UI for SettingsWindow.
// 
//==============================================================================
#pragma once

#include <array>
#include <Windows.h>

#include "apps/systems/audio/ApuVoice.h"

namespace mm2hack::core::ui
{
    // The layout of the sound settings UI
    class SoundSettingsUI
    {
    public:
        explicit SoundSettingsUI(HWND parent);

        // Create the controls for the sound settings UI
        void CreateControls();
        // Save the selected settings.
        void SaveSettings() const;

    private:
        void createSlider_(LPCWSTR label, int x, int y, HWND& out_slider) const;    // Helper to create a slider control
        void addSoundSourceOptions_() const;                                        // Populate sound source options in the combo box
        void loadSettings_() const;                                                 // Load settings from config and apply to UI controls

    private:
        HWND _parent;

        HWND _slider_master;
        HWND _slider_bgm;
        HWND _slider_se;
        HWND _check_sound_enabled;
        HWND _combo_source;
        std::array<HWND, apps::systems::audio::kApuVoiceCount> _voiceChecks{};
    };
}
