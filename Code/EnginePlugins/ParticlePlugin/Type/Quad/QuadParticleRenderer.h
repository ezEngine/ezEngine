#pragma once

#include <ParticlePlugin/Declarations.h>
#include <ParticlePlugin/Renderer/ParticleRenderer.h>
#include <RendererCore/Pipeline/Declarations.h>
#include <RendererCore/Pipeline/RenderData.h>
#include <RendererFoundation/Resources/BufferPool.h>

#include <RendererCore/../../../Data/Plugins/ParticlePlugin/Shaders/Particles/BillboardQuadParticleShaderData.h>
#include <RendererCore/../../../Data/Plugins/ParticlePlugin/Shaders/Particles/TangentQuadParticleShaderData.h>

/// Render data for quad particles.
class EZ_PARTICLEPLUGIN_DLL ezParticleQuadRenderData final : public ezRenderData
{
  EZ_ADD_DYNAMIC_REFLECTION(ezParticleQuadRenderData, ezRenderData);

public:
  virtual bool CanBatch(const ezRenderData& other) const override;

  ezBorrowedResourceHandle<ezTexture2DResource> m_hTexture;
  ezArrayPtr<ezBaseParticleShaderData> m_BaseParticleData;
  ezArrayPtr<ezBillboardQuadParticleShaderData> m_BillboardParticleData;
  ezArrayPtr<ezTangentQuadParticleShaderData> m_TangentParticleData;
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

/// All members are POD (resource handles are borrowed), so the frame allocator doesn't need to call the destructor.
template <>
struct ezRenderDataNeedsDestructor<ezParticleQuadRenderData>
{
  static constexpr bool value = false;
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
  void ConfigureRenderMode(const ezParticleQuadRenderData* pRenderData, ezRenderContext* pRenderContext) const;

  static const ezUInt32 s_uiParticlesPerBatch = 1024;
  ezGALBufferPool m_BaseDataBuffer;
  ezGALBufferPool m_BillboardDataBuffer;
  ezGALBufferPool m_TangentDataBuffer;
};
