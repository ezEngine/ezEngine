#include <RendererCore/RendererCorePCH.h>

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
  data.Sort(RenderDataComparer());
  EZ_XSTAT_END(Sort, sort);
  EZ_XSTAT_BEGIN(batch);

  const bool bIsStereo = m_Camera.GetCameraMode() == ezCameraMode::Stereo;
  const ezUInt32 uiStereoCorrectionShift = bIsStereo ? 1 : 0;

  auto FillDataOffsets = [&](const ezRenderData* pRenderData, const ezRTTI* pType)
  {
    if (!pType->IsDerivedFrom<ezInstanceableRenderData>())
      return;

    auto pInstanceableRenderData = static_cast<const ezInstanceableRenderData*>(pRenderData);
    if (pInstanceableRenderData->m_uiNumInstances > 0)
    {
      auto& dataOffsets = pInstanceableRenderData->m_DataOffsets;
      for (ezUInt32 uiInstanceIndex = 0; uiInstanceIndex < pInstanceableRenderData->m_uiNumInstances; ++uiInstanceIndex)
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
    }
  };

  // Find batches
  const ezRenderData* pCurrentBatchRenderData = data[0].m_pRenderData;
  const ezRTTI* pCurrentBatchType = pCurrentBatchRenderData->GetDynamicRTTI();
  ezUInt32 uiCurrentBatchStartIndex = 0;
  ezUInt32 uiCurrentDataOffsetIndex = 0;
  FillDataOffsets(pCurrentBatchRenderData, pCurrentBatchType);

  for (ezUInt32 uiRenderDataIndex = 1; uiRenderDataIndex < data.GetCount(); ++uiRenderDataIndex)
  {
    const ezRenderData* pRenderData = data[uiRenderDataIndex].m_pRenderData;
    const ezRTTI* pRenderDataType = pRenderData->GetDynamicRTTI();

    if (pRenderDataType != pCurrentBatchType || pRenderData->CanBatch(*pCurrentBatchRenderData) == false)
    {
      auto& batch = dataPerCategory.m_Batches.ExpandAndGetRef();
      batch.m_Data = ezMakeArrayPtr(&data[uiCurrentBatchStartIndex], uiRenderDataIndex - uiCurrentBatchStartIndex);
      batch.m_uiFirstDataOffsetIndex = uiCurrentDataOffsetIndex;
      batch.m_uiInstanceCount = (dataPerCategory.m_DataOffsets.GetCount() - uiCurrentDataOffsetIndex) >> uiStereoCorrectionShift;

      pCurrentBatchRenderData = pRenderData;
      pCurrentBatchType = pRenderDataType;
      uiCurrentBatchStartIndex = uiRenderDataIndex;
      uiCurrentDataOffsetIndex = dataPerCategory.m_DataOffsets.GetCount();
    }

    FillDataOffsets(pRenderData, pRenderDataType);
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
