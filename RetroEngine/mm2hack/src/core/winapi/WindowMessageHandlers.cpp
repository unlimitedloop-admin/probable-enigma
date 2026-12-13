#include "pch.h"

#include "WindowMessageHandlers.h"

#include <cstdio>
#include <filesystem>

#include "../resource.h"
#include "apps/resources/ResourceManager.h"
#include "apps/runtime/GameContext.h"
#include "apps/sequence/SequenceManager.h"
#include "apps/systems/audio/AudioManager.h"
#include "config/ConfigUIManager.h"
#include "config/HudConfig.h"
#include "core/assembly/ScreenshotManager.h"
#include "core/GameState.h"
#include "core/GameStateManager.h"
#include "core/overlay/InputConfigOverlay.h"
#include "core/overlay/PauseManager.h"
#include "core/save/SaveData.h"
#include "core/save/SaveSystem.h"
#include "core/ui/SettingsWindow.h"
#include "exceptions/CoreException.h"
#include "exceptions/ErrorLevel.h"
#include "WindowManager.h"

// VC F12 is reserved for use by the debugger, so we use F11 in debug mode.
// For more details, refer to the following page: RegisterHotKey function (winuser.h)
// => https://learn.microsoft.com/en-us/windows/win32/api/winuser/nf-winuser-registerhotkey
#ifdef _DEBUG
constexpr int SCREENSHOT_KEY = VK_F11;
#else
constexpr int SCREENSHOT_KEY = VK_F12;  // Use F12 for screenshots in release mode
#endif

namespace
{
    using namespace mm2hack::core;

    const wchar_t* GetLoadErrorMessage(save::LoadResult result) noexcept
    {
        switch (result)
        {
        case save::LoadResult::FileNotFound:
            return L"No save data exists in the selected slot.";
        case save::LoadResult::Corrupt:
            return L"The save data is corrupted.";
        case save::LoadResult::UnsupportedVersion:
            return L"This save data version is not supported.";
        case save::LoadResult::IncompatibleContent:
            return L"This save data is not compatible with the current game content.";
        case save::LoadResult::IoError:
            return L"The save data could not be read. Check file access and storage.";
        case save::LoadResult::Success:
        default:
            return L"Failed to load game.";
        }
    }

    // Update the state of the save/load slot menu items based on the current save slot
    static void UpdateSlotMenuState(HWND hWnd)
    {
        HMENU hMenu = GetMenu(hWnd);
        int selectedSlot = save::SaveSystem::GetCurrentSlot();
        for (int i = 0; i <= 9; ++i)
        {
            CheckMenuItem(hMenu, ID_SLOT_0 + i, MF_BYCOMMAND | ((i == selectedSlot) ? MF_CHECKED : MF_UNCHECKED));
        }
    }
}

namespace mm2hack::core::winapi
{
    void HandleCreate(HWND hWnd, LPARAM lParam)
    {
        HMENU hMenu = GetMenu(hWnd);
        CheckMenuItem(hMenu, ID_SLOT_0, MF_BYCOMMAND | MF_CHECKED); // Set the first slot as checked by default.
        CheckMenuItem(hMenu, ID_HUD_FRAMECOUNTER,
            config::ConfigUIManager::GetCurrentHudConfig().showFrameTime ? MF_BYCOMMAND | MF_CHECKED : MF_BYCOMMAND | MF_UNCHECKED
        );  // Set the frame time display state based on the HUD configuration.
        CheckMenuItem(hMenu, ID_HUD_FPS,
            config::ConfigUIManager::GetCurrentHudConfig().showFps ? MF_BYCOMMAND | MF_CHECKED : MF_BYCOMMAND | MF_UNCHECKED
        );  // Set the FPS display state based on the HUD configuration.
        CheckMenuItem(hMenu, ID_HUD_SCROLLINGSYNCLINE,
            config::ConfigUIManager::GetCurrentHudConfig().showScrollLine ? MF_BYCOMMAND | MF_CHECKED : MF_BYCOMMAND | MF_UNCHECKED
        );  // Set the scrolling sync line display state based on the HUD configuration.
        CheckMenuItem(hMenu, ID_HUD_PLAYERPOSITION,
            config::ConfigUIManager::GetCurrentHudConfig().showPlayerPosition ? MF_BYCOMMAND | MF_CHECKED : MF_BYCOMMAND | MF_UNCHECKED
        );  // Set the player position display state based on the HUD configuration.
        CheckMenuItem(hMenu, ID_HUD_HITBOXES,
            config::ConfigUIManager::GetCurrentHudConfig().showHitboxes ? MF_BYCOMMAND | MF_CHECKED : MF_BYCOMMAND | MF_UNCHECKED
        );  // Set the hit box outline display state based on the HUD configuration.
    }

    void HandleDestroy(HWND hWnd)
    {
        PostQuitMessage(0);
    }

    void HandleCommand(HWND hWnd, WPARAM wParam)
    {
        using namespace apps::sequence;
        using namespace save;
        using namespace ui;
        auto& seq = SequenceManager::GetInstance();

        auto setGameState = [](GameState state)
        {
            auto& context = apps::runtime::GameContext::GetInstance();
            if (context.IsInitialized() && GameStateManager::GetInstance().Is(GameState::Paused) &&
                state != GameState::Paused)
                context.GetResourceManager().GetAudioManager().Resume();
            GameStateManager::GetInstance().SetState(state);
            WindowManager::GetInstance().UpdateMenuBarState();
        };

        auto shouldConfirmReboot = [&]() -> bool
        {
            int result = MessageBox(
                hWnd,
                L"Reboot sequence?",
                L"mm2hack",
                MB_OKCANCEL | MB_ICONQUESTION | MB_DEFBUTTON2
            );
            return result == IDCANCEL;
        };

        switch (LOWORD(wParam))
        {
        case ID_APP_EXIT:
            PostQuitMessage(0);
            break;

        case ID_FILE_RESET:
            seq.RebootCurrentSequence();
            if (seq.GetCurrentSequenceType() != SequenceType::None)
            {
                // NOTE: Even if a reset command is issued while paused, the system is designed to resume operation.
                setGameState(GameState::Running);
            }
            break;

        case ID_FILE_START:
            if (seq.GetCurrentSequenceType() == SequenceType::Standard)
            {
                if (shouldConfirmReboot())
                {
                    break;
                }
            }
            seq.StartStandardSequence();
            setGameState(GameState::Running);
            break;

        case ID_FILE_START_DEBUG:
            if (seq.GetCurrentSequenceType() == SequenceType::Debug)
            {
                if (shouldConfirmReboot())
                {
                    break;
                }
            }
            seq.StartDebugSequence();
            setGameState(GameState::Running);
            break;

        case ID_FILE_STOP:
            seq.StopCurrentSequence();
            setGameState(GameState::Standby);
            break;

        case ID_FILE_SAVE:
            if (GameStateManager::GetInstance().Is(GameState::Paused))
            {
                SaveData data{};
                const auto path = SaveSystem::GetCurrentSlotFilename();
                if (auto* sequence = seq.GetCurrentSequence(); sequence != nullptr)
                {
                    if (sequence->Save(data) && SaveSystem::Save(path, data))
                    {
                        MessageBox(hWnd, (L"Saved to " + path).c_str(), L"Save", MB_OK);
                        break;
                    }
                }
                MessageBox(hWnd, L"Failed to save game.", L"Error", MB_ICONERROR);
            }
            else
            {
                THROW_EXCEPTION_EX(L"Cannot save while the game is running.", L"WindowManager", exceptions::ErrorLevel::Info);
            }
            break;

        case ID_FILE_LOAD:
            if (GameStateManager::GetInstance().Is(GameState::Paused))
            {
                SaveData data{};
                const auto path = SaveSystem::GetCurrentSlotFilename();
                const LoadResult load_result = SaveSystem::Load(path, data);
                if (load_result != LoadResult::Success)
                {
                    MessageBox(
                        hWnd,
                        GetLoadErrorMessage(load_result),
                        L"Error",
                        MB_OK | MB_ICONERROR);
                    break;
                }
                if (seq.LoadState(data))
                {
                    // The menu only loads while paused. The restored audio can be playing.
                    apps::runtime::GameContext::GetInstance().GetResourceManager().GetAudioManager().Pause();
                    MessageBox(hWnd, (L"Loaded from " + path).c_str(), L"Load", MB_OK);
                    break;
                }
                MessageBox(
                    hWnd,
                    L"The save data is valid, but its game state could not be restored.",
                    L"Error",
                    MB_OK | MB_ICONERROR);
            }
            else
            {
                THROW_EXCEPTION_EX(L"Cannot load while the game is running.", L"WindowManager", exceptions::ErrorLevel::Info);
            }
            break;

        case ID_SLOT_NEXT:
        {
            int nextSlot = (SaveSystem::GetCurrentSlot() + 1) % 10;
            SaveSystem::SetCurrentSlot(nextSlot);
            UpdateSlotMenuState(hWnd);
            break;
        }

        case ID_SLOT_PREVIOUS:
        {
            int prevSlot = (SaveSystem::GetCurrentSlot() + 9) % 10;
            SaveSystem::SetCurrentSlot(prevSlot);
            UpdateSlotMenuState(hWnd);
            break;
        }

        case ID_SLOT_EMPTY:
        {
            // Find the first empty save slot.
            for (int i = 0; i < 10; ++i)
            {
                wchar_t buffer[32];
                swprintf_s(buffer, L"sav/slot%02d.sav", i);

                if (!std::filesystem::exists(buffer))
                {
                    SaveSystem::SetCurrentSlot(i);
                    UpdateSlotMenuState(hWnd);
                    break;
                }
            }
            break;
        }

        case ID_SLOT_0: case ID_SLOT_1: case ID_SLOT_2:
        case ID_SLOT_3: case ID_SLOT_4: case ID_SLOT_5:
        case ID_SLOT_6: case ID_SLOT_7: case ID_SLOT_8: case ID_SLOT_9:
        {
            int selectedSlot = LOWORD(wParam) - ID_SLOT_0;
            SaveSystem::SetCurrentSlot(selectedSlot);
            UpdateSlotMenuState(hWnd);
            break;
        }

        case ID_SCREEN_1X:
            WindowManager::GetInstance().ChangeWindowSize(1.0f);
            break;

        case ID_SCREEN_2X:
            WindowManager::GetInstance().ChangeWindowSize(2.0f);
            break;

        case ID_SCREEN_4X:
            WindowManager::GetInstance().ChangeWindowSize(4.0f);
            break;

        case ID_MENU_GAMEPAD_SETTINGS:
        {
            auto& keyBinding = apps::runtime::GameContext::GetInstance().Joystick().GetKeyBinding();
            auto steps = overlay::BuildStepsFull16();
            overlay::InputConfigOverlay::GetInstance().Open(keyBinding, steps);
            break;
        }

        case ID_MENU_GRAPHICS_SETTINGS:
            // Open the graphics settings window.
            SettingsWindow::OpenTab(hWnd, SettingsWindow::Tab::Graphics);
            break;

        case ID_MENU_SOUND_SETTINGS:
            // Open the sound settings window.
            SettingsWindow::OpenTab(hWnd, SettingsWindow::Tab::Sound);
            break;

        case ID_HUD_FRAMECOUNTER:
        {
            using confUI = config::ConfigUIManager;
            auto& hudConfig = confUI::GetCurrentHudConfig();
            config::HudConfig newConfig = hudConfig;
            newConfig.showFrameTime = !newConfig.showFrameTime;
            confUI::SetCurrentHudConfig(newConfig);

            // Add check/uncheck the HUD => Frame Counter menu item.
            HMENU hMenu = GetMenu(hWnd);
            CheckMenuItem(hMenu, ID_HUD_FRAMECOUNTER, MF_BYCOMMAND | (newConfig.showFrameTime ? MF_CHECKED : MF_UNCHECKED));
            break;
        }

        case ID_HUD_FPS:
        {
            using confUI = config::ConfigUIManager;
            auto& hudConfig = confUI::GetCurrentHudConfig();
            config::HudConfig newConfig = hudConfig;
            newConfig.showFps = !newConfig.showFps;
            confUI::SetCurrentHudConfig(newConfig);

            // Add check/uncheck the HUD => FPS menu item.
            HMENU hMenu = GetMenu(hWnd);
            CheckMenuItem(hMenu, ID_HUD_FPS, MF_BYCOMMAND | (newConfig.showFps ? MF_CHECKED : MF_UNCHECKED));
            break;
        }

        case ID_HUD_SCROLLINGSYNCLINE:
        {
            using confUI = config::ConfigUIManager;
            auto& hudConfig = confUI::GetCurrentHudConfig();
            config::HudConfig newConfig = hudConfig;
            newConfig.showScrollLine = !newConfig.showScrollLine;
            confUI::SetCurrentHudConfig(newConfig);
            // Add check/uncheck the HUD => Scrolling Sync Line menu item.
            HMENU hMenu = GetMenu(hWnd);
            CheckMenuItem(hMenu, ID_HUD_SCROLLINGSYNCLINE, MF_BYCOMMAND | (newConfig.showScrollLine ? MF_CHECKED : MF_UNCHECKED));
            break;
        }

        case ID_HUD_PLAYERPOSITION:
        {
            using confUI = config::ConfigUIManager;
            auto& hudConfig = confUI::GetCurrentHudConfig();
            config::HudConfig newConfig = hudConfig;
            newConfig.showPlayerPosition = !newConfig.showPlayerPosition;
            confUI::SetCurrentHudConfig(newConfig);
            // Add check/uncheck the HUD => Player Position menu item.
            HMENU hMenu = GetMenu(hWnd);
            CheckMenuItem(hMenu, ID_HUD_PLAYERPOSITION, MF_BYCOMMAND | (newConfig.showPlayerPosition ? MF_CHECKED : MF_UNCHECKED));
            break;
        }

        case ID_HUD_HITBOXES:
        {
            using confUI = config::ConfigUIManager;
            auto& hudConfig = confUI::GetCurrentHudConfig();
            config::HudConfig newConfig = hudConfig;
            newConfig.showHitboxes = !newConfig.showHitboxes;
            confUI::SetCurrentHudConfig(newConfig);
            // Add check/uncheck the HUD => Hit boxes menu item.
            HMENU hMenu = GetMenu(hWnd);
            CheckMenuItem(hMenu, ID_HUD_HITBOXES, MF_BYCOMMAND | (newConfig.showHitboxes ? MF_CHECKED : MF_UNCHECKED));
            break;
        }

        case ID_INSERT_CHEATS:
            SettingsWindow::OpenTab(hWnd, SettingsWindow::Tab::Cheats);
            break;

        case ID_SCRIPT_001:
            seq.StartTestSequence(1);
            setGameState(GameState::Running);
            break;

        case ID_SCRIPT_002:
            seq.StartTestSequence(2);
            setGameState(GameState::Running);
            break;

        case ID_SCRIPT_004:
            seq.StartTestSequence(4);
            setGameState(GameState::Running);
            break;

        case ID_SCRIPT_005:
            seq.StartTestSequence(5);
            setGameState(GameState::Running);
            break;

        case ID_SCRIPT_NES_PULSE:
            seq.StartTestSequence(6);
            setGameState(GameState::Running);
            break;
        case ID_SCRIPT_FAMISTUDIO:
            seq.StartTestSequence(7);
            setGameState(GameState::Running);
            break;
        case ID_SCRIPT_FAMISTUDIO_WILY:
            seq.StartTestSequence(8);
            setGameState(GameState::Running);
            break;
        case ID_SCRIPT_APU_PREEMPTION:
            seq.StartTestSequence(9);
            setGameState(GameState::Running);
            break;
        case ID_SCRIPT_FAMISTUDIO_SFX:
            seq.StartTestSequence(10);
            setGameState(GameState::Running);
            break;

        default:
            break;
        }
    }

    void HandlePaint(HWND hWnd)
    {
    }

    void HandleSize(HWND hWnd, WPARAM wParam, LPARAM lParam)
    {
    }

    void HandleKeyDown(HWND hWnd, WPARAM wParam, LPARAM lParam)
    {
        auto& gameContext = apps::runtime::GameContext::GetInstance();
        auto& gameState = GameStateManager::GetInstance();
        auto& windowManager = WindowManager::GetInstance();

        // Handles screenshot key input with consistently high-priority execution.
        if (!(lParam & (static_cast<long long>(1) << 30)) && wParam == SCREENSHOT_KEY)
        {
            assembly::ScreenshotManager::CaptureToPng();
            apps::sequence::SequenceManager::GetInstance().SendFeedback(L"Screenshot taken.");
        }

        // bit 30 = previous key state (1 = down before this message, 0 = was up before).
        const bool isFirstPress = !(lParam & (static_cast<long long>(1) << 30));
        if (!isFirstPress)
        {
            return;
        }

        // Pressing the ESC key immediately triggers a return and transitions the game state,
        // without interference from other key inputs.
        if (wParam == VK_ESCAPE || wParam == VK_PAUSE)
        {
            if (gameState.Is(GameState::Running))
            {
                gameState.SetState(GameState::Paused);
                if (gameContext.IsInitialized())
                {
                    gameContext.GetResourceManager().GetAudioManager().Pause();
                }
            }
            else if (gameState.Is(GameState::Paused))
            {
                gameState.SetState(GameState::Running);
                if (gameContext.IsInitialized())
                {
                    gameContext.GetResourceManager().GetAudioManager().Resume();
                }
            }

            windowManager.UpdateMenuBarState();
            return;
        }

        // If the game is running, we do not handle other key presses.
        if (gameState.Is(GameState::Running))
        {
            return;
        }

        switch (wParam)
        {
        case VK_F1:
            if (GetKeyState(VK_SHIFT) & 0x8000)
            {
                // Handle Shift + F1 key press for starting the debug sequence.
                SendMessage(hWnd, WM_COMMAND, ID_FILE_START_DEBUG, 0);
            }
            else
            {
                // Handle F1 key press for starting the standard sequence.
                SendMessage(hWnd, WM_COMMAND, ID_FILE_START, 0);
            }
            break;

        case 'Q':
            if ((GetKeyState(VK_CONTROL) & 0x8000) && (GetKeyState(VK_SHIFT) & 0x8000))
            {
                // Handle Ctrl + Shift + Q key press for exiting the application.
                SendMessage(hWnd, WM_COMMAND, ID_APP_EXIT, 0);
            }
            break;

        case 'R':
            if (GetKeyState(VK_CONTROL) & 0x8000)
            {
                // Handle Ctrl + R key press for reset the sequence.
                SendMessage(hWnd, WM_COMMAND, ID_FILE_RESET, 0);
            }
            break;

        case 'S':
            if (GetKeyState(VK_CONTROL) & 0x8000)
            {
                // Handle Ctrl + S key press for saving the sequence.
                SendMessage(hWnd, WM_COMMAND, ID_FILE_SAVE, 0);
            }
            break;

        case 'L':
            if (GetKeyState(VK_CONTROL) & 0x8000)
            {
                // Handle Ctrl + L key press for loading the sequence.
                SendMessage(hWnd, WM_COMMAND, ID_FILE_LOAD, 0);
            }
            break;

        case VK_F5:
            // Handle F5 key press for toggling the menu bar.
            windowManager.UpdateMenuBarState();
            break;

        case VK_OEM_102:
            // VK_OEM_102 is the key next to the left Shift key on Japanese keyboards. (backslash key)
            if (gameState.Is(GameState::Paused) && gameContext.IsInitialized())
            {
                // Advance one frame while remaining paused.
                apps::runtime::GameContext::GetInstance().Time().StepOneFrame();
            }
            break;

        default:
            break;
        }
    }

    void HandleKeyUp(HWND hWnd, WPARAM wParam)
    {
    }
}
