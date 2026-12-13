#include <Inspector/InspectorPCH.h>

#include <Foundation/Communication/Telemetry.h>
#include <Foundation/Containers/Bitfield.h>
#include <GuiFoundation/GuiFoundationDLL.h>
#include <Inspector/MemoryWidget.moc.h>
#include <QHeaderView>
#include <QKeyEvent>
#include <QMenu>
#include <QPainter>
#include <QTreeWidgetItemIterator>
#include <algorithm>

ezQtMemoryWidget* ezQtMemoryWidget::s_pWidget = nullptr;

namespace
{
  const QColor s_RootColors[] = {
    QColor(255, 106, 0),   // orange
    QColor(182, 255, 0),   // lime green
    QColor(255, 0, 255),   // pink
    QColor(0, 148, 255),   // light blue
    QColor(255, 0, 0),     // red
    QColor(0, 255, 255),   // turquoise
    QColor(217, 128, 255), // purple
    QColor(128, 147, 255), // dark blue
    QColor(164, 128, 255), // lilac
  };

  struct Timeframe
  {
    ezUInt32 m_uiSeconds;
    const char* m_szLabel;
  };

  constexpr Timeframe s_Timeframes[] = {
    {10, "Timeframe: 10 seconds"},
    {30, "Timeframe: 30 seconds"},
    {60, "Timeframe: 1 minute"},
    {120, "Timeframe: 2 minutes"},
    {300, "Timeframe: 5 minutes"},
    {600, "Timeframe: 10 minutes"},
  };

  constexpr ezUInt32 s_uiDefaultTimeframe = 2;

  /// Samples older than this are not needed anymore, because no timeframe can display them.
  ezTime GetMaxHistoryDuration()
  {
    return ezTime::MakeFromSeconds(s_Timeframes[EZ_ARRAY_SIZE(s_Timeframes) - 1].m_uiSeconds);
  }

  /// Returns the first sample in [itBegin, itEnd) that was recorded after the given time.
  template <typename Iterator>
  Iterator FindFirstSampleAfter(Iterator itBegin, Iterator itEnd, ezTime time)
  {
    return std::upper_bound(itBegin, itEnd, time, [](ezTime t, const auto& sample)
      { return t < sample.m_AtGlobalTime; });
  }

  ezUInt64 SaturatingSubtract(ezUInt64 a, ezUInt64 b)
  {
    return a > b ? a - b : 0;
  }

  QString FormatMemory(ezUInt64 uiBytes)
  {
    ezStringBuilder s;
    s.SetFormat("{}", ezArgFileSize(uiBytes));
    return ezMakeQString(s.GetData());
  }

  QTreeWidgetItem* GetRootItem(QTreeWidgetItem* pItem)
  {
    while (pItem->parent() != nullptr)
      pItem = pItem->parent();
    return pItem;
  }

  /// Moves all children of pDiscard to pKeep and deletes pDiscard. Returns the item that remains, which may be either one or null.
  QTreeWidgetItem* MergeTreeItems(QTreeWidgetItem* pKeep, QTreeWidgetItem* pDiscard)
  {
    if (pKeep == nullptr)
      return pDiscard;

    if (pDiscard != nullptr)
    {
      while (pDiscard->childCount() > 0)
        pKeep->addChild(pDiscard->takeChild(0));
      delete pDiscard;
    }

    return pKeep;
  }

  /// Variation of the root color for a child allocator.
  ///
  /// Even siblings get decreasing brightness, odd siblings get decreasing lightness, so neighboring siblings are easy to tell apart.
  /// Saturation decreases with depth.
  QColor GetChildColor(const QColor& rootColor, ezUInt32 uiDepth, ezInt32 iSiblingIndex, ezInt32 iSiblingCount)
  {
    constexpr ezInt32 MIN_CHILD_VALUE = 125;
    constexpr ezInt32 MAX_CHILD_VALUE = 245;
    constexpr ezInt32 MAX_LIGHTNESS = 160;
    constexpr ezInt32 LIGHTNESS_RANGE = 60;

    const ezInt32 iHue = rootColor.hsvHue();
    const ezInt32 iSaturation = ezMath::Clamp(rootColor.hsvSaturation() - 20 * static_cast<int>(uiDepth), 100, 255);
    const ezInt32 iGroupIndex = iSiblingIndex / 2;

    QColor color;
    if (iSiblingIndex % 2 == 0)
    {
      const ezInt32 iGroupCount = (iSiblingCount + 1) / 2;
      const ezInt32 iBrightness = iGroupCount <= 1 ? MAX_CHILD_VALUE : MAX_CHILD_VALUE - (MAX_CHILD_VALUE - MIN_CHILD_VALUE) * iGroupIndex / (iGroupCount - 1);
      color.setHsv(iHue, iSaturation, iBrightness);
    }
    else
    {
      const ezInt32 iGroupCount = iSiblingCount / 2;
      const ezInt32 iLightness = iGroupCount <= 1 ? MAX_LIGHTNESS : MAX_LIGHTNESS - LIGHTNESS_RANGE * iGroupIndex / (iGroupCount - 1);
      color.setHsv(iHue, iSaturation, MAX_CHILD_VALUE);
      color = color.lighter(iLightness);
    }

    return color;
  }

  /// Returns the pixel in [1, width - 1] whose time span (GetTimeAtPixel(x), GetTimeAtPixel(x + 1)] contains the given time.
  ezInt32 GetPixelContainingTime(const ezQtTimelineWidget& timeline, ezTime time)
  {
    ezInt32 iFirst = 1;
    ezInt32 iLast = timeline.GetPixelWidth() - 1;
    while (iFirst < iLast)
    {
      const ezInt32 iMid = iFirst + (iLast - iFirst) / 2;
      if (timeline.GetTimeAtPixel(iMid + 1) < time)
        iFirst = iMid + 1;
      else
        iLast = iMid;
    }
    return iFirst;
  }
} // namespace

ezQtMemoryWidget::ezQtMemoryWidget(ads::CDockManager* pDockManager, QWidget* pParent)
  : ezQtInspectorDockWidget(pDockManager, "Memory Widget", pParent)
{
  s_pWidget = this;

  setIcon(QIcon(":/Icons/Icons/Memory.svg"));

  InitializeUi(this);

  {
    ezQtScopedBlockSignals block(ComboTimeframe);
    for (const Timeframe& timeframe : s_Timeframes)
      ComboTimeframe->addItem(timeframe.m_szLabel);
    ComboTimeframe->setCurrentIndex(s_uiDefaultTimeframe);
  }

  MemorySplitter->setStretchFactor(0, 1);
  MemorySplitter->setStretchFactor(1, 3);
  MemorySplitter->setSizes({280, 600});

  UsedMemoryView->SetContent(this);
  UsedMemoryView->SetDisplayInterval(ezTime::MakeFromSeconds(s_Timeframes[s_uiDefaultTimeframe].m_uiSeconds));
  UsedMemoryView->SetUseBinarySteps(true);
  UsedMemoryView->SetValueFormatter([](double fValue)
    { return FormatMemory(static_cast<ezUInt64>(ezMath::Max(fValue, 0.0))); });
  connect(UsedMemoryView, &ezQtTimelineWidget::HoverTimeChanged, this, [this](bool, ezTime)
    { UpdateTreeValues(); });

  ListAllocators->installEventFilter(this);
  ListAllocators->header()->setSectionsClickable(false);
  ListAllocators->header()->setSectionResizeMode(0, QHeaderView::Stretch);
  ListAllocators->header()->setSectionResizeMode(1, QHeaderView::Interactive);
  ListAllocators->setColumnWidth(1, 100);
  connect(ListAllocators, &QTreeView::customContextMenuRequested, this, &ezQtMemoryWidget::CustomContextMenuRequested);
  connect(ListAllocators, &QTreeWidget::itemChanged, this, [this](QTreeWidgetItem* pItem, int iColumn)
    {
      if (iColumn != 0)
        return;

      SetItemDisplayState(pItem, pItem->checkState(0) == Qt::Checked);
      InvalidateGraph(); //
    });
  connect(ListAllocators, &QTreeWidget::itemExpanded, this, [this](QTreeWidgetItem*)
    { InvalidateGraph(); });
  connect(ListAllocators, &QTreeWidget::itemCollapsed, this, [this](QTreeWidgetItem*)
    { InvalidateGraph(); });
  connect(ListAllocators, &QTreeWidget::itemSelectionChanged, this, [this]()
    { InvalidateGraph(); });

  ResetStats();
}

void ezQtMemoryWidget::ProcessTelemetry(void* pUnused)
{
  if (s_pWidget == nullptr)
    return;

  ezTelemetryMessage msg;
  while (ezTelemetry::RetrieveMessage(' MEM', msg) == EZ_SUCCESS)
  {
    switch (msg.GetMessageID())
    {
      case 'BGN':
        s_pWidget->BeginSnapshot(msg.GetReader());
        break;
      case 'STAT':
        s_pWidget->ReadAllocatorStats(msg.GetReader());
        break;
      case 'END':
        s_pWidget->EndSnapshot(msg.GetReader());
        break;
    }
  }
}

void ezQtMemoryWidget::ResetStats()
{
  m_AllocatorData.Clear();
  InvalidateGraph();

  m_bAllocatorsChanged = true;
  m_bReceivingSnapshot = false;
  m_uiReceivedAllocators = 0;
  m_SnapshotTime = ezTime::MakeZero();
  m_NewestTime = ezTime::MakeZero();
  ListAllocators->clear();
  UsedMemoryView->Reset();
}

void ezQtMemoryWidget::UpdateStats()
{
  if (!isVisible())
    return;

  if (!ezTelemetry::IsConnectedToServer())
  {
    ListAllocators->setEnabled(false);
    LabelNumAllocs->setText("Alloc Counter: N/A");
    LabelNumLiveAllocs->setText("Live Allocs: N/A");
    return;
  }

  ListAllocators->setEnabled(true);

  const bool bRebuildTree = m_bAllocatorsChanged;
  if (bRebuildTree)
    RebuildAllocatorTree();

  // While hovering the graph, the tree shows the values at the hovered time instead.
  if (bRebuildTree || !UsedMemoryView->IsHovered())
    UpdateTreeValues();

  if (m_NewestTime.IsZero() || m_NewestTime == m_LastDisplayedTime)
    return;

  m_LastDisplayedTime = m_NewestTime;
  UpdateSummaryLabels();
  UsedMemoryView->Advance(m_NewestTime);
}

//////////////////////////////////////////////////////////////////////////
// Telemetry snapshots
//////////////////////////////////////////////////////////////////////////
///
void ezQtMemoryWidget::BeginSnapshot(ezStreamReader& inout_stream)
{
  inout_stream >> m_SnapshotTime;
  m_uiReceivedAllocators = 0;
  m_bReceivingSnapshot = true;

  for (auto it : m_AllocatorData)
    it.Value().m_bStillInUse = false;
}

void ezQtMemoryWidget::ReadAllocatorStats(ezStreamReader& inout_stream)
{
  if (!m_bReceivingSnapshot)
    return;

  ezUInt32 uiAllocatorId = 0;
  ezString sAllocatorName;
  ezUInt32 uiParentId = 0;
  ezAllocator::Stats stats;

  inout_stream >> uiAllocatorId;
  inout_stream >> sAllocatorName;
  inout_stream >> uiParentId;
  inout_stream >> stats;

  UpdateAllocator(uiAllocatorId, sAllocatorName, uiParentId, stats);
  ++m_uiReceivedAllocators;
}

void ezQtMemoryWidget::EndSnapshot(ezStreamReader& inout_stream)
{
  if (!m_bReceivingSnapshot)
    return;

  ezUInt32 uiAllocatorCount = 0;
  inout_stream >> uiAllocatorCount;

  // If messages of the snapshot are missing, allocators that weren't received can't be considered removed.
  const bool bSnapshotComplete = m_uiReceivedAllocators == uiAllocatorCount;
  m_bReceivingSnapshot = false;
  m_NewestTime = m_SnapshotTime;

  MarkMissingAllocatorsRemoved(bSnapshotComplete);
  ResolvePendingAllocators(bSnapshotComplete);
  PurgeRemovedAllocators();

  for (auto it : m_AllocatorData)
  {
    if (it.Value().m_pTreeItem == nullptr)
    {
      m_bAllocatorsChanged = true;
      break;
    }
  }
}

void ezQtMemoryWidget::UpdateAllocator(ezUInt64 uiId, ezStringView sName, ezUInt64 uiParentId, const ezAllocator::Stats& stats)
{
  bool bExisted = false;
  AllocatorData& allocator = m_AllocatorData.FindOrAdd(uiId, &bExisted).Value();

  if (bExisted && (allocator.m_sName != sName || allocator.m_uiParentId != uiParentId))
    m_bAllocatorsChanged = true;

  allocator.m_bStillInUse = true;
  allocator.m_sName = sName;
  allocator.m_uiParentId = uiParentId;
  allocator.m_uiAllocs = stats.m_uiNumAllocations;
  allocator.m_uiDeallocs = stats.m_uiNumDeallocations;
  AddSample(allocator.m_UsedMemory, m_SnapshotTime, stats.m_uiAllocationSize);

  if (!bExisted)
  {
    allocator.m_bAwaitingMatch = true;
  }
  else if (allocator.m_bRemoved)
  {
    allocator.m_bRemoved = false;
    UpdateAllocatorLabel(allocator);
  }
}

void ezQtMemoryWidget::MarkMissingAllocatorsRemoved(bool bSnapshotComplete)
{
  bool bAnyRemoved = false;

  for (auto it : m_AllocatorData)
  {
    AllocatorData& allocator = it.Value();
    if (allocator.m_bStillInUse || (!allocator.m_bRemoved && !bSnapshotComplete))
      continue;

    // For allocators that were removed earlier, this only trims the history, which eventually allows purging them.
    AddSample(allocator.m_UsedMemory, m_SnapshotTime, 0);

    if (allocator.m_bRemoved)
      continue;

    allocator.m_bRemoved = true;
    allocator.m_RemovedAt = m_SnapshotTime;
    allocator.m_uiAllocs = 0;
    allocator.m_uiDeallocs = 0;
    UpdateAllocatorLabel(allocator);
    bAnyRemoved = true;
  }

  if (bAnyRemoved)
    InvalidateGraph();
}

void ezQtMemoryWidget::ResolvePendingAllocators(bool bSnapshotComplete)
{
  ezHybridArray<ezUInt64, 8> pending;
  for (auto it : m_AllocatorData)
  {
    if (it.Value().m_bAwaitingMatch)
      pending.PushBack(it.Key());
  }

  // Allocator messages can arrive before those of their parents, and children can only be matched once their parent is
  // resolved, so repeat until nothing changes anymore.
  bool bProgress = true;
  while (bProgress)
  {
    bProgress = false;
    for (ezUInt32 i = 0; i < pending.GetCount();)
    {
      if (TryResolvePendingAllocator(pending[i], bSnapshotComplete))
      {
        pending.RemoveAtAndSwap(i);
        bProgress = true;
      }
      else
      {
        ++i;
      }
    }
  }
}

bool ezQtMemoryWidget::TryResolvePendingAllocator(ezUInt64 uiId, bool bSnapshotComplete)
{
  AllocatorData* pAllocator = m_AllocatorData.GetValue(uiId);

  // Already merged into a newer allocator by TryReviveAllocator().
  if (pAllocator == nullptr)
    return true;

  // Revival compares parent IDs, so wait until the parent can't change its ID anymore.
  const AllocatorData* pParent = m_AllocatorData.GetValue(pAllocator->m_uiParentId);
  if (pParent != nullptr && (pParent->m_bAwaitingMatch || (pParent->m_bRemoved && !bSnapshotComplete)))
    return false;

  if (TryReviveAllocator(uiId))
    return true;

  const bool bParentKnown = pAllocator->m_uiParentId == ezInvalidIndex || pParent != nullptr;
  if (!bSnapshotComplete || !bParentKnown)
    return false;

  pAllocator->m_bAwaitingMatch = false;
  return true;
}

ezQtMemoryWidget::AllocatorMap::Iterator ezQtMemoryWidget::FindRemovedPredecessor(ezUInt64 uiId)
{
  const AllocatorData& allocator = m_AllocatorData[uiId];

  AllocatorMap::Iterator itBest;
  for (auto it = m_AllocatorData.GetIterator(); it.IsValid(); ++it)
  {
    const AllocatorData& candidate = it.Value();
    if (it.Key() == uiId || !candidate.m_bRemoved || candidate.m_sName != allocator.m_sName || candidate.m_uiParentId != allocator.m_uiParentId)
      continue;

    if (!itBest.IsValid() || candidate.m_RemovedAt > itBest.Value().m_RemovedAt)
      itBest = it;
  }

  return itBest;
}

bool ezQtMemoryWidget::TryReviveAllocator(ezUInt64 uiId)
{
  auto itPredecessor = FindRemovedPredecessor(uiId);
  if (!itPredecessor.IsValid())
    return false;

  const ezUInt64 uiOldId = itPredecessor.Key();
  AllocatorData& predecessor = itPredecessor.Value();
  AllocatorData& allocator = m_AllocatorData[uiId];

  // The allocator keeps its current state, but takes over the history and UI state of its predecessor.
  AppendSamples(predecessor.m_UsedMemory, allocator.m_UsedMemory);
  allocator.m_UsedMemory = std::move(predecessor.m_UsedMemory);
  allocator.m_bDisplay = predecessor.m_bDisplay;
  allocator.m_Color = predecessor.m_Color;
  allocator.m_bAwaitingMatch = false;

  {
    ezQtScopedBlockSignals block(ListAllocators);
    allocator.m_pTreeItem = MergeTreeItems(predecessor.m_pTreeItem, allocator.m_pTreeItem);
    if (allocator.m_pTreeItem != nullptr)
      allocator.m_pTreeItem->setData(0, Qt::UserRole, static_cast<qulonglong>(uiId));
  }

  // Removing another entry doesn't invalidate the reference to 'allocator'.
  m_AllocatorData.Remove(uiOldId);

  for (auto it : m_AllocatorData)
  {
    if (it.Value().m_uiParentId == uiOldId)
      it.Value().m_uiParentId = uiId;
  }

  UpdateAllocatorLabel(allocator);
  InvalidateGraph();
  return true;
}

void ezQtMemoryWidget::PurgeRemovedAllocators()
{
  const auto HasOnlyZeroSamples = [](const ezDeque<MemorySample>& samples)
  {
    return samples.IsEmpty() || (samples.GetCount() == 1 && samples.PeekFront().m_uiUsedMemory == 0);
  };

  bool bAnyPurged = false;

  // Purging a child can make its parent purgeable, so repeat until nothing changes anymore.
  bool bPurged = true;
  while (bPurged)
  {
    bPurged = false;
    for (auto it = m_AllocatorData.GetIterator(); it.IsValid();)
    {
      const AllocatorData& allocator = it.Value();
      if (!allocator.m_bRemoved || !HasOnlyZeroSamples(allocator.m_UsedMemory) || HasChildAllocators(it.Key(), allocator))
      {
        ++it;
        continue;
      }

      {
        ezQtScopedBlockSignals block(ListAllocators);
        delete allocator.m_pTreeItem;
      }

      it = m_AllocatorData.Remove(it);
      bPurged = true;
      bAnyPurged = true;
    }
  }

  if (bAnyPurged)
    InvalidateGraph();
}

bool ezQtMemoryWidget::HasChildAllocators(ezUInt64 uiId, const AllocatorData& allocator) const
{
  if (allocator.m_pTreeItem != nullptr && allocator.m_pTreeItem->childCount() > 0)
    return true;

  for (auto it : m_AllocatorData)
  {
    if (it.Value().m_uiParentId == uiId)
      return true;
  }

  return false;
}

//////////////////////////////////////////////////////////////////////////
// Memory Samples
//////////////////////////////////////////////////////////////////////////

void ezQtMemoryWidget::AddSample(ezDeque<MemorySample>& ref_samples, ezTime time, ezUInt64 uiUsedMemory)
{
  if (ref_samples.IsEmpty() || ref_samples.PeekBack().m_uiUsedMemory != uiUsedMemory)
  {
    MemorySample& sample = ref_samples.ExpandAndGetRef();
    sample.m_AtGlobalTime = time;
    sample.m_uiUsedMemory = uiUsedMemory;
  }

  // Keep the last sample before the oldest displayable time, it defines the value at the start of the graph.
  const ezTime oldestTime = time - GetMaxHistoryDuration();
  while (ref_samples.GetCount() > 1 && ref_samples[1].m_AtGlobalTime < oldestTime)
    ref_samples.PopFront();
}

void ezQtMemoryWidget::AppendSamples(ezDeque<MemorySample>& ref_history, const ezDeque<MemorySample>& newerSamples)
{
  if (newerSamples.IsEmpty())
    return;

  // A pending allocator may have samples older than the snapshot that marked its predecessor as removed.
  const ezTime firstNewTime = newerSamples.PeekFront().m_AtGlobalTime;
  while (!ref_history.IsEmpty() && ref_history.PeekBack().m_AtGlobalTime >= firstNewTime)
    ref_history.PopBack();

  for (const MemorySample& sample : newerSamples)
    AddSample(ref_history, sample.m_AtGlobalTime, sample.m_uiUsedMemory);
}

ezUInt64 ezQtMemoryWidget::GetValueBefore(const ezDeque<MemorySample>& samples, ezTime time)
{
  auto itAfter = FindFirstSampleAfter(begin(samples), end(samples), time);
  return itAfter == begin(samples) ? 0 : (itAfter - 1)->m_uiUsedMemory;
}

//////////////////////////////////////////////////////////////////////////
// Allocator tree
//////////////////////////////////////////////////////////////////////////

bool ezQtMemoryWidget::eventFilter(QObject* pObject, QEvent* pEvent)
{
  if (pObject == ListAllocators && pEvent->type() == QEvent::KeyPress)
  {
    const auto* pKeyEvent = static_cast<QKeyEvent*>(pEvent);
    const bool bSpace = pKeyEvent->key() == Qt::Key_Space && pKeyEvent->modifiers() == Qt::NoModifier;
    const auto selectedItems = bSpace ? ListAllocators->selectedItems() : QList<QTreeWidgetItem*>();

    // Space toggles all selected items instead of only the current one.
    if (selectedItems.size() > 1 && ListAllocators->currentItem() != nullptr)
    {
      ezQtScopedUpdatesDisabled update(ListAllocators);
      ezQtScopedBlockSignals block(ListAllocators);
      const bool bDisplay = ListAllocators->currentItem()->checkState(0) != Qt::Checked;

      for (QTreeWidgetItem* pItem : selectedItems)
        SetItemDisplayState(pItem, bDisplay);

      InvalidateGraph();
      return true;
    }
  }

  return ads::CDockWidget::eventFilter(pObject, pEvent);
}

void ezQtMemoryWidget::on_ComboTimeframe_currentIndexChanged(int index)
{
  UsedMemoryView->SetDisplayInterval(ezTime::MakeFromSeconds(s_Timeframes[index].m_uiSeconds));
}

void ezQtMemoryWidget::on_actionEnableOnlyThis_triggered(bool)
{
  SetAllDisplayed(false);

  ezQtScopedUpdatesDisabled update(ListAllocators);
  ezQtScopedBlockSignals block(ListAllocators);

  // The root has to be displayed as well, otherwise its whole subtree is hidden in the graph.
  for (QTreeWidgetItem* pItem : ListAllocators->selectedItems())
  {
    SetItemDisplayState(pItem, true);
    SetItemDisplayState(GetRootItem(pItem), true);
  }

  InvalidateGraph();
}

void ezQtMemoryWidget::on_actionEnableAll_triggered(bool)
{
  SetAllDisplayed(true);
}

void ezQtMemoryWidget::on_actionDisableAll_triggered(bool)
{
  SetAllDisplayed(false);
}

void ezQtMemoryWidget::on_actionEnableAllChildren_triggered(bool)
{
  SetSelectedChildrenDisplayed(true);
}

void ezQtMemoryWidget::on_actionDisableAllChildren_triggered(bool)
{
  SetSelectedChildrenDisplayed(false);
}

void ezQtMemoryWidget::CustomContextMenuRequested(const QPoint& pos)
{
  QMenu m;
  if (!ListAllocators->selectedItems().isEmpty())
  {
    m.addAction(actionEnableOnlyThis);
    m.addSeparator();
    m.addAction(actionEnableAllChildren);
    m.addAction(actionDisableAllChildren);
    m.addSeparator();
  }

  m.addAction(actionEnableAll);
  m.addAction(actionDisableAll);

  m.exec(ListAllocators->viewport()->mapToGlobal(pos));
}

ezQtMemoryWidget::AllocatorData* ezQtMemoryWidget::GetAllocator(QTreeWidgetItem* pItem)
{
  return m_AllocatorData.GetValue(pItem->data(0, Qt::UserRole).toULongLong());
}

void ezQtMemoryWidget::SetItemDisplayState(QTreeWidgetItem* pItem, bool bDisplay)
{
  pItem->setCheckState(0, bDisplay ? Qt::Checked : Qt::Unchecked);

  if (AllocatorData* pData = GetAllocator(pItem))
    pData->m_bDisplay = bDisplay;
}

void ezQtMemoryWidget::SetChildrenDisplayState(QTreeWidgetItem* pItem, bool bDisplay)
{
  for (ezInt32 i = 0; i < pItem->childCount(); ++i)
  {
    SetItemDisplayState(pItem->child(i), bDisplay);
    SetChildrenDisplayState(pItem->child(i), bDisplay);
  }
}

void ezQtMemoryWidget::SetAllDisplayed(bool bDisplay)
{
  ezQtScopedUpdatesDisabled update(ListAllocators);
  ezQtScopedBlockSignals block(ListAllocators);

  for (QTreeWidgetItemIterator it(ListAllocators); *it; ++it)
    SetItemDisplayState(*it, bDisplay);

  InvalidateGraph();
}

void ezQtMemoryWidget::SetSelectedChildrenDisplayed(bool bDisplay)
{
  ezQtScopedUpdatesDisabled update(ListAllocators);
  ezQtScopedBlockSignals block(ListAllocators);

  for (QTreeWidgetItem* pItem : ListAllocators->selectedItems())
    SetChildrenDisplayState(pItem, bDisplay);

  InvalidateGraph();
}

void ezQtMemoryWidget::RebuildAllocatorTree()
{
  m_bAllocatorsChanged = false;

  {
    ezQtScopedUpdatesDisabled update(ListAllocators);
    ezQtScopedBlockSignals block(ListAllocators);

    ListAllocators->clear();

    for (auto it : m_AllocatorData)
    {
      AllocatorData& allocator = it.Value();
      allocator.m_Color = GetAllocatorColor(it.Key());

      QTreeWidgetItem* pItem = new QTreeWidgetItem();
      pItem->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable | Qt::ItemIsUserCheckable);
      pItem->setCheckState(0, allocator.m_bDisplay ? Qt::Checked : Qt::Unchecked);
      pItem->setData(0, Qt::UserRole, static_cast<qulonglong>(it.Key()));
      pItem->setForeground(0, allocator.m_Color);

      allocator.m_pTreeItem = pItem;
      UpdateAllocatorLabel(allocator);
    }

    // Parents are only known once all items exist.
    for (auto it : m_AllocatorData)
    {
      if (const AllocatorData* pParent = m_AllocatorData.GetValue(it.Value().m_uiParentId))
        pParent->m_pTreeItem->addChild(it.Value().m_pTreeItem);
      else
        ListAllocators->addTopLevelItem(it.Value().m_pTreeItem);
    }

    ListAllocators->expandAll();
  }

  InvalidateGraph();
}

void ezQtMemoryWidget::UpdateAllocatorLabel(AllocatorData& ref_allocator)
{
  if (ref_allocator.m_pTreeItem == nullptr)
    return;

  ezQtScopedBlockSignals block(ListAllocators);
  QString sName = ezMakeQString(ref_allocator.m_sName.GetData());
  if (ref_allocator.m_bRemoved)
    sName += " [removed]";
  ref_allocator.m_pTreeItem->setText(0, sName);
}

void ezQtMemoryWidget::UpdateTreeValues()
{
  ezQtScopedBlockSignals block(ListAllocators);

  const bool bHovered = UsedMemoryView->IsHovered();
  const ezTime hoverTime = UsedMemoryView->GetHoverTime();

  for (QTreeWidgetItemIterator it(ListAllocators); *it; ++it)
  {
    const AllocatorData* pData = GetAllocator(*it);
    if (pData == nullptr || pData->m_UsedMemory.IsEmpty())
    {
      (*it)->setText(1, QString());
      continue;
    }

    const ezUInt64 uiValue = bHovered ? GetValueBefore(pData->m_UsedMemory, hoverTime) : pData->m_UsedMemory.PeekBack().m_uiUsedMemory;
    (*it)->setText(1, FormatMemory(uiValue));
  }
}

void ezQtMemoryWidget::UpdateSummaryLabels()
{
  ezUInt64 uiAllocs = 0;
  ezUInt64 uiDeallocs = 0;

  for (auto it : m_AllocatorData)
  {
    uiAllocs += it.Value().m_uiAllocs;
    uiDeallocs += it.Value().m_uiDeallocs;
  }

  const ezUInt64 uiUsedMemory = EvaluateGraph(m_NewestTime);

  ezStringBuilder s;

  s.SetFormat("Allocs: {0}  [Total Selected: {1}]", uiAllocs - uiDeallocs, ezArgFileSize(uiUsedMemory));
  LabelNumLiveAllocs->setText(ezMakeQString(s.GetData()));

  s.SetFormat("Counter: {0} / {1}", uiAllocs, uiDeallocs);
  LabelNumAllocs->setText(ezMakeQString(s.GetData()));
}

QColor ezQtMemoryWidget::GetAllocatorColor(ezUInt64 uiAllocatorId) const
{
  const AllocatorData* pAllocator = m_AllocatorData.GetValue(uiAllocatorId);
  if (pAllocator == nullptr)
    return s_RootColors[0];

  ezUInt64 uiRootId = uiAllocatorId;
  ezUInt32 uiDepth = 0;
  const AllocatorData* pRoot = pAllocator;
  while (const AllocatorData* pParent = m_AllocatorData.GetValue(pRoot->m_uiParentId))
  {
    uiRootId = pRoot->m_uiParentId;
    pRoot = pParent;
    ++uiDepth;
  }

  const QColor rootColor = s_RootColors[GetRootIndex(uiRootId) % EZ_ARRAY_SIZE(s_RootColors)];
  if (uiDepth == 0)
    return rootColor;

  ezInt32 iSiblingIndex = 0;
  ezInt32 iSiblingCount = 0;
  for (auto it : m_AllocatorData)
  {
    if (it.Value().m_uiParentId != pAllocator->m_uiParentId)
      continue;

    if (it.Key() == uiAllocatorId)
      iSiblingIndex = iSiblingCount;

    ++iSiblingCount;
  }

  return GetChildColor(rootColor, uiDepth, iSiblingIndex, iSiblingCount);
}

ezUInt32 ezQtMemoryWidget::GetRootIndex(ezUInt64 uiRootId) const
{
  ezUInt32 uiRootIndex = 0;
  for (auto it : m_AllocatorData)
  {
    if (it.Key() == uiRootId)
      break;

    if (!m_AllocatorData.Contains(it.Value().m_uiParentId))
      ++uiRootIndex;
  }

  return uiRootIndex;
}

//////////////////////////////////////////////////////////////////////////
// Graph
//////////////////////////////////////////////////////////////////////////

void ezQtMemoryWidget::InvalidateGraph()
{
  m_LastDisplayedTime = ezTime::MakeZero();
  UsedMemoryView->Invalidate();
}

void ezQtMemoryWidget::GetGraphChangePixels(const ezQtTimelineWidget& timeline, ezDynamicArray<ezInt32>& out_pixels) const
{
  out_pixels.Clear();
  const ezInt32 iWidth = timeline.GetPixelWidth();
  if (iWidth <= 0)
    return;

  ezDynamicBitfield changes;
  changes.SetCount(iWidth, false);
  changes.SetBit(0);

  const ezTime firstPixelTime = timeline.GetTimeAtPixel(1);
  const ezTime lastPixelTime = timeline.GetTimeAtPixel(iWidth);
  for (auto it : m_AllocatorData)
  {
    const auto& samples = it.Value().m_UsedMemory;
    auto itSample = FindFirstSampleAfter(begin(samples), end(samples), firstPixelTime);

    while (itSample != end(samples) && itSample->m_AtGlobalTime <= lastPixelTime)
    {
      const ezInt32 iPixel = GetPixelContainingTime(timeline, itSample->m_AtGlobalTime);
      changes.SetBit(iPixel);

      // All further samples within the same pixel don't add anything.
      itSample = FindFirstSampleAfter(itSample, end(samples), timeline.GetTimeAtPixel(iPixel + 1));
    }
  }

  for (ezUInt32 uiPixel : changes)
    out_pixels.PushBack(static_cast<ezInt32>(uiPixel));
}

ezUInt64 ezQtMemoryWidget::EvaluateGraph(ezTime time, ezDynamicArray<GraphArea>* out_pAreas)
{
  if (out_pAreas != nullptr)
    out_pAreas->Clear();

  ezUInt64 uiTotal = 0;
  for (ezInt32 i = 0; i < ListAllocators->topLevelItemCount(); ++i)
  {
    QTreeWidgetItem* pRoot = ListAllocators->topLevelItem(i);
    uiTotal += EvaluateGraphNode(pRoot, time, pRoot->isSelected(), out_pAreas);
  }
  return uiTotal;
}

ezUInt64 ezQtMemoryWidget::EvaluateGraphNode(QTreeWidgetItem* pItem, ezTime time, bool bRootSelected, ezDynamicArray<GraphArea>* out_pAreas)
{
  const AllocatorData* pAllocator = GetAllocator(pItem);
  if (pAllocator == nullptr)
    return 0;

  // Expanded items show their children as separate areas and only the remaining memory as their own area.
  const bool bSplit = pItem->isExpanded() && pItem->childCount() > 0;
  const bool bRoot = pItem->parent() == nullptr;

  // Hiding a root hides its whole subtree, hiding an expanded child still shows its children.
  if (!pAllocator->m_bDisplay && (bRoot || !bSplit))
    return 0;

  const ezUInt64 uiValue = pAllocator->m_bDisplay ? GetValueBefore(pAllocator->m_UsedMemory, time) : 0;

  if (!bSplit)
  {
    if (out_pAreas != nullptr)
      out_pAreas->PushBack({GetGraphAreaColor(pItem, *pAllocator, bRootSelected, bSplit), uiValue});
    return uiValue;
  }

  // Areas are stacked bottom-up in reverse order. The remainder of a split child is added before its children, so it is
  // drawn above them. The remainder of a split root is added last, so it is drawn at the bottom.
  ezUInt32 uiOwnArea = ezInvalidIndex;
  if (!bRoot && pAllocator->m_bDisplay && out_pAreas != nullptr)
  {
    uiOwnArea = out_pAreas->GetCount();
    out_pAreas->PushBack({GetGraphAreaColor(pItem, *pAllocator, bRootSelected, bSplit), 0});
  }

  ezUInt64 uiChildrenValue = 0;
  // The root remainder excludes all direct children, including those hidden from the graph.
  ezUInt64 uiRootRemainder = uiValue;
  for (ezInt32 i = 0; i < pItem->childCount(); ++i)
  {
    QTreeWidgetItem* pChild = pItem->child(i);
    uiChildrenValue += EvaluateGraphNode(pChild, time, bRootSelected, out_pAreas);

    if (bRoot)
    {
      if (const AllocatorData* pChildAllocator = GetAllocator(pChild))
        uiRootRemainder = SaturatingSubtract(uiRootRemainder, GetValueBefore(pChildAllocator->m_UsedMemory, time));
    }
  }

  const ezUInt64 uiRemainder = bRoot ? uiRootRemainder : SaturatingSubtract(uiValue, uiChildrenValue);
  if (uiOwnArea != ezInvalidIndex)
    (*out_pAreas)[uiOwnArea].m_uiValue = uiRemainder;
  else if (bRoot && out_pAreas != nullptr)
    out_pAreas->PushBack({GetGraphAreaColor(pItem, *pAllocator, bRootSelected, bSplit), uiRemainder});

  return uiChildrenValue + uiRemainder;
}

QColor ezQtMemoryWidget::GetGraphAreaColor(QTreeWidgetItem* pItem, const AllocatorData& allocator, bool bRootSelected, bool bSplit) const
{
  if (pItem->isSelected() || bRootSelected)
    return ListAllocators->palette().color(QPalette::Highlight);

  return bSplit ? allocator.m_Color.darker(130) : allocator.m_Color;
}

bool ezQtMemoryWidget::GetValueRange(const ezQtTimelineWidget& timeline, ezTime startTime, ezTime endTime, double& out_fMin, double& out_fMax)
{
  ezDynamicArray<ezInt32> changePixels;
  GetGraphChangePixels(timeline, changePixels);

  ezDynamicArray<GraphArea> areas;
  ezUInt64 uiMax = 0;
  for (ezInt32 iX : changePixels)
    uiMax = ezMath::Max(uiMax, EvaluateGraph(timeline.GetTimeAtPixel(iX + 1), &areas));

  out_fMin = 0.0;
  out_fMax = static_cast<double>(uiMax);
  return !areas.IsEmpty();
}

void ezQtMemoryWidget::Draw(QPainter& ref_painter, const ezQtTimelineWidget& timeline, ezTime startTime, ezTime endTime)
{
  ezDynamicArray<ezInt32> changePixels;
  GetGraphChangePixels(timeline, changePixels);

  const ezInt32 iZeroY = static_cast<ezInt32>(ezMath::Round(timeline.ValueToY(0.0)));

  ezDynamicArray<GraphArea> areas;
  for (ezUInt32 i = 0; i < changePixels.GetCount(); ++i)
  {
    // The graph is constant until the next change pixel.
    const ezInt32 iX = changePixels[i];
    const ezInt32 iEndX = i + 1 < changePixels.GetCount() ? changePixels[i + 1] : timeline.GetPixelWidth();
    EvaluateGraph(timeline.GetTimeAtPixel(iX + 1), &areas);

    ezUInt64 uiStackedValue = 0;
    ezInt32 iBottomY = iZeroY;
    for (ezUInt32 uiArea = areas.GetCount(); uiArea-- > 0;)
    {
      const GraphArea& area = areas[uiArea];
      if (area.m_uiValue == 0)
        continue;

      uiStackedValue += area.m_uiValue;
      const ezInt32 iTopY = static_cast<ezInt32>(ezMath::Round(timeline.ValueToY(static_cast<double>(uiStackedValue))));

      // Skip areas that are less than a pixel high, their value still counts for the areas above.
      if (iTopY >= iBottomY)
        continue;

      ref_painter.fillRect(QRect(iX, iTopY, iEndX - iX, iBottomY - iTopY), area.m_Color);
      iBottomY = iTopY;
    }
  }
}
