#pragma once

#include <QMetaObject>
#include <QWidget>
#include <ads/DockWidget.h>

class ezQtInspectorDockWidget : public ads::CDockWidget
{
public:
  ezQtInspectorDockWidget(ads::CDockManager* pDockManager, const QString& sTitle, QWidget* pParent)
    : ads::CDockWidget(pDockManager, sTitle, pParent)
  {
  }

protected:
  template <typename WidgetType = QWidget, typename UiType>
  void InitializeUi(UiType* pUi)
  {
    WidgetType* pWidget = new WidgetType(this);
    pUi->setupUi(pWidget);
    setWidget(pWidget);
    setWindowTitle(pWidget->windowTitle());
    QMetaObject::connectSlotsByName(this);
  }
};
