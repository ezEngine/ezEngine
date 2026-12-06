#include <GuiFoundation/GuiFoundationPCH.h>

#include <Foundation/Basics.h>
#include <Foundation/Math/ColorScheme.h>
#include <QPalette>
#include <QWidget>

QPalette ezQtUtils::CreateEditorPalette()
{
  QPalette palette;

  const ezColorGammaUB highlightColor = ezColorScheme::DarkUI(ezColorScheme::Yellow);
  const ezColorGammaUB highlightColorDisabled = ezColorScheme::DarkUI(ezColorScheme::Yellow) * 0.5f;
  const ezColorGammaUB linkVisitedColor = ezColorScheme::LightUI(ezColorScheme::Yellow);

  palette.setBrush(QPalette::NoRole, QBrush(QColor(0, 0, 0), Qt::NoBrush));
  palette.setColor(QPalette::WindowText, QColor(255, 255, 255));          // labels, tabs, property grid
  palette.setColor(QPalette::Button, QColor(51, 51, 51));                 // buttons, toolbuttons, dashboard background
  palette.setColor(QPalette::Light, QColor(81, 58, 47));                  // lines between tabs, inactive tab gradient
  palette.setColor(QPalette::Dark, QColor(0, 0, 0));                      // line below active window highlight
  palette.setColor(QPalette::Mid, QColor(90, 90, 90));                    // color of the box around component properties (collapsible group box)
  palette.setColor(QPalette::Text, QColor(204, 204, 204));                // scene graph, values in spin boxes, checkmarks
  palette.setColor(QPalette::ButtonText, QColor(204, 204, 204));          // menus, comboboxes, headers
  palette.setColor(QPalette::Base, QColor(24, 24, 24));                   // background inside complex windows (scenegraph)
  palette.setColor(QPalette::Window, QColor(42, 42, 42));                 // window borders, toolbars
  palette.setColor(QPalette::Shadow, QColor(70, 70, 70));                 // background color for arrays in property grids
  palette.setColor(QPalette::Highlight, ezToQtColor(highlightColor));     // selected items
  palette.setColor(QPalette::HighlightedText, QColor(255, 255, 255));     // text of selected items
  palette.setColor(QPalette::Link, QColor(104, 205, 254));                // manipulator links in property grid
  palette.setColor(QPalette::LinkVisited, ezToQtColor(linkVisitedColor)); // manipulator links in property grid when active
  palette.setColor(QPalette::AlternateBase, QColor(49, 49, 49));          // second base color, mainly used for alternate row colors
  palette.setColor(QPalette::PlaceholderText, QColor(142, 142, 142));     // text in search fields
  palette.setColor(QPalette::Midlight, QColor(58, 58, 58));               // unused ?
  palette.setColor(QPalette::BrightText, QColor(221, 221, 221));          // unused ?
  palette.setColor(QPalette::ToolTipBase, QColor(52, 52, 52));            // unused / not working ?
  palette.setColor(QPalette::ToolTipText, QColor(221, 221, 221));         // unused / not working ?

  palette.setColor(QPalette::Disabled, QPalette::Window, QColor(25, 25, 25));
  palette.setColor(QPalette::Disabled, QPalette::WindowText, QColor(128, 128, 128));
  palette.setColor(QPalette::Disabled, QPalette::Button, QColor(35, 35, 35));
  palette.setColor(QPalette::Disabled, QPalette::Text, QColor(105, 105, 105));
  palette.setColor(QPalette::Disabled, QPalette::ButtonText, QColor(128, 128, 128));
  palette.setColor(QPalette::Disabled, QPalette::Highlight, ezToQtColor(highlightColorDisabled));

  return palette;
}

ezQtScopedUpdatesDisabled::ezQtScopedUpdatesDisabled(
  QWidget* pWidget1, QWidget* pWidget2, QWidget* pWidget3, QWidget* pWidget4, QWidget* pWidget5, QWidget* pWidget6)
{
  QWidget* pWidgets[] = {pWidget1, pWidget2, pWidget3, pWidget4, pWidget5, pWidget6};

  for (int i = 0; i < EZ_ARRAY_SIZE(pWidgets); ++i)
  {
    if (pWidgets[i] != nullptr && pWidgets[i]->updatesEnabled())
    {
      m_pWidgets[i] = pWidgets[i];
      m_pWidgets[i]->setUpdatesEnabled(false);
    }
    else
    {
      m_pWidgets[i] = nullptr;
    }
  }
}

ezQtScopedUpdatesDisabled::~ezQtScopedUpdatesDisabled()
{
  for (int i = EZ_ARRAY_SIZE(m_pWidgets) - 1; i >= 0; --i)
  {
    if (m_pWidgets[i] != nullptr)
    {
      m_pWidgets[i]->setUpdatesEnabled(true);
    }
  }
}

ezQtScopedBlockSignals::ezQtScopedBlockSignals(
  QObject* pObject1, QObject* pObject2, QObject* pObject3, QObject* pObject4, QObject* pObject5, QObject* pObject6)
{
  QObject* pObjects[] = {pObject1, pObject2, pObject3, pObject4, pObject5, pObject6};

  for (int i = 0; i < EZ_ARRAY_SIZE(pObjects); ++i)
  {
    if (pObjects[i] != nullptr && !pObjects[i]->signalsBlocked())
    {
      m_pObjects[i] = pObjects[i];
      m_pObjects[i]->blockSignals(true);
    }
    else
    {
      m_pObjects[i] = nullptr;
    }
  }
}

ezQtScopedBlockSignals::~ezQtScopedBlockSignals()
{
  for (int i = EZ_ARRAY_SIZE(m_pObjects) - 1; i >= 0; --i)
  {
    if (m_pObjects[i] != nullptr)
    {
      m_pObjects[i]->blockSignals(false);
    }
  }
}
