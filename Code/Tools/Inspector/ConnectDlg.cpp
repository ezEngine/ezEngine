#include <Inspector/InspectorPCH.h>

#include <Inspector/ConnectDlg.moc.h>
#include <QStyle>

ezQtConnectDlg::ezQtConnectDlg(const QString& sAddress, QWidget* pParent)
  : QDialog(pParent)
{
  setupUi(this);

  ButtonOk->setIcon(style()->standardIcon(QStyle::SP_DialogOkButton));
  ButtonCancel->setIcon(style()->standardIcon(QStyle::SP_DialogCancelButton));
  const int iButtonWidth = ezMath::Max(ezMath::Max(ButtonEditor->sizeHint().width(), ButtonEngine->sizeHint().width()),
    ezMath::Max(ButtonOk->sizeHint().width(), ButtonCancel->sizeHint().width()));
  GridLayout->setColumnMinimumWidth(0, iButtonWidth);
  GridLayout->setColumnMinimumWidth(1, iButtonWidth);

  Address->setText(sAddress);
  Address->setFocus();
  Address->selectAll();
}

QString ezQtConnectDlg::GetAddress() const
{
  return Address->text();
}

void ezQtConnectDlg::on_ButtonEditor_clicked()
{
  Address->setText("localhost:1050");
  Address->setFocus();
}

void ezQtConnectDlg::on_ButtonEngine_clicked()
{
  Address->setText("localhost:1040");
  Address->setFocus();
}
