#include <GameComponentsPlugin/GameComponentsPCH.h>

#include <Core/Input/InputManager.h>
#include <Core/Interfaces/SoundInterface.h>
#include <Core/World/World.h>
#include <Core/WorldSerializer/WorldReader.h>
#include <Core/WorldSerializer/WorldWriter.h>
#include <Foundation/Configuration/CVar.h>
#include <Foundation/Configuration/Singleton.h>
#include <Foundation/System/Screen.h>
#include <Foundation/System/SystemInformation.h>
#include <Foundation/Threading/ThreadUtils.h>
#include <GameComponentsPlugin/UI/RmlUiMainMenuComponent.h>
#include <GameEngine/Configuration/AppSettings.h>
#include <GameEngine/GameApplication/GameApplication.h>
#include <GameEngine/GameState/GameState.h>
#include <RendererCore/Pipeline/RenderPipelineCVars.h>
#include <RendererCore/RenderWorld/RenderWorld.h>
#include <RmlUiPlugin/RmlUiContext.h>
#include <RmlUiPlugin/RmlUiUtils.h>

#include <RmlUi/Core/Element.h>
#include <RmlUi/Core/ElementDocument.h>
#include <RmlUi/Core/Elements/ElementFormControlInput.h>
#include <RmlUi/Core/Elements/ElementFormControlSelect.h>
#include <RmlUi/Core/Event.h>
#include <RmlUi/Core/Factory.h>
#include <RmlUi/Core/StringUtilities.h>
#include <RmlUi/Core/StyleSheetContainer.h>

// Not used by the engine, it demonstrates a text field. The other 'Options.' CVars are in ezAppSettings.
ezCVarString cvar_OptionsPlayerName("Options.Game.PlayerName", "Player", ezCVarFlags::Save, "The name that the player chose.");

namespace
{
  constexpr const char* s_szDefaultMenuDocument = "{ 1c5c6a91-80d3-ccce-3c89-ac2150700d87 }";     // rmlui-menu/ez-main-menu.ezRmlUiAsset
  constexpr const char* s_szDefaultSettingsDocument = "{ 31a4e443-c1eb-e15d-3bfc-6e5750ce191a }"; // rmlui-menu/ez-app-settings.ezRmlUiAsset

  ezWindowPlatformShared* GetMainWindow()
  {
    ezGameState* pGameState = ezGameState::GetActiveGameState();
    return pGameState != nullptr ? pGameState->GetMainWindow() : nullptr;
  }

  ezView* GetMainView()
  {
    ezGameState* pGameState = ezGameState::GetActiveGameState();
    return pGameState != nullptr ? pGameState->GetMainView() : nullptr;
  }

  /// Rounded, otherwise e.g. 0.53 turns into 52, and showing that in a slider also writes it back.
  ezInt32 ToPercent(float fValue)
  {
    return (ezInt32)ezMath::Round(fValue * 100.0f);
  }
} // namespace

// clang-format off
EZ_BEGIN_STATIC_REFLECTED_TYPE(ezRmlUiSoundGroupSetting, ezNoBase, 1, ezRTTIDefaultAllocator<ezRmlUiSoundGroupSetting>)
{
  EZ_BEGIN_PROPERTIES
  {
    EZ_MEMBER_PROPERTY("Label", m_sLabel),
    EZ_MEMBER_PROPERTY("SoundGroup", m_sSoundGroup),
  }
  EZ_END_PROPERTIES;
}
EZ_END_STATIC_REFLECTED_TYPE;

EZ_BEGIN_COMPONENT_TYPE(ezRmlUiMainMenuComponent, 2, ezComponentMode::Static)
{
  EZ_BEGIN_PROPERTIES
  {
    EZ_RESOURCE_ACCESSOR_PROPERTY("MenuFile", GetMenuResource, SetMenuResource)->AddAttributes(new ezAssetBrowserAttribute("CompatibleAsset_Rml_UI"), new ezDefaultValueAttribute(s_szDefaultMenuDocument)),
    EZ_RESOURCE_ACCESSOR_PROPERTY("SettingsFile", GetSettingsResource, SetSettingsResource)->AddAttributes(new ezAssetBrowserAttribute("CompatibleAsset_Rml_UI"), new ezDefaultValueAttribute(s_szDefaultSettingsDocument)),
    EZ_MEMBER_PROPERTY("Title", m_sTitle),
    EZ_MEMBER_PROPERTY("StyleSheet", m_sStyleSheet)->AddAttributes(new ezFileBrowserAttribute("Select Style Sheet", "*.rcss", {}, {}, ezDependencyFlags::Package)),
    EZ_ACCESSOR_PROPERTY("PauseWorld", GetPauseWorld, SetPauseWorld)->AddAttributes(new ezDefaultValueAttribute(true)),
    EZ_ARRAY_MEMBER_PROPERTY("SoundGroups", m_SoundGroups),
    EZ_ARRAY_MEMBER_PROPERTY("InputSets", m_InputSets),
  }
  EZ_END_PROPERTIES;
  EZ_BEGIN_ATTRIBUTES
  {
    new ezCategoryAttribute("Input/RmlUi"),
  }
  EZ_END_ATTRIBUTES;
}
EZ_END_COMPONENT_TYPE
// clang-format on

ezRmlUiMainMenuComponent::ezRmlUiMainMenuComponent()
{
  m_hMenuResource = ezResourceManager::LoadResource<ezRmlUiResource>(s_szDefaultMenuDocument);
  m_hSettingsResource = ezResourceManager::LoadResource<ezRmlUiResource>(s_szDefaultSettingsDocument);
}

ezRmlUiMainMenuComponent::~ezRmlUiMainMenuComponent() = default;

void ezRmlUiMainMenuComponent::SerializeComponent(ezWorldWriter& inout_stream) const
{
  SUPER::SerializeComponent(inout_stream);

  auto& s = inout_stream.GetStream();

  s << m_hMenuResource;
  s << m_hSettingsResource;
  s << m_sTitle;
  s << m_sStyleSheet;
  s << m_bPauseWorld;
  s << m_SoundGroups.GetCount();

  for (const auto& group : m_SoundGroups)
  {
    s << group.m_sLabel;
    s << group.m_sSoundGroup;
  }

  s << m_InputSets.GetCount();

  for (const auto& sSet : m_InputSets)
  {
    s << sSet;
  }
}

void ezRmlUiMainMenuComponent::DeserializeComponent(ezWorldReader& inout_stream)
{
  SUPER::DeserializeComponent(inout_stream);
  const ezUInt32 uiVersion = inout_stream.GetComponentTypeVersion(GetStaticRTTI());

  auto& s = inout_stream.GetStream();

  s >> m_hMenuResource;
  s >> m_hSettingsResource;

  if (uiVersion >= 2)
  {
    s >> m_sTitle;
    s >> m_sStyleSheet;
  }

  s >> m_bPauseWorld;

  ezUInt32 uiNumSoundGroups = 0;
  s >> uiNumSoundGroups;

  m_SoundGroups.SetCount(uiNumSoundGroups);
  for (auto& group : m_SoundGroups)
  {
    s >> group.m_sLabel;
    s >> group.m_sSoundGroup;
  }

  ezUInt32 uiNumInputSets = 0;
  s >> uiNumInputSets;

  m_InputSets.SetCount(uiNumInputSets);
  for (auto& sSet : m_InputSets)
  {
    s >> sSet;
  }
}

void ezRmlUiMainMenuComponent::SetMenuResource(const ezRmlUiResourceHandle& hResource)
{
  m_hMenuResource = hResource;
}

void ezRmlUiMainMenuComponent::SetSettingsResource(const ezRmlUiResourceHandle& hResource)
{
  m_hSettingsResource = hResource;
}

void ezRmlUiMainMenuComponent::SetPauseWorld(bool bPause)
{
  m_bPauseWorld = bPause;
}

ezRmlUiCanvas2DComponent* ezRmlUiMainMenuComponent::CreateCanvas(const char* szName, const ezRmlUiResourceHandle& hResource, ezTypedComponentHandle<ezRmlUiCanvas2DComponent>& out_hCanvas)
{
  ezGameObjectDesc desc;
  desc.m_sName.Assign(szName);
  desc.m_hParent = GetOwner()->GetHandle();

  ezGameObject* pObject = nullptr;
  GetWorld()->CreateObject(desc, pObject);

  ezRmlUiCanvas2DComponent* pCanvas = nullptr;
  out_hCanvas = ezRmlUiCanvas2DComponent::CreateComponent(pObject, pCanvas);

  pCanvas->SetRmlResource(hResource);
  pCanvas->SetPassInput(true);
  pCanvas->SetActiveFlag(false);

  return pCanvas;
}

ezRmlUiCanvas2DComponent* ezRmlUiMainMenuComponent::GetCanvas(const ezTypedComponentHandle<ezRmlUiCanvas2DComponent>& hCanvas)
{
  ezRmlUiCanvas2DComponent* pCanvas = nullptr;
  if (!GetWorld()->TryGetComponent(hCanvas, pCanvas))
    return nullptr;

  return pCanvas;
}

void ezRmlUiMainMenuComponent::OnActivated()
{
  SUPER::OnActivated();

  if (m_hMenuResource.IsValid())
  {
    CreateCanvas("MainMenuPage", m_hMenuResource, m_hMenuCanvas);
  }

  if (m_hSettingsResource.IsValid())
  {
    CreateCanvas("SettingsPage", m_hSettingsResource, m_hSettingsCanvas);
  }

  m_Page = Page::Closed;

  RequestApplySettings();
}

void ezRmlUiMainMenuComponent::OnSimulationStarted()
{
  SUPER::OnSimulationStarted();

  // Not done in OnActivated(), because in the editor the scene is activated before the game state registers its input actions.
  m_InputRebinding.CollectActions(m_InputSets);
  ezInputRebinding::ApplyUserBindings();

  UnregisterExecutionEvents();

  if (ezGameApplicationBase* pApp = ezGameApplicationBase::GetGameApplicationBaseInstance())
  {
    m_ExecutionEventsId = pApp->m_ExecutionEvents.AddEventHandler(ezMakeDelegate(&ezRmlUiMainMenuComponent::OnExecutionEvent, this));
  }
}

void ezRmlUiMainMenuComponent::OnDeactivated()
{
  // the world must not stay paused
  SetMenuPage(Page::Closed);

  // OnSimulationStarted() is called again when the component gets reactivated
  UnregisterExecutionEvents();

  ezInputManager::PopMouseCursorOverride(m_uiCursorOverrideId);
  m_uiCursorOverrideId = 0;

  if (ezRmlUiCanvas2DComponent* pCanvas = GetCanvas(m_hMenuCanvas))
  {
    GetWorld()->DeleteObjectDelayed(pCanvas->GetOwner()->GetHandle());
  }

  if (ezRmlUiCanvas2DComponent* pCanvas = GetCanvas(m_hSettingsCanvas))
  {
    GetWorld()->DeleteObjectDelayed(pCanvas->GetOwner()->GetHandle());
  }

  m_hMenuCanvas.Invalidate();
  m_hSettingsCanvas.Invalidate();

  // the new canvases get new RmlUi contexts
  m_bMenuHandlersRegistered = false;
  m_bSettingsHandlersRegistered = false;
  m_MenuStyleSheet = {};
  m_SettingsStyleSheet = {};

  SUPER::OnDeactivated();
}

void ezRmlUiMainMenuComponent::UnregisterExecutionEvents()
{
  if (m_ExecutionEventsId == 0)
    return;

  if (ezGameApplicationBase* pApp = ezGameApplicationBase::GetGameApplicationBaseInstance())
  {
    pApp->m_ExecutionEvents.RemoveEventHandler(m_ExecutionEventsId);
  }

  m_ExecutionEventsId = 0;
}

void ezRmlUiMainMenuComponent::OnExecutionEvent(const ezGameApplicationExecutionEvent& e)
{
  // BeginAppTick is sent from the main thread before the world update, later events may come from a worker thread
  if (e.m_Type != ezGameApplicationExecutionEvent::Type::BeginAppTick || !IsActive())
    return;

  EZ_LOCK(GetWorld()->GetWriteMarker());

  HandleEscape();
  TickMainThread();
}

void ezRmlUiMainMenuComponent::OpenMenu()
{
  if (IsMenuOpen())
    return;

  m_bIgnoreEscape = true;
  SetMenuPage(Page::Menu);
}

void ezRmlUiMainMenuComponent::HandleEscape()
{
  const bool bIgnore = m_bIgnoreEscape;
  m_bIgnoreEscape = false;

  // A raw slot, because the exclusive input set of the open menu suppresses all actions, and the ESC action only exists in development builds.
  // While a rebinding waits for a key, ESC cancels that instead.
  if (bIgnore || m_InputRebinding.IsCapturing() || ezInputManager::GetInputSlotState(ezInputSlot_KeyEscape) != ezKeyState::Pressed)
    return;

  switch (m_Page)
  {
    case Page::Closed:
      // opening the menu is up to the game state
      break;
    case Page::Menu:
      SetMenuPage(Page::Closed);
      break;
    case Page::Settings:
      SetMenuPage(Page::Menu);
      break;
  }
}

void ezRmlUiMainMenuComponent::SetMenuPage(Page page)
{
  if (m_Page == page)
    return;

  const bool bWasOpen = IsMenuOpen();

  m_Page = page;
  m_bFocusPending = (page != Page::Closed);

  if (ezRmlUiCanvas2DComponent* pCanvas = GetCanvas(m_hMenuCanvas))
  {
    pCanvas->SetActiveFlag(page == Page::Menu);
  }

  if (ezRmlUiCanvas2DComponent* pCanvas = GetCanvas(m_hSettingsCanvas))
  {
    pCanvas->SetActiveFlag(page == Page::Settings);

    if (page != Page::Settings)
    {
      // refilled when the page is opened again, to show what is configured at that point
      m_bWidgetsInitialized = false;

      m_InputRebinding.CancelCapture();

      if (m_InputRebinding.HasUnsavedChanges())
      {
        m_InputRebinding.SaveUserBindings();
      }
    }
  }

  if (m_bPauseWorld && bWasOpen != IsMenuOpen())
  {
    if (IsMenuOpen())
    {
      m_bClockWasPaused = GetWorld()->GetClock().GetPaused();
      GetWorld()->GetClock().SetPaused(true);
    }
    else
    {
      GetWorld()->GetClock().SetPaused(m_bClockWasPaused);
    }
  }
}

void ezRmlUiMainMenuComponent::ApplySettings()
{
  const float fUiScale = ezAppSettings::GetUiScale();

  if (ezRmlUiCanvas2DComponent* pCanvas = GetCanvas(m_hMenuCanvas))
  {
    pCanvas->SetCustomScale(fUiScale);
  }

  if (ezRmlUiCanvas2DComponent* pCanvas = GetCanvas(m_hSettingsCanvas))
  {
    pCanvas->SetCustomScale(fUiScale);
  }

  ezAppSettings::ApplySettings();
}

void ezRmlUiMainMenuComponent::RegisterMenuEventHandlers(ezRmlUiContext* pContext)
{
  pContext->RegisterEventHandler("MainMenu-Resume", [this](Rml::Event& e)
    {
      SetMenuPage(Page::Closed);
      //
    });

  pContext->RegisterEventHandler("MainMenu-Settings", [this](Rml::Event& e)
    {
      SetMenuPage(Page::Settings);
      //
    });

  pContext->RegisterEventHandler("MainMenu-Exit", [](Rml::Event& e)
    {
      // in the editor this stops the play-the-game mode
      if (ezGameStateBase* pGameState = ezGameState::GetActiveGameState())
      {
        pGameState->RequestQuit("game");
      }
      //
    });
}

void ezRmlUiMainMenuComponent::RegisterSettingsEventHandlers(ezRmlUiContext* pContext)
{
  pContext->RegisterEventHandler("MainMenu-Back", [this](Rml::Event& e)
    {
      SetMenuPage(Page::Menu);
      //
    });

  pContext->RegisterEventHandler("toggle-vsync", [](Rml::Event& e)
    {
      ezGameApplication::cvar_AppVSync = e.GetParameter("checked", false);
      //
    });

  pContext->RegisterEventHandler("toggle-ssao", [this](Rml::Event& e)
    {
      cvar_RenderingPipelineSSAO = e.GetParameter("checked", false) ? -1 : 0; // select default SSAO implementation
      RequestApplySettings();
      //
    });

  pContext->RegisterEventHandler("toggle-sss", [this](Rml::Event& e)
    {
      cvar_RenderingPipelineSSS = e.GetParameter("checked", false);
      RequestApplySettings();
      //
    });

  pContext->RegisterEventHandler("toggle-render-scale-auto", [](Rml::Event& e)
    {
      if (e.GetParameter("checked", false))
      {
        ezGameApplication::cvar_AppRenderScale = 0.0f;
      }
      else if (ezGameApplication::cvar_AppRenderScale <= 0.0f)
      {
        // keep the scale that was used automatically, so that the image doesn't change
        ezGameApplication::cvar_AppRenderScale = ezRenderWorld::GetEffectiveRenderScale(GetMainView(), ezGameApplication::cvar_AppRenderScale);
      } });

  pContext->RegisterEventHandler("render-scale-change", [](Rml::Event& e)
    {
      // In auto mode the slider only displays the scale in use, and setting its value from code also sends this event.
      if (ezGameApplication::cvar_AppRenderScale <= 0.0f)
        return;

      ezGameApplication::cvar_AppRenderScale = ezRmlUiUtils::GetChangedValue(e) / 100.0f; });

  pContext->RegisterEventHandler("toggle-fps", [](Rml::Event& e)
    {
      ezGameApplication::cvar_AppShowFPS = e.GetParameter("checked", false);
      //
    });

  pContext->RegisterEventHandler("ui-scale-change", [this](Rml::Event& e)
    {
      cvar_OptionsUiScale = ezRmlUiUtils::GetChangedValue(e) / 100.0f;
      RequestApplySettings();
      m_bUpdateValueLabels = true;
      //
    });

  pContext->RegisterEventHandler("texture-filtering-change", [this](Rml::Event& e)
    {
      const ezInt32 iSelection = static_cast<Rml::ElementFormControlSelect*>(e.GetCurrentElement())->GetSelection();

      if (iSelection >= 0)
      {
        cvar_OptionsTextureFiltering = iSelection;
        RequestApplySettings();
      }
      //
    });

  pContext->RegisterEventHandler("texture-quality-change", [this](Rml::Event& e)
    {
      const ezInt32 iSelection = static_cast<Rml::ElementFormControlSelect*>(e.GetCurrentElement())->GetSelection();

      if (iSelection >= 0)
      {
        cvar_OptionsTextureQuality = iSelection;
        RequestApplySettings();
      }
      //
    });

  pContext->RegisterEventHandler("shadow-quality-change", [this](Rml::Event& e)
    {
      const ezInt32 iSelection = static_cast<Rml::ElementFormControlSelect*>(e.GetCurrentElement())->GetSelection();

      if (iSelection >= 0)
      {
        cvar_OptionsShadowQuality = iSelection;
        RequestApplySettings();
      }
      //
    });

  pContext->RegisterEventHandler("master-volume-change", [this](Rml::Event& e)
    {
      cvar_OptionsMasterVolume = ezRmlUiUtils::GetChangedValue(e) / 100.0f;
      RequestApplySettings();
      m_bUpdateValueLabels = true;
      //
    });

  pContext->RegisterEventHandler("sound-group-volume-change", [this](Rml::Event& e)
    {
      // the element ID ends with the index, see RebuildSoundGroupRows()
      Rml::Element* pElement = e.GetCurrentElement();

      ezUInt32 uiIndex = 0;
      if (ezConversionUtils::StringToUInt(pElement->GetId().c_str() + ezStringUtils::GetStringElementCount("sound-group-"), uiIndex).Failed())
        return;

      if (uiIndex >= m_SoundGroups.GetCount())
        return;

      ezAppSettings::SetSoundGroupVolume(m_SoundGroups[uiIndex].m_sSoundGroup, ezRmlUiUtils::GetChangedValue(e) / 100.0f);
      RequestApplySettings();
      m_bUpdateValueLabels = true;
      //
    });

  pContext->RegisterEventHandler("input-rebind", [this](Rml::Event& e)
    {
      // the element ID ends with '<binding>-<slot>', see RebuildInputBindingRows()
      const char* szIndices = e.GetCurrentElement()->GetId().c_str() + ezStringUtils::GetStringElementCount("input-bind-");
      const char* szSeparator = ezStringUtils::FindSubString(szIndices, "-");

      if (szSeparator == nullptr)
        return;

      ezUInt32 uiBinding = 0;
      ezUInt32 uiSlot = 0;

      if (ezConversionUtils::StringToUInt(ezStringView(szIndices, szSeparator), uiBinding).Failed() ||
          ezConversionUtils::StringToUInt(szSeparator + 1, uiSlot).Failed())
        return;

      m_InputRebinding.StartCapture(uiBinding, uiSlot);
      m_bUpdateBindingLabels = true;
      //
    });

  pContext->RegisterEventHandler("input-unbind", [this](Rml::Event& e)
    {
      ezUInt32 uiBinding = 0;
      if (ezConversionUtils::StringToUInt(e.GetCurrentElement()->GetId().c_str() + ezStringUtils::GetStringElementCount("input-unbind-"), uiBinding).Failed())
        return;

      m_InputRebinding.ClearBindings(uiBinding);
      m_bUpdateBindingLabels = true;
      //
    });

  pContext->RegisterEventHandler("input-restore", [this](Rml::Event& e)
    {
      ezUInt32 uiBinding = 0;
      if (ezConversionUtils::StringToUInt(e.GetCurrentElement()->GetId().c_str() + ezStringUtils::GetStringElementCount("input-restore-"), uiBinding).Failed())
        return;

      m_InputRebinding.RestoreDefault(uiBinding);
      m_bUpdateBindingLabels = true;
      //
    });

  pContext->RegisterEventHandler("player-name-change", [](Rml::Event& e)
    {
      cvar_OptionsPlayerName = e.GetParameter("value", Rml::String()).c_str();
      //
    });

  pContext->RegisterEventHandler("settings-defaults", [this](Rml::Event& e)
    {
      RestoreDefaultSettings(e.GetCurrentElement()->GetOwnerDocument());
      //
    });

  pContext->RegisterEventHandler("window-mode-change", [this](Rml::Event& e)
    {
      // the radio button that loses its check mark reports a change as well
      if (!e.GetParameter("checked", false))
        return;

      ezUInt32 uiSelection = 0;

      if (ezConversionUtils::StringToUInt(e.GetParameter("value", Rml::String()).c_str(), uiSelection).Succeeded() && uiSelection < ezAppSettings::GetWindowModes().GetCount())
      {
        m_PendingWindowDesc.m_WindowMode = ezAppSettings::GetWindowModes()[uiSelection];

        // a fullscreen window uses the monitor's resolution
        RebuildResolutionList(e.GetCurrentElement()->GetOwnerDocument());
        UpdateResolutionEnabledState(e.GetCurrentElement()->GetOwnerDocument());
      }
      //
    });

  pContext->RegisterEventHandler("monitor-change", [this](Rml::Event& e)
    {
      // entry 0 is 'primary monitor' (-1), the rest map to the enumerated screens
      const ezInt32 iSelection = static_cast<Rml::ElementFormControlSelect*>(e.GetCurrentElement())->GetSelection();

      if (iSelection >= 0)
      {
        m_PendingWindowDesc.m_iMonitor = static_cast<ezInt8>(iSelection - 1);

        RebuildResolutionList(e.GetCurrentElement()->GetOwnerDocument());
      }
      //
    });

  pContext->RegisterEventHandler("resolution-change", [this](Rml::Event& e)
    {
      // RebuildResolutionList() also triggers this event. In fullscreen it shows the monitor's resolution,
      // which must not replace the resolution for windowed mode.
      if (ezWindowMode::IsFullscreen(m_PendingWindowDesc.m_WindowMode))
        return;

      const ezInt32 iSelection = static_cast<Rml::ElementFormControlSelect*>(e.GetCurrentElement())->GetSelection();

      if (iSelection >= 0 && iSelection < (ezInt32)m_Resolutions.GetCount())
      {
        m_PendingWindowDesc.m_Resolution = m_Resolutions[iSelection];
      }
      //
    });

  pContext->RegisterEventHandler("msaa-change", [this](Rml::Event& e)
    {
      const ezInt32 iSelection = static_cast<Rml::ElementFormControlSelect*>(e.GetCurrentElement())->GetSelection();

      if (iSelection >= 0 && iSelection < (ezInt32)m_MsaaModes.GetCount())
      {
        // the render pipeline picks this up through its blackboard, no restart needed
        cvar_RenderingPipelineMSAA = m_MsaaModes[iSelection];
      }
      //
    });

  pContext->RegisterEventHandler("display-apply", [this](Rml::Event& e)
    {
      // applied in TickMainThread(), resizing the window from a worker thread deadlocks
      m_bApplyDisplaySettings = true;
      //
    });
}

void ezRmlUiMainMenuComponent::ApplyStyleSheet(Rml::ElementDocument* pDocument, StyleSheetState& inout_state)
{
  if (m_sStyleSheet.IsEmpty() || pDocument->GetStyleSheetContainer() == inout_state.m_pApplied.get() || pDocument == inout_state.m_pFailedDocument)
    return;

  // not cached by RmlUi, so changes to the file show up when the document gets reloaded
  Rml::SharedPtr<Rml::StyleSheetContainer> pExtraSheet = Rml::Factory::InstanceStyleSheetFile(m_sStyleSheet.GetData());

  if (pExtraSheet == nullptr)
  {
    ezLog::Error("Failed to load the main menu style sheet '{}'.", m_sStyleSheet);
    inout_state.m_pFailedDocument = pDocument;
    return;
  }

  // the same as what RmlUi does for several <link> elements
  if (const Rml::StyleSheetContainer* pDocumentSheet = pDocument->GetStyleSheetContainer())
  {
    inout_state.m_pApplied = pDocumentSheet->CombineStyleSheetContainer(*pExtraSheet);
  }
  else
  {
    inout_state.m_pApplied = pExtraSheet;
  }

  pDocument->SetStyleSheetContainer(inout_state.m_pApplied);
}

void ezRmlUiMainMenuComponent::Update()
{
  // m_SoundGroups is a property and may change while the component is active, e.g. when it is edited during play-the-game
  if (m_uiSoundGroupRows != m_SoundGroups.GetCount())
  {
    m_uiSoundGroupRows = m_SoundGroups.GetCount();
    m_bWidgetsInitialized = false;
  }

  ezRmlUiCanvas2DComponent* pMenuCanvas = GetCanvas(m_hMenuCanvas);

  if (pMenuCanvas != nullptr && pMenuCanvas->IsActive())
  {
    if (ezRmlUiContext* pContext = pMenuCanvas->GetRmlContext())
    {
      if (Rml::ElementDocument* pDocument = pContext->GetDocument(0))
      {
        ApplyStyleSheet(pDocument, m_MenuStyleSheet);

        if (!m_bMenuHandlersRegistered)
        {
          m_bMenuHandlersRegistered = true;
          RegisterMenuEventHandlers(pContext);
          UpdateStats(pDocument);
          UpdateTitle(pDocument);
        }

        if (m_bFocusPending)
        {
          m_bFocusPending = false;
          ezRmlUiUtils::FocusFirstElement(pDocument);
        }
      }
    }
  }

  ezRmlUiCanvas2DComponent* pSettingsCanvas = GetCanvas(m_hSettingsCanvas);

  if (pSettingsCanvas == nullptr)
    return;

  // done here, because this component updates before the canvas
  pSettingsCanvas->SetPassInput(!m_InputRebinding.IsBlockingUiInput());

  if (!pSettingsCanvas->IsActive())
    return;

  ezRmlUiContext* pContext = pSettingsCanvas->GetRmlContext();

  if (pContext == nullptr)
    return;

  // the canvas loads the document during its first update
  Rml::ElementDocument* pDocument = pContext->GetDocument(0);

  if (pDocument == nullptr)
    return;

  if (!m_bSettingsHandlersRegistered)
  {
    m_bSettingsHandlersRegistered = true;
    RegisterSettingsEventHandlers(pContext);
  }

  ApplyStyleSheet(pDocument, m_SettingsStyleSheet);

  // these CVars can also be changed from elsewhere, e.g. the console
  ezRmlUiUtils::SetChecked(pDocument->GetElementById("check-vsync"), ezGameApplication::cvar_AppVSync);
  ezRmlUiUtils::SetChecked(pDocument->GetElementById("check-fps"), ezGameApplication::cvar_AppShowFPS);
  ezRmlUiUtils::SetChecked(pDocument->GetElementById("check-ssao"), cvar_RenderingPipelineSSAO != 0);
  ezRmlUiUtils::SetChecked(pDocument->GetElementById("check-sss"), cvar_RenderingPipelineSSS);

  // The canvas only updates its document when it gets input. While a key is captured it gets none, so the changes from here have to be announced.
  bool bDocumentChanged = UpdateRenderScaleWidgets(pDocument);

  if (!m_bWidgetsInitialized)
  {
    m_bWidgetsInitialized = true;
    bDocumentChanged = true;

    if (auto pWindow = GetMainWindow())
    {
      m_PendingWindowDesc = pWindow->GetCreationDescription();
    }

    RebuildMonitorList(pDocument);
    RebuildResolutionList(pDocument);
    RebuildMsaaList(pDocument);
    RebuildSoundGroupRows(pDocument);
    RebuildInputBindingRows(pDocument);
    InitializeWidgetsFromSettings(pDocument);
    UpdateValueLabels(pDocument);
    UpdateInputBindingLabels(pDocument);
  }

  if (m_bFocusPending)
  {
    m_bFocusPending = false;
    ezRmlUiUtils::FocusFirstElement(pDocument);
  }

  if (m_bUpdateValueLabels)
  {
    m_bUpdateValueLabels = false;
    bDocumentChanged = true;
    UpdateValueLabels(pDocument);
  }

  if (m_bUpdateBindingLabels)
  {
    m_bUpdateBindingLabels = false;
    bDocumentChanged = true;
    UpdateInputBindingLabels(pDocument);
  }

  ezRmlUiUtils::SetInnerRmlIfChanged(pDocument->GetElementById("display-status"), m_sDisplayStatus.GetData());

  if (auto pOverlay = pDocument->GetElementById("rebind-overlay"))
  {
    const bool bShowOverlay = m_InputRebinding.IsCapturing();

    if (pOverlay->IsClassSet("visible") != bShowOverlay)
    {
      pOverlay->SetClass("visible", bShowOverlay);
      bDocumentChanged = true;
    }
  }

  if (bDocumentChanged)
  {
    pSettingsCanvas->RequestUpdate();
  }
}

void ezRmlUiMainMenuComponent::TickMainThread()
{
  if (IsMenuOpen())
  {
    if (m_uiCursorOverrideId == 0)
    {
      // the game may hide the cursor or clip it to the window
      ezMouseCursorOverrideDesc cursorDesc;
      cursorDesc.m_OSCursor = ezMouseCursorOverride::ForceOSCursor;
      cursorDesc.m_bForceNoClip = true;

      m_uiCursorOverrideId = ezInputManager::PushMouseCursorOverride(cursorDesc);
    }
  }
  else
  {
    ezInputManager::PopMouseCursorOverride(m_uiCursorOverrideId);
    m_uiCursorOverrideId = 0;
  }

  if (m_InputRebinding.UpdateCapture())
  {
    m_bUpdateBindingLabels = true;
  }

  if (m_bApplySettings)
  {
    m_bApplySettings = false;
    ApplySettings();
  }

  if (m_bApplyDisplaySettings)
  {
    m_bApplyDisplaySettings = false;
    ApplyDisplaySettings();
  }
}

void ezRmlUiMainMenuComponent::InitializeWidgetsFromSettings(Rml::ElementDocument* pDocument)
{
  // Read from the 'Options.' CVars rather than from the engine state, so the menu shows the choice that was made,
  // even where several choices map to the same engine state.
  if (auto pSelect = ezRmlUiUtils::GetSelectElement(pDocument, "select-texture-filtering"))
  {
    pSelect->SetSelection(ezMath::Clamp<ezInt32>(cvar_OptionsTextureFiltering, 0, ezGALTextureQuality::Anisotropic16x));
  }

  if (auto pSelect = ezRmlUiUtils::GetSelectElement(pDocument, "select-texture-quality"))
  {
    pSelect->SetSelection(ezMath::Clamp<ezInt32>(cvar_OptionsTextureQuality, 0, ezAppSettings::NumTextureQualityLevels - 1));
  }

  if (auto pSelect = ezRmlUiUtils::GetSelectElement(pDocument, "select-shadow-quality"))
  {
    pSelect->SetSelection(ezMath::Clamp<ezInt32>(cvar_OptionsShadowQuality, 0, ezAppSettings::NumShadowQualityLevels - 1));
  }

  ezStringBuilder sValue;

  {
    const bool bHasSound = ezSingletonRegistry::GetSingletonInstance<ezSoundInterface>() != nullptr;

    if (auto pInput = ezRmlUiUtils::GetInputElement(pDocument, "master-volume"))
    {
      ezRmlUiUtils::SetDisabled(pInput, !bHasSound);

      sValue.SetFormat("{}", ToPercent(cvar_OptionsMasterVolume));
      pInput->SetValue(sValue.GetData());
    }

    for (ezUInt32 i = 0; i < m_SoundGroups.GetCount(); ++i)
    {
      sValue.SetFormat("sound-group-{}", i);

      auto pInput = ezRmlUiUtils::GetInputElement(pDocument, sValue.GetData());

      if (pInput == nullptr)
        continue;

      ezRmlUiUtils::SetDisabled(pInput, !bHasSound || m_SoundGroups[i].m_sSoundGroup.IsEmpty());

      sValue.SetFormat("{}", ToPercent(ezAppSettings::GetSoundGroupVolume(m_SoundGroups[i].m_sSoundGroup)));
      pInput->SetValue(sValue.GetData());
    }

    if (auto pStatus = pDocument->GetElementById("audio-status"))
    {
      pStatus->SetInnerRML(bHasSound ? "" : "No sound plugin is loaded.");
    }
  }

  if (auto pInput = ezRmlUiUtils::GetInputElement(pDocument, "ui-scale"))
  {
    sValue.SetFormat("{}", ToPercent(cvar_OptionsUiScale));
    pInput->SetValue(sValue.GetData());
  }

  {
    // a mode that isn't offered shows up as the closest match
    const auto windowModes = ezAppSettings::GetWindowModes();
    ezInt32 iSelected = ezWindowMode::IsFullscreen(m_PendingWindowDesc.m_WindowMode) ? 1 : 0;

    for (ezInt32 i = 0; i < (ezInt32)windowModes.GetCount(); ++i)
    {
      if (windowModes[i] == m_PendingWindowDesc.m_WindowMode)
      {
        iSelected = i;
        break;
      }
    }

    // this ends up in the 'window-mode-change' handler, which sets the same mode again
    for (ezInt32 i = 0; i < (ezInt32)windowModes.GetCount(); ++i)
    {
      sValue.SetFormat("window-mode-{}", i);
      ezRmlUiUtils::SetChecked(ezRmlUiUtils::GetInputElement(pDocument, sValue.GetData()), i == iSelected);
    }
  }

  if (auto pInput = ezRmlUiUtils::GetInputElement(pDocument, "player-name"))
  {
    pInput->SetValue(cvar_OptionsPlayerName.GetValue().GetData());
  }

  UpdateResolutionEnabledState(pDocument);
}

void ezRmlUiMainMenuComponent::RebuildSoundGroupRows(Rml::ElementDocument* pDocument)
{
  auto pRows = pDocument->GetElementById("sound-group-rows");

  if (pRows == nullptr)
    return;

  ezStringBuilder sRml, sRow;

  for (ezUInt32 i = 0; i < m_SoundGroups.GetCount(); ++i)
  {
    sRow.SetFormat("<tr><td>{}</td><td><input type=\"range\" min=\"0\" max=\"100\" value=\"{}\" id=\"sound-group-{}\" onchange=\"sound-group-volume-change\"/></td><td class=\"value\" id=\"sound-group-{}-value\"></td></tr>",
      m_SoundGroups[i].m_sLabel, ToPercent(ezAppSettings::GetSoundGroupVolume(m_SoundGroups[i].m_sSoundGroup)), i, i);

    sRml.Append(sRow.GetView());
  }

  pRows->SetInnerRML(sRml.GetData());
}

void ezRmlUiMainMenuComponent::UpdateValueLabels(Rml::ElementDocument* pDocument)
{
  // Must not be called from a slider's change event: writing to the same row makes the slider send the event again, endlessly.
  ezStringBuilder sId, sValue;

  auto SetLabel = [&](const char* szId, const char* szText)
  {
    if (auto pElement = pDocument->GetElementById(szId))
    {
      pElement->SetInnerRML(szText);
    }
  };

  sValue.SetFormat("{}%%", ToPercent(cvar_OptionsMasterVolume));
  SetLabel("master-volume-value", sValue.GetData());

  sValue.SetFormat("{}%%", ToPercent(cvar_OptionsUiScale));
  SetLabel("ui-scale-value", sValue.GetData());

  for (ezUInt32 i = 0; i < m_SoundGroups.GetCount(); ++i)
  {
    sId.SetFormat("sound-group-{}-value", i);
    sValue.SetFormat("{}%%", ToPercent(ezAppSettings::GetSoundGroupVolume(m_SoundGroups[i].m_sSoundGroup)));

    SetLabel(sId.GetData(), sValue.GetData());
  }
}

void ezRmlUiMainMenuComponent::RebuildInputBindingRows(Rml::ElementDocument* pDocument)
{
  auto pRows = pDocument->GetElementById("input-binding-rows");
  const auto bindings = m_InputRebinding.GetBindings();

  if (pRows == nullptr || bindings.IsEmpty())
    return;

  // with several input sets the same action name can appear more than once
  bool bShowInputSet = false;

  for (const auto& binding : bindings)
  {
    if (binding.m_sInputSet != bindings[0].m_sInputSet)
    {
      bShowInputSet = true;
      break;
    }
  }

  ezStringBuilder sRml, sRow, sLabel;

  for (ezUInt32 i = 0; i < bindings.GetCount(); ++i)
  {
    const auto& binding = bindings[i];

    sLabel = ezInputManager::GetActionDisplayName(binding.m_sAction);

    if (bShowInputSet)
    {
      sLabel.PrependFormat("{}: ", binding.m_sInputSet);
    }

    sRow.SetFormat("<tr><td>{}</td>", sLabel);

    // the RML document has one column per slot
    for (ezUInt32 uiSlot = 0; uiSlot < ezInputRebinding::MaxSlots; ++uiSlot)
    {
      // the caption is set by UpdateInputBindingLabels()
      sRow.AppendFormat("<td><button class=\"binding\" id=\"input-bind-{}-{}\" onclick=\"input-rebind\"></button></td>", i, uiSlot);
    }

    sRow.AppendFormat("<td><button class=\"restore\" id=\"input-restore-{}\" onclick=\"input-restore\">&lt;</button></td>", i);
    sRow.AppendFormat("<td><button class=\"unbind\" id=\"input-unbind-{}\" onclick=\"input-unbind\">X</button></td>", i);

    // the empty margin column
    sRow.Append("<td></td></tr>");

    sRml.Append(sRow.GetView());
  }

  pRows->SetInnerRML(sRml.GetData());
}

void ezRmlUiMainMenuComponent::UpdateInputBindingLabels(Rml::ElementDocument* pDocument)
{
  ezStringBuilder sId, sLabel;

  for (ezUInt32 i = 0; i < m_InputRebinding.GetBindings().GetCount(); ++i)
  {
    for (ezUInt32 uiSlot = 0; uiSlot < ezInputRebinding::MaxSlots; ++uiSlot)
    {
      sId.SetFormat("input-bind-{}-{}", i, uiSlot);

      auto pButton = pDocument->GetElementById(sId.GetData());

      if (pButton == nullptr)
        continue;

      const ezString sSlot = m_InputRebinding.GetBoundSlot(i, uiSlot);

      if (m_InputRebinding.IsCapturing(i, uiSlot))
      {
        sLabel = "Press a key...";
      }
      else if (sSlot.IsEmpty())
      {
        sLabel = "-";
      }
      else
      {
        sLabel = ezInputManager::GetInputSlotDisplayName(sSlot);
      }

      pButton->SetInnerRML(sLabel.GetData());
    }
  }
}

void ezRmlUiMainMenuComponent::RestoreDefaultSettings(Rml::ElementDocument* pDocument)
{
  // Only the visible settings are reset. Checking visibility instead of a tab index keeps this working with a different tab layout.
  // The window settings are left alone, they only change through 'Apply'.
  auto IsShown = [&](const char* szId) -> bool
  {
    auto pElement = pDocument->GetElementById(szId);
    return pElement != nullptr && pElement->IsVisible(true);
  };

  if (IsShown("check-fps"))
  {
    ezGameApplication::cvar_AppShowFPS = ezGameApplication::cvar_AppShowFPS.GetValue(ezCVarValue::Default);
  }

  if (IsShown("player-name"))
  {
    cvar_OptionsPlayerName = cvar_OptionsPlayerName.GetValue(ezCVarValue::Default);
  }

  if (IsShown("ui-scale"))
  {
    cvar_OptionsUiScale = cvar_OptionsUiScale.GetValue(ezCVarValue::Default);
  }

  if (IsShown("check-vsync"))
  {
    ezGameApplication::cvar_AppVSync = ezGameApplication::cvar_AppVSync.GetValue(ezCVarValue::Default);
  }

  if (IsShown("check-ssao"))
  {
    cvar_RenderingPipelineSSAO = cvar_RenderingPipelineSSAO.GetValue(ezCVarValue::Default);
  }

  if (IsShown("check-sss"))
  {
    cvar_RenderingPipelineSSS = cvar_RenderingPipelineSSS.GetValue(ezCVarValue::Default);
  }

  if (IsShown("render-scale"))
  {
    ezGameApplication::cvar_AppRenderScale = ezGameApplication::cvar_AppRenderScale.GetValue(ezCVarValue::Default);
  }

  if (IsShown("select-texture-filtering"))
  {
    cvar_OptionsTextureFiltering = cvar_OptionsTextureFiltering.GetValue(ezCVarValue::Default);
  }

  if (IsShown("select-texture-quality"))
  {
    cvar_OptionsTextureQuality = cvar_OptionsTextureQuality.GetValue(ezCVarValue::Default);
  }

  if (IsShown("select-shadow-quality"))
  {
    cvar_OptionsShadowQuality = cvar_OptionsShadowQuality.GetValue(ezCVarValue::Default);
  }

  if (IsShown("select-msaa"))
  {
    cvar_RenderingPipelineMSAA = cvar_RenderingPipelineMSAA.GetValue(ezCVarValue::Default);
    RebuildMsaaList(pDocument);
  }

  if (IsShown("master-volume"))
  {
    cvar_OptionsMasterVolume = cvar_OptionsMasterVolume.GetValue(ezCVarValue::Default);
  }

  ezStringBuilder sId;
  for (ezUInt32 i = 0; i < m_SoundGroups.GetCount(); ++i)
  {
    sId.SetFormat("sound-group-{}", i);

    if (IsShown(sId))
    {
      ezAppSettings::SetSoundGroupVolume(m_SoundGroups[i].m_sSoundGroup, 1.0f);
    }
  }

  if (IsShown("input-binding-rows"))
  {
    m_InputRebinding.RestoreDefaults();
  }

  RequestApplySettings();

  InitializeWidgetsFromSettings(pDocument);
  UpdateValueLabels(pDocument);
  UpdateInputBindingLabels(pDocument);
}

void ezRmlUiMainMenuComponent::UpdateStats(Rml::ElementDocument* pDocument)
{
  auto pElement = pDocument->GetElementById("menu-stats");

  if (pElement == nullptr)
    return;

  // __DATE__ is the compile date of this file, the closest to a build date that is available
  ezStringBuilder sStats;
  sStats.SetFormat("ezEngine {}.{}.{} ({})<br/>{}<br/>{} {}<br/>Built {}",
    BUILDSYSTEM_SDKVERSION_MAJOR, BUILDSYSTEM_SDKVERSION_MINOR, BUILDSYSTEM_SDKVERSION_PATCH, BUILDSYSTEM_BUILDTYPE,
    ezGameApplicationBase::GetGameApplicationBaseInstance()->GetApplicationName(),
    ezSystemInformation::Get().GetPlatformName(), ezSystemInformation::Get().Is64BitOS() ? "64 Bit" : "32 Bit",
    __DATE__);

  pElement->SetInnerRML(sStats.GetData());
}

void ezRmlUiMainMenuComponent::UpdateTitle(Rml::ElementDocument* pDocument)
{
  auto pElement = pDocument->GetElementById("menu-title");

  if (pElement == nullptr)
    return;

  ezStringBuilder sTitle = m_sTitle;

  if (sTitle.IsEmpty() && ezFileSystem::ResolveSpecialDirectory(">project", sTitle).Succeeded())
  {
    sTitle.Trim(nullptr, "/\\");
    sTitle = sTitle.GetFileName();
  }

  // the title is plain text, not RML
  pElement->SetInnerRML(Rml::StringUtilities::EncodeRml(sTitle.GetData()));
}

void ezRmlUiMainMenuComponent::RebuildMonitorList(Rml::ElementDocument* pDocument)
{
  m_Screens.Clear();
  ezScreen::EnumerateScreens(m_Screens).IgnoreResult();

  auto pSelect = ezRmlUiUtils::GetSelectElement(pDocument, "select-monitor");

  if (pSelect == nullptr)
    return;

  pSelect->RemoveAll();

  // index 0 maps to monitor -1
  ezRmlUiUtils::AddIndexedOption(pSelect, "Primary Monitor", 0);

  ezStringBuilder sName;

  for (ezUInt32 i = 0; i < m_Screens.GetCount(); ++i)
  {
    const auto& screen = m_Screens[i];

    sName = screen.m_sDisplayName.IsEmpty() ? screen.m_sDisplayID : screen.m_sDisplayName;

    if (screen.m_bIsPrimary)
    {
      sName.Append(" (Primary)");
    }

    ezRmlUiUtils::AddIndexedOption(pSelect, sName.GetData(), i + 1);
  }

  if (m_PendingWindowDesc.m_iMonitor >= 0 && m_PendingWindowDesc.m_iMonitor < (ezInt8)m_Screens.GetCount())
  {
    pSelect->SetSelection(m_PendingWindowDesc.m_iMonitor + 1);
  }
  else
  {
    pSelect->SetSelection(0);
  }
}

void ezRmlUiMainMenuComponent::RebuildResolutionList(Rml::ElementDocument* pDocument)
{
  const ezInt32 iScreen = ezAppSettings::FindScreen(m_Screens, m_PendingWindowDesc.m_iMonitor);
  ezAppSettings::GetResolutions(m_Screens, iScreen, m_Resolutions);

  // A fullscreen window shows the monitor's resolution. m_PendingWindowDesc keeps the windowed resolution,
  // so that switching back to windowed returns to the user's size.
  ezSizeU32 shownResolution = m_PendingWindowDesc.m_Resolution;

  if (ezWindowMode::IsFullscreen(m_PendingWindowDesc.m_WindowMode) && iScreen >= 0)
  {
    shownResolution.width = m_Screens[iScreen].m_iResolutionX;
    shownResolution.height = m_Screens[iScreen].m_iResolutionY;
  }

  auto pSelect = ezRmlUiUtils::GetSelectElement(pDocument, "select-resolution");

  if (pSelect == nullptr)
    return;

  pSelect->RemoveAll();

  ezInt32 iCurrent = -1;
  ezStringBuilder sLabel;

  for (ezUInt32 i = 0; i < m_Resolutions.GetCount(); ++i)
  {
    sLabel.SetFormat("{} x {}", m_Resolutions[i].width, m_Resolutions[i].height);
    ezRmlUiUtils::AddIndexedOption(pSelect, sLabel.GetData(), i);

    if (m_Resolutions[i] == shownResolution)
    {
      iCurrent = i;
    }
  }

  if (iCurrent < 0)
  {
    // e.g. a freely resized window, added as an extra entry rather than silently changed
    sLabel.SetFormat("{} x {}", shownResolution.width, shownResolution.height);
    m_Resolutions.PushBack(shownResolution);
    iCurrent = m_Resolutions.GetCount() - 1;

    ezRmlUiUtils::AddIndexedOption(pSelect, sLabel.GetData(), iCurrent);
  }

  pSelect->SetSelection(iCurrent);
}

void ezRmlUiMainMenuComponent::UpdateResolutionEnabledState(Rml::ElementDocument* pDocument)
{
  if (auto pSelect = ezRmlUiUtils::GetSelectElement(pDocument, "select-resolution"))
  {
    ezRmlUiUtils::SetDisabled(pSelect, ezWindowMode::IsFullscreen(m_PendingWindowDesc.m_WindowMode));
  }
}

void ezRmlUiMainMenuComponent::RebuildMsaaList(Rml::ElementDocument* pDocument)
{
  ezAppSettings::GetSupportedMsaaModes(m_MsaaModes);

  auto pSelect = ezRmlUiUtils::GetSelectElement(pDocument, "select-msaa");

  if (pSelect == nullptr)
    return;

  pSelect->RemoveAll();

  // an unsupported setting, e.g. from a config made on another GPU, is replaced by the closest lower mode
  const ezInt32 iCVarMode = cvar_RenderingPipelineMSAA;
  ezInt32 iCurrent = 0;
  ezStringBuilder sLabel;

  for (ezUInt32 i = 0; i < m_MsaaModes.GetCount(); ++i)
  {
    const ezGALMSAASampleCount::Enum mode = ezAppSettings::GetMsaaSampleCount(m_MsaaModes[i]);

    if (mode == ezGALMSAASampleCount::None)
    {
      sLabel = "Off";
    }
    else
    {
      sLabel.SetFormat("{}x", (ezInt32)mode);
    }

    ezRmlUiUtils::AddIndexedOption(pSelect, sLabel.GetData(), i);

    if (m_MsaaModes[i] <= iCVarMode)
    {
      iCurrent = i;
    }
  }

  if (m_MsaaModes.IsEmpty())
    return;

  if (cvar_RenderingPipelineMSAA != m_MsaaModes[iCurrent])
  {
    cvar_RenderingPipelineMSAA = m_MsaaModes[iCurrent];
  }

  pSelect->SetSelection(iCurrent);
}

bool ezRmlUiMainMenuComponent::UpdateRenderScaleWidgets(Rml::ElementDocument* pDocument)
{
  const bool bAuto = ezGameApplication::cvar_AppRenderScale <= 0.0f;
  const ezInt32 iPercent = (ezInt32)ezMath::Round(ezRenderWorld::GetEffectiveRenderScale(GetMainView(), ezGameApplication::cvar_AppRenderScale) * 100.0f);

  ezRmlUiUtils::SetChecked(pDocument->GetElementById("check-render-scale-auto"), bAuto);

  bool bChanged = false;
  ezStringBuilder sValue;

  if (auto pInput = ezRmlUiUtils::GetInputElement(pDocument, "render-scale"))
  {
    ezRmlUiUtils::SetDisabled(pInput, bAuto);

    // Only written when it differs, because setting the value sends a change event.
    double fShown = 0.0;
    if (ezConversionUtils::StringToFloat(pInput->GetValue().c_str(), fShown).Failed() || (ezInt32)ezMath::Round(fShown) != iPercent)
    {
      sValue.SetFormat("{}", iPercent);
      pInput->SetValue(sValue.GetData());
      bChanged = true;
    }
  }

  sValue.SetFormat("{}%%", iPercent);
  if (auto pLabel = pDocument->GetElementById("render-scale-value"); pLabel != nullptr && pLabel->GetInnerRML() != sValue.GetData())
  {
    pLabel->SetInnerRML(sValue.GetData());
    bChanged = true;
  }

  return bChanged;
}

void ezRmlUiMainMenuComponent::ApplyDisplaySettings()
{
  m_sDisplayStatus = ezAppSettings::GetWindowResultText(ezAppSettings::ApplyWindowSettings(m_PendingWindowDesc));
}

EZ_STATICLINK_FILE(GameComponentsPlugin, GameComponentsPlugin_UI_Implementation_RmlUiMainMenuComponent);
