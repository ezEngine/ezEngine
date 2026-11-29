#pragma once

#include <Core/GameApplication/WindowOutputTargetBase.h>
#include <GameEngine/GameEngineDLL.h>

#include <Foundation/Math/Size.h>
#include <Foundation/Time/Time.h>
#include <Foundation/Types/SharedPtr.h>
#include <RendererFoundation/Descriptors/Descriptors.h>
#include <RendererFoundation/RendererFoundationDLL.h>
#include <RendererFoundation/Resources/ReadbackHelper.h>

struct ezGALDeviceEvent;
class ezRenderGraph;

/// Creates a swapchain and keeps it up to date with the window.
///
/// If the window is resized or ezGameApplication::cvar_AppVSync changes, the swapchain is recreated in AcquireImage(). The swapchain handle stays the same.
/// If onSwapChainChanged is valid, it is called whenever the size of the swapchain changed. The application should respond to it and update anything that depends on the size, e.g. the viewport of an ezView.
///
/// The swapchain size can differ from the window client area size, because the renderer may clamp it to what the surface allows (some drivers only allow the exact size of the native window).
/// Recreation is therefore triggered by changes of the requested size, not by a mismatch between the requested and the actual swapchain size.
class EZ_GAMEENGINE_DLL ezWindowOutputTargetGAL : public ezWindowOutputTargetBase
{
public:
  using OnSwapChainChanged = ezDelegate<void(ezGALSwapChainHandle hSwapChain, ezSizeU32 size)>;
  ezWindowOutputTargetGAL(OnSwapChainChanged onSwapChainChanged = {});
  ~ezWindowOutputTargetGAL();

  void CreateSwapchain(const ezGALWindowSwapChainCreationDescription& desc);

  virtual void PresentImage(bool bEnableVSync) override;
  virtual void AcquireImage() override;
  virtual ezResult StartCaptureImage() override;
  virtual ezEnum<ezCaptureImageResult> WaitCaptureImage(ezImage& out_image) override;

  ezGALSwapChainHandle m_hSwapChain;

private:
  void SwapChainUpdatedEventHandler(const ezGALSwapChain* pSwapChain);
  void OnRenderEvent(const ezGALDeviceEvent& e);

  OnSwapChainChanged m_OnSwapChainChanged;
  ezSizeU32 m_Size = ezSizeU32(0, 0);          ///< The size of the swapchain, as reported through the swapchain updated event.
  ezSizeU32 m_RequestedSize = ezSizeU32(0, 0); ///< The window client area size that was used for the last (re-)creation of the swapchain.
  ezGALWindowSwapChainCreationDescription m_CurrentDesc;

  // Detection of excessive swapchain recreation
  ezTime m_RecreationCountStart;
  ezUInt32 m_uiRecreationCount = 0;
  bool m_bWarnedAboutRecreation = false;

  // Capture image functionality
  ezGALReadbackTextureHelper m_Readback;
  ezSharedPtr<ezRenderGraph> m_pRenderGraph;
  bool m_bCaptureRequested = false;
  bool m_bCaptureInFlight = false;
  ezGALTextureCreationDescription m_CaptureBackbufferDesc; ///< Needs to be stored as the swapchain could be resized between the two capture calls.
};
