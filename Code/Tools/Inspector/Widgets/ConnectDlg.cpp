#include <Inspector/InspectorPCH.h>

#include <Inspector/Widgets/ConnectDlg.moc.h>
#include <QStyle>

ezQtConnectDlg::ezQtConnectDlg(const QString& sAddress, QWidget* pParent)
  : QDialog(pParent)
{
  setupUi(this);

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
