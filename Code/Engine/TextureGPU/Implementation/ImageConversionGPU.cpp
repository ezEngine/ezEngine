#include <TextureGPU/TextureGPUPCH.h>

#include <Foundation/Configuration/Plugin.h>
#include <Foundation/Configuration/Startup.h>
#include <Foundation/IO/FileSystem/FileSystem.h>
#include <Foundation/Threading/ThreadUtils.h>
#include <Foundation/Utilities/CommandLineUtils.h>
#include <RendererCore/ShaderCompiler/ShaderManager.h>
#include <RendererFoundation/Device/Device.h>
#include <RendererFoundation/Device/DeviceFactory.h>
#include <Texture/Image/ImageConversion.h>
#include <TextureGPU/BlockCompressorGPU.h>
#include <TextureGPU/ImageConversionGPU.h>

namespace
{
  // The negative penalty makes ezImageConversion prefer these conversions over the ones for the CPU
  constexpr float s_fPenalty = -1.0f;

  const ezImageConversionEntry s_GpuConversions[] = {
    ezImageConversionEntry(ezImageFormat::R8G8B8A8_UNORM, ezImageFormat::BC1_UNORM, ezImageConversionFlags::Default, s_fPenalty),
    ezImageConversionEntry(ezImageFormat::R8G8B8A8_UNORM_SRGB, ezImageFormat::BC1_UNORM_SRGB, ezImageConversionFlags::Default, s_fPenalty),
    ezImageConversionEntry(ezImageFormat::R8G8B8A8_UNORM, ezImageFormat::BC2_UNORM, ezImageConversionFlags::Default, s_fPenalty),
    ezImageConversionEntry(ezImageFormat::R8G8B8A8_UNORM_SRGB, ezImageFormat::BC2_UNORM_SRGB, ezImageConversionFlags::Default, s_fPenalty),
    ezImageConversionEntry(ezImageFormat::R8G8B8A8_UNORM, ezImageFormat::BC3_UNORM, ezImageConversionFlags::Default, s_fPenalty),
    ezImageConversionEntry(ezImageFormat::R8G8B8A8_UNORM_SRGB, ezImageFormat::BC3_UNORM_SRGB, ezImageConversionFlags::Default, s_fPenalty),

    ezImageConversionEntry(ezImageFormat::R8_UNORM, ezImageFormat::BC4_UNORM, ezImageConversionFlags::Default, s_fPenalty),
    ezImageConversionEntry(ezImageFormat::R8G8_UNORM, ezImageFormat::BC4_UNORM, ezImageConversionFlags::Default, s_fPenalty),
    ezImageConversionEntry(ezImageFormat::R8G8B8A8_UNORM, ezImageFormat::BC4_UNORM, ezImageConversionFlags::Default, s_fPenalty),
    ezImageConversionEntry(ezImageFormat::R8_SNORM, ezImageFormat::BC4_SNORM, ezImageConversionFlags::Default, s_fPenalty),
    ezImageConversionEntry(ezImageFormat::R8G8_SNORM, ezImageFormat::BC4_SNORM, ezImageConversionFlags::Default, s_fPenalty),
    ezImageConversionEntry(ezImageFormat::R8G8B8A8_SNORM, ezImageFormat::BC4_SNORM, ezImageConversionFlags::Default, s_fPenalty),

    ezImageConversionEntry(ezImageFormat::R8G8_UNORM, ezImageFormat::BC5_UNORM, ezImageConversionFlags::Default, s_fPenalty),
    ezImageConversionEntry(ezImageFormat::R8G8B8A8_UNORM, ezImageFormat::BC5_UNORM, ezImageConversionFlags::Default, s_fPenalty),
    ezImageConversionEntry(ezImageFormat::R8G8_SNORM, ezImageFormat::BC5_SNORM, ezImageConversionFlags::Default, s_fPenalty),
    ezImageConversionEntry(ezImageFormat::R8G8B8A8_SNORM, ezImageFormat::BC5_SNORM, ezImageConversionFlags::Default, s_fPenalty),

    ezImageConversionEntry(ezImageFormat::R32G32B32A32_FLOAT, ezImageFormat::BC6H_UF16, ezImageConversionFlags::Default, s_fPenalty),
    ezImageConversionEntry(ezImageFormat::R32G32B32A32_FLOAT, ezImageFormat::BC6H_SF16, ezImageConversionFlags::Default, s_fPenalty),

    ezImageConversionEntry(ezImageFormat::R8G8B8A8_UNORM, ezImageFormat::BC7_UNORM, ezImageConversionFlags::Default, s_fPenalty),
    ezImageConversionEntry(ezImageFormat::R8G8B8A8_UNORM_SRGB, ezImageFormat::BC7_UNORM_SRGB, ezImageConversionFlags::Default, s_fPenalty),
  };

  constexpr const char* s_szDataDirGroup = "ImageConversionGPU";

  /// Creating a device takes longer than compressing this number of blocks on the CPU.
  constexpr ezUInt32 s_uiMinBlocksToCreateDevice = 32 * 32;

  /// ezResourceManager doesn't load any resources after the high level systems were shut down, until the core systems are restarted.
  bool s_bCanCreateDevice = true;
} // namespace

// clang-format off
EZ_BEGIN_SUBSYSTEM_DECLARATION(TextureGPU, ImageConversionGPU)

  BEGIN_SUBSYSTEM_DEPENDENCIES
    "Foundation",
    "Core"
  END_SUBSYSTEM_DEPENDENCIES

  ON_CORESYSTEMS_STARTUP
  {
    s_bCanCreateDevice = true;
  }

EZ_END_SUBSYSTEM_DECLARATION;
// clang-format on

class ezImageConversion_CompressGPU : public ezImageConversionStepCompressBlocks
{
public:
  ~ezImageConversion_CompressGPU()
  {
    m_pCompressor.Clear();
    DestroyDevice();
  }

  virtual ezArrayPtr<const ezImageConversionEntry> GetSupportedConversions() const override
  {
    return s_GpuConversions;
  }

  virtual ezResult CompressBlocks(ezConstByteBlobPtr source, ezByteBlobPtr target, ezUInt32 uiNumBlocksX, ezUInt32 uiNumBlocksY, ezImageFormat::Enum sourceFormat, ezImageFormat::Enum targetFormat) const override
  {
    const ezImageConversionStepCompressBlocks* pFallback = FindFallback(sourceFormat, targetFormat);

    if (ezThreadUtils::IsMainThread() && !m_bFailed)
    {
      const bool bWorthwhile = m_pCompressor != nullptr || pFallback == nullptr || ezGALDevice::HasDefaultDevice() || uiNumBlocksX * uiNumBlocksY >= s_uiMinBlocksToCreateDevice;

      if (bWorthwhile)
      {
        if (EnsureCompressor().Succeeded() && m_pCompressor->CompressBlocks(source, target, uiNumBlocksX, uiNumBlocksY, sourceFormat, targetFormat).Succeeded())
          return EZ_SUCCESS;

        // Don't try again for every mipmap
        m_bFailed = true;
        ezLog::Warning("GPU texture compression is not available, using the CPU instead.");
      }
    }

    if (pFallback == nullptr)
    {
      ezLog::Error("There is no CPU implementation to compress an image to '{}'.", ezImageFormat::GetName(targetFormat));
      return EZ_FAILURE;
    }

    return pFallback->CompressBlocks(source, target, uiNumBlocksX, uiNumBlocksY, sourceFormat, targetFormat);
  }

private:
  /// Finds the implementation that would be used without this class.
  const ezImageConversionStepCompressBlocks* FindFallback(ezImageFormat::Enum sourceFormat, ezImageFormat::Enum targetFormat) const
  {
    const ezImageConversionStep* pBest = nullptr;
    float fBestPenalty = ezMath::Infinity<float>();

    for (const ezImageConversionStep* pStep = ezImageConversionStep::GetFirstInstance(); pStep != nullptr; pStep = pStep->GetNextInstance())
    {
      if (pStep == this)
        continue;

      for (const ezImageConversionEntry& entry : pStep->GetSupportedConversions())
      {
        if (entry.m_sourceFormat == sourceFormat && entry.m_targetFormat == targetFormat && entry.m_fAdditionalPenalty < fBestPenalty)
        {
          pBest = pStep;
          fBestPenalty = entry.m_fAdditionalPenalty;
        }
      }
    }

    // All steps from an uncompressed to a compressed format have this type
    return static_cast<const ezImageConversionStepCompressBlocks*>(pBest);
  }

  ezResult EnsureCompressor() const
  {
    if (m_pCompressor != nullptr)
      return EZ_SUCCESS;

    if (!ezGALDevice::HasDefaultDevice())
    {
      EZ_SUCCEED_OR_RETURN(CreateDevice());
    }

    if (!ezGALDevice::GetDefaultDevice()->GetCapabilities().m_bHardwareAccelerated)
    {
      ezLog::Info("The graphics device is a software implementation.");
      return EZ_FAILURE;
    }

    m_pCompressor = EZ_DEFAULT_NEW(ezBlockCompressorGPU);
    return EZ_SUCCESS;
  }

  ezResult CreateDevice() const
  {
    if (!s_bCanCreateDevice)
    {
      ezLog::Info("The device can't be created again before the core systems are restarted.");
      return EZ_FAILURE;
    }

    EZ_LOG_BLOCK("Creating device for GPU texture compression");

#if defined(BUILDSYSTEM_DEFAULT_RENDERER)
    constexpr const char* szDefaultRenderer = BUILDSYSTEM_DEFAULT_RENDERER;
#elif defined(BUILDSYSTEM_ENABLE_D3D11_SUPPORT)
    constexpr const char* szDefaultRenderer = "DX11";
#else
    constexpr const char* szDefaultRenderer = "Vulkan";
#endif

    const ezCommandLineUtils* pCmd = ezCommandLineUtils::GetGlobalInstance();
    const ezStringView sRenderer = pCmd->GetStringOption("-renderer", 0, szDefaultRenderer);

    // Same folder as for all other applications, so usually the compiled shaders already exist
    if (ezFileSystem::AddDataDirectory(">sdk/Output/", s_szDataDirGroup, "shadercache", ezDataDirUsage::AllowWrites).Failed() ||
        ezFileSystem::AddDataDirectory(">sdk/Data/Base", s_szDataDirGroup, "base").Failed())
    {
      ezFileSystem::RemoveDataDirectoryGroup(s_szDataDirGroup);
      return EZ_FAILURE;
    }

    const char* szShaderModel = "";
    const char* szShaderCompiler = "";
    ezGALDeviceFactory::GetShaderModelAndCompiler(sRenderer, szShaderModel, szShaderCompiler);

    ezShaderManager::Configure(szShaderModel, true);

    if (ezPlugin::LoadPlugin(szShaderCompiler, ezPluginLoadFlags::PluginIsOptional).Failed())
    {
      ezLog::Warning("Shader compiler plugin '{}' not found.", szShaderCompiler);
    }

    ezGALDeviceCreationDescription desc;
    desc.m_bDebugDevice = pCmd->GetBoolOption("-debugdevice", false);

    m_pDevice = ezGALDeviceFactory::CreateDevice(sRenderer, ezFoundation::GetDefaultAllocator(), desc);

    if (m_pDevice == nullptr || m_pDevice->Init().Failed())
    {
      ezLog::Info("The device could not be initialized.");
      m_pDevice.Clear();
      ezFileSystem::RemoveDataDirectoryGroup(s_szDataDirGroup);
      return EZ_FAILURE;
    }

    ezGALDevice::SetDefaultDevice(m_pDevice.Borrow());
    ezStartup::StartupHighLevelSystems();
    return EZ_SUCCESS;
  }

  void DestroyDevice()
  {
    if (m_pDevice == nullptr)
      return;

    s_bCanCreateDevice = false;
    ezStartup::ShutdownHighLevelSystems();
    ezResourceManager::FreeAllUnusedResources();

    m_pDevice->Shutdown().IgnoreResult();
    m_pDevice.Clear();

    ezFileSystem::RemoveDataDirectoryGroup(s_szDataDirGroup);
  }

  // Only accessed by the main thread
  mutable bool m_bFailed = false;
  mutable ezUniquePtr<ezBlockCompressorGPU> m_pCompressor;
  mutable ezUniquePtr<ezGALDevice> m_pDevice; ///< Only set if the device was created by this class.
};

static ezUniquePtr<ezImageConversion_CompressGPU> s_pConversionStep;

void ezImageConversionGPU::Enable()
{
  if (s_pConversionStep == nullptr)
  {
    s_pConversionStep = EZ_DEFAULT_NEW(ezImageConversion_CompressGPU);
  }
}

void ezImageConversionGPU::Disable()
{
  s_pConversionStep.Clear();
}

bool ezImageConversionGPU::IsEnabled()
{
  return s_pConversionStep != nullptr;
}

EZ_STATICLINK_FILE(TextureGPU, TextureGPU_Implementation_ImageConversionGPU);
