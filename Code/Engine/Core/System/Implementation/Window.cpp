#include <Core/CorePCH.h>

#include <Core/System/Window.h>
#include <Foundation/IO/FileSystem/FileReader.h>
#include <Foundation/IO/FileSystem/FileWriter.h>
#include <Foundation/IO/OpenDdlReader.h>
#include <Foundation/IO/OpenDdlUtils.h>
#include <Foundation/IO/OpenDdlWriter.h>
#include <Foundation/System/Screen.h>

ezResult ezWindowPlatformShared::Reconfigure(const ezWindowCreationDesc& desc)
{
  EZ_IGNORE_UNUSED(desc);

  // not implemented on this platform, the caller has to recreate the window
  return EZ_FAILURE;
}

ezResult ezWindowCreationDesc::AdjustWindowSizeAndPosition()
{
  ezTempHybridArray<ezScreenInfo, 2> screens;
  if (ezScreen::EnumerateScreens(screens).Failed() || screens.IsEmpty())
    return EZ_FAILURE;

  ezInt32 iShowOnMonitor = m_iMonitor;

  if (iShowOnMonitor >= (ezInt32)screens.GetCount())
    iShowOnMonitor = -1;

  const ezScreenInfo* pScreen = nullptr;

  // this means 'pick the primary screen'
  if (iShowOnMonitor < 0)
  {
    pScreen = &screens[0];

    for (ezUInt32 i = 0; i < screens.GetCount(); ++i)
    {
      if (screens[i].m_bIsPrimary)
      {
        pScreen = &screens[i];
        break;
      }
    }
  }
  else
  {
    pScreen = &screens[iShowOnMonitor];
  }

  if (m_WindowMode == ezWindowMode::FullscreenBorderlessNativeResolution)
  {
    m_Resolution.width = pScreen->m_iResolutionX;
    m_Resolution.height = pScreen->m_iResolutionY;
  }
  else
  {
    // clamp the resolution to the native resolution ?
    // m_ClientAreaSize.width = ezMath::Min<ezUInt32>(m_ClientAreaSize.width, pScreen->m_iResolutionX);
    // m_ClientAreaSize.height= ezMath::Min<ezUInt32>(m_ClientAreaSize.height,pScreen->m_iResolutionY);
  }

  if (m_bCenterWindowOnDisplay)
  {
    m_Position.Set(pScreen->m_iOffsetX + (pScreen->m_iResolutionX - (ezInt32)m_Resolution.width) / 2, pScreen->m_iOffsetY + (pScreen->m_iResolutionY - (ezInt32)m_Resolution.height) / 2);
  }
  else
  {
    m_Position.Set(pScreen->m_iOffsetX, pScreen->m_iOffsetY);
  }

  return EZ_SUCCESS;
}

void ezWindowCreationDesc::SaveToDDL(ezOpenDdlWriter& ref_writer) const
{
  ref_writer.BeginObject("WindowDesc");

  ezOpenDdlUtils::StoreString(ref_writer, m_Title, "Title");

  switch (m_WindowMode.GetValue())
  {
    case ezWindowMode::FullscreenBorderlessNativeResolution:
      ezOpenDdlUtils::StoreString(ref_writer, "Borderless", "Mode");
      break;
    case ezWindowMode::FullscreenFixedResolution:
      ezOpenDdlUtils::StoreString(ref_writer, "Fullscreen", "Mode");
      break;
    case ezWindowMode::WindowFixedResolution:
      ezOpenDdlUtils::StoreString(ref_writer, "Window", "Mode");
      break;
    case ezWindowMode::WindowResizable:
      ezOpenDdlUtils::StoreString(ref_writer, "ResizableWindow", "Mode");
      break;
  }

  if (m_iMonitor >= 0)
    ezOpenDdlUtils::StoreInt8(ref_writer, m_iMonitor, "Monitor");

  if (m_Position != ezVec2I32(0x80000000, 0x80000000))
  {
    ezOpenDdlUtils::StoreVec2I(ref_writer, m_Position, "Position");
  }

  ezOpenDdlUtils::StoreVec2U(ref_writer, ezVec2U32(m_Resolution.width, m_Resolution.height), "Resolution");

  ezOpenDdlUtils::StoreBool(ref_writer, m_bClipMouseCursor, "ClipMouseCursor");
  ezOpenDdlUtils::StoreBool(ref_writer, m_bShowMouseCursor, "ShowMouseCursor");
  ezOpenDdlUtils::StoreBool(ref_writer, m_bSetForegroundOnInit, "SetForegroundOnInit");
  ezOpenDdlUtils::StoreBool(ref_writer, m_bCenterWindowOnDisplay, "CenterWindowOnDisplay");

  ref_writer.EndObject();
}


ezResult ezWindowCreationDesc::SaveToDDL(ezStringView sFile) const
{
  ezFileWriter file;
  EZ_SUCCEED_OR_RETURN(file.Open(sFile));

  ezOpenDdlWriter writer;
  writer.SetOutputStream(&file);

  SaveToDDL(writer);

  return EZ_SUCCESS;
}

void ezWindowCreationDesc::LoadFromDDL(const ezOpenDdlReaderElement* pParentElement)
{
  if (const ezOpenDdlReaderElement* pDesc = pParentElement->FindChildOfType("WindowDesc"))
  {
    if (const ezOpenDdlReaderElement* pTitle = pDesc->FindChildOfType(ezOpenDdlPrimitiveType::String, "Title"))
      m_Title = pTitle->GetPrimitivesString()[0];

    if (const ezOpenDdlReaderElement* pMode = pDesc->FindChildOfType(ezOpenDdlPrimitiveType::String, "Mode"))
    {
      auto mode = pMode->GetPrimitivesString()[0];

      if (mode == "Borderless")
        m_WindowMode = ezWindowMode::FullscreenBorderlessNativeResolution;
      else if (mode == "Fullscreen")
        m_WindowMode = ezWindowMode::FullscreenFixedResolution;
      else if (mode == "Window")
        m_WindowMode = ezWindowMode::WindowFixedResolution;
      else if (mode == "ResizableWindow")
        m_WindowMode = ezWindowMode::WindowResizable;
    }

    if (const ezOpenDdlReaderElement* pMonitor = pDesc->FindChildOfType(ezOpenDdlPrimitiveType::Int8, "Monitor"))
    {
      m_iMonitor = pMonitor->GetPrimitivesInt8()[0];
    }

    if (const ezOpenDdlReaderElement* pPosition = pDesc->FindChild("Position"))
    {
      ezOpenDdlUtils::ConvertToVec2I(pPosition, m_Position).IgnoreResult();
    }

    if (const ezOpenDdlReaderElement* pPosition = pDesc->FindChild("Resolution"))
    {
      ezVec2U32 res;
      ezOpenDdlUtils::ConvertToVec2U(pPosition, res).IgnoreResult();
      m_Resolution.width = res.x;
      m_Resolution.height = res.y;
    }

    if (const ezOpenDdlReaderElement* pClipMouseCursor = pDesc->FindChildOfType(ezOpenDdlPrimitiveType::Bool, "ClipMouseCursor"))
      m_bClipMouseCursor = pClipMouseCursor->GetPrimitivesBool()[0];

    if (const ezOpenDdlReaderElement* pShowMouseCursor = pDesc->FindChildOfType(ezOpenDdlPrimitiveType::Bool, "ShowMouseCursor"))
      m_bShowMouseCursor = pShowMouseCursor->GetPrimitivesBool()[0];

    if (const ezOpenDdlReaderElement* pSetForegroundOnInit = pDesc->FindChildOfType(ezOpenDdlPrimitiveType::Bool, "SetForegroundOnInit"))
      m_bSetForegroundOnInit = pSetForegroundOnInit->GetPrimitivesBool()[0];

    if (const ezOpenDdlReaderElement* pCenterWindowOnDisplay = pDesc->FindChildOfType(ezOpenDdlPrimitiveType::Bool, "CenterWindowOnDisplay"))
      m_bCenterWindowOnDisplay = pCenterWindowOnDisplay->GetPrimitivesBool()[0];
  }
}

ezResult ezWindowCreationDesc::LoadFromDDL(ezStringView sFile)
{
  ezFileReader file;
  EZ_SUCCEED_OR_RETURN(file.Open(sFile));

  ezOpenDdlReader reader;
  EZ_SUCCEED_OR_RETURN(reader.ParseDocument(file));

  LoadFromDDL(reader.GetRootElement());

  return EZ_SUCCESS;
}

ezWindowPlatformShared::ezWindowPlatformShared() = default;

ezWindowPlatformShared::~ezWindowPlatformShared()
{
  EZ_ASSERT_DEV(m_iReferenceCount == 0, "The window is still being referenced, probably by a swapchain. Make sure to destroy all swapchains and call ezGALDevice::WaitIdle before destroying a window.");

  ezWindowEvent e;
  e.m_Type = ezWindowEvent::Type::WindowDestruction;
  e.m_pWindow = this;

  m_WindowEvents.Broadcast(e);
}

void ezWindowPlatformShared::OnResize(const ezSizeU32& newWindowSize)
{
  m_CreationDescription.m_Resolution = newWindowSize;

  ezWindowEvent e;
  e.m_Type = ezWindowEvent::Type::SizeChanged;
  e.m_pWindow = this;
  e.m_iPayload1 = newWindowSize.width;
  e.m_iPayload2 = newWindowSize.height;

  m_WindowEvents.Broadcast(e);
}

void ezWindowPlatformShared::OnWindowMove(const ezInt32 iNewPosX, const ezInt32 iNewPosY)
{
  ezWindowEvent e;
  e.m_Type = ezWindowEvent::Type::PositionChanged;
  e.m_pWindow = this;
  e.m_iPayload1 = iNewPosX;
  e.m_iPayload2 = iNewPosY;

  m_WindowEvents.Broadcast(e);
}

void ezWindowPlatformShared::OnContentScaleChanged(float fNewContentScale)
{
  m_fContentScaleFactor = fNewContentScale;

  ezWindowEvent e;
  e.m_Type = ezWindowEvent::Type::ContentScaleChanged;
  e.m_pWindow = this;

  m_WindowEvents.Broadcast(e);
}

void ezWindowPlatformShared::OnFocus(bool bHasFocus)
{
  m_bHasFocus = bHasFocus;

  ezWindowEvent e;
  e.m_Type = ezWindowEvent::Type::FocusChanged;
  e.m_pWindow = this;
  e.m_iPayload1 = bHasFocus ? 1 : 0;

  m_WindowEvents.Broadcast(e);
}

void ezWindowPlatformShared::OnVisibleChange(bool bVisible)
{
  m_bVisible = bVisible;

  ezWindowEvent e;
  e.m_Type = ezWindowEvent::Type::VisibilityChanged;
  e.m_pWindow = this;
  e.m_iPayload1 = bVisible ? 1 : 0;

  m_WindowEvents.Broadcast(e);
}

void ezWindowPlatformShared::OnClickClose()
{
  ezWindowEvent e;
  e.m_Type = ezWindowEvent::Type::CloseButtonClicked;
  e.m_pWindow = this;

  m_WindowEvents.Broadcast(e);
}
