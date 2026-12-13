#pragma once

#include <Foundation/Basics.h>
#include <Foundation/Containers/Deque.h>
#include <Foundation/Logging/Log.h>
#include <Foundation/Strings/String.h>
#include <Inspector/Widgets/InspectorDockWidget.h>
#include <Inspector/ui_LogDockWidget.h>

class ezQtLogDockWidget : public ezQtInspectorDockWidget, public Ui_LogDockWidget
{
public:
  Q_OBJECT

public:
  ezQtLogDockWidget(ads::CDockManager* pDockManager, QWidget* pParent = 0);

  void Log(const ezFormatString& text);

  static ezQtLogDockWidget* s_pWidget;

public:
  static void ProcessTelemetry(void* pUnuseed);

  void ResetStats();
};
