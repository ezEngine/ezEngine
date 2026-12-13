#include <Inspector/InspectorPCH.h>

#include <Foundation/Communication/Telemetry.h>
#include <Foundation/Utilities/ConversionUtils.h>
#include <GuiFoundation/GuiFoundationDLL.h>
#include <Inspector/MainWidget.moc.h>
#include <Inspector/MainWindow.moc.h>
#include <Inspector/Widgets/ConnectDlg.moc.h>
#include <QDir>
#include <QMenu>
#include <QSettings>
#include <QStandardPaths>
#include <algorithm>

ezQtMainWidget* ezQtMainWidget::s_pWidget = nullptr;

ezQtMainWidget::ezQtMainWidget(ads::CDockManager* pDockManager, QWidget* pParent)
  : ezQtInspectorDockWidget(pDockManager, "Main", pParent)
{
  s_pWidget = this;

  InitializeUi(this);

  const auto updateSmoothing = [this](bool bSmoothed)
  {
    if (bSmoothed)
      ResetSmoothing();
    else
      UpdateAllStatValues();
  };
  connect(ButtonAllSmoothed, &QToolButton::toggled, this, updateSmoothing);
  connect(ButtonFavoriteSmoothed, &QToolButton::toggled, this, updateSmoothing);

  setFeature(ads::CDockWidget::DockWidgetClosable, false);

  m_uiMaxStatSamples = 20000; // should be enough for 5 minutes of history at 60 Hz

  setContextMenuPolicy(Qt::NoContextMenu);

  TreeStats->setContextMenuPolicy(Qt::CustomContextMenu);

  ResetStats();

  LoadFavorites();

  QSettings Settings;
  Settings.beginGroup("MainWidget");

  if (Settings.contains("SplitterState"))
    splitter->restoreState(Settings.value("SplitterState").toByteArray());
  else
    splitter->setSizes({450, 120});

  splitter->restoreGeometry(Settings.value("SplitterSize", splitter->saveGeometry()).toByteArray());
  splitter->setStretchFactor(0, 1);
  splitter->setStretchFactor(1, 0);

  Settings.endGroup();
}

ezQtMainWidget::~ezQtMainWidget()
{
  SaveFavorites();
}

void ezQtMainWidget::ProcessTelemetry(void* pUnuseed)
{
  if (!s_pWidget)
    return;

  ezTelemetryMessage Msg;

  while (ezTelemetry::RetrieveMessage('STAT', Msg) == EZ_SUCCESS)
  {
    switch (Msg.GetMessageID())
    {
      case ' DEL':
      {
        ezString sStatName;
        Msg.GetReader() >> sStatName;

        ezMap<ezString, StatData>::Iterator it = s_pWidget->m_Stats.Find(sStatName);

        if (!it.IsValid())
          break;

        delete it.Value().m_pItem;
        delete it.Value().m_pItemFavorite;

        s_pWidget->m_Stats.Remove(it);
      }
      break;

      case ' SET':
      {
        ezString sStatName;
        Msg.GetReader() >> sStatName;

        StatData& sd = s_pWidget->m_Stats[sStatName];

        Msg.GetReader() >> sd.m_Value;

        // ezTime values are stored in milliseconds so that the graphs show a readable scale
        StatSample ss;
        if (sd.m_Value.IsA<ezTime>())
          ss.m_Value = sd.m_Value.Get<ezTime>().GetMilliseconds();
        else if (sd.m_Value.CanConvertTo<double>())
          ss.m_Value = sd.m_Value.ConvertTo<double>();
        Msg.GetReader() >> ss.m_AtGlobalTime;

        ss.m_fSmoothedValue = sd.m_History.IsEmpty()
                                ? ss.m_Value
                                : ezMath::Lerp(sd.m_History.PeekBack().m_fSmoothedValue, ss.m_Value, 0.05);

        sd.m_History.PushBack(ss);

        s_pWidget->m_MaxGlobalTime = ezMath::Max(s_pWidget->m_MaxGlobalTime, ss.m_AtGlobalTime);

        // remove excess samples
        if (sd.m_History.GetCount() > s_pWidget->m_uiMaxStatSamples)
          sd.m_History.PopFront(sd.m_History.GetCount() - s_pWidget->m_uiMaxStatSamples);

        if (sd.m_pItem == nullptr)
        {
          sd.m_pItem = s_pWidget->CreateStat(sStatName.GetData(), false);

          if (s_pWidget->m_Favorites.Find(sStatName).IsValid())
            sd.m_pItem->setCheckState(0, Qt::Checked);
        }

        s_pWidget->UpdateStatValues(sd);
      }
      break;
    }
  }
}

void ezQtMainWidget::on_ButtonConnect_clicked()
{
  QSettings Settings;
  const QString sServer = Settings.value("LastConnection", QLatin1String("localhost:1040")).toString();

  ezQtConnectDlg dialog(sServer, this);
  if (dialog.exec() != QDialog::Accepted)
    return;

  const QString sRes = dialog.GetAddress();
  Settings.setValue("LastConnection", sRes);
  ezQtMainWindow::s_pWidget->SetConnectionTarget(sRes);

  ezTelemetry::ConnectToServer(sRes.toUtf8().data()).IgnoreResult();
}

void ezQtMainWidget::SaveFavorites()
{
  QString sFile = QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation);
  QDir dir;
  dir.mkpath(sFile);

  sFile.append("/Favourites.stats");

  QFile f(sFile);
  if (!f.open(QIODevice::WriteOnly))
    return;

  QDataStream stream(&f);

  const ezUInt32 uiNumFavorites = m_Favorites.GetCount();
  stream << uiNumFavorites;

  for (ezSet<ezString>::Iterator it = m_Favorites.GetIterator(); it.IsValid(); ++it)
  {
    const QString s = it.Key().GetData();
    stream << s;
  }

  f.close();
}

void ezQtMainWidget::LoadFavorites()
{
  QString sFile = QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation);
  QDir dir;
  dir.mkpath(sFile);
  sFile.append("/Favourites.stats");

  QFile f(sFile);
  if (!f.open(QIODevice::ReadOnly))
    return;

  m_Favorites.Clear();

  QDataStream stream(&f);

  ezUInt32 uiNumFavorites = 0;
  stream >> uiNumFavorites;

  for (ezUInt32 i = 0; i < uiNumFavorites; ++i)
  {
    QString s;
    stream >> s;

    ezString ezs = s.toUtf8().data();

    m_Favorites.Insert(ezs);
  }

  f.close();
}

void ezQtMainWidget::ResetStats()
{
  m_Stats.Clear();
  m_MaxGlobalTime = ezTime::MakeZero();
  TreeStats->clear();
  TreeFavorites->clear();
}

void ezQtMainWidget::UpdateStats()
{
  static bool bWasConnected = false;
  const bool bIsConnected = ezTelemetry::IsConnectedToServer();

  if (bIsConnected)
    LabelPing->setText(ezMakeQString("<p>Ping: %1ms</p>").arg((ezUInt32)ezTelemetry::GetPingToServer().GetMilliseconds()));

  if (bWasConnected == bIsConnected)
    return;

  bWasConnected = bIsConnected;

  if (!bIsConnected)
  {
    LabelPing->setText("<p>Ping: N/A</p>");
    LabelStatus->setText(
      "<p><span style=\" font-weight:600;\">Status: </span><span style=\" font-weight:600; color:#ff0000;\">Not Connected</span></p>");
    LabelServer->setText("<p>Server: N/A</p>");
  }
  else
  {
    ezStringBuilder tmp;

    LabelStatus->setText("<p><span style=\" font-weight:600;\">Status: </span><span style=\" font-weight:600; color:#00aa00;\">Connected</span></p>");
    LabelServer->setText(ezMakeQString("<p>Server: %1:%2</p>").arg(ezTelemetry::GetServerIP().GetData(tmp)).arg(ezTelemetry::s_uiPort));
  }
}


void ezQtMainWidget::closeEvent(QCloseEvent* pEvent)
{
  QSettings Settings;

  Settings.beginGroup("MainWidget");

  Settings.setValue("SplitterState", splitter->saveState());
  Settings.setValue("SplitterGeometry", splitter->saveGeometry());

  Settings.endGroup();
}

QTreeWidgetItem* ezQtMainWidget::CreateStat(ezStringView sPath, bool bParent)
{
  ezStringBuilder sCleanPath = sPath;
  if (sCleanPath.EndsWith("/"))
    sCleanPath.Shrink(0, 1);

  ezMap<ezString, StatData>::Iterator it = m_Stats.Find(sCleanPath.GetData());

  if (it.IsValid() && it.Value().m_pItem != nullptr)
    return it.Value().m_pItem;

  QTreeWidgetItem* pParent = nullptr;
  StatData& sd = m_Stats[sCleanPath.GetData()];

  {
    ezStringBuilder sParentPath = sCleanPath.GetData();
    sParentPath.PathParentDirectory(1);

    sd.m_pItem = new QTreeWidgetItem();
    sd.m_pItem->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable | (bParent ? Qt::NoItemFlags : Qt::ItemIsUserCheckable));
    sd.m_pItem->setData(0, Qt::UserRole, QString(sCleanPath.GetData()));

    if (bParent)
      sd.m_pItem->setIcon(0, QIcon(":/Icons/Icons/StatGroup.svg"));
    else
      sd.m_pItem->setIcon(0, QIcon(":/Icons/Icons/Stat.svg"));

    if (!bParent)
      sd.m_pItem->setCheckState(0, Qt::Unchecked);

    if (!sParentPath.IsEmpty())
    {
      pParent = CreateStat(sParentPath.GetData(), true);
      pParent->addChild(sd.m_pItem);
      pParent->setExpanded(false);
    }
    else
    {
      TreeStats->addTopLevelItem(sd.m_pItem);
    }
  }

  {
    ezString sFileName = sCleanPath.GetFileName();
    sd.m_pItem->setData(0, Qt::DisplayRole, sFileName.GetData());

    if (pParent)
      pParent->sortChildren(0, Qt::AscendingOrder);
    else
      TreeStats->sortByColumn(0, Qt::AscendingOrder);

    TreeStats->resizeColumnToContents(0);
  }

  return sd.m_pItem;
}

void ezQtMainWidget::SetFavorite(const ezString& sStat, bool bFavorite)
{
  StatData& sd = m_Stats[sStat];

  if (bFavorite)
  {
    m_Favorites.Insert(sStat);

    if (!sd.m_pItemFavorite)
    {
      sd.m_pItemFavorite = new QTreeWidgetItem();
      TreeFavorites->addTopLevelItem(sd.m_pItemFavorite);
      sd.m_pItemFavorite->setData(0, Qt::DisplayRole, sStat.GetData());
      sd.m_pItemFavorite->setIcon(0, QIcon(":/Icons/Icons/StatFavourite.svg"));
      UpdateStatValues(sd);

      TreeFavorites->resizeColumnToContents(0);
    }
  }
  else
  {
    if (sd.m_pItemFavorite)
    {
      m_Favorites.Remove(sStat);

      delete sd.m_pItemFavorite;
      sd.m_pItemFavorite = nullptr;
    }
  }
}

void ezQtMainWidget::UpdateStatValues(StatData& ref_stat)
{
  if (ref_stat.m_History.IsEmpty())
    return;

  const StatSample& sample = ref_stat.m_History.PeekBack();
  const bool bAllSmoothed = ButtonAllSmoothed->isChecked();
  const bool bFavoriteSmoothed = ButtonFavoriteSmoothed->isChecked();

  if (ref_stat.m_pItem != nullptr)
    ref_stat.m_pItem->setData(1, Qt::DisplayRole, FormatStatValue(ref_stat, sample, bAllSmoothed));
  if (ref_stat.m_pItemFavorite != nullptr)
    ref_stat.m_pItemFavorite->setData(1, Qt::DisplayRole, FormatStatValue(ref_stat, sample, bFavoriteSmoothed));
}

ezUInt32 ezQtMainWidget::FindFirstSampleAfter(const ezDeque<StatSample>& samples, ezTime time)
{
  auto it = std::upper_bound(begin(samples), end(samples), time, [](ezTime t, const StatSample& sample)
    { return t < sample.m_AtGlobalTime; });
  return static_cast<ezUInt32>(it - begin(samples));
}

QString ezQtMainWidget::FormatStatValue(const StatData& stat, const StatSample& sample, bool bSmoothed)
{
  // non-numeric values can't be restored from the history, so they always show the latest value
  ezVariant value = stat.m_Value;

  if (stat.m_Value.IsA<ezTime>())
    value = ezTime::MakeFromMilliseconds(bSmoothed ? sample.m_fSmoothedValue : sample.m_Value);
  else if (stat.m_Value.IsFloatingPoint())
    return QString::number(bSmoothed ? sample.m_fSmoothedValue : sample.m_Value, 'f', 4);
  else if (bSmoothed && stat.m_Value.IsNumber() && !stat.m_Value.IsA<bool>())
    return QString::number(sample.m_fSmoothedValue, 'f', 0);
  else if (stat.m_Value.IsNumber())
    value = ezVariant(sample.m_Value).ConvertTo(stat.m_Value.GetType());

  return ezMakeQString(value.ConvertTo<ezString>().GetData());
}

void ezQtMainWidget::UpdateAllStatValues()
{
  for (auto it = m_Stats.GetIterator(); it.IsValid(); ++it)
    UpdateStatValues(it.Value());
}

void ezQtMainWidget::ResetSmoothing()
{
  for (auto it = m_Stats.GetIterator(); it.IsValid(); ++it)
  {
    if (!it.Value().m_History.IsEmpty())
    {
      StatSample& sample = it.Value().m_History.PeekBack();
      sample.m_fSmoothedValue = sample.m_Value;
    }
  }

  UpdateAllStatValues();
  Q_EMIT SmoothingReset();
}

void ezQtMainWidget::on_TreeStats_itemChanged(QTreeWidgetItem* item, int column)
{
  if (column == 0)
  {
    ezString sPath = item->data(0, Qt::UserRole).toString().toUtf8().data();

    SetFavorite(sPath, (item->checkState(0) == Qt::Checked));
  }
}

void ezQtMainWidget::on_TreeStats_customContextMenuRequested(const QPoint& p)
{
  if (!TreeStats->currentItem())
    return;

  QMenu mSub;
  mSub.setTitle("Show in");
  mSub.setIcon(QIcon(":/Icons/Icons/StatHistory.svg"));

  QMenu m;
  m.addMenu(&mSub);

  for (ezInt32 i = 0; i < 10; ++i)
  {
    ezQtMainWindow::s_pWidget->m_pActionShowStatIn[i]->setText(ezQtMainWindow::s_pWidget->m_pStatHistoryWidgets[i]->LineName->text());
    mSub.addAction(ezQtMainWindow::s_pWidget->m_pActionShowStatIn[i]);
  }

  if (TreeStats->currentItem()->childCount() > 0)
    mSub.setEnabled(false);

  m.exec(TreeStats->viewport()->mapToGlobal(p));
}


void ezQtMainWidget::ShowStatIn(bool)
{
  if (!TreeStats->currentItem())
    return;

  QAction* pAction = (QAction*)sender();

  ezInt32 iHistoryWidget = 0;
  for (iHistoryWidget = 0; iHistoryWidget < 10; ++iHistoryWidget)
  {
    if (ezQtMainWindow::s_pWidget->m_pActionShowStatIn[iHistoryWidget] == pAction)
      goto found;
  }

  return;

found:

  ezString sPath = TreeStats->currentItem()->data(0, Qt::UserRole).toString().toUtf8().data();

  ezQtMainWindow::s_pWidget->m_pStatHistoryWidgets[iHistoryWidget]->AddStat(sPath);
}
