#pragma once

#include <Foundation/Basics.h>
#include <Foundation/Containers/Deque.h>
#include <Foundation/Containers/DynamicArray.h>
#include <Foundation/Containers/Map.h>
#include <Foundation/IO/Stream.h>
#include <Foundation/Strings/String.h>
#include <Foundation/Time/Time.h>
#include <Inspector/Widgets/InspectorDockWidget.h>
#include <Inspector/Widgets/TimelineWidget.moc.h>
#include <Inspector/ui_MemoryWidget.h>
#include <QAction>
#include <QColor>

class QTreeWidgetItem;

/// Shows the allocators of the connected application as a tree and their memory usage over time as a stacked area graph.
///
/// The application sends a snapshot of all allocators periodically ('BGN', one 'STAT' per allocator, 'END').
/// Allocator IDs are not stable: when an allocator is destroyed and later created again, it reappears with a new ID. Such allocators are matched to their removed predecessor by name and parent ("revived"), so that their history and display state is kept.
class ezQtMemoryWidget : public ezQtInspectorDockWidget, public Ui_MemoryWidget, public ezQtTimelineContent
{
public:
  Q_OBJECT

public:
  ezQtMemoryWidget(ads::CDockManager* pDockManager, QWidget* pParent = nullptr);

  static ezQtMemoryWidget* s_pWidget;

  static void ProcessTelemetry(void* pUnused);

  void ResetStats();
  void UpdateStats();

private Q_SLOTS:
  void on_ComboTimeframe_currentIndexChanged(int index);
  void on_actionEnableOnlyThis_triggered(bool);
  void on_actionEnableAll_triggered(bool);
  void on_actionDisableAll_triggered(bool);
  void on_actionEnableAllChildren_triggered(bool);
  void on_actionDisableAllChildren_triggered(bool);

private:
  struct MemorySample
  {
    ezTime m_AtGlobalTime;
    ezUInt64 m_uiUsedMemory = 0;
  };

  struct AllocatorData
  {
    /// Only contains changes of the used memory, consecutive samples always have different values.
    ezDeque<MemorySample> m_UsedMemory;
    ezString m_sName;

    bool m_bStillInUse = true;     ///< Whether the allocator was part of the current snapshot.
    bool m_bRemoved = false;       ///< Whether a complete snapshot didn't contain the allocator anymore.
    bool m_bAwaitingMatch = false; ///< New allocator that may still turn out to be a revived one, see TryReviveAllocator().
    bool m_bDisplay = true;        ///< Whether the allocator is checked in the tree and shown in the graph.
    ezTime m_RemovedAt;
    ezUInt64 m_uiParentId = ezInvalidIndex;
    ezUInt64 m_uiAllocs = 0;
    ezUInt64 m_uiDeallocs = 0;
    QColor m_Color;
    QTreeWidgetItem* m_pTreeItem = nullptr;
  };

  using AllocatorMap = ezMap<ezUInt64, AllocatorData>;

  /// One stacked area of the graph at a certain point in time.
  struct GraphArea
  {
    QColor m_Color;
    ezUInt64 m_uiValue = 0;
  };

  /// \name Telemetry Snapshots
  ///@{

  void BeginSnapshot(ezStreamReader& inout_stream);
  void ReadAllocatorStats(ezStreamReader& inout_stream);
  void EndSnapshot(ezStreamReader& inout_stream);

  void UpdateAllocator(ezUInt64 uiId, ezStringView sName, ezUInt64 uiParentId, const ezAllocator::Stats& stats);
  void MarkMissingAllocatorsRemoved(bool bSnapshotComplete);

  /// Decides for all allocators that are awaiting a match, whether they are a revived or a new allocator.
  ///
  /// Allocators are only accepted as new once a complete snapshot confirms their parent.
  void ResolvePendingAllocators(bool bSnapshotComplete);

  /// Returns true, if the allocator doesn't await a match anymore.
  bool TryResolvePendingAllocator(ezUInt64 uiId, bool bSnapshotComplete);

  /// Finds the most recently removed allocator with the same name and parent.
  AllocatorMap::Iterator FindRemovedPredecessor(ezUInt64 uiId);

  /// Merges the history, display state and tree item of a removed predecessor into the allocator with the given ID.
  bool TryReviveAllocator(ezUInt64 uiId);

  /// Deletes removed allocators whose non-zero samples all dropped out of the history and that have no children anymore.
  void PurgeRemovedAllocators();
  bool HasChildAllocators(ezUInt64 uiId, const AllocatorData& allocator) const;

  ///@}
  /// \name Memory Samples
  ///@{

  /// Appends a sample, if the value changed, and drops samples that are too old to be displayed.
  static void AddSample(ezDeque<MemorySample>& ref_samples, ezTime time, ezUInt64 uiUsedMemory);
  static void AppendSamples(ezDeque<MemorySample>& ref_history, const ezDeque<MemorySample>& newerSamples);
  static ezUInt64 GetValueBefore(const ezDeque<MemorySample>& samples, ezTime time);

  ///@}
  /// \name Allocator Tree
  ///@{

  virtual bool eventFilter(QObject* pObject, QEvent* pEvent) override;
  void CustomContextMenuRequested(const QPoint& pos);
  AllocatorData* GetAllocator(QTreeWidgetItem* pItem);
  void SetItemDisplayState(QTreeWidgetItem* pItem, bool bDisplay);
  void SetChildrenDisplayState(QTreeWidgetItem* pItem, bool bDisplay);
  void SetAllDisplayed(bool bDisplay);
  void SetSelectedChildrenDisplayed(bool bDisplay);
  void RebuildAllocatorTree();
  void UpdateAllocatorLabel(AllocatorData& ref_allocator);
  void UpdateTreeValues();
  void UpdateSummaryLabels();

  /// Root allocators get distinct colors, children get variations of the color of their root.
  QColor GetAllocatorColor(ezUInt64 uiAllocatorId) const;
  ezUInt32 GetRootIndex(ezUInt64 uiRootId) const;

  ///@}
  /// \name Graph
  ///@{

  void InvalidateGraph();

  /// Returns the pixels at which the graph may change its value, so that it only needs to be evaluated there.
  void GetGraphChangePixels(const ezQtTimelineWidget& timeline, ezDynamicArray<ezInt32>& out_pixels) const;

  /// Returns the total memory of all displayed allocators at the given time and optionally the areas to stack, bottom area last.
  ezUInt64 EvaluateGraph(ezTime time, ezDynamicArray<GraphArea>* out_pAreas = nullptr);
  ezUInt64 EvaluateGraphNode(QTreeWidgetItem* pItem, ezTime time, bool bRootSelected, ezDynamicArray<GraphArea>* out_pAreas);
  QColor GetGraphAreaColor(QTreeWidgetItem* pItem, const AllocatorData& allocator, bool bRootSelected, bool bSplit) const;

  virtual bool GetValueRange(const ezQtTimelineWidget& timeline, ezTime startTime, ezTime endTime, double& out_fMin, double& out_fMax) override;
  virtual void Draw(QPainter& ref_painter, const ezQtTimelineWidget& timeline, ezTime startTime, ezTime endTime) override;

  ///@}

private:
  bool m_bAllocatorsChanged = true; ///< The allocator tree has to be rebuilt.
  bool m_bReceivingSnapshot = false;
  ezUInt32 m_uiReceivedAllocators = 0;
  ezTime m_SnapshotTime;
  ezTime m_NewestTime;
  ezTime m_LastDisplayedTime;
  AllocatorMap m_AllocatorData;
};
