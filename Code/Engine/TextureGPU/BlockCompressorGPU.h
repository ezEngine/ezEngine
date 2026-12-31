#pragma once

#include <Foundation/Containers/DynamicArray.h>
#include <Foundation/SimdMath/SimdVec4f.h>
#include <Foundation/Types/ArrayPtr.h>
#include <Foundation/Types/UniquePtr.h>
#include <RendererCore/Shader/ShaderResource.h>
#include <RendererFoundation/RendererFoundationDLL.h>
#include <RendererFoundation/Resources/ReadbackHelper.h>
#include <Texture/Image/ImageFormat.h>
#include <TextureGPU/TextureGPUDLL.h>

/// Compresses images to the BC1 to BC7 formats with compute shaders.
///
/// Uses the default ezGALDevice and the default ezRenderContext, and compiles the shaders on first use. Therefore the device, the
/// resource manager and the shader manager have to be set up already, see ezImageConversionGPU for applications that don't use a renderer.
///
/// All functions, including the destructor, have to be called from the main thread, while the default device exists.
class EZ_TEXTUREGPU_DLL ezBlockCompressorGPU
{
  EZ_DISALLOW_COPY_AND_ASSIGN(ezBlockCompressorGPU);

public:
  ezBlockCompressorGPU();
  ~ezBlockCompressorGPU();

  /// Whether CompressBlocks() can convert between these two formats.
  static bool IsSupported(ezImageFormat::Enum sourceFormat, ezImageFormat::Enum targetFormat);

  /// Compresses a single 2D image and waits for the result.
  ///
  /// The source has to consist of tightly packed rows and its size has to be a multiple of 4x4 pixels.
  /// Every block is compressed with the goal to minimize the sum of the squared errors of all channels. For sRGB formats this is the error
  /// of the sRGB values.
  ///
  /// BC1 only stores whether a pixel is opaque. As in the CPU implementation, every pixel with an alpha value below 255 becomes transparent.
  ///
  /// This begins and ends one or multiple frames on the device, so it must not be called between ezGALDevice::BeginFrame() and
  /// ezGALDevice::EndFrame().
  ezResult CompressBlocks(ezConstByteBlobPtr source, ezByteBlobPtr target, ezUInt32 uiNumBlocksX, ezUInt32 uiNumBlocksY, ezImageFormat::Enum sourceFormat, ezImageFormat::Enum targetFormat);

private:
  struct FormatInfo;
  static const FormatInfo* FindFormatInfo(ezImageFormat::Enum sourceFormat, ezImageFormat::Enum targetFormat);

  ezResult EnsureBufferSize(ezUInt32 uiSourceSize, ezUInt32 uiTargetSize);
  void DestroyBuffers();

  ezGALDevice* m_pDevice = nullptr;
  ezGALBufferHandle m_hSourceBuffer;
  ezGALBufferHandle m_hTargetBuffer;
  ezUInt32 m_uiSourceBufferSize = 0;
  ezUInt32 m_uiTargetBufferSize = 0;
  ezGALReadbackBufferHelper m_Readback;
  ezDynamicArray<ezSimdVec4f, ezAlignedAllocatorWrapper> m_AlignedSource; ///< Only used for source data that isn't aligned.
};
