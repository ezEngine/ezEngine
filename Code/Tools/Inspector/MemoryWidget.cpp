#include <Inspector/InspectorPCH.h>

#include <Foundation/Communication/Telemetry.h>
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
  const QColor s_Colors[] = {
    QColor(255, 106, 0),
    QColor(182, 255, 0),
    QColor(255, 0, 255),
    QColor(0, 148, 255),
    QColor(255, 0, 0),
    QColor(0, 255, 255),
    QColor(217, 128, 255),
    QColor(128, 147, 255),
    QColor(164, 128, 255),
  };

  constexpr ezUInt32 s_TimeframeSeconds[] = {10, 30, 60, 120, 300, 600};

  bool IsOtherAllocator(ezUInt64 uiId)
  {
    return (uiId >> 32) != 0;
  }
}

void FormatSize(ezStringBuilder& s, ezStringView sPrefix, ezUInt64 uiSize)
{
  if (uiSize < 1024)
    s.SetFormat("{0}{1} Bytes", sPrefix, uiSize);
  else if (uiSize < 1024 * 1024)
    s.SetFormat("{0}{1} KB", sPrefix, ezArgF(uiSize / 1024.0, 1));
  else if (uiSize < 1024 * 1024 * 1024)
    s.SetFormat("{0}{1} MB", sPrefix, ezArgF(uiSize / 1024.0 / 1024.0, 2));
  else
    s.SetFormat("{0}{1} GB", sPrefix, ezArgF(uiSize / 1024.0 / 1024.0 / 1024.0, 2));
}

ezQtMemoryWidget::ezQtMemoryWidget(ads::CDockManager* pDockManager, QWidget* pParent)
  : ads::CDockWidget(pDockManager, "Memory Widget", pParent)
{
  s_pWidget = this;

  setIcon(QIcon(":/Icons/Icons/Memory.svg"));

  QWidget* pWidget = new QWidget(this);
  setupUi(pWidget);
  setWidget(pWidget);
  setWindowTitle(pWidget->windowTitle());
  QMetaObject::connectSlotsByName(this);

  MemorySplitter->setStretchFactor(0, 1);
  MemorySplitter->setStretchFactor(1, 3);
  MemorySplitter->setSizes({280, 600});

  UsedMemoryView->SetContent(this);
  UsedMemoryView->SetDisplayInterval(ezTime::MakeFromSeconds(60.0));
  UsedMemoryView->SetUseBinarySteps(true);
  UsedMemoryView->SetValueFormatter([](double fValue)
    {
    ezStringBuilder sSize;
    FormatSize(sSize, "", static_cast<ezUInt64>(ezMath::Max(fValue, 0.0)));
    return QString::fromUtf8(sSize.GetData()); });
  connect(UsedMemoryView, &ezQtTimelineWidget::HoverTimeChanged, this, [this](bool, ezTime)
    { UpdateTreeValues(); });

  ListAllocators->installEventFilter(this);
  ListAllocators->header()->setSectionsClickable(false);
  ListAllocators->header()->setStretchLastSection(false);
  ListAllocators->header()->setSectionResizeMode(0, QHeaderView::Stretch);
  ListAllocators->header()->setSectionResizeMode(1, QHeaderView::Interactive);
  ListAllocators->setColumnWidth(1, 100);
  connect(ListAllocators, &QTreeView::customContextMenuRequested, this, &ezQtMemoryWidget::CustomContextMenuRequested);
  connect(ListAllocators, &QTreeWidget::itemChanged, this, [this](QTreeWidgetItem* pItem, int iColumn)
    {
      if (iColumn != 0)
        return;

      SetItemDisplayState(pItem, pItem->checkState(0) == Qt::Checked);
      InvalidateGraph(); });
  connect(ListAllocators, &QTreeWidget::itemExpanded, this, [this](QTreeWidgetItem*)
    { InvalidateGraph(); });
  connect(ListAllocators, &QTreeWidget::itemCollapsed, this, [this](QTreeWidgetItem*)
    { InvalidateGraph(); });
  connect(ListAllocators, &QTreeWidget::itemSelectionChanged, this, [this]()
    { InvalidateGraph(); });

  ResetStats();
}


bool ezQtMemoryWidget::eventFilter(QObject* pObject, QEvent* pEvent)
{
  if (pObject == ListAllocators && pEvent->type() == QEvent::KeyPress)
  {
    const auto* pKeyEvent = static_cast<QKeyEvent*>(pEvent);
    if (pKeyEvent->key() == Qt::Key_Space && pKeyEvent->modifiers() == Qt::NoModifier)
    {
      const auto selectedItems = ListAllocators->selectedItems();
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
  }

  return ads::CDockWidget::eventFilter(pObject, pEvent);
}

void ezQtMemoryWidget::on_ComboTimeframe_currentIndexChanged(int index)
{
  UsedMemoryView->SetDisplayInterval(ezTime::MakeFromSeconds(s_TimeframeSeconds[index]));
}

void ezQtMemoryWidget::on_actionEnableOnlyThis_triggered(bool)
{
  SetAllDisplayed(false);

  ezQtScopedUpdatesDisabled update(ListAllocators);
  ezQtScopedBlockSignals block(ListAllocators);

  for (QTreeWidgetItem* pItem : ListAllocators->selectedItems())
  {
    SetItemDisplayState(pItem, true);

    QTreeWidgetItem* pRoot = pItem;
    while (pRoot->parent() != nullptr)
      pRoot = pRoot->parent();
    SetItemDisplayState(pRoot, true);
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

void ezQtMemoryWidget::UpdateAllocator(ezUInt64 uiId, ezStringView sName, ezUInt64 uiParentId, ezTime time, ezUInt64 uiUsedMemory)
{
  bool bExisted = false;
  AllocatorData& ad = m_AllocatorData.FindOrAdd(uiId, &bExisted).Value();

  ad.m_bStillInUse = true;
  if (!bExisted || ad.m_sName != sName || ad.m_uiParentId != uiParentId)
    m_bAllocatorsChanged = true;

  ad.m_sName = sName;
  ad.m_uiParentId = uiParentId;
  AddSample(ad.m_UsedMemory, time, uiUsedMemory);
}

void ezQtMemoryWidget::AddSample(ezDeque<MemorySample>& ref_samples, ezTime time, ezUInt64 uiUsedMemory)
{
  if (ref_samples.IsEmpty() || ref_samples.PeekBack().m_uiUsedMemory != uiUsedMemory)
  {
    MemorySample& sample = ref_samples.ExpandAndGetRef();
    sample.m_AtGlobalTime = time;
    sample.m_uiUsedMemory = uiUsedMemory;
  }

  // Keep the sample preceding the longest selectable interval for step interpolation.
  const ezTime oldestTime = time - ezTime::MakeFromSeconds(s_TimeframeSeconds[EZ_ARRAY_SIZE(s_TimeframeSeconds) - 1]);
  while (ref_samples.GetCount() > 1 && ref_samples[1].m_AtGlobalTime < oldestTime)
    ref_samples.PopFront();
}

void ezQtMemoryWidget::ProcessTelemetry(void* pUnuseed)
{
  if (s_pWidget == nullptr)
    return;

  auto& allocators = s_pWidget->m_AllocatorData;
  ezTelemetryMessage Msg;

  while (ezTelemetry::RetrieveMessage(' MEM', Msg) == EZ_SUCCESS)
  {
    if (Msg.GetMessageID() == 'BGN')
    {
      Msg.GetReader() >> s_pWidget->m_SnapshotTime;
      s_pWidget->m_uiReceivedAllocators = 0;
      s_pWidget->m_bReceivingSnapshot = true;

      for (auto it : allocators)
      {
        it.Value().m_bStillInUse = false;
      }
      continue;
    }

    if (!s_pWidget->m_bReceivingSnapshot)
      continue;

    if (Msg.GetMessageID() == 'STAT')
    {
      ezString sAllocatorName;
      ezUInt32 uiAllocatorId;
      ezUInt32 uiParentId;
      ezAllocator::Stats MemStat;

      Msg.GetReader() >> uiAllocatorId;
      Msg.GetReader() >> sAllocatorName;
      Msg.GetReader() >> uiParentId;
      Msg.GetReader() >> MemStat;

      s_pWidget->UpdateAllocator(uiAllocatorId, sAllocatorName, uiParentId, s_pWidget->m_SnapshotTime, MemStat.m_uiAllocationSize);

      AllocatorData& ad = allocators[uiAllocatorId];
      ad.m_uiAllocs = MemStat.m_uiNumAllocations;
      ad.m_uiDeallocs = MemStat.m_uiNumDeallocations;
      ad.m_uiLiveAllocs = MemStat.m_uiNumAllocations - MemStat.m_uiNumDeallocations;
      ++s_pWidget->m_uiReceivedAllocators;
      continue;
    }

    if (Msg.GetMessageID() != 'END')
      continue;

    ezUInt32 uiAllocatorCount = 0;
    Msg.GetReader() >> uiAllocatorCount;
    const bool bComplete = s_pWidget->m_uiReceivedAllocators == uiAllocatorCount;
    s_pWidget->m_bReceivingSnapshot = false;
    s_pWidget->m_NewestTime = s_pWidget->m_SnapshotTime;

    if (bComplete)
    {
      for (auto it = allocators.GetIterator(); it.IsValid();)
      {
        if (!IsOtherAllocator(it.Key()) && !it.Value().m_bStillInUse)
        {
          s_pWidget->m_bAllocatorsChanged = true;
          s_pWidget->InvalidateGraph();
          it = allocators.Remove(it);
        }
        else
        {
          ++it;
        }
      }
    }

    // Every root allocator gets an 'Other' child that shows the memory none of its direct children account for.
    ezMap<ezUInt64, ezInt64> otherMemory;
    for (auto it : allocators)
    {
      if (!IsOtherAllocator(it.Key()) && !allocators.Contains(it.Value().m_uiParentId))
        otherMemory[it.Key()] = it.Value().m_UsedMemory.PeekBack().m_uiUsedMemory;
    }

    for (auto it : allocators)
    {
      ezInt64* pOther = otherMemory.GetValue(it.Value().m_uiParentId);
      if (pOther != nullptr && !IsOtherAllocator(it.Key()))
        *pOther -= it.Value().m_UsedMemory.PeekBack().m_uiUsedMemory;
    }

    for (auto it : otherMemory)
    {
      s_pWidget->UpdateAllocator((1ull << 32) | it.Key(), "Other", it.Key(), s_pWidget->m_SnapshotTime, ezMath::Max<ezInt64>(it.Value(), 0));
    }

    if (bComplete)
    {
      for (auto it = allocators.GetIterator(); it.IsValid();)
      {
        if (IsOtherAllocator(it.Key()) && !it.Value().m_bStillInUse)
        {
          s_pWidget->m_bAllocatorsChanged = true;
          s_pWidget->InvalidateGraph();
          it = allocators.Remove(it);
        }
        else
        {
          ++it;
        }
      }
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

    LabelNumAllocs->setText(QString::fromUtf8("Alloc Counter: N/A"));
    LabelNumLiveAllocs->setText(QString::fromUtf8("Live Allocs: N/A"));

    return;
  }

  ListAllocators->setEnabled(true);

  if (m_bAllocatorsChanged)
  {
    m_bAllocatorsChanged = false;

    {
      ezQtScopedUpdatesDisabled _1(ListAllocators);
      ezQtScopedBlockSignals _2(ListAllocators);

      ListAllocators->clear();

      for (auto it = m_AllocatorData.GetIterator(); it.IsValid(); ++it)
      {
        it.Value().m_Color = GetAllocatorColor(it.Key());

        QTreeWidgetItem* pItem = new QTreeWidgetItem();
        pItem->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable | Qt::ItemIsUserCheckable);
        pItem->setCheckState(0, it.Value().m_bDisplay ? Qt::Checked : Qt::Unchecked);
        pItem->setData(0, Qt::UserRole, static_cast<qulonglong>(it.Key()));

        pItem->setText(0, it.Value().m_sName.GetData());
        pItem->setForeground(0, it.Value().m_Color);

        it.Value().m_pTreeItem = pItem;
      }

      // 'Other' allocators have the largest keys, so they are added after the real children of their root
      for (auto it = m_AllocatorData.GetIterator(); it.IsValid(); ++it)
      {
        auto parent = m_AllocatorData.Find(it.Value().m_uiParentId);
        if (parent.IsValid())
          parent.Value().m_pTreeItem->addChild(it.Value().m_pTreeItem);
        else
          ListAllocators->addTopLevelItem(it.Value().m_pTreeItem);
      }

      ListAllocators->expandAll();
      UpdateTreeValues();
    }

    InvalidateGraph();
  }

  // once a second update the display of the allocators in the list
  if (ezTime::Now() - m_LastUpdatedAllocatorList > ezTime::MakeFromSeconds(1))
  {
    ezQtScopedBlockSignals block(ListAllocators);
    m_LastUpdatedAllocatorList = ezTime::Now();

    for (auto it = m_AllocatorData.GetIterator(); it.IsValid(); ++it)
    {
      if (!it.Value().m_pTreeItem || it.Value().m_UsedMemory.IsEmpty())
        continue;

      ezStringBuilder sSize;
      FormatSize(sSize, "", it.Value().m_UsedMemory.PeekBack().m_uiUsedMemory);

      ezStringBuilder sText = it.Value().m_sName;
      sText.AppendFormat(" [{0}]", sSize);

      it.Value().m_pTreeItem->setText(0, sText.GetData());
    }
  }

  if (!UsedMemoryView->IsHovered())
    UpdateTreeValues();

  if (m_NewestTime.IsZero() || m_NewestTime == m_LastDisplayedTime)
    return;

  m_LastDisplayedTime = m_NewestTime;

  ezUInt64 uiLiveAllocs = 0;
  ezUInt64 uiAllocs = 0;
  ezUInt64 uiDeallocs = 0;

  for (auto it = m_AllocatorData.GetIterator(); it.IsValid(); ++it)
  {
    uiLiveAllocs += it.Value().m_uiLiveAllocs;
    uiAllocs += it.Value().m_uiAllocs;
    uiDeallocs += it.Value().m_uiDeallocs;
  }

  const ezUInt64 uiUsedMemory = EvaluateGraph(m_NewestTime);

  {
    ezStringBuilder s;

    ezStringBuilder sTotal;
    FormatSize(sTotal, "", uiUsedMemory);
    s.SetFormat("Allocs: {0}  [Total Selected: {1}]", uiLiveAllocs, sTotal.GetData());
    LabelNumLiveAllocs->setText(QString::fromUtf8(s.GetData()));

    s.SetFormat("Counter: {0} / {1}", uiAllocs, uiDeallocs);
    LabelNumAllocs->setText(QString::fromUtf8(s.GetData()));
  }

  UsedMemoryView->Advance(m_NewestTime);
}

void ezQtMemoryWidget::CustomContextMenuRequested(const QPoint& pos)
{
  QList<QTreeWidgetItem*> selectedItems = ListAllocators->selectedItems();

  QMenu m;
  if (!selectedItems.isEmpty())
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

void ezQtMemoryWidget::UpdateTreeValues()
{
  ezQtScopedBlockSignals block(ListAllocators);

  for (QTreeWidgetItemIterator it(ListAllocators); *it; ++it)
  {
    const AllocatorData* pData = GetAllocator(*it);
    if (pData == nullptr || pData->m_UsedMemory.IsEmpty())
    {
      (*it)->setText(1, QString());
      continue;
    }

    const ezUInt64 uiValue = UsedMemoryView->IsHovered() ? GetValueBefore(pData->m_UsedMemory, UsedMemoryView->GetHoverTime()) : pData->m_UsedMemory.PeekBack().m_uiUsedMemory;

    ezStringBuilder sValue;
    FormatSize(sValue, "", uiValue);
    (*it)->setText(1, sValue.GetData());
  }
}

void ezQtMemoryWidget::InvalidateGraph()
{
  // the areas and their order depend on the tree state and are collected again before the graph gets redrawn
  m_bGraphLayoutDirty = true;
  m_LastDisplayedTime = ezTime::MakeZero();
  UsedMemoryView->Invalidate();
}

ezUInt64 ezQtMemoryWidget::GetValueBefore(const ezDeque<MemorySample>& samples, ezTime time)
{
  auto itAfter = std::upper_bound(begin(samples), end(samples), time, [](ezTime t, const MemorySample& sample)
    { return t < sample.m_AtGlobalTime; });

  return itAfter == begin(samples) ? 0 : (itAfter - 1)->m_uiUsedMemory;
}

void ezQtMemoryWidget::UpdateGraphLayout()
{
  if (!m_bGraphLayoutDirty)
    return;

  m_bGraphLayoutDirty = false;
  m_GraphNodes.Clear();
  m_GraphRootNodes.Clear();
  m_GraphAreas.Clear();

  for (ezInt32 iTop = 0; iTop < ListAllocators->topLevelItemCount(); ++iTop)
  {
    const ezUInt32 uiNode = AddGraphNode(ListAllocators->topLevelItem(iTop));
    if (uiNode != ezInvalidIndex)
      m_GraphRootNodes.PushBack(uiNode);
  }
}

ezUInt32 ezQtMemoryWidget::AddGraphNode(QTreeWidgetItem* pItem)
{
  const AllocatorData* pAllocator = GetAllocator(pItem);
  if (pAllocator == nullptr)
    return ezInvalidIndex;

  const bool bSplit = pItem->isExpanded() && pItem->childCount() > 0;

  // An unchecked root hides its entire subtree; other expanded allocators can still show their children.
  if (!pAllocator->m_bDisplay && (pItem->parent() == nullptr || !bSplit))
    return ezInvalidIndex;

  const ezUInt32 uiNode = m_GraphNodes.GetCount();
  {
    GraphNode& node = m_GraphNodes.ExpandAndGetRef();
    node.m_pAllocator = pAllocator;
    node.m_bSplit = bSplit;

    // An expanded root uses its 'Other' child rather than a separate remainder area.
    if (pAllocator->m_bDisplay && !(bSplit && pItem->parent() == nullptr))
    {
      node.m_uiArea = m_GraphAreas.GetCount();
      QTreeWidgetItem* pRoot = pItem;
      while (pRoot->parent() != nullptr)
        pRoot = pRoot->parent();

      GraphArea& area = m_GraphAreas.ExpandAndGetRef();
      if (pItem->isSelected() || pRoot->isSelected())
        area.m_Color = ListAllocators->palette().color(QPalette::Highlight);
      else
        area.m_Color = bSplit ? pAllocator->m_Color.darker(130) : pAllocator->m_Color;
    }
  }

  if (bSplit)
  {
    ezUInt32 uiPrevChild = ezInvalidIndex;
    for (ezInt32 i = 0; i < pItem->childCount(); ++i)
    {
      const ezUInt32 uiChild = AddGraphNode(pItem->child(i));
      if (uiChild == ezInvalidIndex)
        continue;

      // m_GraphNodes may have been reallocated, so don't hold references across AddGraphNode()
      if (uiPrevChild == ezInvalidIndex)
        m_GraphNodes[uiNode].m_uiFirstChild = uiChild;
      else
        m_GraphNodes[uiPrevChild].m_uiNextSibling = uiChild;

      uiPrevChild = uiChild;
    }
  }

  return uiNode;
}

ezUInt64 ezQtMemoryWidget::EvaluateGraph(ezTime time)
{
  UpdateGraphLayout();

  ezUInt64 uiTotal = 0;
  for (ezUInt32 uiRoot : m_GraphRootNodes)
    uiTotal += EvaluateGraphNode(uiRoot, time);

  return uiTotal;
}

ezUInt64 ezQtMemoryWidget::EvaluateGraphNode(ezUInt32 uiNode, ezTime time)
{
  const GraphNode& node = m_GraphNodes[uiNode];
  const bool bDisplay = node.m_uiArea != ezInvalidIndex;
  const ezUInt64 uiValue = bDisplay ? GetValueBefore(node.m_pAllocator->m_UsedMemory, time) : 0;

  if (!node.m_bSplit)
  {
    if (bDisplay)
      m_GraphAreas[node.m_uiArea].m_uiValue = uiValue;
    return uiValue;
  }

  ezUInt64 uiChildrenValue = 0;
  for (ezUInt32 uiChild = node.m_uiFirstChild; uiChild != ezInvalidIndex; uiChild = m_GraphNodes[uiChild].m_uiNextSibling)
    uiChildrenValue += EvaluateGraphNode(uiChild, time);

  // the parent's area shows the memory that is not covered by the displayed children
  const ezUInt64 uiOther = uiValue > uiChildrenValue ? uiValue - uiChildrenValue : 0;
  if (bDisplay)
    m_GraphAreas[node.m_uiArea].m_uiValue = uiOther;

  return uiChildrenValue + uiOther;
}

QColor ezQtMemoryWidget::GetAllocatorColor(ezUInt64 uiAllocatorId) const
{
  const AllocatorData* pAllocator = m_AllocatorData.GetValue(uiAllocatorId);
  if (pAllocator == nullptr)
    return QColor(255, 106, 0);

  if (IsOtherAllocator(uiAllocatorId))
    return GetAllocatorColor(pAllocator->m_uiParentId).darker(130);

  const AllocatorData* pRoot = pAllocator;
  ezUInt64 uiRootId = uiAllocatorId;
  ezUInt32 uiDepth = 0;
  while (const AllocatorData* pParent = m_AllocatorData.GetValue(pRoot->m_uiParentId))
  {
    uiRootId = pRoot->m_uiParentId;
    pRoot = pParent;
    ++uiDepth;
  }

  ezUInt32 uiRootIndex = 0;
  for (auto it = m_AllocatorData.GetIterator(); it.IsValid(); ++it)
  {
    if (!m_AllocatorData.Contains(it.Value().m_uiParentId))
    {
      if (it.Key() == uiRootId)
        break;
      ++uiRootIndex;
    }
  }

  QColor color = s_Colors[uiRootIndex % EZ_ARRAY_SIZE(s_Colors)];
  if (uiDepth == 0)
    return color;

  constexpr int MIN_CHILD_VALUE = 125;
  constexpr int MAX_CHILD_VALUE = 245;

  ezInt32 iSiblingIndex = 0;
  ezInt32 iSiblingCount = 0;
  for (auto it = m_AllocatorData.GetIterator(); it.IsValid(); ++it)
  {
    if (it.Value().m_uiParentId == pAllocator->m_uiParentId && !IsOtherAllocator(it.Key()))
    {
      if (it.Key() == uiAllocatorId)
        iSiblingIndex = iSiblingCount;
      ++iSiblingCount;
    }
  }

  const int iHue = color.hsvHue();
  const int iSaturation = ezMath::Clamp(color.hsvSaturation() - 20 * static_cast<int>(uiDepth), 100, 255);
  const int iGroupIndex = iSiblingIndex / 2;

  if (iSiblingIndex % 2 == 0)
  {
    const int iGroupCount = (iSiblingCount + 1) / 2;
    const int iBrightness = iGroupCount <= 1 ? MAX_CHILD_VALUE : MAX_CHILD_VALUE - (MAX_CHILD_VALUE - MIN_CHILD_VALUE) * iGroupIndex / (iGroupCount - 1);
    color.setHsv(iHue, iSaturation, iBrightness);
  }
  else
  {
    const int iGroupCount = iSiblingCount / 2;
    const int iLightness = iGroupCount <= 1 ? 160 : 160 - 60 * iGroupIndex / (iGroupCount - 1);
    color.setHsv(iHue, iSaturation, MAX_CHILD_VALUE);
    color = color.lighter(iLightness);
  }

  return color;
}

bool ezQtMemoryWidget::GetColumnRange(ezTime startTime, ezTime endTime, double& out_fMin, double& out_fMax)
{
  const ezUInt64 uiTotal = EvaluateGraph(endTime);
  if (m_GraphAreas.IsEmpty())
    return false;

  out_fMin = 0.0;
  out_fMax = static_cast<double>(uiTotal);
  return true;
}

void ezQtMemoryWidget::DrawColumn(QPainter& ref_painter, const ezQtTimelineWidget& timeline, ezTime startTime, ezTime endTime, ezInt32 iX)
{
  EvaluateGraph(endTime);

  // the first area is the topmost one in the graph
  ezUInt64 uiBottom = 0;
  ezInt32 iBottomY = static_cast<ezInt32>(ezMath::Round(timeline.ValueToY(0.0)));
  for (ezUInt32 uiArea = m_GraphAreas.GetCount(); uiArea-- > 0;)
  {
    const GraphArea& area = m_GraphAreas[uiArea];
    if (area.m_uiValue == 0)
      continue;

    uiBottom += area.m_uiValue;
    const ezInt32 iTopY = static_cast<ezInt32>(ezMath::Round(timeline.ValueToY(static_cast<double>(uiBottom))));
    if (iTopY >= iBottomY)
      continue;

    ref_painter.fillRect(QRect(iX, iTopY, 1, iBottomY - iTopY), area.m_Color);
    iBottomY = iTopY;
  }
}
