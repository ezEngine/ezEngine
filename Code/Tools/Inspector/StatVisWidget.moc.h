#pragma once

#include <Foundation/Basics.h>
#include <Foundation/Containers/Map.h>
#include <Foundation/Strings/String.h>
#include <Foundation/Time/Time.h>
#include <Inspector/Widgets/InspectorDockWidget.h>
#include <Inspector/Widgets/TimelineWidget.moc.h>
#include <Inspector/ui_StatVisWidget.h>
#include <QAction>
#include <QTreeWidgetItem>

class ezQtStatVisWidget : public ezQtInspectorDockWidget, public Ui_StatVisWidget, public ezQtTimelineContent
{
public:
  Q_OBJECT

public:
  static const ezUInt8 s_uiMaxColors = 9;

  ezQtStatVisWidget(ads::CDockManager* pDockManager, QWidget* pParent, ezInt32 iWindowNumber);
  ~ezQtStatVisWidget();

  void UpdateStats();

  static ezQtStatVisWidget* s_pWidget;

  void AddStat(const ezString& sStatPath, bool bEnabled = true, bool bRaiseWindow = true);
  void ResetStats();

  void Save();
  void Load();

private Q_SLOTS:

  void on_ComboTimeframe_currentIndexChanged(int index);
  void on_LineName_textChanged(const QString& text);
  void on_ToggleVisible();
  void on_ListStats_itemChanged(QTreeWidgetItem* item, int iColumn);

public:
  QAction m_ShowWindowAction;

private:
  void RemoveSelectedStats();
  void UpdateTreeValues();
  virtual bool GetValueRange(const ezQtTimelineWidget& timeline, ezTime startTime, ezTime endTime, double& out_fMin, double& out_fMax) override;
  virtual void Draw(QPainter& ref_painter, const ezQtTimelineWidget& timeline, ezTime startTime, ezTime endTime) override;
  void DrawStat(QPainter& ref_painter, const ezQtTimelineWidget& timeline, ezTime startTime, ezTime endTime, const ezString& sStatPath, const QColor& color);

  static bool GetStatSpan(const ezString& sStatPath, ezTime startTime, ezTime endTime, double& out_fMin, double& out_fMax);

private:
  ezInt32 m_iWindowNumber;
  struct StatsData
  {
    QTreeWidgetItem* m_pListItem = nullptr;
    ezUInt8 m_uiColor = 0;
  };

  ezMap<ezString, StatsData> m_Stats;
};
