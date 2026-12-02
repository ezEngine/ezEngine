#include <RendererCore/RendererCorePCH.h>

#include <Foundation/Configuration/CVar.h>
#include <Foundation/Memory/FrameAllocator.h>
#include <Foundation/Profiling/Profiling.h>
#include <RendererCore/Pipeline/ExtractStats.h> // EXPERIMENT instrumentation
#include <RendererCore/Pipeline/ExtractedRenderData.h>
#include <RendererCore/Textures/Texture2DResource.h>
#include <RendererCore/Textures/Texture3DResource.h>
#include <RendererCore/Textures/TextureCubeResource.h>
#include <RendererFoundation/Device/Device.h>
#include <RendererFoundation/Resources/Buffer.h>

ezExtractedRenderData::ezExtractedRenderData() = default;

ezExtractedRenderData::~ezExtractedRenderData()
{
  ezGALDevice* pDevice = ezGALDevice::GetDefaultDevice();

  for (auto& dataPerCategory : m_DataPerCategory)
  {
    pDevice->DestroyBuffer(dataPerCategory.m_hDataOffsetsBuffer);
  }
}

void ezExtractedRenderData::AddSamplerBinding(ezTempHashedString sSlotName, ezGALSamplerStateHandle hSampler)
{
  if (hSampler.IsInvalidated())
    return;
  ezSamplerBinding& sampler = m_SamplerBindings.ExpandAndGetRef();
  sampler.m_sSlotName = sSlotName;
  sampler.m_Sampler.m_hSampler = hSampler;
}

void ezExtractedRenderData::AddBufferBinding(ezTempHashedString sSlotName, ezGALBufferHandle hBuffer, ezGALBufferRange bufferRange, ezEnum<ezGALResourceFormat> overrideTexelBufferFormat)
{
  if (hBuffer.IsInvalidated())
    return;
  ezBufferBinding& buffer = m_BufferBindings.ExpandAndGetRef();
  buffer.m_sSlotName = sSlotName;
  buffer.m_Buffer.m_hBuffer = hBuffer;
  buffer.m_Buffer.m_BufferRange = bufferRange;
  buffer.m_Buffer.m_OverrideTexelBufferFormat = overrideTexelBufferFormat;
}


void ezExtractedRenderData::AddTextureBinding(ezTempHashedString sSlotName, ezGALTextureHandle hTexture, ezGALTextureRange textureRange, ezEnum<ezGALResourceFormat> overrideViewFormat, ezEnum<ezGALTextureType> overrideViewType)
{
  if (hTexture.IsInvalidated())
    return;
  ezTextureBinding& texture = m_TextureBindings.ExpandAndGetRef();
  texture.m_sSlotName = sSlotName;
  texture.m_Texture.m_hTexture = hTexture;
  texture.m_Texture.m_TextureRange = textureRange;
  texture.m_Texture.m_OverrideViewFormat = overrideViewFormat;
  texture.m_Texture.m_OverrideViewType = overrideViewType;
}

void ezExtractedRenderData::AddTextureBinding(ezTempHashedString sSlotName, const ezTexture2DResourceHandle& hTexture, ezResourceAcquireMode acquireMode, ezGALTextureRange textureRange, ezEnum<ezGALResourceFormat> overrideViewFormat, ezEnum<ezGALTextureType> overrideViewType)
{
  if (hTexture.IsValid())
  {
    ezResourceLock<ezTexture2DResource> pTexture(hTexture, acquireMode);
    AddTextureBinding(sSlotName, pTexture->GetGALTexture(), textureRange, overrideViewFormat, overrideViewType);
    AddSamplerBinding(sSlotName, pTexture->GetGALSamplerState());
  }
}

void ezExtractedRenderData::AddTextureBinding(ezTempHashedString sSlotName, const ezTexture3DResourceHandle& hTexture, ezResourceAcquireMode acquireMode, ezGALTextureRange textureRange, ezEnum<ezGALResourceFormat> overrideViewFormat, ezEnum<ezGALTextureType> overrideViewType)
{
  if (hTexture.IsValid())
  {
    ezResourceLock<ezTexture3DResource> pTexture(hTexture, acquireMode);
    AddTextureBinding(sSlotName, pTexture->GetGALTexture(), textureRange, overrideViewFormat, overrideViewType);
    AddSamplerBinding(sSlotName, pTexture->GetGALSamplerState());
  }
}

void ezExtractedRenderData::AddTextureBinding(ezTempHashedString sSlotName, const ezTextureCubeResourceHandle& hTexture, ezResourceAcquireMode acquireMode, ezGALTextureRange textureRange, ezEnum<ezGALResourceFormat> overrideViewFormat, ezEnum<ezGALTextureType> overrideViewType)
{
  if (hTexture.IsValid())
  {
    ezResourceLock<ezTextureCubeResource> pTexture(hTexture, acquireMode);
    AddTextureBinding(sSlotName, pTexture->GetGALTexture(), textureRange, overrideViewFormat, overrideViewType);
    AddSamplerBinding(sSlotName, pTexture->GetGALSamplerState());
  }
}

void ezExtractedRenderData::SortAndBatch()
{
  EZ_PROFILE_SCOPE("ezExtractedRenderData::SortAndBatch");

  for (ezUInt32 i = 0; i < m_DataPerCategory.GetCount(); ++i)
  {
    auto& dataPerCategory = m_DataPerCategory[i];
    if (dataPerCategory.m_SortableRenderData.IsEmpty())
      continue;

    SortAndBatchCategory(dataPerCategory, ezRenderData::Category(i));
  }
}

void ezExtractedRenderData::Clear()
{
  for (auto& dataPerCategory : m_DataPerCategory)
  {
    dataPerCategory.m_Batches.Clear();
    dataPerCategory.m_SortableRenderData.Clear();
    dataPerCategory.m_DataOffsets.Clear();
    dataPerCategory.m_TextureDependencies.Clear();
    dataPerCategory.m_BufferDependencies.Clear();
  }

  m_FrameData.Clear();
  m_ViewTextureDependencies.Clear();
  m_ViewBufferDependencies.Clear();

  m_TextureBindings.Clear();
  m_BufferBindings.Clear();
  m_SamplerBindings.Clear();
}

ezRenderDataBatchList ezExtractedRenderData::GetRenderDataBatchesWithCategory(ezRenderData::Category category) const
{
  if (category.m_uiValue < m_DataPerCategory.GetCount())
  {
    ezRenderDataBatchList list;
    list.m_Batches = m_DataPerCategory[category.m_uiValue].m_Batches;

    return list;
  }

  return ezRenderDataBatchList();
}

ezArrayPtr<const ezRenderDataBatch::SortableRenderData> ezExtractedRenderData::GetRawRenderDataWithCategory(ezRenderData::Category category) const
{
  if (category.m_uiValue < m_DataPerCategory.GetCount())
  {
    return m_DataPerCategory[category.m_uiValue].m_SortableRenderData;
  }

  return {};
}

ezArrayPtr<const ezTextureDependency> ezExtractedRenderData::GetTextureDependenciesWithCategory(ezRenderData::Category category) const
{
  if (category.m_uiValue < m_DataPerCategory.GetCount())
  {
    return m_DataPerCategory[category.m_uiValue].m_TextureDependencies;
  }

  return {};
}

ezArrayPtr<const ezBufferDependency> ezExtractedRenderData::GetBufferDependenciesWithCategory(ezRenderData::Category category) const
{
  if (category.m_uiValue < m_DataPerCategory.GetCount())
  {
    return m_DataPerCategory[category.m_uiValue].m_BufferDependencies;
  }

  return {};
}

const ezRenderData* ezExtractedRenderData::GetFrameData(const ezRTTI* pRtti) const
{
  for (auto pData : m_FrameData)
  {
    if (pData->IsInstanceOf(pRtti))
    {
      return pData;
    }
  }

  return nullptr;
}

#if defined(_MSC_VER) && (defined(_M_X64) || defined(_M_IX86))
#  include <xmmintrin.h>
#  define EZ_RENDERDATA_PREFETCH(ptr) _mm_prefetch(reinterpret_cast<const char*>(ptr), _MM_HINT_T0)
#elif defined(__GNUC__) || defined(__clang__)
#  define EZ_RENDERDATA_PREFETCH(ptr) __builtin_prefetch((ptr), 0, 3)
#else
#  define EZ_RENDERDATA_PREFETCH(ptr)
#endif
ezCVarBool cvar_RenderingRadixSort("Rendering.RadixSort", true, ezCVarFlags::Default, "Sort large render data lists with a radix sort instead of a comparison sort. For comparing performance.");

namespace
{
  /// LSD radix sort by (m_uiSortingKey, m_uiOwner), the same order as RenderDataComparer in SortAndBatchCategory.
  ///
  /// Sorts one byte per pass, least significant first, 16 passes for the 128 bits. Byte positions where all elements have the same value
  /// are skipped, which is common: within a category many render data share their type, material and mesh, and owner IDs share their
  /// upper bits. The scratch buffer comes from the thread's frame allocator.
  template <typename T>
  void RadixSortRenderData(T* pData, ezUInt32 uiCount)
  {
    constexpr ezUInt32 uiNumDigits = 16; // 8 bytes of the owner ID first, then 8 bytes of the sorting key

    auto GetDigit = [](const T& element, ezUInt32 uiDigit) -> ezUInt32
    {
      return uiDigit < 8 ? static_cast<ezUInt32>((element.m_uiOwner >> (uiDigit * 8)) & 0xFF) : static_cast<ezUInt32>((element.m_uiSortingKey >> ((uiDigit - 8) * 8)) & 0xFF);
    };

    // all histograms in one pass over the data
    ezUInt32 histograms[uiNumDigits][256] = {};
    for (ezUInt32 i = 0; i < uiCount; ++i)
    {
      ezUInt64 uiOwner = pData[i].m_uiOwner;
      ezUInt64 uiKey = pData[i].m_uiSortingKey;
      for (ezUInt32 d = 0; d < 8; ++d)
      {
        ++histograms[d][uiOwner & 0xFF];
        ++histograms[d + 8][uiKey & 0xFF];
        uiOwner >>= 8;
        uiKey >>= 8;
      }
    }

    T* pScratch = static_cast<T*>(ezFrameAllocator::GetCurrentThreadAllocator()->Allocate(sizeof(T) * uiCount, alignof(T)));
    T* pSrc = pData;
    T* pDst = pScratch;

    for (ezUInt32 d = 0; d < uiNumDigits; ++d)
    {
      const ezUInt32* pHistogram = histograms[d];
      if (pHistogram[GetDigit(pSrc[0], d)] == uiCount)
        continue; // all elements have the same value here, nothing to do

      ezUInt32 offsets[256];
      ezUInt32 uiSum = 0;
      for (ezUInt32 b = 0; b < 256; ++b)
      {
        offsets[b] = uiSum;
        uiSum += pHistogram[b];
      }

      for (ezUInt32 i = 0; i < uiCount; ++i)
      {
        const T& element = pSrc[i];
        pDst[offsets[GetDigit(element, d)]++] = element;
      }

      ezMath::Swap(pSrc, pDst);
    }

    if (pSrc != pData)
    {
      ezMemoryUtils::Copy(pData, pSrc, uiCount);
    }
  }
} // namespace

void ezExtractedRenderData::SortAndBatchCategory(DataPerCategory& dataPerCategory, ezRenderData::Category category)
{
  struct RenderDataComparer
  {
    EZ_FORCE_INLINE bool Less(const ezRenderDataBatch::SortableRenderData& a, const ezRenderDataBatch::SortableRenderData& b) const
    {
      if (a.m_uiSortingKey != b.m_uiSortingKey)
      {
        return a.m_uiSortingKey < b.m_uiSortingKey;
      }

      return a.m_pRenderData->m_hOwner < b.m_pRenderData->m_hOwner;
    }
  };

  EZ_PROFILE_SCOPE("SortCategory");

  auto& data = dataPerCategory.m_SortableRenderData;

#if EZ_XSTAT_ENABLED
  EZ_SCOPE_EXIT(ezExtractStats::FlushThreadLocal());
#endif

  // Sort
  EZ_XSTAT_BEGIN(sort);
  if (data.GetCount() >= 512 && cvar_RenderingRadixSort)
  {
    // a radix sort makes a few linear passes instead of O(n log n) comparisons, which pays off for large lists
    RadixSortRenderData(data.GetData(), data.GetCount());
  }
  else
  {
    data.Sort(RenderDataComparer());
  }
  EZ_XSTAT_END(Sort, sort);

#if EZ_ENABLED(EZ_COMPILE_FOR_DEBUG)
  for (ezUInt32 i = 1; i < data.GetCount(); ++i)
  {
    EZ_ASSERT_DEBUG(!RenderDataComparer().Less(data[i], data[i - 1]), "Render data is not sorted");
  }
#endif
  EZ_XSTAT_BEGIN(batch);

  const bool bIsStereo = m_Camera.GetCameraMode() == ezCameraMode::Stereo;
  const ezUInt32 uiStereoCorrectionShift = bIsStereo ? 1 : 0;

  // The type of each render data decides whether it has instance data offsets. Checking that per batch instead of per element saves
  // an RTTI walk for every render data.
  auto FillDataOffsets = [&](const ezRenderData* pRenderData, bool bInstanceable)
  {
    if (!bInstanceable)
      return;

    auto pInstanceableRenderData = static_cast<const ezInstanceableRenderData*>(pRenderData);
    const ezUInt32 uiNumInstances = pInstanceableRenderData->m_uiNumInstances;
    const auto& dataOffsets = pInstanceableRenderData->m_DataOffsets;
    for (ezUInt32 uiInstanceIndex = 0; uiInstanceIndex < uiNumInstances; ++uiInstanceIndex)
    {
      auto& instanceDataOffset = dataPerCategory.m_DataOffsets.ExpandAndGetRef();
      instanceDataOffset.m_uiInstance = dataOffsets.m_uiInstance + uiInstanceIndex;
      instanceDataOffset.m_uiCustomInstance = dataOffsets.m_uiCustomInstance + uiInstanceIndex;
      instanceDataOffset.m_uiMaterial = dataOffsets.m_uiMaterial;
      instanceDataOffset.m_uiSkinning = dataOffsets.m_uiSkinning;

      // Stereo rendering uses twice the number of instances so we need to duplicate the data offsets
      if (bIsStereo)
      {
        dataPerCategory.m_DataOffsets.PushBack(instanceDataOffset);
      }
    }
  };

  // Usually one instance per render data, reserving avoids growing the array step by step.
  dataPerCategory.m_DataOffsets.Reserve(data.GetCount() << uiStereoCorrectionShift);

  // Find batches
  const ezRenderData* pCurrentBatchRenderData = data[0].m_pRenderData;
  const ezRTTI* pCurrentBatchType = pCurrentBatchRenderData->GetDynamicRTTI();
  bool bCurrentBatchInstanceable = pCurrentBatchType->IsDerivedFrom<ezInstanceableRenderData>();
  ezUInt32 uiCurrentBatchStartIndex = 0;
  ezUInt32 uiCurrentDataOffsetIndex = 0;
  FillDataOffsets(pCurrentBatchRenderData, bCurrentBatchInstanceable);

  // The render data is scattered in memory, in sorted order every access is likely a cache miss, so fetch a few elements ahead.
  constexpr ezUInt32 uiPrefetchDistance = 8;

  for (ezUInt32 uiRenderDataIndex = 1; uiRenderDataIndex < data.GetCount(); ++uiRenderDataIndex)
  {
    if (uiRenderDataIndex + uiPrefetchDistance < data.GetCount())
    {
      EZ_RENDERDATA_PREFETCH(data[uiRenderDataIndex + uiPrefetchDistance].m_pRenderData);
    }

    const ezRenderData* pRenderData = data[uiRenderDataIndex].m_pRenderData;
    const ezRTTI* pRenderDataType = pRenderData->GetDynamicRTTI();

    if (pRenderDataType != pCurrentBatchType || pRenderData->CanBatch(*pCurrentBatchRenderData) == false)
    {
      auto& batch = dataPerCategory.m_Batches.ExpandAndGetRef();
      batch.m_Data = ezMakeArrayPtr(&data[uiCurrentBatchStartIndex], uiRenderDataIndex - uiCurrentBatchStartIndex);
      batch.m_uiFirstDataOffsetIndex = uiCurrentDataOffsetIndex;
      batch.m_uiInstanceCount = (dataPerCategory.m_DataOffsets.GetCount() - uiCurrentDataOffsetIndex) >> uiStereoCorrectionShift;

      if (pRenderDataType != pCurrentBatchType)
      {
        bCurrentBatchInstanceable = pRenderDataType->IsDerivedFrom<ezInstanceableRenderData>();
      }

      pCurrentBatchRenderData = pRenderData;
      pCurrentBatchType = pRenderDataType;
      uiCurrentBatchStartIndex = uiRenderDataIndex;
      uiCurrentDataOffsetIndex = dataPerCategory.m_DataOffsets.GetCount();
    }

    FillDataOffsets(pRenderData, bCurrentBatchInstanceable);
  }

  auto& batch = dataPerCategory.m_Batches.ExpandAndGetRef();
  batch.m_Data = ezMakeArrayPtr(&data[uiCurrentBatchStartIndex], data.GetCount() - uiCurrentBatchStartIndex);
  batch.m_uiFirstDataOffsetIndex = uiCurrentDataOffsetIndex;
  batch.m_uiInstanceCount = (dataPerCategory.m_DataOffsets.GetCount() - uiCurrentDataOffsetIndex) >> uiStereoCorrectionShift;
  EZ_XSTAT_END(Batch, batch);

  // Create or update data offsets buffer
  if (dataPerCategory.m_DataOffsets.IsEmpty() == false)
  {
#if EZ_XSTAT_ENABLED
    EZ_XSTAT_BEGIN(upload);
    EZ_SCOPE_EXIT(EZ_XSTAT_END(OffsetsUpload, upload));
#endif
    ezGALDevice* pDevice = ezGALDevice::GetDefaultDevice();

    if (!dataPerCategory.m_hDataOffsetsBuffer.IsInvalidated())
    {
      auto& bufferDesc = pDevice->GetBuffer(dataPerCategory.m_hDataOffsetsBuffer)->GetDescription();
      if (bufferDesc.m_uiTotalSize < dataPerCategory.m_DataOffsets.GetCount() * sizeof(ezInstanceableRenderData::DataOffsets))
      {
        pDevice->DestroyBuffer(dataPerCategory.m_hDataOffsetsBuffer);
      }
    }

    const ezUInt32 uiNumDataOffsets = ezMemoryUtils::AlignSize(dataPerCategory.m_DataOffsets.GetCount(), 64u);

    if (dataPerCategory.m_hDataOffsetsBuffer.IsInvalidated())
    {
      dataPerCategory.m_DataOffsets.SetCount(uiNumDataOffsets); // make sure the buffer is large enough

      ezGALBufferCreationDescription bufferDesc;
      bufferDesc.m_uiStructSize = sizeof(ezInstanceableRenderData::DataOffsets);
      bufferDesc.m_uiTotalSize = uiNumDataOffsets * bufferDesc.m_uiStructSize;
      bufferDesc.m_BufferFlags = ezGALBufferUsageFlags::VertexBuffer;
      bufferDesc.m_ResourceAccess.m_bImmutable = false;

      dataPerCategory.m_hDataOffsetsBuffer = pDevice->CreateBuffer(bufferDesc, dataPerCategory.m_DataOffsets.GetByteArrayPtr());

#if EZ_ENABLED(EZ_COMPILE_FOR_DEVELOPMENT)
      ezStringBuilder sb = m_ViewData.m_sName.GetView();
      sb.Append(" - ");
      sb.Append(ezRenderData::GetCategoryName(category).GetView());
      sb.Append(" - Data Offsets");

      pDevice->GetBuffer(dataPerCategory.m_hDataOffsetsBuffer)->SetDebugName(sb);
#endif
    }
    else
    {
      pDevice->UpdateBufferForNextFrame(dataPerCategory.m_hDataOffsetsBuffer, dataPerCategory.m_DataOffsets.GetByteArrayPtr(), 0);
    }

    // Set buffer handle on batches
    for (auto& batch : dataPerCategory.m_Batches)
    {
      batch.m_hDataOffsetsBuffer = dataPerCategory.m_hDataOffsetsBuffer;
    }
  }
}
