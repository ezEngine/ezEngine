#include <EditorPluginRiver/EditorPluginRiverPCH.h>

#include <EditorEngineProcessFramework/LongOps/LongOpControllerManager.h>
#include <EditorPluginRiver/Widgets/RiverBakeWidget.moc.h>

#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QTimer>

namespace
{
  /// The bake of this component, nullptr if there is none. The mutex of the manager must be locked.
  const ezLongOpControllerManager::ProxyOpInfo* FindBake(const ezUuid& componentGuid)
  {
    for (const auto& pOp : ezLongOpControllerManager::GetSingleton()->GetOperations())
    {
      if (pOp->m_ComponentGuid == componentGuid)
        return pOp.Borrow();
    }
    return nullptr;
  }
} // namespace

ezQtRiverBakeWidget::ezQtRiverBakeWidget()
{
  QHBoxLayout* pLayout = new QHBoxLayout(this);
  pLayout->setContentsMargins(0, 0, 0, 0);

  m_pInfo = new QLabel(this);
  m_pInfo->setWordWrap(true);
  m_pInfo->setTextInteractionFlags(Qt::TextSelectableByMouse);
  m_pInfo->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
  pLayout->addWidget(m_pInfo, 1);

  m_pButton = new QPushButton("Bake River", this);
  m_pButton->setObjectName("ezBakeRiver");
  m_pButton->setToolTip("Computes the flow of the river over the static geometry of the open scene");
  m_pButton->setEnabled(false);
  pLayout->addWidget(m_pButton);
  connect(m_pButton, &QPushButton::clicked, this, [this]()
    { OnClicked(); });

  // the events of the manager may come from other threads and it may also be started elsewhere, looking is simpler
  QTimer* pTimer = new QTimer(this);
  connect(pTimer, &QTimer::timeout, this, [this]()
    { UpdateButton(); });
  pTimer->start(250);
}

void ezQtRiverBakeWidget::SetSelection(const ezArrayPtr<ezPropertySelection>& items)
{
  ezQtStandardPropertyWidget::SetSelection(items);
  UpdateButton();
}

void ezQtRiverBakeWidget::InternalSetValue(const ezVariant& value)
{
  const ezString sInfo = value.IsValid() ? value.ConvertTo<ezString>() : ezString();
  m_pInfo->setText(sInfo.IsEmpty() ? QString("Not baked yet") : ezMakeQString(sInfo));
}

void ezQtRiverBakeWidget::OnClicked()
{
  if (m_Items.GetCount() != 1)
    return;

  auto* pManager = ezLongOpControllerManager::GetSingleton();
  EZ_LOCK(pManager->m_Mutex);

  if (const auto* pBake = FindBake(m_Items[0].m_pObject->GetGuid()))
  {
    if (pBake->m_bIsRunning)
      pManager->CancelOperation(pBake->m_OperationGuid);
    else
      pManager->StartOperation(pBake->m_OperationGuid);
  }

  UpdateButton();
}

void ezQtRiverBakeWidget::UpdateButton()
{
  if (IsUndead())
    return;

  auto* pManager = ezLongOpControllerManager::GetSingleton();
  EZ_LOCK(pManager->m_Mutex);

  const auto* pBake = m_Items.GetCount() == 1 ? FindBake(m_Items[0].m_pObject->GetGuid()) : nullptr;

  m_pButton->setEnabled(pBake != nullptr);
  if (pBake != nullptr && pBake->m_bIsRunning)
    m_pButton->setText(QString("Cancel (%1 %)").arg((int)(pBake->m_fCompletion * 100.0f)));
  else
    m_pButton->setText("Bake River");
}
