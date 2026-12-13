#pragma once

#include <Foundation/Basics.h>
#include <Foundation/Containers/Map.h>
#include <Foundation/Strings/String.h>
#include <Inspector/Widgets/InspectorDockWidget.h>
#include <Inspector/ui_PluginsWidget.h>

class ezQtPluginsWidget : public ezQtInspectorDockWidget, public Ui_PluginsWidget
{
public:
  Q_OBJECT

public:
  ezQtPluginsWidget(ads::CDockManager* pDockManager, QWidget* pParent = 0);

  static ezQtPluginsWidget* s_pWidget;

public:
  static void ProcessTelemetry(void* pUnuseed);

  void ResetStats();
  void UpdateStats();

private:
  void UpdatePlugins();

  struct PluginsData
  {
    bool m_bReloadable;
    ezString m_sDependencies;
  };

  bool m_bUpdatePlugins;
  ezMap<ezString, PluginsData> m_Plugins;
};
