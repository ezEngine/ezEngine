#include <Inspector/InspectorPCH.h>

#include <Inspector/CVarsWidget.moc.h>
#include <Inspector/DataTransferWidget.moc.h>
#include <Inspector/FileWidget.moc.h>
#include <Inspector/GlobalEventsWidget.moc.h>
#include <Inspector/InputWidget.moc.h>
#include <Inspector/LogDockWidget.moc.h>
#include <Inspector/MainWidget.moc.h>
#include <Inspector/MainWindow.moc.h>
#include <Inspector/MemoryWidget.moc.h>
#include <Inspector/PluginsWidget.moc.h>
#include <Inspector/ReflectionWidget.moc.h>
#include <Inspector/RenderGraphWidget.moc.h>
#include <Inspector/ResourceWidget.moc.h>
#include <Inspector/SubsystemsWidget.moc.h>

const int g_iDockingStateVersion = 1;

ezQtMainWindow* ezQtMainWindow::s_pWidget = nullptr;

ezQtMainWindow::ezQtMainWindow()
  : QMainWindow()
{
  s_pWidget = this;

  setupUi(this);

  m_DockManager = new ads::CDockManager(this);
  // The palette of the editor is made for the regular style sheet. By default the docking system would use another one for dark palettes.
  m_DockManager->setColorSchemeMode(ads::CDockManager::ColorSchemeMode::Light);
  m_DockManager->setConfigFlags(
    static_cast<ads::CDockManager::ConfigFlags>(ads::CDockManager::DockAreaHasCloseButton | ads::CDockManager::DockAreaCloseButtonClosesTab |
                                                ads::CDockManager::OpaqueSplitterResize | ads::CDockManager::AllTabsHaveCloseButton));

  QSettings Settings;
  m_sConnectionTarget = Settings.value("LastConnection", QLatin1String("localhost:1040")).toString();
  SetAlwaysOnTop((OnTopMode)Settings.value("AlwaysOnTop", (int)WhenConnected).toInt());

  Settings.beginGroup("MainWindow");

  const bool bRestoreDockingState = Settings.value("DockingVersion") == g_iDockingStateVersion;

  if (bRestoreDockingState)
  {
    restoreGeometry(Settings.value("WindowGeometry", saveGeometry()).toByteArray());
  }

  // The dock manager will set ownership to null on add so there is no reason to provide an owner here. Setting one will actually cause memory corruptions on shutdown for unknown reasons.
  ezQtMainWidget* pMainWidget = new ezQtMainWidget(m_DockManager);
  ezQtLogDockWidget* pLogWidget = new ezQtLogDockWidget(m_DockManager);
  ezQtMemoryWidget* pMemoryWidget = new ezQtMemoryWidget(m_DockManager);
  ezQtInputWidget* pInputWidget = new ezQtInputWidget(m_DockManager);
  ezQtCVarsWidget* pCVarsWidget = new ezQtCVarsWidget(m_DockManager);
  ezQtSubsystemsWidget* pSubsystemsWidget = new ezQtSubsystemsWidget(m_DockManager);
  ezQtFileWidget* pFileWidget = new ezQtFileWidget(m_DockManager);
  ezQtPluginsWidget* pPluginsWidget = new ezQtPluginsWidget(m_DockManager);
  ezQtGlobalEventsWidget* pGlobalEventesWidget = new ezQtGlobalEventsWidget(m_DockManager);
  ezQtReflectionWidget* pReflectionWidget = new ezQtReflectionWidget(m_DockManager);
  ezQtDataWidget* pDataWidget = new ezQtDataWidget(m_DockManager);
  ezQtResourceWidget* pResourceWidget = new ezQtResourceWidget(m_DockManager);
  ezQtRenderGraphWidget* pRenderGraphWidget = new ezQtRenderGraphWidget(m_DockManager);

  EZ_VERIFY(nullptr != QWidget::connect(pMainWidget, &ads::CDockWidget::viewToggled, this, &ezQtMainWindow::DockWidgetVisibilityChanged), "");
  EZ_VERIFY(nullptr != QWidget::connect(pLogWidget, &ads::CDockWidget::viewToggled, this, &ezQtMainWindow::DockWidgetVisibilityChanged), "");
  EZ_VERIFY(nullptr != QWidget::connect(pMemoryWidget, &ads::CDockWidget::viewToggled, this, &ezQtMainWindow::DockWidgetVisibilityChanged), "");
  EZ_VERIFY(nullptr != QWidget::connect(pInputWidget, &ads::CDockWidget::viewToggled, this, &ezQtMainWindow::DockWidgetVisibilityChanged), "");
  EZ_VERIFY(nullptr != QWidget::connect(pCVarsWidget, &ads::CDockWidget::viewToggled, this, &ezQtMainWindow::DockWidgetVisibilityChanged), "");
  EZ_VERIFY(nullptr != QWidget::connect(pReflectionWidget, &ads::CDockWidget::viewToggled, this, &ezQtMainWindow::DockWidgetVisibilityChanged), "");
  EZ_VERIFY(nullptr != QWidget::connect(pSubsystemsWidget, &ads::CDockWidget::viewToggled, this, &ezQtMainWindow::DockWidgetVisibilityChanged), "");
  EZ_VERIFY(nullptr != QWidget::connect(pFileWidget, &ads::CDockWidget::viewToggled, this, &ezQtMainWindow::DockWidgetVisibilityChanged), "");
  EZ_VERIFY(nullptr != QWidget::connect(pPluginsWidget, &ads::CDockWidget::viewToggled, this, &ezQtMainWindow::DockWidgetVisibilityChanged), "");
  EZ_VERIFY(
    nullptr != QWidget::connect(pGlobalEventesWidget, &ads::CDockWidget::viewToggled, this, &ezQtMainWindow::DockWidgetVisibilityChanged), "");
  EZ_VERIFY(nullptr != QWidget::connect(pDataWidget, &ads::CDockWidget::viewToggled, this, &ezQtMainWindow::DockWidgetVisibilityChanged), "");
  EZ_VERIFY(nullptr != QWidget::connect(pResourceWidget, &ads::CDockWidget::viewToggled, this, &ezQtMainWindow::DockWidgetVisibilityChanged), "");
  EZ_VERIFY(nullptr != QWidget::connect(pRenderGraphWidget, &ads::CDockWidget::viewToggled, this, &ezQtMainWindow::DockWidgetVisibilityChanged), "");

  QMenu* pHistoryMenu = new QMenu;
  pHistoryMenu->setTearOffEnabled(true);
  pHistoryMenu->setTitle(QLatin1String("Stat Histories"));
  pHistoryMenu->setIcon(QIcon(":/Icons/Icons/StatHistory.svg"));

  for (ezUInt32 i = 0; i < 10; ++i)
  {
    m_pStatHistoryWidgets[i] = new ezQtStatVisWidget(m_DockManager, this, i);

    EZ_VERIFY(
      nullptr != QWidget::connect(m_pStatHistoryWidgets[i], &ads::CDockWidget::viewToggled, this, &ezQtMainWindow::DockWidgetVisibilityChanged), "");

    pHistoryMenu->addAction(&m_pStatHistoryWidgets[i]->m_ShowWindowAction);

    m_pActionShowStatIn[i] = new QAction(this);

    EZ_VERIFY(nullptr != QWidget::connect(m_pActionShowStatIn[i], &QAction::triggered, ezQtMainWidget::s_pWidget, &ezQtMainWidget::ShowStatIn), "");
  }

  setContextMenuPolicy(Qt::NoContextMenu);

  menuWindows->addMenu(pHistoryMenu);

  ads::CDockAreaWidget* pMainArea = m_DockManager->addDockWidget(ads::LeftDockWidgetArea, pMainWidget);
  ads::CDockAreaWidget* pRightArea = m_DockManager->addDockWidget(ads::RightDockWidgetArea, pCVarsWidget);
  // pMainArea is in the horizontal splitter here, after the log is docked below it, it is in a vertical one
  m_DockManager->setSplitterSizes(pMainArea, {220, 900});
  m_DockManager->addDockWidget(ads::BottomDockWidgetArea, pLogWidget, pMainArea);

  m_DockManager->addDockWidgetTabToArea(pGlobalEventesWidget, pRightArea);
  m_DockManager->addDockWidgetTabToArea(pDataWidget, pRightArea);
  m_DockManager->addDockWidgetTabToArea(pInputWidget, pRightArea);
  m_DockManager->addDockWidgetTabToArea(pPluginsWidget, pRightArea);
  m_DockManager->addDockWidgetTabToArea(pReflectionWidget, pRightArea);
  m_DockManager->addDockWidgetTabToArea(pResourceWidget, pRightArea);
  m_DockManager->addDockWidgetTabToArea(pRenderGraphWidget, pRightArea);
  m_DockManager->addDockWidgetTabToArea(pSubsystemsWidget, pRightArea);

  ads::CDockAreaWidget* pBottomArea = m_DockManager->addDockWidget(ads::BottomDockWidgetArea, pFileWidget, pRightArea);
  m_DockManager->addDockWidgetTabToArea(pMemoryWidget, pBottomArea);

  for (ezUInt32 i = 0; i < 10; ++i)
  {
    m_DockManager->addDockWidgetTabToArea(m_pStatHistoryWidgets[i], pBottomArea);
    m_pStatHistoryWidgets[i]->toggleView(false);
  }

  m_DockManager->setSplitterSizes(pMainArea, {550, 120});

  pMemoryWidget->raise();
  pLogWidget->raise();
  pCVarsWidget->raise();

  if (bRestoreDockingState)
  {
    auto dockState = Settings.value("DockManagerState");
    if (dockState.isValid() && dockState.typeId() == QMetaType::QByteArray)
    {
      m_DockManager->restoreState(dockState.toByteArray(), 1);
    }

    move(Settings.value("WindowPosition", pos()).toPoint());
    resize(Settings.value("WindowSize", size()).toSize());

    if (Settings.value("IsMaximized", isMaximized()).toBool())
    {
      showMaximized();
    }

    restoreState(Settings.value("WindowState", saveState()).toByteArray());
  }

  Settings.endGroup();

  for (ezInt32 i = 0; i < 10; ++i)
    m_pStatHistoryWidgets[i]->Load();

  UpdateWindowTitle();
  SetupNetworkTimer();
}

ezQtMainWindow::~ezQtMainWindow()
{
  for (ezInt32 i = 0; i < 10; ++i)
  {
    m_pStatHistoryWidgets[i]->Save();
  }
  // The dock manager does not take ownership of dock widgets.
  auto dockWidgets = m_DockManager->dockWidgetsMap();
  for (auto it = dockWidgets.begin(); it != dockWidgets.end(); ++it)
  {
    m_DockManager->removeDockWidget(it.value());
    delete it.value();
  }
}

void ezQtMainWindow::closeEvent(QCloseEvent* pEvent)
{
  const bool bMaximized = isMaximized();
  if (bMaximized)
    showNormal();

  QSettings Settings;

  Settings.beginGroup("MainWindow");

  Settings.setValue("DockingVersion", g_iDockingStateVersion);
  Settings.setValue("DockManagerState", m_DockManager->saveState(1));
  Settings.setValue("WindowGeometry", saveGeometry());
  Settings.setValue("WindowState", saveState());
  Settings.setValue("IsMaximized", bMaximized);
  Settings.setValue("WindowPosition", pos());
  if (!bMaximized)
    Settings.setValue("WindowSize", size());

  Settings.endGroup();
}

void ezQtMainWindow::SetupNetworkTimer()
{
  if (m_pNetworkTimer == nullptr)
  {
    m_pNetworkTimer = new QTimer(this);
    m_pNetworkTimer->setSingleShot(true);
    m_pNetworkTimer->setTimerType(Qt::PreciseTimer);
    connect(m_pNetworkTimer, &QTimer::timeout, this, &ezQtMainWindow::UpdateNetworkTimeOut);
  }

  m_pNetworkTimer->start(40);
}

void ezQtMainWindow::UpdateNetworkTimeOut()
{
  UpdateNetwork();

  SetupNetworkTimer();
}

void ezQtMainWindow::UpdateNetwork()
{
  bool bResetStats = false;

  {
    static ezUInt32 uiServerID = 0;

    if (ezTelemetry::IsConnectedToServer())
    {
      if (uiServerID != ezTelemetry::GetServerID())
      {
        uiServerID = ezTelemetry::GetServerID();
        bResetStats = true;

        ezStringBuilder s;
        s.SetFormat("Connected to new Server with ID {0}", uiServerID);

        ezQtLogDockWidget::s_pWidget->Log(s.GetData());
      }
      else if (!m_bConnectedToServer)
      {
        ezQtLogDockWidget::s_pWidget->Log("Reconnected to Server.");
      }

      if (m_sLastServerName != ezTelemetry::GetServerName())
      {
        m_sLastServerName = ezTelemetry::GetServerName();
        UpdateWindowTitle();
      }

      if (!m_bConnectedToServer)
      {
        m_bConnectedToServer = true;
        UpdateWindowTitle();
      }
    }
    else
    {
      if (m_bConnectedToServer)
      {
        ezQtLogDockWidget::s_pWidget->Log("Lost Connection to Server.");
        m_sLastServerName.Clear();
        m_bConnectedToServer = false;
        UpdateWindowTitle();
      }
    }
  }

  if (bResetStats)
  {


    ezQtMainWidget::s_pWidget->ResetStats();
    ezQtLogDockWidget::s_pWidget->ResetStats();
    ezQtMemoryWidget::s_pWidget->ResetStats();
    ezQtInputWidget::s_pWidget->ResetStats();
    ezQtCVarsWidget::s_pWidget->ResetStats();
    ezQtReflectionWidget::s_pWidget->ResetStats();
    ezQtFileWidget::s_pWidget->ResetStats();
    ezQtPluginsWidget::s_pWidget->ResetStats();
    ezQtSubsystemsWidget::s_pWidget->ResetStats();
    ezQtGlobalEventsWidget::s_pWidget->ResetStats();
    ezQtDataWidget::s_pWidget->ResetStats();
    ezQtResourceWidget::s_pWidget->ResetStats();
    ezQtRenderGraphWidget::s_pWidget->ResetStats();

    for (ezQtStatVisWidget* pWidget : m_pStatHistoryWidgets)
      pWidget->ResetStats();
  }

  UpdateAlwaysOnTop();

  ezQtMainWidget::s_pWidget->UpdateStats();
  ezQtPluginsWidget::s_pWidget->UpdateStats();
  ezQtSubsystemsWidget::s_pWidget->UpdateStats();
  ezQtMemoryWidget::s_pWidget->UpdateStats();
  ezQtFileWidget::s_pWidget->UpdateStats();
  ezQtResourceWidget::s_pWidget->UpdateStats();
  ezQtRenderGraphWidget::s_pWidget->UpdateStats();
  // ezQtDataWidget::s_pWidget->UpdateStats();

  for (ezInt32 i = 0; i < 10; ++i)
    m_pStatHistoryWidgets[i]->UpdateStats();

  ezTelemetry::PerFrameUpdate();
}

void ezQtMainWindow::UpdateWindowTitle()
{
  if (m_bConnectedToServer && !m_sLastServerName.IsEmpty())
    setWindowTitle(QString("ezInspector [%1] - %2").arg(m_sConnectionTarget, m_sLastServerName.GetData()));
  else if (m_bConnectedToServer)
    setWindowTitle(QString("ezInspector [%1] - connected").arg(m_sConnectionTarget));
  else
    setWindowTitle(QString("ezInspector [%1] - not connected").arg(m_sConnectionTarget));
}

void ezQtMainWindow::SetConnectionTarget(const QString& sTarget)
{
  m_sConnectionTarget = sTarget;
  UpdateWindowTitle();
}

void ezQtMainWindow::DockWidgetVisibilityChanged(bool bVisible)
{
  // TODO: add menu entry for qt main widget

  ActionShowWindowLog->setChecked(!ezQtLogDockWidget::s_pWidget->isClosed());
  ActionShowWindowMemory->setChecked(!ezQtMemoryWidget::s_pWidget->isClosed());
  ActionShowWindowInput->setChecked(!ezQtInputWidget::s_pWidget->isClosed());
  ActionShowWindowCVar->setChecked(!ezQtCVarsWidget::s_pWidget->isClosed());
  ActionShowWindowReflection->setChecked(!ezQtReflectionWidget::s_pWidget->isClosed());
  ActionShowWindowSubsystems->setChecked(!ezQtSubsystemsWidget::s_pWidget->isClosed());
  ActionShowWindowFile->setChecked(!ezQtFileWidget::s_pWidget->isClosed());
  ActionShowWindowPlugins->setChecked(!ezQtPluginsWidget::s_pWidget->isClosed());
  ActionShowWindowGlobalEvents->setChecked(!ezQtGlobalEventsWidget::s_pWidget->isClosed());
  ActionShowWindowData->setChecked(!ezQtDataWidget::s_pWidget->isClosed());
  ActionShowWindowResource->setChecked(!ezQtResourceWidget::s_pWidget->isClosed());
  ActionShowWindowRenderGraph->setChecked(!ezQtRenderGraphWidget::s_pWidget->isClosed());

  for (ezInt32 i = 0; i < 10; ++i)
    m_pStatHistoryWidgets[i]->m_ShowWindowAction.setChecked(!m_pStatHistoryWidgets[i]->isClosed());
}


void ezQtMainWindow::SetAlwaysOnTop(OnTopMode Mode)
{
  m_OnTopMode = Mode;

  QSettings Settings;
  Settings.setValue("AlwaysOnTop", (int)m_OnTopMode);

  ActionNeverOnTop->setChecked((m_OnTopMode == Never) ? Qt::Checked : Qt::Unchecked);
  ActionAlwaysOnTop->setChecked((m_OnTopMode == Always) ? Qt::Checked : Qt::Unchecked);
  ActionOnTopWhenConnected->setChecked((m_OnTopMode == WhenConnected) ? Qt::Checked : Qt::Unchecked);

  UpdateAlwaysOnTop();
}

void ezQtMainWindow::UpdateAlwaysOnTop()
{
  static bool bOnTop = false;

  bool bNewState = bOnTop;
  EZ_IGNORE_UNUSED(bNewState);

  if (m_OnTopMode == Always || (m_OnTopMode == WhenConnected && ezTelemetry::IsConnectedToServer()))
    bNewState = true;
  else
    bNewState = false;

  if (bOnTop != bNewState)
  {
    bOnTop = bNewState;

    hide();

    if (bOnTop)
      setWindowFlags(windowFlags() | Qt::WindowStaysOnTopHint);
    else
      setWindowFlags(windowFlags() & ~Qt::WindowStaysOnTopHint);

    show();
  }
}

void ezQtMainWindow::ProcessTelemetry(void* pUnuseed)
{
  if (!s_pWidget)
    return;

  ezTelemetryMessage Msg;

  while (ezTelemetry::RetrieveMessage(' APP', Msg) == EZ_SUCCESS)
  {
    switch (Msg.GetMessageID())
    {
      case 'ASRT':
      {
        ezString sSourceFile, sFunction, sExpression, sMessage;
        ezUInt32 uiLine = 0;

        Msg.GetReader() >> sSourceFile;
        Msg.GetReader() >> uiLine;
        Msg.GetReader() >> sFunction;
        Msg.GetReader() >> sExpression;
        Msg.GetReader() >> sMessage;

        ezQtLogDockWidget::s_pWidget->Log("");
        ezQtLogDockWidget::s_pWidget->Log("<<< Application Assertion >>>");
        ezQtLogDockWidget::s_pWidget->Log("");

        ezQtLogDockWidget::s_pWidget->Log(ezFmt("    Expression: '{0}'", sExpression));
        ezQtLogDockWidget::s_pWidget->Log("");

        ezQtLogDockWidget::s_pWidget->Log(ezFmt("    Message: '{0}'", sMessage));
        ezQtLogDockWidget::s_pWidget->Log("");

        ezQtLogDockWidget::s_pWidget->Log(ezFmt("   File: '{0}'", sSourceFile));

        ezQtLogDockWidget::s_pWidget->Log(ezFmt("   Line: {0}", uiLine));

        ezQtLogDockWidget::s_pWidget->Log(ezFmt("   In Function: '{0}'", sFunction));

        ezQtLogDockWidget::s_pWidget->Log("");

        ezQtLogDockWidget::s_pWidget->Log(">>> Application Assertion <<<");
        ezQtLogDockWidget::s_pWidget->Log("");
      }
      break;
    }
  }
}
