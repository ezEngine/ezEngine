#pragma once

#include <ParticlePlugin/Declarations.h>
#include <ParticlePlugin/Renderer/ParticleRenderer.h>
#include <RendererCore/Pipeline/Declarations.h>
#include <RendererCore/Pipeline/RenderData.h>
#include <RendererFoundation/Resources/BufferPool.h>

#include <RendererCore/../../../Data/Plugins/ParticlePlugin/Shaders/Particles/BillboardQuadParticleShaderData.h>
#include <RendererCore/../../../Data/Plugins/ParticlePlugin/Shaders/Particles/TangentQuadParticleShaderData.h>

/// Particle data of many quad particle systems, which is uploaded to the GPU at once.
///
/// Created by ezParticleQuadBuffers, lives in the frame allocator.
struct ezParticleQuadChunk
{
  /// The GPU buffers for up to ezParticleQuadBuffers::s_uiChunkCapacity particles.
  struct Part
  {
    ezGALBufferHandle m_hBaseData;
    ezGALBufferHandle m_hExtraData; ///< Billboard or tangent data.
    ezUInt32 m_uiNumUploaded = 0;
  };

  ezBaseParticleShaderData* m_pBaseData = nullptr;
  ezBillboardQuadParticleShaderData* m_pBillboardData = nullptr; ///< Only set in billboard chunks.
  ezTangentQuadParticleShaderData* m_pTangentData = nullptr;     ///< Only set in tangent chunks.
  ezUInt32 m_uiNumUsed = 0;
  ezArrayPtr<Part> m_Parts;                                      ///< More than one only for a system that is larger than a regular chunk.

  ezUInt64 m_uiUploadFrame = ezInvalidIndex;                     ///< The frame in which m_Parts was filled, only used by the renderer.
};

/// Hands out ranges for the particle data of quad particle systems.
class ezParticleQuadBuffers
{
public:
  static constexpr ezUInt32 s_uiChunkCapacity = 32768;

  enum class Kind
  {
    Billboard,
    Tangent,
  };

  struct Range
  {
    ezParticleQuadChunk* m_pChunk = nullptr;
    ezUInt32 m_uiFirstParticle = 0;
    ezBaseParticleShaderData* m_pBaseData = nullptr;
    ezBillboardQuadParticleShaderData* m_pBillboardData = nullptr;
    ezTangentQuadParticleShaderData* m_pTangentData = nullptr;
  };

  /// Reserves room for uiCount particles, valid as long as other frame allocator memory of this frame. Thread safe.
  static Range Allocate(Kind kind, ezUInt32 uiCount);
};

/// Render data for quad particles.
class EZ_PARTICLEPLUGIN_DLL ezParticleQuadRenderData final : public ezRenderData
{
  EZ_ADD_DYNAMIC_REFLECTION(ezParticleQuadRenderData, ezRenderData);

public:
  EZ_RENDERDATA_NO_DESTRUCTOR(ezParticleQuadRenderData);

  virtual bool CanBatch(const ezRenderData& other) const override;

  ezBorrowedResourceHandle<ezTexture2DResource> m_hTexture;
  ezParticleQuadChunk* m_pChunk = nullptr;
  ezUInt32 m_uiFirstParticle = 0; ///< Index of the first particle inside m_pChunk.
  ezUInt32 m_uiNumParticles = 0;
  ezTransform m_GlobalTransform;
  ezTime m_TotalEffectLifeTime;
  float m_fSizeScale = 1.0f; ///< The uniform scale of the effect, for the particle size, where m_GlobalTransform doesn't apply it.
  ezUInt8 m_uiNumVariationsX = 1;
  ezUInt8 m_uiNumVariationsY = 1;
  ezUInt8 m_uiNumFlipbookAnimationsX = 1;
  ezUInt8 m_uiNumFlipbookAnimationsY = 1;
  ezEnum<ezParticleTextureAtlasOrientation> m_TextureAtlasOrientation;
  ezEnum<ezParticleTypeRenderMode> m_RenderMode;
  ezEnum<ezParticleLightingMode> m_LightingMode;

  ezTempHashedString m_QuadModePermutation;

  float m_fNormalCurvature = 0.5f;
  float m_fLightDirectionality = 0.5f;
  float m_fGeometryProximityFadeOut = 0.1f;
  float m_fCameraProximityFadeOut = 0.5f;
  ezBorrowedResourceHandle<ezMaterialResource> m_hCustomMaterial;
};

/// Renderer for quad particle systems.
class EZ_PARTICLEPLUGIN_DLL ezParticleQuadRenderer final : public ezParticleRenderer
{
  EZ_ADD_DYNAMIC_REFLECTION(ezParticleQuadRenderer, ezParticleRenderer);
  EZ_DISALLOW_COPY_AND_ASSIGN(ezParticleQuadRenderer);

public:
  ezParticleQuadRenderer();
  ~ezParticleQuadRenderer();

  virtual void GetSupportedRenderDataTypes(ezDynamicArray<const ezRTTI*>& out_types) const override;
  virtual void RenderBatch(const ezRenderViewContext& renderContext, const ezRenderPipelinePass* pPass, const ezRenderDataBatch& batch) const override;


protected:
  /// The values that are written into the system constant buffer.
  struct SystemConstants
  {
    ezTransform m_Transform;
    float m_fTotalEffectLifeTime;
    float m_fNormalCurvature;
    float m_fLightDirectionality;
    float m_fGeometryProximityFadeOut;
    float m_fCameraProximityFadeOut;
    float m_fSizeScale;
    ezUInt8 m_uiNumVariationsX;
    ezUInt8 m_uiNumVariationsY;
    ezUInt8 m_uiNumFlipbookAnimationsX;
    ezUInt8 m_uiNumFlipbookAnimationsY;
    ezUInt8 m_uiTextureAtlasOrientation;
    ezUInt8 m_Padding[3];
  };

  void CreateResources() const;
  void UpdateSystemConstants(const ezParticleQuadRenderData* pRenderData) const;
  void UploadChunkPart(ezRenderContext* pRenderContext, ezParticleQuadChunk& ref_chunk, ezUInt32 uiPart) const;
  void ConfigureRenderMode(const ezParticleQuadRenderData* pRenderData, ezRenderContext* pRenderContext) const;

  ezGALBufferPool m_BaseDataBuffer;
  ezGALBufferPool m_BillboardDataBuffer;
  ezGALBufferPool m_TangentDataBuffer;

  // created on first use
  mutable ezGALBufferHandle m_hIndexBuffer;
  mutable ezGALBufferHandle m_hUnusedBillboardData; ///< Bound where a chunk has no billboard data.
  mutable ezGALBufferHandle m_hUnusedTangentData;   ///< Bound where a chunk has no tangent data.
  mutable TempSystemCB* m_pSystemConstants = nullptr;

  mutable SystemConstants m_WrittenConstants;
  mutable bool m_bConstantsWritten = false;
};
