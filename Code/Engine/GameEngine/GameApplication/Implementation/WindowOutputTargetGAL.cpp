#include <GameEngine/GameEnginePCH.h>

#include <Foundation/Logging/Log.h>
#include <GameEngine/GameApplication/GameApplication.h>
#include <GameEngine/GameApplication/WindowOutputTarget.h>
#include <RendererCore/Pipeline/Declarations.h>
#include <RendererCore/RenderGraph/RenderGraph.h>
#include <RendererCore/RenderGraph/RenderGraphManager.h>
#include <RendererCore/RenderWorld/RenderWorld.h>
#include <RendererCore/Textures/TextureUtils.h>
#include <RendererFoundation/CommandEncoder/CommandEncoder.h>
#include <RendererFoundation/Device/Device.h>
#include <RendererFoundation/Device/OffscreenSwapChain.h>
#include <RendererFoundation/Device/SwapChain.h>
#include <RendererFoundation/Resources/Texture.h>
#include <Texture/Image/Image.h>

ezWindowOutputTargetGAL::ezWindowOutputTargetGAL(OnSwapChainChanged onSwapChainChanged)
  : m_OnSwapChainChanged(onSwapChainChanged)
{
  ezGALDevice::GetDefaultDevice()->s_SwapChainUpdatedEvent.AddEventHandler(ezMakeDelegate(&ezWindowOutputTargetGAL::SwapChainUpdatedEventHandler, this));
  ezGALDevice::s_Events.AddEventHandler(ezMakeDelegate(&ezWindowOutputTargetGAL::OnRenderEvent, this));
  m_pRenderGraph = ezRenderGraphManager::CreateRenderGraph("CaptureImage", ezRenderGraphPhase::PostRender);
}

ezWindowOutputTargetGAL::~ezWindowOutputTargetGAL()
{
  ezGALDevice::GetDefaultDevice()->s_SwapChainUpdatedEvent.RemoveEventHandler(ezMakeDelegate(&ezWindowOutputTargetGAL::SwapChainUpdatedEventHandler, this));
  ezGALDevice::s_Events.RemoveEventHandler(ezMakeDelegate(&ezWindowOutputTargetGAL::OnRenderEvent, this));

  ezGALDevice::GetDefaultDevice()->DestroySwapChain(m_hSwapChain);
  m_hSwapChain.Invalidate();
  // After the swapchain is destroyed it can still be used in the renderer. As right after this usually the window is destroyed we must ensure that nothing still renders to it.
  ezGALDevice::GetDefaultDevice()->WaitIdle();
}

void ezWindowOutputTargetGAL::CreateSwapchain(const ezGALWindowSwapChainCreationDescription& desc)
{
  m_CurrentDesc = desc;
  // ezWindowOutputTargetGAL takes over the present mode and keeps it up to date with cvar_AppVSync.
  m_CurrentDesc.m_InitialPresentMode = ezGameApplication::cvar_AppVSync ? ezGALPresentMode::VSync : ezGALPresentMode::Immediate;
  m_RequestedSize = desc.m_pWindow->GetClientAreaSize();

  const bool bSwapChainExisted = !m_hSwapChain.IsInvalidated();
  if (bSwapChainExisted)
  {
    ezGALDevice* pDevice = ezGALDevice::GetDefaultDevice();
    pDevice->UpdateSwapChain(m_hSwapChain, m_CurrentDesc.m_InitialPresentMode).AssertSuccess("");
  }
  else
  {
    m_Size = m_RequestedSize;
    ezWindowHandle nativeWindowHandle = desc.m_pWindow->GetNativeWindowHandle();
    ezWindowHandle invalidWindowHandle = INVALID_WINDOW_HANDLE_VALUE;
    m_hSwapChain = nativeWindowHandle == invalidWindowHandle ? ezGALOffscreenSwapChain::Create(m_CurrentDesc) : ezGALWindowSwapChain::Create(m_CurrentDesc);

    // The swapchain updated event is sent before m_hSwapChain is set, so get the actual size here.
    if (const ezGALSwapChain* pSwapChain = ezGALDevice::GetDefaultDevice()->GetSwapChain(m_hSwapChain))
    {
      m_Size = pSwapChain->GetCurrentSize();
    }
  }
}

void ezWindowOutputTargetGAL::PresentImage(bool bEnableVSync)
{
  // For now, the actual present call is done during ezGALDevice::EndFrame by calling ezGALDevice::EnqueueFrameSwapChain before the render loop.
}

void ezWindowOutputTargetGAL::AcquireImage()
{
  // For now, the actual acquire call is done during ezGALDevice::BeginFrame by calling ezGALDevice::EnqueueFrameSwapChain before the render loop.
  // This call is only used to recreate the swapchain at a safe location.

  const ezSizeU32 currentSize = m_CurrentDesc.m_pWindow->GetClientAreaSize();
  if (!currentSize.HasNonZeroArea())
  {
    // A swapchain can't have a zero extent (e.g. minimized window). Keep the old one until the window has a valid size again.
    return;
  }

  // Compare against the size that was requested, not the size of the swapchain (m_Size). The renderer may clamp the swapchain size to what the surface supports,
  // in which case the swapchain size never matches the window size and comparing against it would recreate the swapchain every frame.
  ezEnum<ezGALPresentMode> presentMode = ezGameApplication::cvar_AppVSync ? ezGALPresentMode::VSync : ezGALPresentMode::Immediate;
  if (m_RequestedSize != currentSize || presentMode != m_CurrentDesc.m_InitialPresentMode)
  {
    const ezTime tNow = ezTime::Now();
    if (tNow - m_RecreationCountStart > ezTime::MakeFromSeconds(5))
    {
      m_RecreationCountStart = tNow;
      m_uiRecreationCount = 0;
    }

    ++m_uiRecreationCount;

    // Resizing a window recreates the swapchain many times, but not every frame for several seconds.
    if (m_uiRecreationCount > 100 && !m_bWarnedAboutRecreation)
    {
      m_bWarnedAboutRecreation = true;
      ezLog::Warning("Swapchain was recreated {} times within 5 seconds. Requested size: {}x{} -> {}x{}, swapchain size: {}x{}, present mode: {} -> {}.", m_uiRecreationCount, m_RequestedSize.width, m_RequestedSize.height, currentSize.width, currentSize.height, m_Size.width, m_Size.height, m_CurrentDesc.m_InitialPresentMode.GetValue(), presentMode.GetValue());
    }

    CreateSwapchain(m_CurrentDesc);
  }
}

ezResult ezWindowOutputTargetGAL::StartCaptureImage()
{
  if (m_bCaptureInFlight || m_bCaptureRequested)
    return EZ_FAILURE;

  m_bCaptureRequested = true;
  return EZ_SUCCESS;
}

void ezWindowOutputTargetGAL::OnRenderEvent(const ezGALDeviceEvent& e)
{
  if (e.m_Type != ezGALDeviceEvent::AfterBeginFrame)
    return;

  if (!m_bCaptureRequested)
    return;

  m_bCaptureRequested = false;

  ezGALDevice* pDevice = ezGALDevice::GetDefaultDevice();

  const ezGALSwapChain* pSwapChain = pDevice->GetSwapChain(m_hSwapChain);
  ezGALTextureHandle hBackbuffer = pSwapChain ? pSwapChain->GetRenderTargets().m_hRTs[0] : ezGALTextureHandle();
  if (hBackbuffer.IsInvalidated())
    return;

  const ezGALTexture* pBackbuffer = pDevice->GetTexture(hBackbuffer);
  m_CaptureBackbufferDesc = pBackbuffer->GetDescription();

  m_pRenderGraph->Reset();

  ezRenderGraphTextureHandle hTex = m_pRenderGraph->ImportTexture(hBackbuffer);

  {
    auto pass = m_pRenderGraph->AddTransferPass("CaptureImage");
    pass.ReadTexture(hTex, {}, ezGALResourceState::CopySource);
    pass.HasSideEffects();
    pass.SetExecuteCallback([this, hTex](const ezRenderGraphContext& ctx)
      { m_Readback.ReadbackTexture(*ctx.GetCommandEncoder(), ctx.ResolveTexture(hTex)); });
  }
  ezRenderGraphManager::EnqueueRenderGraph(m_pRenderGraph);
  m_bCaptureInFlight = true;
}

ezEnum<ezCaptureImageResult> ezWindowOutputTargetGAL::WaitCaptureImage(ezImage& out_image)
{
  if (!m_bCaptureInFlight)
    return m_bCaptureRequested ? ezCaptureImageResult::Pending : ezCaptureImageResult::NotStarted;

  ezGALDevice::GetDefaultDevice()->Flush();
  ezEnum<ezGALAsyncResult> res = m_Readback.GetReadbackResult(ezTime::MakeFromHours(1));
  if (res == ezGALAsyncResult::Pending)
    return ezCaptureImageResult::Pending;

  if (res == ezGALAsyncResult::Expired)
  {
    m_bCaptureInFlight = false;
    return ezCaptureImageResult::NotStarted;
  }

  // Ready
  ezGALTextureSubresource sourceSubResource;
  ezArrayPtr<ezGALTextureSubresource> sourceSubResources(&sourceSubResource, 1);
  ezTempHybridArray<ezGALSystemMemoryDescription, 1> memory;
  ezReadbackTextureLock lock = m_Readback.LockTexture(sourceSubResources, memory);
  if (!lock)
  {
    m_bCaptureInFlight = false;
    return ezCaptureImageResult::NotStarted;
  }

  ezTextureUtils::CopySubResourceToImage(m_CaptureBackbufferDesc, sourceSubResource, memory[0], out_image, true);

  m_bCaptureInFlight = false;
  return ezCaptureImageResult::Ready;
}

void ezWindowOutputTargetGAL::SwapChainUpdatedEventHandler(const ezGALSwapChain* pSwapChain)
{
  if (m_hSwapChain.IsInvalidated())
    return;

  ezGALDevice* pDevice = ezGALDevice::GetDefaultDevice();
  const ezGALSwapChain* pMySwapChain = pDevice->GetSwapChain(m_hSwapChain);

  if (pSwapChain == nullptr || pSwapChain != pMySwapChain || !m_OnSwapChainChanged.IsValid())
    return;

  ezSizeU32 currentSize = pSwapChain->GetCurrentSize();
  if (m_Size == currentSize)
    return;

  m_Size = currentSize;
  m_OnSwapChainChanged(m_hSwapChain, currentSize);
}
