#include <Inspector/InspectorPCH.h>

#include <Foundation/Communication/Telemetry.h>
#include <Foundation/Containers/HybridArray.h>
#include <GuiFoundation/GuiFoundationDLL.h>
#include <Inspector/MainWidget.moc.h>
#include <Inspector/MainWindow.moc.h>
#include <Inspector/StatVisWidget.moc.h>
#include <QHeaderView>
#include <QPainter>
#include <QSettings>

ezQtStatVisWidget* ezQtStatVisWidget::s_pWidget = nullptr;

namespace StatVisWidgetDetail
{
  static QColor s_Colors[ezQtStatVisWidget::s_uiMaxColors] = {
    QColor(255, 106, 0), // orange
    QColor(182, 255, 0), // lime green
    QColor(255, 0, 255), // pink
    QColor(0, 148, 255), // light blue
    QColor(255, 0, 0),   // red
    QColor(0, 255, 255), // turquoise
    QColor(178, 0, 255), // purple
    QColor(0, 38, 255),  // dark blue
    QColor(72, 0, 255),  // lilac
  };

  static ezInt32 FindSamplePixel(const ezQtTimelineWidget& timeline, ezTime sampleTime, ezInt32 iFirst, ezInt32 iWidth)
  {
    ezInt32 iLast = iWidth;
    while (iFirst < iLast)
    {
      const ezInt32 iMid = iFirst + (iLast - iFirst) / 2;
      if (timeline.GetTimeAtPixel(iMid) < sampleTime)
        iFirst = iMid + 1;
      else
        iLast = iMid;
    }

    return timeline.GetTimeAtPixel(iFirst) == sampleTime ? iFirst : iFirst - 1;
  }
}

ezQtStatVisWidget::ezQtStatVisWidget(ads::CDockManager* pDockManager, QWidget* pParent, ezInt32 iWindowNumber)
  : ezQtInspectorDockWidget(pDockManager, QString("StatVisWidget") + QString::number(iWindowNumber), pParent)
  , m_ShowWindowAction(pParent)
{
  m_iWindowNumber = iWindowNumber;

  s_pWidget = this;

  InitializeUi(this);

  {
    ezQtScopedBlockSignals block(ComboTimeframe);
    ComboTimeframe->addItem("Timeframe: 10 seconds");
    ComboTimeframe->addItem("Timeframe: 30 seconds");
    ComboTimeframe->addItem("Timeframe: 1 minute");
    ComboTimeframe->addItem("Timeframe: 2 minutes");
    ComboTimeframe->addItem("Timeframe: 5 minutes");
    ComboTimeframe->addItem("Timeframe: 10 minutes");
    ComboTimeframe->setCurrentIndex(2);
  }

  connect(ButtonSmoothed, &QToolButton::toggled, this, [this](bool bSmoothed)
    {
      if (bSmoothed)
        ezQtMainWidget::s_pWidget->ResetSmoothing();
      else
        UpdateTreeValues(); //
    });
  connect(ezQtMainWidget::s_pWidget, &ezQtMainWidget::SmoothingReset, this, &ezQtStatVisWidget::UpdateTreeValues);

  HistorySplitter->setStretchFactor(0, 1);
  HistorySplitter->setStretchFactor(1, 3);
  HistorySplitter->setSizes({280, 600});

  ListStats->header()->setSectionsClickable(false);
  QAction* pRemoveAction = new QAction(QIcon(":/Icons/Icons/ClearList.svg"), "Remove Selected", ListStats);
  pRemoveAction->setShortcut(QKeySequence::Delete);
  pRemoveAction->setShortcutContext(Qt::WidgetWithChildrenShortcut);
  pRemoveAction->setEnabled(false);
  ListStats->addAction(pRemoveAction);
  connect(pRemoveAction, &QAction::triggered, this, &ezQtStatVisWidget::RemoveSelectedStats);
  connect(ListStats, &QTreeWidget::itemSelectionChanged, this, [this, pRemoveAction]()
    {
      pRemoveAction->setEnabled(!ListStats->selectedItems().isEmpty());
      StatHistoryView->Invalidate(); //
    });

  StatHistoryView->SetContent(this);
  StatHistoryView->SetDisplayInterval(ezTime::MakeFromSeconds(60.0));
  connect(StatHistoryView, &ezQtTimelineWidget::HoverTimeChanged, this, [this](bool, ezTime)
    { UpdateTreeValues(); });

  m_ShowWindowAction.setCheckable(true);

  ezStringBuilder sStatHistory;
  sStatHistory.SetFormat("StatHistory{0}", m_iWindowNumber);

  QSettings Settings;
  Settings.beginGroup(sStatHistory.GetData());
  LineName->setText(Settings.value(QLatin1String("Name"), QLatin1String(sStatHistory.GetData())).toString());
  Settings.endGroup();

  EZ_VERIFY(nullptr != QWidget::connect(&m_ShowWindowAction, SIGNAL(triggered()), this, SLOT(on_ToggleVisible())), "");
}


ezQtStatVisWidget::~ezQtStatVisWidget() = default;

void ezQtStatVisWidget::on_ComboTimeframe_currentIndexChanged(int index)
{
  const ezUInt32 uiSeconds[] = {
    10,
    30,
    60 * 1,
    60 * 2,
    60 * 5,
    60 * 10,
  };

  StatHistoryView->SetDisplayInterval(ezTime::MakeFromSeconds(uiSeconds[index]));
}

void ezQtStatVisWidget::on_LineName_textChanged(const QString& text)
{
  ezStringBuilder sStatHistory;
  sStatHistory.SetFormat("StatHistory{0}", m_iWindowNumber);

  QSettings Settings;
  Settings.beginGroup(sStatHistory.GetData());
  Settings.setValue(QLatin1String("Name"), LineName->text());
  Settings.endGroup();

  setWindowTitle(QLatin1String("Stats: ") + LineName->text());
  m_ShowWindowAction.setText(LineName->text());
}

void ezQtStatVisWidget::on_ToggleVisible()
{
  toggleView(isClosed());

  if (!isClosed())
    raise();
}

void ezQtStatVisWidget::on_ListStats_itemChanged(QTreeWidgetItem* item, int iColumn)
{
  if (iColumn == 0)
    StatHistoryView->Invalidate();
}

void ezQtStatVisWidget::RemoveSelectedStats()
{
  const auto selectedItems = ListStats->selectedItems();
  for (QTreeWidgetItem* pItem : selectedItems)
  {
    const QByteArray sStatPath = pItem->text(0).toUtf8();
    auto it = m_Stats.Find(sStatPath.constData());
    if (it.IsValid() && it.Value().m_pListItem == pItem)
    {
      delete pItem;
      m_Stats.Remove(it);
    }
  }

  if (!selectedItems.isEmpty())
    StatHistoryView->Invalidate();
}

void ezQtStatVisWidget::UpdateTreeValues()
{
  ezQtScopedBlockSignals block(ListStats);

  for (auto it = m_Stats.GetIterator(); it.IsValid(); ++it)
  {
    QString sValue;
    auto itStat = ezQtMainWidget::s_pWidget->m_Stats.Find(it.Key());
    if (itStat.IsValid() && !itStat.Value().m_History.IsEmpty())
    {
      const auto& samples = itStat.Value().m_History;
      const ezUInt32 uiEnd = StatHistoryView->IsHovered() ? ezQtMainWidget::FindFirstSampleAfter(samples, StatHistoryView->GetHoverTime()) : samples.GetCount();
      if (uiEnd > 0)
        sValue = ezQtMainWidget::FormatStatValue(itStat.Value(), samples[uiEnd - 1], ButtonSmoothed->isChecked());
    }
    it.Value().m_pListItem->setText(1, sValue);
  }
}

void ezQtStatVisWidget::Save()
{
  ezStringBuilder sStatHistory;
  sStatHistory.SetFormat("/StatWindow{0}.stats", m_iWindowNumber);

  QString sFile = QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation);
  QDir dir;
  dir.mkpath(sFile);

  sFile.append(sStatHistory.GetData());

  QFile f(sFile);
  if (!f.open(QIODevice::WriteOnly))
    return;

  QDataStream stream(&f);

  const ezUInt32 uiNumFavorites = m_Stats.GetCount();
  stream << uiNumFavorites;

  for (auto it = m_Stats.GetIterator(); it.IsValid(); ++it)
  {
    const QString s = it.Key().GetData();
    stream << s;
    stream << (it.Value().m_pListItem->checkState(0) == Qt::Checked);
  }

  f.close();
}

void ezQtStatVisWidget::Load()
{
  ezStringBuilder sStatHistory;
  sStatHistory.SetFormat("/StatWindow{0}.stats", m_iWindowNumber);

  QString sFile = QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation);
  QDir dir;
  dir.mkpath(sFile);

  sFile.append(sStatHistory.GetData());

  QFile f(sFile);
  if (!f.open(QIODevice::ReadOnly))
    return;

  m_Stats.Clear();

  QDataStream stream(&f);

  ezUInt32 uiNumFavorites = 0;
  stream >> uiNumFavorites;

  for (ezUInt32 i = 0; i < uiNumFavorites; ++i)
  {
    QString s;
    stream >> s;

    bool bChecked = true;
    stream >> bChecked;

    ezString ezs = s.toUtf8().data();

    AddStat(ezs, bChecked, false);
  }

  f.close();
}

void ezQtStatVisWidget::AddStat(const ezString& sStatPath, bool bEnabled, bool bRaiseWindow)
{
  if (bRaiseWindow)
  {
    toggleView(true);
    raise();
  }

  StatsData& Stat = m_Stats[sStatPath];

  if (Stat.m_pListItem == nullptr)
  {
    // Choose the least-used color, starting with the default color 0.
    ezUInt32 colorUsage[s_uiMaxColors] = {};
    for (auto it = m_Stats.GetIterator(); it.IsValid(); ++it)
    {
      if (it.Value().m_pListItem != nullptr)
        ++colorUsage[it.Value().m_uiColor];
    }

    for (ezUInt8 uiColor = 1; uiColor < s_uiMaxColors; ++uiColor)
    {
      if (colorUsage[uiColor] < colorUsage[Stat.m_uiColor])
        Stat.m_uiColor = uiColor;
    }

    Stat.m_pListItem = new QTreeWidgetItem();
    Stat.m_pListItem->setText(0, sStatPath.GetData());
    Stat.m_pListItem->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable | Qt::ItemIsUserCheckable);
    Stat.m_pListItem->setCheckState(0, bEnabled ? Qt::Checked : Qt::Unchecked);
    Stat.m_pListItem->setForeground(0, StatVisWidgetDetail::s_Colors[Stat.m_uiColor]);

    ListStats->addTopLevelItem(Stat.m_pListItem);
    UpdateTreeValues();
    StatHistoryView->Invalidate();
  }
}

void ezQtStatVisWidget::ResetStats()
{
  StatHistoryView->Reset();
}

void ezQtStatVisWidget::UpdateStats()
{
  if (isClosed())
    return;

  if (!StatHistoryView->IsHovered())
    UpdateTreeValues();

  const ezTime newestTime = ezQtMainWidget::s_pWidget->m_MaxGlobalTime;
  if (newestTime.IsZero())
    return;

  StatHistoryView->Advance(newestTime);
}

bool ezQtStatVisWidget::GetStatSpan(const ezString& sStatPath, ezTime startTime, ezTime endTime, double& out_fMin, double& out_fMax)
{
  auto itStat = ezQtMainWidget::s_pWidget->m_Stats.Find(sStatPath);
  if (!itStat.IsValid())
    return false;

  const ezDeque<ezQtMainWidget::StatSample>& samples = itStat.Value().m_History;

  const ezUInt32 uiFirst = ezQtMainWidget::FindFirstSampleAfter(samples, startTime);

  bool bHasData = false;

  // stats are only sent when they change, so the previous value is still valid at the start of the column
  if (uiFirst > 0)
  {
    out_fMin = samples[uiFirst - 1].m_Value;
    out_fMax = out_fMin;
    bHasData = true;
  }

  for (ezUInt32 i = uiFirst; i < samples.GetCount() && samples[i].m_AtGlobalTime < endTime; ++i)
  {
    const double fValue = samples[i].m_Value;
    out_fMin = bHasData ? ezMath::Min(out_fMin, fValue) : fValue;
    out_fMax = bHasData ? ezMath::Max(out_fMax, fValue) : fValue;
    bHasData = true;
  }

  return bHasData;
}

bool ezQtStatVisWidget::GetValueRange(const ezQtTimelineWidget& timeline, ezTime startTime, ezTime endTime, double& out_fMin, double& out_fMax)
{
  bool bHasData = false;

  for (auto it = m_Stats.GetIterator(); it.IsValid(); ++it)
  {
    if (it.Value().m_pListItem->checkState(0) != Qt::Checked)
      continue;

    double fMin = 0.0;
    double fMax = 0.0;
    if (!GetStatSpan(it.Key(), startTime, endTime, fMin, fMax))
      continue;

    out_fMin = bHasData ? ezMath::Min(out_fMin, fMin) : fMin;
    out_fMax = bHasData ? ezMath::Max(out_fMax, fMax) : fMax;
    bHasData = true;
  }

  return bHasData;
}

void ezQtStatVisWidget::Draw(QPainter& ref_painter, const ezQtTimelineWidget& timeline, ezTime startTime, ezTime endTime)
{
  ezHybridArray<const ezString*, 8> selectedStats;
  for (auto it = m_Stats.GetIterator(); it.IsValid(); ++it)
  {
    const QTreeWidgetItem* pItem = it.Value().m_pListItem;
    if (pItem->checkState(0) != Qt::Checked)
      continue;

    if (pItem->isSelected())
      selectedStats.PushBack(&it.Key());
    else
      DrawStat(ref_painter, timeline, startTime, endTime, it.Key(), StatVisWidgetDetail::s_Colors[it.Value().m_uiColor]);
  }

  // Draw selected lines last so they remain visible where lines overlap.
  const QColor selectedColor = ListStats->palette().color(QPalette::Highlight);
  for (const ezString* pStatPath : selectedStats)
    DrawStat(ref_painter, timeline, startTime, endTime, *pStatPath, selectedColor);
}

void ezQtStatVisWidget::DrawStat(QPainter& ref_painter, const ezQtTimelineWidget& timeline, ezTime startTime, ezTime endTime, const ezString& sStatPath, const QColor& color)
{
  auto itStat = ezQtMainWidget::s_pWidget->m_Stats.Find(sStatPath);
  if (!itStat.IsValid())
    return;

  const ezInt32 iThickness = timeline.GetLineThickness();
  const ezInt32 iWidth = timeline.GetPixelWidth();
  const auto& samples = itStat.Value().m_History;
  ezUInt32 uiNext = ezQtMainWidget::FindFirstSampleAfter(samples, startTime);
  ezUInt32 uiPrevious = uiNext > 0 ? uiNext - 1 : ezInvalidIndex;

  auto drawSpan = [&](ezInt32 iX, ezInt32 iSpanWidth, double fMin, double fMax)
  {
    const ezInt32 iTop = static_cast<ezInt32>(timeline.ValueToY(fMax)) - iThickness / 2;
    const ezInt32 iBottom = static_cast<ezInt32>(timeline.ValueToY(fMin)) - iThickness / 2 + iThickness;
    ref_painter.fillRect(QRect(iX, iTop, iSpanWidth, iBottom - iTop), color);
  };

  ezInt32 iX = 0;
  while (iX < iWidth && uiNext < samples.GetCount() && samples[uiNext].m_AtGlobalTime <= endTime)
  {
    // Find the first pixel affected by this sample, including samples exactly on a boundary.
    const ezInt32 iSamplePixel = StatVisWidgetDetail::FindSamplePixel(timeline, samples[uiNext].m_AtGlobalTime, iX, iWidth);
    if (iSamplePixel >= iWidth)
      break;

    if (iSamplePixel > iX && uiPrevious != ezInvalidIndex)
      drawSpan(iX, iSamplePixel - iX, samples[uiPrevious].m_Value, samples[uiPrevious].m_Value);

    iX = iSamplePixel;
    const ezTime pixelStart = timeline.GetTimeAtPixel(iX);
    const ezTime pixelEnd = timeline.GetTimeAtPixel(iX + 1);

    // At a pixel boundary only the last sample at that time is carried into the pixel.
    while (uiNext < samples.GetCount() && samples[uiNext].m_AtGlobalTime <= pixelStart)
      uiPrevious = uiNext++;

    bool bHasData = uiPrevious != ezInvalidIndex;
    double fMin = 0.0;
    double fMax = 0.0;
    if (bHasData)
      fMin = fMax = samples[uiPrevious].m_Value;

    while (uiNext < samples.GetCount() && samples[uiNext].m_AtGlobalTime < pixelEnd)
    {
      uiPrevious = uiNext++;
      const double fValue = samples[uiPrevious].m_Value;
      fMin = bHasData ? ezMath::Min(fMin, fValue) : fValue;
      fMax = bHasData ? ezMath::Max(fMax, fValue) : fValue;
      bHasData = true;
    }

    if (bHasData)
      drawSpan(iX, 1, fMin, fMax);
    ++iX;
  }

  if (iX < iWidth && uiPrevious != ezInvalidIndex)
    drawSpan(iX, iWidth - iX, samples[uiPrevious].m_Value, samples[uiPrevious].m_Value);
}
