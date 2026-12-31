#include <TextureGPU/TextureGPUPCH.h>

#include <Foundation/Profiling/Profiling.h>
#include <Foundation/Threading/ThreadUtils.h>
#include <RendererCore/RenderContext/RenderContext.h>
#include <RendererFoundation/CommandEncoder/CommandEncoder.h>
#include <RendererFoundation/Device/Device.h>
#include <TextureGPU/BlockCompressorGPU.h>

#include <RendererCore/../../../Data/Base/Shaders/TextureGPU/BlockCompressionConstants.h>

struct ezBlockCompressorGPU::FormatInfo
{
  ezImageFormat::Enum m_SourceFormat;
  ezImageFormat::Enum m_TargetFormat;
  const char* m_szShader;
  const char* m_szPermutationVariable;
  const char* m_szPermutationValue;
  ezUInt8 m_uiSourceType;
  bool m_bSigned;

  /// Larger images are split up. The limits are chosen such that slow GPUs don't run into the timeout of the operating system.
  ezUInt32 m_uiMaxBlocksPerDispatch;
};

namespace
{
  constexpr const char* s_szShaderBC1 = "Shaders/TextureGPU/CompressBC1.ezShader";
  constexpr const char* s_szShaderBC4 = "Shaders/TextureGPU/CompressBC4.ezShader";
  constexpr const char* s_szShaderBC6H = "Shaders/TextureGPU/CompressBC6H.ezShader";
  constexpr const char* s_szShaderBC7 = "Shaders/TextureGPU/CompressBC7.ezShader";

  constexpr const char* s_szColorFormat = "BLOCKCOMPRESSION_COLOR_FORMAT";
  constexpr const char* s_szBC5 = "BLOCKCOMPRESSION_BC5";

  constexpr ezUInt32 s_uiManyBlocks = 64 * 1024;
  constexpr ezUInt32 s_uiFewBlocks = 16 * 1024;
} // namespace

const ezBlockCompressorGPU::FormatInfo* ezBlockCompressorGPU::FindFormatInfo(ezImageFormat::Enum sourceFormat, ezImageFormat::Enum targetFormat)
{
  static const FormatInfo s_FormatInfos[] = {
    {ezImageFormat::R8G8B8A8_UNORM, ezImageFormat::BC1_UNORM, s_szShaderBC1, s_szColorFormat, "BLOCKCOMPRESSION_COLOR_FORMAT_BC1", BLOCKCOMPRESSION_SOURCE_RGBA8, false, s_uiManyBlocks},
    {ezImageFormat::R8G8B8A8_UNORM_SRGB, ezImageFormat::BC1_UNORM_SRGB, s_szShaderBC1, s_szColorFormat, "BLOCKCOMPRESSION_COLOR_FORMAT_BC1", BLOCKCOMPRESSION_SOURCE_RGBA8, false, s_uiManyBlocks},
    {ezImageFormat::R8G8B8A8_UNORM, ezImageFormat::BC2_UNORM, s_szShaderBC1, s_szColorFormat, "BLOCKCOMPRESSION_COLOR_FORMAT_BC2", BLOCKCOMPRESSION_SOURCE_RGBA8, false, s_uiManyBlocks},
    {ezImageFormat::R8G8B8A8_UNORM_SRGB, ezImageFormat::BC2_UNORM_SRGB, s_szShaderBC1, s_szColorFormat, "BLOCKCOMPRESSION_COLOR_FORMAT_BC2", BLOCKCOMPRESSION_SOURCE_RGBA8, false, s_uiManyBlocks},
    {ezImageFormat::R8G8B8A8_UNORM, ezImageFormat::BC3_UNORM, s_szShaderBC1, s_szColorFormat, "BLOCKCOMPRESSION_COLOR_FORMAT_BC3", BLOCKCOMPRESSION_SOURCE_RGBA8, false, s_uiManyBlocks},
    {ezImageFormat::R8G8B8A8_UNORM_SRGB, ezImageFormat::BC3_UNORM_SRGB, s_szShaderBC1, s_szColorFormat, "BLOCKCOMPRESSION_COLOR_FORMAT_BC3", BLOCKCOMPRESSION_SOURCE_RGBA8, false, s_uiManyBlocks},

    {ezImageFormat::R8_UNORM, ezImageFormat::BC4_UNORM, s_szShaderBC4, s_szBC5, "FALSE", BLOCKCOMPRESSION_SOURCE_R8, false, s_uiManyBlocks},
    {ezImageFormat::R8G8_UNORM, ezImageFormat::BC4_UNORM, s_szShaderBC4, s_szBC5, "FALSE", BLOCKCOMPRESSION_SOURCE_RG8, false, s_uiManyBlocks},
    {ezImageFormat::R8G8B8A8_UNORM, ezImageFormat::BC4_UNORM, s_szShaderBC4, s_szBC5, "FALSE", BLOCKCOMPRESSION_SOURCE_RGBA8, false, s_uiManyBlocks},
    {ezImageFormat::R8_SNORM, ezImageFormat::BC4_SNORM, s_szShaderBC4, s_szBC5, "FALSE", BLOCKCOMPRESSION_SOURCE_R8, true, s_uiManyBlocks},
    {ezImageFormat::R8G8_SNORM, ezImageFormat::BC4_SNORM, s_szShaderBC4, s_szBC5, "FALSE", BLOCKCOMPRESSION_SOURCE_RG8, true, s_uiManyBlocks},
    {ezImageFormat::R8G8B8A8_SNORM, ezImageFormat::BC4_SNORM, s_szShaderBC4, s_szBC5, "FALSE", BLOCKCOMPRESSION_SOURCE_RGBA8, true, s_uiManyBlocks},

    {ezImageFormat::R8G8_UNORM, ezImageFormat::BC5_UNORM, s_szShaderBC4, s_szBC5, "TRUE", BLOCKCOMPRESSION_SOURCE_RG8, false, s_uiManyBlocks},
    {ezImageFormat::R8G8B8A8_UNORM, ezImageFormat::BC5_UNORM, s_szShaderBC4, s_szBC5, "TRUE", BLOCKCOMPRESSION_SOURCE_RGBA8, false, s_uiManyBlocks},
    {ezImageFormat::R8G8_SNORM, ezImageFormat::BC5_SNORM, s_szShaderBC4, s_szBC5, "TRUE", BLOCKCOMPRESSION_SOURCE_RG8, true, s_uiManyBlocks},
    {ezImageFormat::R8G8B8A8_SNORM, ezImageFormat::BC5_SNORM, s_szShaderBC4, s_szBC5, "TRUE", BLOCKCOMPRESSION_SOURCE_RGBA8, true, s_uiManyBlocks},

    {ezImageFormat::R32G32B32A32_FLOAT, ezImageFormat::BC6H_UF16, s_szShaderBC6H, nullptr, nullptr, BLOCKCOMPRESSION_SOURCE_RGBA32F, false, s_uiFewBlocks},
    {ezImageFormat::R32G32B32A32_FLOAT, ezImageFormat::BC6H_SF16, s_szShaderBC6H, nullptr, nullptr, BLOCKCOMPRESSION_SOURCE_RGBA32F, true, s_uiFewBlocks},

    {ezImageFormat::R8G8B8A8_UNORM, ezImageFormat::BC7_UNORM, s_szShaderBC7, nullptr, nullptr, BLOCKCOMPRESSION_SOURCE_RGBA8, false, s_uiFewBlocks},
    {ezImageFormat::R8G8B8A8_UNORM_SRGB, ezImageFormat::BC7_UNORM_SRGB, s_szShaderBC7, nullptr, nullptr, BLOCKCOMPRESSION_SOURCE_RGBA8, false, s_uiFewBlocks},
  };

  for (const FormatInfo& info : s_FormatInfos)
  {
    if (info.m_SourceFormat == sourceFormat && info.m_TargetFormat == targetFormat)
      return &info;
  }

  return nullptr;
}

ezBlockCompressorGPU::ezBlockCompressorGPU() = default;

ezBlockCompressorGPU::~ezBlockCompressorGPU()
{
  DestroyBuffers();
}

bool ezBlockCompressorGPU::IsSupported(ezImageFormat::Enum sourceFormat, ezImageFormat::Enum targetFormat)
{
  return FindFormatInfo(sourceFormat, targetFormat) != nullptr;
}

ezResult ezBlockCompressorGPU::CompressBlocks(ezConstByteBlobPtr source, ezByteBlobPtr target, ezUInt32 uiNumBlocksX, ezUInt32 uiNumBlocksY, ezImageFormat::Enum sourceFormat, ezImageFormat::Enum targetFormat)
{
  EZ_PROFILE_SCOPE("ezBlockCompressorGPU::CompressBlocks");
  EZ_ASSERT_DEV(ezThreadUtils::IsMainThread(), "The GPU can only be used from the main thread");

  const FormatInfo* pInfo = FindFormatInfo(sourceFormat, targetFormat);
  if (pInfo == nullptr)
  {
    ezLog::Error("GPU compression from '{}' to '{}' is not supported.", ezImageFormat::GetName(sourceFormat), ezImageFormat::GetName(targetFormat));
    return EZ_FAILURE;
  }

  if (uiNumBlocksX == 0 || uiNumBlocksY == 0)
    return EZ_SUCCESS;

  if (!ezGALDevice::HasDefaultDevice())
  {
    ezLog::Error("GPU compression requires a graphics device.");
    return EZ_FAILURE;
  }

  ezShaderResourceHandle hShader = ezResourceManager::LoadResource<ezShaderResource>(pInfo->m_szShader);
  {
    ezResourceLock<ezShaderResource> pShader(hShader, ezResourceAcquireMode::BlockTillLoaded_NeverFail);
    if (pShader.GetAcquireResult() != ezResourceAcquireResult::Final || !pShader->IsShaderValid())
    {
      ezLog::Error("The shader '{}' could not be loaded.", pInfo->m_szShader);
      return EZ_FAILURE;
    }
  }

  const ezUInt32 uiSourceRowPitch = uiNumBlocksX * 4 * ezImageFormat::GetBitsPerPixel(sourceFormat) / 8;
  const ezUInt32 uiSourceBytesPerBlockRow = uiSourceRowPitch * 4;
  const ezUInt32 uiTargetBytesPerBlockRow = uiNumBlocksX * ezImageFormat::GetBitsPerBlock(targetFormat) / 8;

  EZ_ASSERT_DEV(source.GetCount() == ezUInt64(uiSourceBytesPerBlockRow) * uiNumBlocksY, "Unexpected size of the source data");
  EZ_ASSERT_DEV(target.GetCount() == ezUInt64(uiTargetBytesPerBlockRow) * uiNumBlocksY, "Unexpected size of the target data");

  const ezUInt32 uiMaxRowsPerDispatch = ezMath::Clamp<ezUInt32>(pInfo->m_uiMaxBlocksPerDispatch / uiNumBlocksX, 1u, uiNumBlocksY);

  EZ_SUCCEED_OR_RETURN(EnsureBufferSize(uiSourceBytesPerBlockRow * uiMaxRowsPerDispatch, uiTargetBytesPerBlockRow * uiMaxRowsPerDispatch));

  ezRenderContext* pRenderContext = ezRenderContext::GetDefaultInstance();

  for (ezUInt32 uiFirstRow = 0; uiFirstRow < uiNumBlocksY; uiFirstRow += uiMaxRowsPerDispatch)
  {
    const ezUInt32 uiNumRows = ezMath::Min(uiMaxRowsPerDispatch, uiNumBlocksY - uiFirstRow);
    const ezUInt64 uiSourceOffset = ezUInt64(uiSourceBytesPerBlockRow) * uiFirstRow;
    const ezUInt64 uiTargetOffset = ezUInt64(uiTargetBytesPerBlockRow) * uiFirstRow;
    const ezUInt32 uiTargetSize = uiTargetBytesPerBlockRow * uiNumRows;

    ezBlockCompressionConstants constants;
    constants.NumBlocksX = uiNumBlocksX;
    constants.NumBlocksY = uiNumRows;
    constants.SourceRowPitch = uiSourceRowPitch;
    constants.SourceType = pInfo->m_uiSourceType;
    constants.IsSigned = pInfo->m_bSigned ? 1 : 0;

    ezConstByteArrayPtr sourceData(source.GetPtr() + uiSourceOffset, uiSourceBytesPerBlockRow * uiNumRows);

    // Buffer updates require aligned data. The faces and array slices of an image with mipmaps usually aren't, because they directly follow
    // the smallest mipmap of the previous one.
    if (!ezMemoryUtils::IsAligned(sourceData.GetPtr(), 16))
    {
      // All supported formats use at least 16 bytes per block, so the size is a multiple of the element size
      m_AlignedSource.SetCountUninitialized(sourceData.GetCount() / sizeof(ezSimdVec4f));
      ezMemoryUtils::RawByteCopy(m_AlignedSource.GetData(), sourceData.GetPtr(), sourceData.GetCount());
      sourceData = m_AlignedSource.GetByteArrayPtr();
    }

    ezResult result = EZ_SUCCESS;

    m_pDevice->BeginFrame();
    ezGALCommandEncoder* pEncoder = m_pDevice->BeginCommands("Compress Blocks");

    pEncoder->UpdateBuffer(m_hSourceBuffer, 0, sourceData, ezGALUpdateMode::AheadOfTime);
    pEncoder->BufferBarrier(m_hTargetBuffer, ezGALResourceState::Default, ezGALResourceState::UnorderedAccess);

    pRenderContext->BeginCompute("Compress Blocks");
    {
      pRenderContext->BindShader(hShader);
      if (pInfo->m_szPermutationVariable != nullptr)
      {
        pRenderContext->SetShaderPermutationVariable(pInfo->m_szPermutationVariable, ezTempHashedString(pInfo->m_szPermutationValue));
      }

      ezBindGroupBuilder& bindGroup = pRenderContext->GetBindGroup(EZ_GAL_BIND_GROUP_DRAW_CALL);
      bindGroup.BindBuffer("SourcePixels", m_hSourceBuffer);
      bindGroup.BindBuffer("TargetBlocks", m_hTargetBuffer);
      pRenderContext->SetPushConstants("ezBlockCompressionConstants", constants);

      result = pRenderContext->Dispatch(uiNumBlocksX, uiNumRows);
    }
    pRenderContext->EndCompute();

    pEncoder->BufferBarrier(m_hTargetBuffer, ezGALResourceState::UnorderedAccess, ezGALResourceState::CopySource);

    if (result.Succeeded())
    {
      m_Readback.ReadbackBuffer(*pEncoder, m_hTargetBuffer);
    }

    pEncoder->BufferBarrier(m_hTargetBuffer, ezGALResourceState::CopySource, ezGALResourceState::Default);

    if (result.Succeeded())
    {
      result = EZ_FAILURE;

      if (m_Readback.GetReadbackResult(ezTime::MakeFromMinutes(1)) == ezGALAsyncResult::Ready)
      {
        ezArrayPtr<const ezUInt8> memory;
        ezReadbackBufferLock lock = m_Readback.LockBuffer(memory);

        if (lock && memory.GetCount() >= uiTargetSize)
        {
          ezMemoryUtils::RawByteCopy(target.GetPtr() + uiTargetOffset, memory.GetPtr(), uiTargetSize);
          result = EZ_SUCCESS;
        }
      }
    }

    m_pDevice->EndCommands(pEncoder);
    m_pDevice->EndFrame();

    if (result.Failed())
    {
      ezLog::Error("Compressing an image to '{}' on the GPU failed.", ezImageFormat::GetName(targetFormat));
      return EZ_FAILURE;
    }
  }

  return EZ_SUCCESS;
}

ezResult ezBlockCompressorGPU::EnsureBufferSize(ezUInt32 uiSourceSize, ezUInt32 uiTargetSize)
{
  if (m_pDevice != nullptr && uiSourceSize <= m_uiSourceBufferSize && uiTargetSize <= m_uiTargetBufferSize)
    return EZ_SUCCESS;

  // Mipmaps are typically compressed from the largest to the smallest one, so the buffers are usually only created once
  uiSourceSize = ezMath::Max(uiSourceSize, m_uiSourceBufferSize);
  uiTargetSize = ezMath::Max(uiTargetSize, m_uiTargetBufferSize);

  DestroyBuffers();

  m_pDevice = ezGALDevice::GetDefaultDevice();

  ezGALBufferCreationDescription desc;
  desc.m_uiTotalSize = uiSourceSize;
  desc.m_BufferFlags = ezGALBufferUsageFlags::ByteAddressBuffer | ezGALBufferUsageFlags::ShaderResource;
  desc.m_ResourceAccess.m_bImmutable = false;
  m_hSourceBuffer = m_pDevice->CreateBuffer(desc);

  desc.m_uiTotalSize = uiTargetSize;
  desc.m_uiStructSize = sizeof(ezUInt32);
  desc.m_BufferFlags = ezGALBufferUsageFlags::StructuredBuffer | ezGALBufferUsageFlags::ShaderResource | ezGALBufferUsageFlags::UnorderedAccess;
  m_hTargetBuffer = m_pDevice->CreateBuffer(desc);

  if (m_hSourceBuffer.IsInvalidated() || m_hTargetBuffer.IsInvalidated())
  {
    ezLog::Error("Failed to create the buffers for the GPU compression.");
    DestroyBuffers();
    return EZ_FAILURE;
  }

  m_uiSourceBufferSize = uiSourceSize;
  m_uiTargetBufferSize = uiTargetSize;
  return EZ_SUCCESS;
}

void ezBlockCompressorGPU::DestroyBuffers()
{
  if (m_pDevice == nullptr)
    return;

  m_Readback.Reset();

  if (!m_hSourceBuffer.IsInvalidated())
  {
    m_pDevice->DestroyBuffer(m_hSourceBuffer);
    m_hSourceBuffer.Invalidate();
  }

  if (!m_hTargetBuffer.IsInvalidated())
  {
    m_pDevice->DestroyBuffer(m_hTargetBuffer);
    m_hTargetBuffer.Invalidate();
  }

  m_uiSourceBufferSize = 0;
  m_uiTargetBufferSize = 0;
  m_pDevice = nullptr;
}
