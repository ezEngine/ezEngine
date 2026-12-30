#include <RendererCore/RendererCorePCH.h>

#include <Foundation/IO/TypeVersionContext.h>
#include <RendererCore/Pipeline/Passes/ContrastAdaptiveSharpeningPass.h>
#include <RendererCore/Pipeline/View.h>
#include <RendererCore/RenderContext/RenderContext.h>

#include <Core/Graphics/Geometry.h>
#include <RendererCore/../../../Data/Base/Shaders/Pipeline/ContrastAdaptiveSharpeningConstants.h>

// clang-format off
EZ_BEGIN_DYNAMIC_REFLECTED_TYPE(ezContrastAdaptiveSharpeningPass, 1, ezRTTIDefaultAllocator<ezContrastAdaptiveSharpeningPass>)
{
  EZ_BEGIN_PROPERTIES
  {
    EZ_MEMBER_PROPERTY("Input", m_PinInput),
    EZ_MEMBER_PROPERTY("Output", m_PinOutput),
    EZ_ACCESSOR_PROPERTY("SharpeningStrength", GetStrength, SetStrength)->AddAttributes(new ezDefaultValueAttribute(0.2f),new ezClampValueAttribute(0, 1.5f)),
  }
  EZ_END_PROPERTIES;
  EZ_BEGIN_ATTRIBUTES
  {
    new ezCategoryAttribute("Post Processing")
  }
  EZ_END_ATTRIBUTES;
}
EZ_END_DYNAMIC_REFLECTED_TYPE;
// clang-format on

ezContrastAdaptiveSharpeningPass::ezContrastAdaptiveSharpeningPass()
  : ezRenderPipelinePass("Contrast Adaptive Sharpening Pass")

{
  
    // Load shader.
    m_hShader = ezResourceManager::LoadResource<ezShaderResource>("Shaders/Pipeline/ContrastAdaptiveSharpening.ezShader");
    EZ_ASSERT_DEV(m_hShader.IsValid(), "Could not load sharpening shader!");
 

  {
    m_hSharpeningCB = ezRenderContext::CreateConstantBufferStorage<ezContrastAdaptiveSharpeningConstants>();
  }
}

ezContrastAdaptiveSharpeningPass::~ezContrastAdaptiveSharpeningPass()
{
  ezRenderContext::DeleteConstantBufferStorage(m_hSharpeningCB);
}

ezStatus ezContrastAdaptiveSharpeningPass::AddRenderPasses(const ezViewData& viewData, const ezCamera& camera, ezRenderGraph& ref_graph, const ezArrayPtr<const ezRenderPipelinePinConnection> inputs, ezArrayPtr<ezRenderPipelinePinConnection> outputs)
{
  ezRenderGraphTextureHandle hInput = inputs[m_PinInput.m_uiInputIndex].m_TextureHandle;
  if (hInput.IsInvalidated())
    return ezStatus(ezFmt("Input: Not connected"));

  const ezGALTextureCreationDescription inputDesc = ref_graph.GetTextureDesc(hInput);
  ezRenderGraphTextureHandle hOutput = ref_graph.CreateTexture(inputDesc);
  outputs[m_PinOutput.m_uiOutputIndex].m_TextureHandle = hOutput;

  auto pass = ref_graph.AddGraphicsPass("ContrastAdaptiveSharpening");
  pass.AddColorTarget(hOutput, {}, ezGALRenderTargetLoadOp::Clear);
  pass.SetClearColor(0, ezColor(1.0f, 0.0f, 0.0f));
  pass.ReadTexture(hInput, {}, ezGALResourceState::ShaderResource, ezGALShaderStageFlags::PixelShader);
  pass.SetStereoscopic(camera.IsStereoscopic());
  pass.SetExecuteCallback([=](const ezRenderGraphContext& ctx)
    {
    const ezRenderViewContext& renderViewContext = *ctx.GetUserData<ezRenderViewContext>();

    renderViewContext.m_pRenderContext->BindShader(m_hShader);
    renderViewContext.m_pRenderContext->BindNullMeshBuffer(ezGALPrimitiveTopology::Triangles, 1);

    ezBindGroupBuilder& bindGroup = renderViewContext.m_pRenderContext->GetBindGroup();
    bindGroup.BindTexture("Input", ctx.ResolveTexture(hInput));
    bindGroup.BindBuffer("ezContrastAdaptiveSharpeningConstants", m_hSharpeningCB);

    renderViewContext.m_pRenderContext->DrawMeshBuffer().IgnoreResult(); });

  return EZ_SUCCESS;
}

ezResult ezContrastAdaptiveSharpeningPass::Serialize(ezStreamWriter& inout_stream) const
{
  EZ_SUCCEED_OR_RETURN(SUPER::Serialize(inout_stream));
  inout_stream << m_fSharpeningStrength;
  return EZ_SUCCESS;
}

ezResult ezContrastAdaptiveSharpeningPass::Deserialize(ezStreamReader& inout_stream)
{
  EZ_SUCCEED_OR_RETURN(SUPER::Deserialize(inout_stream));
  const ezUInt32 uiVersion = ezTypeVersionReadContext::GetContext()->GetTypeVersion(GetStaticRTTI());
  EZ_IGNORE_UNUSED(uiVersion);
  inout_stream >> m_fSharpeningStrength;
  return EZ_SUCCESS;
}

void ezContrastAdaptiveSharpeningPass::SetStrength(float fSharpeningStrength)
{
  m_fSharpeningStrength = fSharpeningStrength;

  ezContrastAdaptiveSharpeningConstants* cb = ezRenderContext::GetConstantBufferData<ezContrastAdaptiveSharpeningConstants>(m_hSharpeningCB);
  cb->SharpeningStrength = m_fSharpeningStrength;
}

float ezContrastAdaptiveSharpeningPass::GetStrength() const
{
  return m_fSharpeningStrength;
}



EZ_STATICLINK_FILE(RendererCore, RendererCore_Pipeline_Implementation_Passes_ContrastAdaptiveSharpeningPass);
