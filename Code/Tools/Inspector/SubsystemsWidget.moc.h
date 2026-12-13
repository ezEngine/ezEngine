#pragma once

#include <Foundation/Basics.h>
#include <Foundation/Configuration/Startup.h>
#include <Foundation/Containers/Map.h>
#include <Foundation/Strings/String.h>
#include <Inspector/Widgets/InspectorDockWidget.h>
#include <Inspector/ui_SubsystemsWidget.h>

class ezQtSubsystemsWidget : public ezQtInspectorDockWidget, public Ui_SubsystemsWidget
{
public:
  Q_OBJECT

public:
  ezQtSubsystemsWidget(ads::CDockManager* pDockManager, QWidget* pParent = 0);

  static ezQtSubsystemsWidget* s_pWidget;

public:
  static void ProcessTelemetry(void* pUnuseed);

  void ResetStats();
  void UpdateStats();

private:
  void UpdateSubSystems();

  struct SubsystemData
  {
    ezString m_sPlugin;
    bool m_bStartupDone[ezStartupStage::ENUM_COUNT];
    ezString m_sDependencies;
  };

  bool m_bUpdateSubsystems;
  ezMap<ezString, SubsystemData> m_Subsystems;
};
