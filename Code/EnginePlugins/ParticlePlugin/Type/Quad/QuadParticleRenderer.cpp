#include <ParticlePlugin/ParticlePluginPCH.h>

#include <Foundation/Memory/FrameAllocator.h>
#include <ParticlePlugin/Type/Quad/QuadParticleRenderer.h>
#include <RendererCore/Material/MaterialResource.h>
#include <RendererCore/Pipeline/RenderDataBatch.h>
#include <RendererCore/RenderContext/RenderContext.h>
#include <RendererCore/RenderWorld/RenderWorld.h>
#include <RendererFoundation/Device/Device.h>

// clang-format off
EZ_BEGIN_DYNAMIC_REFLECTED_TYPE(ezParticleQuadRenderData, 1, ezRTTINoAllocator)
EZ_END_DYNAMIC_REFLECTED_TYPE;

EZ_BEGIN_DYNAMIC_REFLECTED_TYPE(ezParticleQuadRenderer, 1, ezRTTIDefaultAllocator<ezParticleQuadRenderer>)
EZ_END_DYNAMIC_REFLECTED_TYPE;
// clang-format on

bool ezParticleQuadRenderData::CanBatch(const ezRenderData& other0) const
{
  const auto& other = ezStaticCast<const ezParticleQuadRenderData&>(other0);

  return m_RenderMode == other.m_RenderMode && m_hTexture == other.m_hTexture && m_hCustomMaterial == other.m_hCustomMaterial;
}

//////////////////////////////////////////////////////////////////////////

namespace
{
  template <typename T>
  T* AllocateParticleArray(ezAllocator* pAllocator, ezUInt32 uiCount)
  {
    // the elements are not constructed, so the memory is not touched until particles are written to it
    return static_cast<T*>(pAllocator->Allocate(sizeof(T) * uiCount, 16));
  }

  ezMutex s_ChunkMutex;
  ezParticleQuadChunk* s_pCurrentChunks[2] = {};
  ezUInt64 s_uiChunkSwapCount = 0;
  ezUInt64 s_uiChunkFrame = 0;
} // namespace

ezParticleQuadBuffers::Range ezParticleQuadBuffers::Allocate(Kind kind, ezUInt32 uiCount)
{
  EZ_LOCK(s_ChunkMutex);

  if (s_uiChunkSwapCount != ezFrameAllocator::GetSwapCount() || s_uiChunkFrame != ezRenderWorld::GetFrameCounter())
  {
    s_uiChunkSwapCount = ezFrameAllocator::GetSwapCount();
    s_uiChunkFrame = ezRenderWorld::GetFrameCounter();
    s_pCurrentChunks[0] = nullptr;
    s_pCurrentChunks[1] = nullptr;
  }

  ezParticleQuadChunk* pChunk = s_pCurrentChunks[static_cast<ezUInt32>(kind)];

  if (pChunk == nullptr || pChunk->m_uiNumUsed + uiCount > s_uiChunkCapacity)
  {
    ezAllocator* pAllocator = ezFrameAllocator::GetCurrentAllocator();
    const ezUInt32 uiCapacity = ezMath::Max(uiCount, s_uiChunkCapacity);

    pChunk = EZ_NEW(pAllocator, ezParticleQuadChunk);
    pChunk->m_pBaseData = AllocateParticleArray<ezBaseParticleShaderData>(pAllocator, uiCapacity);

    if (kind == Kind::Billboard)
      pChunk->m_pBillboardData = AllocateParticleArray<ezBillboardQuadParticleShaderData>(pAllocator, uiCapacity);
    else
      pChunk->m_pTangentData = AllocateParticleArray<ezTangentQuadParticleShaderData>(pAllocator, uiCapacity);

    pChunk->m_Parts = EZ_NEW_ARRAY(pAllocator, ezParticleQuadChunk::Part, (uiCapacity + s_uiChunkCapacity - 1) / s_uiChunkCapacity);

    // an oversized chunk is used by a single system only
    if (uiCount <= s_uiChunkCapacity)
    {
      s_pCurrentChunks[static_cast<ezUInt32>(kind)] = pChunk;
    }
  }

  Range range;
  range.m_pChunk = pChunk;
  range.m_uiFirstParticle = pChunk->m_uiNumUsed;
  range.m_pBaseData = pChunk->m_pBaseData + range.m_uiFirstParticle;
  range.m_pBillboardData = pChunk->m_pBillboardData != nullptr ? pChunk->m_pBillboardData + range.m_uiFirstParticle : nullptr;
  range.m_pTangentData = pChunk->m_pTangentData != nullptr ? pChunk->m_pTangentData + range.m_uiFirstParticle : nullptr;

  pChunk->m_uiNumUsed += uiCount;
  return range;
}

//////////////////////////////////////////////////////////////////////////

ezParticleQuadRenderer::ezParticleQuadRenderer()
{
  CreateParticleDataBuffer(m_BaseDataBuffer, sizeof(ezBaseParticleShaderData), ezParticleQuadBuffers::s_uiChunkCapacity);
  CreateParticleDataBuffer(m_BillboardDataBuffer, sizeof(ezBillboardQuadParticleShaderData), ezParticleQuadBuffers::s_uiChunkCapacity);
  CreateParticleDataBuffer(m_TangentDataBuffer, sizeof(ezTangentQuadParticleShaderData), ezParticleQuadBuffers::s_uiChunkCapacity);

  m_hShader = ezResourceManager::LoadResource<ezShaderResource>("Shaders/Particles/DefaultQuadParticle.ezShader");
}

ezParticleQuadRenderer::~ezParticleQuadRenderer()
{
  DestroyParticleDataBuffer(m_BaseDataBuffer);
  DestroyParticleDataBuffer(m_BillboardDataBuffer);
  DestroyParticleDataBuffer(m_TangentDataBuffer);

  if (m_pSystemConstants != nullptr)
  {
    EZ_DEFAULT_DELETE(m_pSystemConstants);
  }

  if (!m_hIndexBuffer.IsInvalidated())
  {
    ezGALDevice* pDevice = ezGALDevice::GetDefaultDevice();
    pDevice->DestroyBuffer(m_hIndexBuffer);
    pDevice->DestroyBuffer(m_hUnusedBillboardData);
    pDevice->DestroyBuffer(m_hUnusedTangentData);
  }
}

void ezParticleQuadRenderer::GetSupportedRenderDataTypes(ezDynamicArray<const ezRTTI*>& out_types) const
{
  out_types.PushBack(ezGetStaticRTTI<ezParticleQuadRenderData>());
}

void ezParticleQuadRenderer::CreateResources() const
{
  if (!m_hIndexBuffer.IsInvalidated())
    return;

  ezGALDevice* pDevice = ezGALDevice::GetDefaultDevice();

  // The indices are 0, 1, 2, ... so that SV_VertexID contains the offset of the first particle of a draw call on all platforms.
  {
    ezDynamicArray<ezUInt32> indices;
    indices.SetCountUninitialized(ezParticleQuadBuffers::s_uiChunkCapacity * 6);

    for (ezUInt32 i = 0; i < indices.GetCount(); ++i)
    {
      indices[i] = i;
    }

    m_hIndexBuffer = pDevice->CreateIndexBuffer(ezGALIndexType::UInt, indices.GetCount(), indices.GetByteArrayPtr());
  }

  // Shaders may declare both buffers, though a chunk has only one of them.
  {
    constexpr ezUInt32 uiNumElements = 1024;

    ezDynamicArray<ezUInt8> zeros;
    zeros.SetCount(uiNumElements * sizeof(ezTangentQuadParticleShaderData));

    ezGALBufferCreationDescription desc;
    desc.m_BufferFlags = ezGALBufferUsageFlags::StructuredBuffer | ezGALBufferUsageFlags::ShaderResource;
    desc.m_uiStructSize = sizeof(ezBillboardQuadParticleShaderData);
    desc.m_uiTotalSize = uiNumElements * desc.m_uiStructSize;
    m_hUnusedBillboardData = pDevice->CreateBuffer(desc, zeros.GetArrayPtr().GetSubArray(0, desc.m_uiTotalSize));

    desc.m_uiStructSize = sizeof(ezTangentQuadParticleShaderData);
    desc.m_uiTotalSize = uiNumElements * desc.m_uiStructSize;
    m_hUnusedTangentData = pDevice->CreateBuffer(desc, zeros.GetArrayPtr().GetSubArray(0, desc.m_uiTotalSize));
  }

  m_pSystemConstants = EZ_DEFAULT_NEW(TempSystemCB, ezRenderContext::GetDefaultInstance());
}

void ezParticleQuadRenderer::UpdateSystemConstants(const ezParticleQuadRenderData* pRenderData) const
{
  SystemConstants constants;
  ezMemoryUtils::ZeroFill(&constants, 1);
  constants.m_Transform = pRenderData->m_GlobalTransform;
  constants.m_fTotalEffectLifeTime = pRenderData->m_TotalEffectLifeTime.AsFloatInSeconds();
  constants.m_fNormalCurvature = pRenderData->m_fNormalCurvature;
  constants.m_fLightDirectionality = pRenderData->m_fLightDirectionality;
  constants.m_fGeometryProximityFadeOut = pRenderData->m_fGeometryProximityFadeOut;
  constants.m_fCameraProximityFadeOut = pRenderData->m_fCameraProximityFadeOut;
  constants.m_fSizeScale = pRenderData->m_fSizeScale;
  constants.m_uiNumVariationsX = pRenderData->m_uiNumVariationsX;
  constants.m_uiNumVariationsY = pRenderData->m_uiNumVariationsY;
  constants.m_uiNumFlipbookAnimationsX = pRenderData->m_uiNumFlipbookAnimationsX;
  constants.m_uiNumFlipbookAnimationsY = pRenderData->m_uiNumFlipbookAnimationsY;
  constants.m_uiTextureAtlasOrientation = static_cast<ezUInt8>(pRenderData->m_TextureAtlasOrientation.GetValue());

  // Only this function writes to the buffer. The storage uploads the content again in every frame on its own.
  if (m_bConstantsWritten && ezMemoryUtils::RawByteCompare(&constants, &m_WrittenConstants, sizeof(SystemConstants)) == 0)
    return;

  m_WrittenConstants = constants;
  m_bConstantsWritten = true;

  m_pSystemConstants->SetGenericData(pRenderData->m_GlobalTransform, pRenderData->m_TotalEffectLifeTime, constants.m_uiNumVariationsX, constants.m_uiNumVariationsY, constants.m_uiNumFlipbookAnimationsX, constants.m_uiNumFlipbookAnimationsY, constants.m_fNormalCurvature, constants.m_fLightDirectionality, constants.m_fGeometryProximityFadeOut, constants.m_fCameraProximityFadeOut, constants.m_uiTextureAtlasOrientation);
  m_pSystemConstants->SetSizeScale(constants.m_fSizeScale);
}

void ezParticleQuadRenderer::UploadChunkPart(ezRenderContext* pRenderContext, ezParticleQuadChunk& ref_chunk, ezUInt32 uiPart) const
{
  const ezUInt32 uiCapacity = ezParticleQuadBuffers::s_uiChunkCapacity;
  const ezUInt32 uiPartStart = uiPart * uiCapacity;
  const ezUInt32 uiPartUsed = ezMath::Min(ref_chunk.m_uiNumUsed - uiPartStart, uiCapacity);

  ezParticleQuadChunk::Part& part = ref_chunk.m_Parts[uiPart];
  if (part.m_uiNumUploaded >= uiPartUsed)
    return;

  if (part.m_uiNumUploaded == 0)
  {
    part.m_hBaseData = m_BaseDataBuffer.GetNewBuffer();
    part.m_hExtraData = ref_chunk.m_pBillboardData != nullptr ? m_BillboardDataBuffer.GetNewBuffer() : m_TangentDataBuffer.GetNewBuffer();
  }

  // Ahead of time updates are executed before all rendering of the frame, so a range must never be written twice.
  const ezUInt32 uiFirst = uiPartStart + part.m_uiNumUploaded;
  const ezUInt32 uiCount = uiPartUsed - part.m_uiNumUploaded;
  ezGALCommandEncoder* pCommandEncoder = pRenderContext->GetCommandEncoder();

  pCommandEncoder->UpdateBuffer(part.m_hBaseData, part.m_uiNumUploaded * sizeof(ezBaseParticleShaderData), ezMakeArrayPtr(ref_chunk.m_pBaseData + uiFirst, uiCount).ToByteArray(), ezGALUpdateMode::AheadOfTime);

  if (ref_chunk.m_pBillboardData != nullptr)
  {
    pCommandEncoder->UpdateBuffer(part.m_hExtraData, part.m_uiNumUploaded * sizeof(ezBillboardQuadParticleShaderData), ezMakeArrayPtr(ref_chunk.m_pBillboardData + uiFirst, uiCount).ToByteArray(), ezGALUpdateMode::AheadOfTime);
  }
  else
  {
    pCommandEncoder->UpdateBuffer(part.m_hExtraData, part.m_uiNumUploaded * sizeof(ezTangentQuadParticleShaderData), ezMakeArrayPtr(ref_chunk.m_pTangentData + uiFirst, uiCount).ToByteArray(), ezGALUpdateMode::AheadOfTime);
  }

  part.m_uiNumUploaded = uiPartUsed;
}

void ezParticleQuadRenderer::RenderBatch(const ezRenderViewContext& renderViewContext, const ezRenderPipelinePass* pPass, const ezRenderDataBatch& batch) const
{
  ezRenderContext* pRenderContext = renderViewContext.m_pRenderContext;
  constexpr ezUInt32 uiCapacity = ezParticleQuadBuffers::s_uiChunkCapacity;

  CreateResources();

  bool bBindShader = true;

  // Bind mesh buffer
  pRenderContext->BindMeshBuffer({}, m_hIndexBuffer, {}, ezGALPrimitiveTopology::Triangles, uiCapacity * 2);

  ezBindGroupBuilder& bindGroupDraw = pRenderContext->GetBindGroup(EZ_GAL_BIND_GROUP_DRAW_CALL);
  bindGroupDraw.BindBuffer("ezParticleSystemConstants", m_pSystemConstants->m_hConstantBuffer);

  // the state that was set for the previous draw call, to only bind what changes
  const ezParticleQuadRenderData* pLastMaterialData = nullptr;
  const ezParticleQuadRenderData* pLastTextureData = nullptr;
  const ezParticleQuadChunk::Part* pBoundPart = nullptr;

  // now render all particle effects of type Quad
  for (auto it = batch.GetIterator<ezParticleQuadRenderData>(0, batch.GetDataCount()); it.IsValid(); ++it)
  {
    const ezParticleQuadRenderData* pRenderData = it;

    if (pRenderData->m_hCustomMaterial.IsValid())
    {
      ezResourceLock<ezMaterialResource> pMat(pRenderData->m_hCustomMaterial, ezResourceAcquireMode::AllowLoadingFallback_NeverFail);
      if (pMat.GetAcquireResult() != ezResourceAcquireResult::Final)
      {
        // skip rendering this particle effect in case the custom material is not yet loaded (or fails to load)
        // otherwise we would get the fallback material, which doesn't work with particle vertex streams
        return;
      }

      if (pLastMaterialData == nullptr || pLastMaterialData->m_hCustomMaterial != pRenderData->m_hCustomMaterial)
      {
        pLastMaterialData = pRenderData;
        pRenderContext->BindMaterial(pRenderData->m_hCustomMaterial);
      }
    }
    else
    {
      if (bBindShader)
      {
        bBindShader = false;
        pLastMaterialData = nullptr;
        pRenderContext->BindShader(m_hShader);
      }

      if (pLastTextureData == nullptr || pLastTextureData->m_hTexture != pRenderData->m_hTexture)
      {
        pLastTextureData = pRenderData;
        bindGroupDraw.BindTexture("ParticleTexture", pRenderData->m_hTexture);
      }
    }

    // always set, a material that got bound may have overridden these
    ConfigureRenderMode(pRenderData, pRenderContext);
    UpdateSystemConstants(pRenderData);

    ezUInt32 uiFirstParticle = pRenderData->m_uiFirstParticle;
    ezUInt32 uiNumParticles = pRenderData->m_uiNumParticles;

    while (uiNumParticles > 0)
    {
      // systems larger than the GPU buffers are drawn in several parts
      ezParticleQuadChunk& chunk = *pRenderData->m_pChunk;
      const ezUInt32 uiPart = uiFirstParticle / uiCapacity;
      const ezUInt32 uiFirstInPart = uiFirstParticle % uiCapacity;
      const ezUInt32 uiNumInPart = ezMath::Min(uiNumParticles, uiCapacity - uiFirstInPart);

      if (chunk.m_uiUploadFrame != ezRenderWorld::GetFrameCounter())
      {
        chunk.m_uiUploadFrame = ezRenderWorld::GetFrameCounter();

        for (ezParticleQuadChunk::Part& part : chunk.m_Parts)
        {
          part.m_uiNumUploaded = 0;
        }

        pBoundPart = nullptr;
      }

      const ezParticleQuadChunk::Part& part = chunk.m_Parts[uiPart];
      if (pBoundPart != &part)
      {
        pBoundPart = &part;
        UploadChunkPart(pRenderContext, chunk, uiPart);

        bindGroupDraw.BindBuffer("particleBaseData", part.m_hBaseData);
        bindGroupDraw.BindBuffer("particleBillboardQuadData", chunk.m_pBillboardData != nullptr ? part.m_hExtraData : m_hUnusedBillboardData);
        bindGroupDraw.BindBuffer("particleTangentQuadData", chunk.m_pTangentData != nullptr ? part.m_hExtraData : m_hUnusedTangentData);
      }

      pRenderContext->DrawMeshBuffer(uiNumInPart * 2, uiFirstInPart * 2).IgnoreResult();

      uiFirstParticle += uiNumInPart;
      uiNumParticles -= uiNumInPart;
    }
  }
}

void ezParticleQuadRenderer::ConfigureRenderMode(const ezParticleQuadRenderData* pRenderData, ezRenderContext* pRenderContext) const
{
  // hashed strings, so that no strings need to be hashed per draw call
  static const ezHashedString sRenderMode = ezMakeHashedString("PARTICLE_RENDER_MODE");
  static const ezHashedString sAdditive = ezMakeHashedString("PARTICLE_RENDER_MODE_ADDITIVE");
  static const ezHashedString sBlended = ezMakeHashedString("PARTICLE_RENDER_MODE_BLENDED");
  static const ezHashedString sOpaque = ezMakeHashedString("PARTICLE_RENDER_MODE_OPAQUE");
  static const ezHashedString sLightingMode = ezMakeHashedString("PARTICLE_LIGHTING_MODE");
  static const ezHashedString sFullbright = ezMakeHashedString("PARTICLE_LIGHTING_MODE_FULLBRIGHT");
  static const ezHashedString sVertexLit = ezMakeHashedString("PARTICLE_LIGHTING_MODE_VERTEX_LIT");
  static const ezHashedString sQuadMode = ezMakeHashedString("PARTICLE_QUAD_MODE");
  static const ezHashedString sBillboard = ezMakeHashedString("PARTICLE_QUAD_MODE_BILLBOARD");
  static const ezHashedString sTangents = ezMakeHashedString("PARTICLE_QUAD_MODE_TANGENTS");
  static const ezHashedString sAxisAligned = ezMakeHashedString("PARTICLE_QUAD_MODE_AXIS_ALIGNED");

  switch (pRenderData->m_RenderMode)
  {
    case ezParticleTypeRenderMode::Additive:
      pRenderContext->SetShaderPermutationVariable(sRenderMode, sAdditive);
      break;
    case ezParticleTypeRenderMode::Blended:
    case ezParticleTypeRenderMode::BlendedForeground:
    case ezParticleTypeRenderMode::BlendedBackground:
      pRenderContext->SetShaderPermutationVariable(sRenderMode, sBlended);
      break;
    case ezParticleTypeRenderMode::Opaque:
      pRenderContext->SetShaderPermutationVariable(sRenderMode, sOpaque);
      break;

    case ezParticleTypeRenderMode::Unused:
    case ezParticleTypeRenderMode::Unused2:
      break;

      EZ_DEFAULT_CASE_NOT_IMPLEMENTED;
  }

  switch (pRenderData->m_LightingMode)
  {
    case ezParticleLightingMode::Fullbright:
      pRenderContext->SetShaderPermutationVariable(sLightingMode, sFullbright);
      break;
    case ezParticleLightingMode::VertexLit:
      pRenderContext->SetShaderPermutationVariable(sLightingMode, sVertexLit);
      break;
  }

  if (sBillboard == pRenderData->m_QuadModePermutation)
    pRenderContext->SetShaderPermutationVariable(sQuadMode, sBillboard);
  else if (sTangents == pRenderData->m_QuadModePermutation)
    pRenderContext->SetShaderPermutationVariable(sQuadMode, sTangents);
  else
    pRenderContext->SetShaderPermutationVariable(sQuadMode, sAxisAligned);
}


EZ_STATICLINK_FILE(ParticlePlugin, ParticlePlugin_Type_Quad_QuadParticleRenderer);
