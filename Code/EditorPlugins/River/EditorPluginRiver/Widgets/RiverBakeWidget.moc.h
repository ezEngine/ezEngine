#pragma once

#include <GuiFoundation/PropertyGrid/PropertyBaseWidget.moc.h>

class QLabel;
class QPushButton;

/// The result of the last bake, and a button that starts or cancels "Bake River" (the same operation as in the panel
/// "Background Operations").
class ezQtRiverBakeWidget : public ezQtStandardPropertyWidget
{
  Q_OBJECT

public:
  ezQtRiverBakeWidget();

  virtual void SetSelection(const ezArrayPtr<ezPropertySelection>& items) override;

  /// The property is read-only, the button is not.
  virtual void SetReadOnly(bool bReadOnly = true) override {}

protected:
  virtual void OnInit() override {}
  virtual void InternalSetValue(const ezVariant& value) override;

private:
  void OnClicked();
  void UpdateButton();

  QLabel* m_pInfo = nullptr;
  QPushButton* m_pButton = nullptr;
};
