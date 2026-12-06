#include <Inspector/InspectorPCH.h>

#include <Foundation/Application/Application.h>
#include <Foundation/Communication/Telemetry.h>
#include <Foundation/Utilities/CommandLineUtils.h>
#include <GuiFoundation/GuiFoundationDLL.h>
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
#include <QApplication>
#include <QPalette>
#include <QSettings>
#include <qstylefactory.h>

class ezInspectorApp : public ezApplication
{
public:
  using SUPER = ezApplication;

  ezInspectorApp()
    : ezApplication("ezInspector")
  {
  }

  void SetStyleSheet()
  {
    QApplication::setStyle(QStyleFactory::create("fusion"));
    QApplication::setPalette(ezQtUtils::CreateEditorPalette());
  }

  virtual ezResult BeforeCoreSystemsStartup() override
  {
    ezStartup::AddApplicationTag("tool");
    ezStartup::AddApplicationTag("inspector");

    return ezApplication::BeforeCoreSystemsStartup();
  }

  virtual void Run() override
  {
    int iArgs = GetArgumentCount();
    char** cArgs = (char**)GetArgumentsArray();

    QApplication app(iArgs, cArgs);
    QCoreApplication::setOrganizationDomain("www.ezengine.net");
    QCoreApplication::setOrganizationName("ezEngine Project");
    QCoreApplication::setApplicationName("ezInspector");
    QCoreApplication::setApplicationVersion("1.0.0");

    SetStyleSheet();

    ezQtMainWindow MainWindow;

    ezTelemetry::AcceptMessagesForSystem('CVAR', true, ezQtCVarsWidget::ProcessTelemetry, nullptr);
    ezTelemetry::AcceptMessagesForSystem('CMD', true, ezQtCVarsWidget::ProcessTelemetryConsole, nullptr);
    ezTelemetry::AcceptMessagesForSystem(' LOG', true, ezQtLogDockWidget::ProcessTelemetry, nullptr);
    ezTelemetry::AcceptMessagesForSystem(' MEM', true, ezQtMemoryWidget::ProcessTelemetry, nullptr);
    ezTelemetry::AcceptMessagesForSystem(' APP', true, ezQtMainWindow::ProcessTelemetry, nullptr);
    ezTelemetry::AcceptMessagesForSystem('FILE', true, ezQtFileWidget::ProcessTelemetry, nullptr);
    ezTelemetry::AcceptMessagesForSystem('INPT', true, ezQtInputWidget::ProcessTelemetry, nullptr);
    ezTelemetry::AcceptMessagesForSystem('STRT', true, ezQtSubsystemsWidget::ProcessTelemetry, nullptr);
    ezTelemetry::AcceptMessagesForSystem('STAT', true, ezQtMainWidget::ProcessTelemetry, nullptr);
    ezTelemetry::AcceptMessagesForSystem('PLUG', true, ezQtPluginsWidget::ProcessTelemetry, nullptr);
    ezTelemetry::AcceptMessagesForSystem('EVNT', true, ezQtGlobalEventsWidget::ProcessTelemetry, nullptr);
    ezTelemetry::AcceptMessagesForSystem('RFLC', true, ezQtReflectionWidget::ProcessTelemetry, nullptr);
    ezTelemetry::AcceptMessagesForSystem('TRAN', true, ezQtDataWidget::ProcessTelemetry, nullptr);
    ezTelemetry::AcceptMessagesForSystem('RESM', true, ezQtResourceWidget::ProcessTelemetry, nullptr);
    ezTelemetry::AcceptMessagesForSystem('RGPH', true, ezQtRenderGraphWidget::ProcessTelemetry, nullptr);

    QSettings Settings;
    const QString sServer = Settings.value("LastConnection", QLatin1String("localhost:1040")).toString();

    // -url and -port can override the stored connection address
    const ezStringView sUrlArg = ezCommandLineUtils::GetGlobalInstance()->GetStringOption("-url");
    const ezInt32 iPortArg = ezCommandLineUtils::GetGlobalInstance()->GetIntOption("-port", -1);

    ezStringBuilder sConnectTo(sServer.toUtf8().data());
    if (!sUrlArg.IsEmpty() || iPortArg > 0)
    {
      const ezStringView sHost = sUrlArg.IsEmpty() ? ezStringView("localhost") : sUrlArg;
      if (iPortArg > 0)
        sConnectTo.SetFormat("{}:{}", sHost, iPortArg);
      else
        sConnectTo = sHost;

      // Persist the command-line override so the Connect dialog reflects it
      const QString sConnectToQt = QString::fromUtf8(sConnectTo.GetData());
      Settings.setValue("LastConnection", sConnectToQt);
      MainWindow.SetConnectionTarget(sConnectToQt);
    }

    ezTelemetry::ConnectToServer(sConnectTo).IgnoreResult();

    MainWindow.show();
    SetReturnCode(app.exec());

    ezTelemetry::CloseConnection();
    QuitApplication();
  }
};

EZ_APPLICATION_ENTRY_POINT(ezInspectorApp);
