#pragma once

#include <Foundation/Basics.h>
#include <Foundation/Containers/Deque.h>
#include <Foundation/Containers/Map.h>
#include <Foundation/Strings/String.h>
#include <Foundation/Time/Time.h>
#include <Inspector/TimelineWidget.moc.h>
#include <Inspector/ui_MemoryWidget.h>
#include <QAction>
#include <QColor>
#include <ads/DockWidget.h>

class QTreeWidgetItem;

class ezQtMemoryWidget : public ads::CDockWidget, public Ui_MemoryWidget, public ezQtTimelineContent
{
public:
  Q_OBJECT

public:
  ezQtMemoryWidget(ads::CDockManager* pDockManager, QWidget* pParent = 0);

  static ezQtMemoryWidget* s_pWidget;

private Q_SLOTS:

  void on_ComboTimeframe_currentIndexChanged(int index);
  void on_actionEnableOnlyThis_triggered(bool);
  void on_actionEnableAll_triggered(bool);
  void on_actionDisableAll_triggered(bool);
  void on_actionEnableAllChildren_triggered(bool);
  void on_actionDisableAllChildren_triggered(bool);

public:
  static void ProcessTelemetry(void* pUnuseed);

  void ResetStats();
  void UpdateStats();

private:
  struct AllocatorData;
  struct MemorySample;

  virtual bool eventFilter(QObject* pObject, QEvent* pEvent) override;
  void CustomContextMenuRequested(const QPoint& pos);
  AllocatorData* GetAllocator(QTreeWidgetItem* pItem);
  void SetItemDisplayState(QTreeWidgetItem* pItem, bool bDisplay);
  void SetChildrenDisplayState(QTreeWidgetItem* pItem, bool bDisplay);
  void SetAllDisplayed(bool bDisplay);
  void SetSelectedChildrenDisplayed(bool bDisplay);
  void UpdateTreeValues();
  void InvalidateGraph();
  QColor GetAllocatorColor(ezUInt64 uiAllocatorId) const;

  /// Stores the latest state of an allocator. The 'Other' allocators that the widget creates go through here as well.
  void UpdateAllocator(ezUInt64 uiId, ezStringView sName, ezUInt64 uiParentId, ezTime time, ezUInt64 uiUsedMemory);
  static void AddSample(ezDeque<MemorySample>& ref_samples, ezTime time, ezUInt64 uiUsedMemory);
  static ezUInt64 GetValueBefore(const ezDeque<MemorySample>& samples, ezTime time);

  /// Builds m_GraphNodes and m_GraphAreas from the current tree state, if it was invalidated.
  void UpdateGraphLayout();
  ezUInt32 AddGraphNode(QTreeWidgetItem* pItem);

  /// Fills the values of m_GraphAreas for the given time and returns the sum of all areas.
  ezUInt64 EvaluateGraph(ezTime time);
  ezUInt64 EvaluateGraphNode(ezUInt32 uiNode, ezTime time);

  virtual bool GetColumnRange(ezTime startTime, ezTime endTime, double& out_fMin, double& out_fMax) override;
  virtual void DrawColumn(QPainter& ref_painter, const ezQtTimelineWidget& timeline, ezTime startTime, ezTime endTime, ezInt32 iX) override;

  /// An allocator that contributes to the graph. Nodes are only created for allocators that are displayed or expanded.
  struct GraphNode
  {
    const AllocatorData* m_pAllocator = nullptr;
    ezUInt32 m_uiFirstChild = ezInvalidIndex;
    ezUInt32 m_uiNextSibling = ezInvalidIndex;
    ezUInt32 m_uiArea = ezInvalidIndex; ///< The area that shows the allocator's own memory, invalid if it is not displayed.
    bool m_bSplit = false;              ///< Expanded with children; a non-root area shows the remainder.
  };

  struct GraphArea
  {
    QColor m_Color;
    ezUInt64 m_uiValue = 0;
  };

  bool m_bGraphLayoutDirty = true;
  ezDynamicArray<GraphNode> m_GraphNodes;
  ezDynamicArray<ezUInt32> m_GraphRootNodes;
  ezDynamicArray<GraphArea> m_GraphAreas; ///< The first area is the topmost one in the graph.

  ezTime m_LastUpdatedAllocatorList;

  bool m_bAllocatorsChanged = true;

  bool m_bReceivingSnapshot = false;
  ezUInt32 m_uiReceivedAllocators = 0;
  ezTime m_SnapshotTime;
  ezTime m_NewestTime;
  ezTime m_LastDisplayedTime;

  struct MemorySample
  {
    ezTime m_AtGlobalTime;
    ezUInt64 m_uiUsedMemory = 0;
  };

  struct AllocatorData
  {
    ezDeque<MemorySample> m_UsedMemory;
    ezString m_sName;

    bool m_bStillInUse = true;
    bool m_bDisplay = true;
    ezUInt64 m_uiParentId = ezInvalidIndex;
    ezUInt64 m_uiAllocs = 0;
    ezUInt64 m_uiDeallocs = 0;
    ezUInt64 m_uiLiveAllocs = 0;
    QColor m_Color;
    QTreeWidgetItem* m_pTreeItem = nullptr;
  };

  /// Real allocators use their 32 bit ezAllocatorId as key, the 'Other' child of a root allocator uses (1 << 32) | rootId.
  ezMap<ezUInt64, AllocatorData> m_AllocatorData;
};
