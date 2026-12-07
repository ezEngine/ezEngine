#pragma once

#include <Core/System/Window.h>
#include <Foundation/Configuration/CVar.h>
#include <Foundation/System/Screen.h>
#include <GameEngine/GameEngineDLL.h>
#include <RendererFoundation/Descriptors/Enumerations.h>

// The player's choices, saved across runs. These are separate from the engine's CVars, because a single choice
// (e.g. 'Medium') maps to several engine values, see ezAppSettings::ApplySettings().
EZ_GAMEENGINE_DLL extern ezCVarInt cvar_OptionsTextureFiltering;
EZ_GAMEENGINE_DLL extern ezCVarInt cvar_OptionsTextureQuality;
EZ_GAMEENGINE_DLL extern ezCVarInt cvar_OptionsShadowQuality;
EZ_GAMEENGINE_DLL extern ezCVarFloat cvar_OptionsMasterVolume;
EZ_GAMEENGINE_DLL extern ezCVarString cvar_OptionsSoundGroupVolumes;
EZ_GAMEENGINE_DLL extern ezCVarFloat cvar_OptionsUiScale;

/// The logic behind a settings menu: graphics quality, audio volumes and the window configuration.
///
/// Contains no UI. ezRmlUiMainMenuComponent uses it, and a game with its own settings page can use it the same way.
/// For the key bindings see ezInputRebinding.
///
/// Most choices are stored in CVars whose names start with 'Options.' and are saved across runs. ApplySettings() maps
/// them to the engine's own CVars and systems. Some engine CVars (VSync, SSAO, MSAA, render scale) need no mapping,
/// a settings page writes those directly. The window configuration is a file instead, see ApplyWindowSettings().
class EZ_GAMEENGINE_DLL ezAppSettings
{
public:
  /// The entries of 'Options.Graphics.TextureQuality', from 'Very Low' to 'Ultra'.
  static constexpr ezUInt32 NumTextureQualityLevels = 6;

  /// The entries of 'Options.Graphics.ShadowQuality', from 'Low' to 'Ultra'.
  static constexpr ezUInt32 NumShadowQualityLevels = 4;

  /// Maps the 'Options.' CVars to the engine's CVars and systems, including the volume of every sound group that has a saved volume.
  ///
  /// The settings are not applied by the engine at startup. A game calls this once when it starts, and again after a change.
  ///
  /// Must be called from the main thread: changing the texture quality recreates sampler states, which deadlocks when it is done
  /// from the world update (where RmlUi event handlers run). Remember the change and call this at the start of the next frame instead.
  static void ApplySettings();

  /// The UI scale that the player chose, clamped to a sensible range. 1 is the size that the UI documents specify.
  static float GetUiScale();

  /// The volume of one sound group, from 0 to 1. A group without a saved volume has full volume.
  ///
  /// What a sound group name means depends on the sound plugin, see ezSoundInterface::SetSoundGroupVolume().
  static float GetSoundGroupVolume(ezStringView sSoundGroup);

  /// Stores the volume in 'Options.Audio.SoundGroupVolumes'. Takes effect with the next ApplySettings().
  static void SetSoundGroupVolume(ezStringView sSoundGroup, float fVolume);

  /// Whether the GPU supports the MSAA mode for the color and depth formats of the default render pipeline.
  static bool IsMsaaModeSupported(ezGALMSAASampleCount::Enum mode);

  /// The values of the 'Rendering.Pipeline.MSAA' CVar that IsMsaaModeSupported(), ascending. 0 (off) is always first.
  static void GetSupportedMsaaModes(ezDynamicArray<ezInt32>& out_modes);

  /// Maps a value of the 'Rendering.Pipeline.MSAA' CVar to the sample count.
  static ezGALMSAASampleCount::Enum GetMsaaSampleCount(ezInt32 iMsaaMode);

  /// The window modes that a settings page should offer: windowed and borderless fullscreen.
  ///
  /// Exclusive fullscreen changes the display resolution, which can't be applied to an existing window, so it isn't offered.
  static ezArrayPtr<const ezWindowMode::Enum> GetWindowModes();

  /// Turns ezWindowCreationDesc::m_iMonitor (-1 for the primary monitor) into an index into the screens. Returns -1 if there is no such screen.
  static ezInt32 FindScreen(ezArrayPtr<const ezScreenInfo> screens, ezInt32 iMonitor);

  /// The window resolutions to offer for one screen, each listed once, the largest first.
  ///
  /// Only the Windows implementation of ezScreen reports the supported resolutions. Elsewhere, or when iScreen is -1, a list of common resolutions is returned.
  static void GetResolutions(ezArrayPtr<const ezScreenInfo> screens, ezInt32 iScreen, ezDynamicArray<ezSizeU32>& out_resolutions);

  enum class WindowResult
  {
    NoWindow,     ///< There is no main window to configure.
    SaveFailed,   ///< The configuration could not be saved, nothing changed.
    Applied,      ///< Saved and applied to the window.
    AfterRestart, ///< Saved, but this platform can't change an existing window. It takes effect after a restart.
  };

  /// Saves the window configuration to ezGameState::s_sUserWindowConfigFile (which ezGameState prefers over the project's) and applies it to the main window.
  ///
  /// Must be called from the main thread, resizing the window from a worker thread deadlocks.
  static WindowResult ApplyWindowSettings(const ezWindowCreationDesc& desc);

  /// A short text for the player about the result of ApplyWindowSettings().
  static ezStringView GetWindowResultText(WindowResult result);
};
