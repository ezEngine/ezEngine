#pragma once

#include <RendererCore/Declarations.h>
#include <RendererCore/Pipeline/RenderPipelinePass.h>
#include <RendererCore/Shader/ConstantBufferStorage.h>
#include <RendererCore/Shader/ShaderResource.h>

/// Render pass that applies a sharpening to an input texture.
///
/// Based on: https://github.com/GPUOpen-Effects/FidelityFX-CAS
/// This algorithm targets an even level of sharpness across the texture, taking into consideration the contrast of areas.
/// Output has the same format as the input.
class EZ_RENDERERCORE_DLL ezContrastAdaptiveSharpeningPass : public ezRenderPipelinePass
{
  EZ_ADD_DYNAMIC_REFLECTION(ezContrastAdaptiveSharpeningPass, ezRenderPipelinePass);

public:
  ezContrastAdaptiveSharpeningPass();
  ~ezContrastAdaptiveSharpeningPass();

  virtual ezStatus AddRenderPasses(const ezViewData& viewData, const ezCamera& camera, ezRenderGraph& ref_graph, const ezArrayPtr<const ezRenderPipelinePinConnection> inputs, ezArrayPtr<ezRenderPipelinePinConnection> outputs) override;
  virtual ezResult Serialize(ezStreamWriter& inout_stream) const override;
  virtual ezResult Deserialize(ezStreamReader& inout_stream) override;

  void SetStrength(float fSharpeningStrength); ///< Sets the sharpening strength.
  float GetStrength() const;                   ///< Returns the current sharpening strength.

protected:
  ezRenderPipelineNodeInputPin m_PinInput;   ///< Input texture to sharpen.
  ezRenderPipelineNodeOutputPin m_PinOutput; ///< Sharpened output texture.

  float m_fSharpeningStrength = 0.2f;              ///< Sharpening strength.
  ezConstantBufferStorageHandle m_hSharpeningCB;   ///< Constant buffer for sharpening parameters.
  ezShaderResourceHandle m_hShader;                ///< Sharpening shader.
};
