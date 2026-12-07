#include <GameEngine/GameEnginePCH.h>

#include <Core/Interfaces/SoundInterface.h>
#include <Foundation/Configuration/Singleton.h>
#include <Foundation/Threading/ThreadUtils.h>
#include <GameEngine/Configuration/AppSettings.h>
#include <GameEngine/GameState/GameState.h>
#include <RendererCore/Pipeline/Passes/SourcePass.h>
#include <RendererCore/RenderContext/RenderContext.h>
#include <RendererCore/Textures/TextureUtils.h>

// defined in ShadowPool.cpp, which has no public header for them
EZ_RENDERERCORE_DLL extern ezCVarInt cvar_RenderingShadowsAtlasSize;
EZ_RENDERERCORE_DLL extern ezCVarInt cvar_RenderingShadowsMaxShadowMapSize;

ezCVarInt cvar_OptionsTextureFiltering("Options.Graphics.TextureFiltering", 4, ezCVarFlags::Save, "Texture filtering, from 0 (nearest) to 6 (anisotropic 16x). Matches ezGALTextureQuality.");
ezCVarInt cvar_OptionsTextureQuality("Options.Graphics.TextureQuality", 5, ezCVarFlags::Save, "Texture quality, from 0 (very low) to 5 (ultra).");
ezCVarInt cvar_OptionsShadowQuality("Options.Graphics.ShadowQuality", 2, ezCVarFlags::Save, "Shadow quality, from 0 (low) to 3 (ultra).");
ezCVarFloat cvar_OptionsMasterVolume("Options.Audio.MasterVolume", 1.0f, ezCVarFlags::Save, "Volume of all sounds, from 0 to 1.");
// The sound groups are only known once a scene is loaded, but CVars must exist before the saved values are read, so all go into one CVar.
ezCVarString cvar_OptionsSoundGroupVolumes("Options.Audio.SoundGroupVolumes", "", ezCVarFlags::Save, "Volumes of the individual sound groups, as a ';' separated list of 'group=volume' pairs.");
ezCVarFloat cvar_OptionsUiScale("Options.UI.Scale", 1.0f, ezCVarFlags::Save, "Size of the menu, 1 being the size that the UI documents specify.");

namespace
{
  // ezShadowPool clamps the max size to a power of two in [64, 2048] and the atlas size to a multiple of it in [max, 8192].
  struct ShadowQualityPreset
  {
    ezUInt32 m_uiMaxShadowMapSize;
    ezUInt32 m_uiAtlasSize;
  };

  constexpr ShadowQualityPreset s_ShadowQualityPresets[] = {
    {256, 2048},  // Low
    {512, 2048},  // Medium
    {1024, 4096}, // High (the engine default)
    {2048, 8192}, // Ultra
  };

  static_assert(EZ_ARRAY_SIZE(s_ShadowQualityPresets) == ezAppSettings::NumShadowQualityLevels);

  // Dropping mips affects every texture, the resolution limit only the large ones.
  struct TextureQualityPreset
  {
    ezUInt32 m_uiDropMips;
    ezUInt32 m_uiMaxResolution;
  };

  constexpr TextureQualityPreset s_TextureQualityPresets[] = {
    {3, 256},   // Very Low
    {2, 512},   // Low
    {1, 1024},  // Medium
    {0, 2048},  // High
    {0, 4096},  // Very High
    {0, 16384}, // Ultra
  };

  static_assert(EZ_ARRAY_SIZE(s_TextureQualityPresets) == ezAppSettings::NumTextureQualityLevels);

  constexpr ezWindowMode::Enum s_WindowModes[] = {
    ezWindowMode::WindowFixedResolution,
    ezWindowMode::FullscreenBorderlessNativeResolution,
  };

  const ezSizeU32 s_FallbackResolutions[] = {
    ezSizeU32(1280, 720),
    ezSizeU32(1600, 900),
    ezSizeU32(1920, 1080),
    ezSizeU32(2560, 1440),
    ezSizeU32(3840, 2160),
  };

  // The index into this array is the value of the 'Rendering.Pipeline.MSAA' CVar
  constexpr ezGALMSAASampleCount::Enum s_MsaaModes[] = {
    ezGALMSAASampleCount::None,
    ezGALMSAASampleCount::TwoSamples,
    ezGALMSAASampleCount::FourSamples,
    ezGALMSAASampleCount::EightSamples,
  };

  /// Calls func(group, volume) for each pair in 'Options.Audio.SoundGroupVolumes'.
  template <typename FUNC>
  void ForEachSavedSoundGroupVolume(FUNC func)
  {
    ezHybridArray<ezStringView, 8> pairs;
    ezStringView(cvar_OptionsSoundGroupVolumes.GetValue().GetData()).Split(false, pairs, ";");

    for (ezStringView sPair : pairs)
    {
      const char* szSeparator = sPair.FindSubString("=");

      if (szSeparator == nullptr)
        continue;

      double fVolume = 1.0;
      if (ezConversionUtils::StringToFloat(ezStringView(szSeparator + 1, sPair.GetEndPointer()), fVolume).Failed())
        continue;

      func(ezStringView(sPair.GetStartPointer(), szSeparator), ezMath::Clamp((float)fVolume, 0.0f, 1.0f));
    }
  }
} // namespace

void ezAppSettings::ApplySettings()
{
  EZ_ASSERT_DEV(ezThreadUtils::IsMainThread(), "The settings can only be applied from the main thread.");

  cvar_RenderingTextureQuality = cvar_OptionsTextureFiltering.GetValue();

  {
    const auto& preset = s_TextureQualityPresets[ezMath::Clamp<ezInt32>(cvar_OptionsTextureQuality, 0, NumTextureQualityLevels - 1)];

    cvar_RenderingTexturesDropMips = preset.m_uiDropMips;
    cvar_RenderingTexturesMaxResolution = preset.m_uiMaxResolution;
  }

  {
    const auto& preset = s_ShadowQualityPresets[ezMath::Clamp<ezInt32>(cvar_OptionsShadowQuality, 0, NumShadowQualityLevels - 1)];

    cvar_RenderingShadowsMaxShadowMapSize = preset.m_uiMaxShadowMapSize;
    cvar_RenderingShadowsAtlasSize = preset.m_uiAtlasSize;
  }

  // without a sound plugin the volumes are only remembered
  if (ezSoundInterface* pSound = ezSingletonRegistry::GetSingletonInstance<ezSoundInterface>())
  {
    pSound->SetMasterChannelVolume(ezMath::Clamp((float)cvar_OptionsMasterVolume, 0.0f, 1.0f));

    ForEachSavedSoundGroupVolume([&](ezStringView sGroup, float fVolume)
      { pSound->SetSoundGroupVolume(sGroup, fVolume); });
  }
}

float ezAppSettings::GetUiScale()
{
  return ezMath::Clamp((float)cvar_OptionsUiScale, 0.5f, 2.0f);
}

float ezAppSettings::GetSoundGroupVolume(ezStringView sSoundGroup)
{
  float fResult = 1.0f;

  ForEachSavedSoundGroupVolume([&](ezStringView sGroup, float fVolume)
    {
      if (sGroup == sSoundGroup)
        fResult = fVolume;
      //
    });

  return fResult;
}

void ezAppSettings::SetSoundGroupVolume(ezStringView sSoundGroup, float fVolume)
{
  if (sSoundGroup.IsEmpty())
    return;

  ezStringBuilder sVolumes;

  // keeps the other groups, also ones that the current scene doesn't know
  ForEachSavedSoundGroupVolume([&](ezStringView sGroup, float fOtherVolume)
    {
      if (sGroup != sSoundGroup)
        sVolumes.AppendFormat("{}{}={}", sVolumes.IsEmpty() ? "" : ";", sGroup, fOtherVolume);
      //
    });

  sVolumes.AppendFormat("{}{}={}", sVolumes.IsEmpty() ? "" : ";", sSoundGroup, ezMath::Clamp(fVolume, 0.0f, 1.0f));

  cvar_OptionsSoundGroupVolumes = sVolumes.GetData();
}

bool ezAppSettings::IsMsaaModeSupported(ezGALMSAASampleCount::Enum mode)
{
  ezBitflags<ezGALResourceFormatSupport> support = ezGALResourceFormatSupport::RenderTarget | ezGALResourceFormatSupport::Texture;

  switch (mode)
  {
    case ezGALMSAASampleCount::None:
      return true;
    case ezGALMSAASampleCount::TwoSamples:
      support.Add(ezGALResourceFormatSupport::MSAA2x);
      break;
    case ezGALMSAASampleCount::FourSamples:
      support.Add(ezGALResourceFormatSupport::MSAA4x);
      break;
    case ezGALMSAASampleCount::EightSamples:
      support.Add(ezGALResourceFormatSupport::MSAA8x);
      break;
    default:
      return false;
  }

  // the color and depth targets of the default render pipeline
  return ezSourcePass::FindFormat(ezRequiredTextureType::Float, ezRequiredTexturePrecision::Bits_16, ezRequiredTextureChannels::Channels_4, support) != ezGALResourceFormat::Invalid &&
         ezSourcePass::FindFormat(ezRequiredTextureType::Depth, ezRequiredTexturePrecision::Bits_24, ezRequiredTextureChannels::Channels_2, support) != ezGALResourceFormat::Invalid;
}

void ezAppSettings::GetSupportedMsaaModes(ezDynamicArray<ezInt32>& out_modes)
{
  out_modes.Clear();

  for (ezUInt32 i = 0; i < EZ_ARRAY_SIZE(s_MsaaModes); ++i)
  {
    if (IsMsaaModeSupported(s_MsaaModes[i]))
    {
      out_modes.PushBack(i);
    }
  }
}

ezGALMSAASampleCount::Enum ezAppSettings::GetMsaaSampleCount(ezInt32 iMsaaMode)
{
  return s_MsaaModes[ezMath::Clamp<ezInt32>(iMsaaMode, 0, EZ_ARRAY_SIZE(s_MsaaModes) - 1)];
}

ezArrayPtr<const ezWindowMode::Enum> ezAppSettings::GetWindowModes()
{
  return s_WindowModes;
}

ezInt32 ezAppSettings::FindScreen(ezArrayPtr<const ezScreenInfo> screens, ezInt32 iMonitor)
{
  if (iMonitor >= 0)
    return iMonitor < (ezInt32)screens.GetCount() ? iMonitor : -1;

  for (ezUInt32 i = 0; i < screens.GetCount(); ++i)
  {
    if (screens[i].m_bIsPrimary)
      return i;
  }

  return -1;
}

void ezAppSettings::GetResolutions(ezArrayPtr<const ezScreenInfo> screens, ezInt32 iScreen, ezDynamicArray<ezSizeU32>& out_resolutions)
{
  out_resolutions.Clear();

  if (iScreen >= 0 && iScreen < (ezInt32)screens.GetCount())
  {
    // each resolution is listed once per bit depth and refresh rate
    for (const auto& res : screens[iScreen].m_SupportedResolutions)
    {
      const ezSizeU32 size(res.m_uiResolutionX, res.m_uiResolutionY);

      if (!out_resolutions.Contains(size))
      {
        out_resolutions.PushBack(size);
      }
    }
  }

  if (out_resolutions.IsEmpty())
  {
    for (const auto& size : s_FallbackResolutions)
    {
      out_resolutions.PushBack(size);
    }
  }

  out_resolutions.Sort([](const ezSizeU32& lhs, const ezSizeU32& rhs)
    { return (lhs.width * lhs.height) > (rhs.width * rhs.height); });
}

ezAppSettings::WindowResult ezAppSettings::ApplyWindowSettings(const ezWindowCreationDesc& desc)
{
  EZ_ASSERT_DEV(ezThreadUtils::IsMainThread(), "The window settings can only be applied from the main thread.");

  ezGameState* pGameState = ezGameState::GetActiveGameState();
  ezWindowPlatformShared* pWindow = pGameState != nullptr ? pGameState->GetMainWindow() : nullptr;

  if (pWindow == nullptr)
    return WindowResult::NoWindow;

  if (desc.SaveToDDL(ezGameState::s_sUserWindowConfigFile).Failed())
    return WindowResult::SaveFailed;

  if (pWindow->Reconfigure(desc).Failed())
    return WindowResult::AfterRestart;

  return WindowResult::Applied;
}

ezStringView ezAppSettings::GetWindowResultText(WindowResult result)
{
  switch (result)
  {
    case WindowResult::NoWindow:
      return "No window to configure.";
    case WindowResult::SaveFailed:
      return "Failed to save the window configuration.";
    case WindowResult::Applied:
      return "Applied.";
    case WindowResult::AfterRestart:
      return "Saved. Takes effect after a restart.";
  }

  return {};
}
