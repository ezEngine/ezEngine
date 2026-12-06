#pragma once

#include <Inspector/ui_ConnectDlg.h>
#include <QDialog>

class ezQtConnectDlg : public QDialog, public Ui_ConnectDlg
{
  Q_OBJECT

public:
  ezQtConnectDlg(const QString& sAddress, QWidget* pParent);

  QString GetAddress() const;

private Q_SLOTS:
  void on_ButtonEditor_clicked();
  void on_ButtonEngine_clicked();
};
