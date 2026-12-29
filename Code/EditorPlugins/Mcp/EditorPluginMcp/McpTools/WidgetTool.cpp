#include <EditorPluginMcp/EditorPluginMcpPCH.h>

#include <EditorPluginMcp/McpDocument.h>
#include <EditorPluginMcp/McpTools/WidgetTool.h>
#include <Mcp/McpJson.h>
#include <Mcp/McpJsonWriter.h>

#include <Foundation/IO/OSFile.h>
#include <Foundation/System/Process.h>
#include <Foundation/Utilities/ConversionUtils.h>
#include <GuiFoundation/ContainerWindow/ContainerWindow.moc.h>
#include <GuiFoundation/DockPanels/ApplicationPanel.moc.h>
#include <GuiFoundation/DocumentWindow/DocumentWindow.moc.h>
#include <GuiFoundation/PropertyGrid/PropertyBaseWidget.moc.h>
#include <GuiFoundation/PropertyGrid/PropertyGridWidget.moc.h>
#include <GuiFoundation/Widgets/GroupBoxBase.moc.h>
#include <ToolsFoundation/Object/DocumentObjectManager.h>
#include <ToolsFoundation/Selection/SelectionManager.h>

#include <QApplication>
#include <QDialog>
#include <QMenu>
#include <QPixmap>
#include <QPointer>
#include <QProgressDialog>
#include <QPushButton>
#include <QTimer>
#include <QToolButton>
#include <ads/DockWidget.h>

// clang-format off
EZ_BEGIN_DYNAMIC_REFLECTED_TYPE(ezMcpWidgetTool, 1, ezRTTIDefaultAllocator<ezMcpWidgetTool>)
EZ_END_DYNAMIC_REFLECTED_TYPE;
// clang-format on

namespace
{
  /// Time for the editor to lay out and fill what was just selected or brought to front.
  constexpr double c_fWidgetToolSettleSeconds = 0.2;
  /// How long property_button_click waits for a button to appear and become enabled.
  constexpr double c_fWidgetToolButtonWaitSeconds = 2.0;

  ezString WidgetToolString(const QString& s)
  {
    return ezString(s.toUtf8().constData());
  }

  bool WidgetToolContains(const QString& sText, ezStringView sPart)
  {
    return sText.contains(QString::fromUtf8(sPart.GetStartPointer(), static_cast<int>(sPart.GetElementCount())), Qt::CaseInsensitive);
  }

  /// Visible top level windows and dialogs, the main window first.
  void WidgetToolCollectWindows(ezDynamicArray<QWidget*>& out_windows)
  {
    QWidget* pMain = ezQtContainerWindow::GetContainerWindow();
    if (pMain != nullptr)
      out_windows.PushBack(pMain);

    for (QWidget* pWidget : QApplication::topLevelWidgets())
    {
      if (pWidget != pMain && pWidget->isVisible() && (!pWidget->windowTitle().isEmpty() || qobject_cast<QDialog*>(pWidget) != nullptr))
        out_windows.PushBack(pWidget);
    }
  }

  void WidgetToolCollectPanels(QWidget* pRoot, ezDynamicArray<ads::CDockWidget*>& ref_panels)
  {
    for (ads::CDockWidget* pDock : pRoot->findChildren<ads::CDockWidget*>())
    {
      // the tabs that hold a whole document window are not panels
      if (qobject_cast<ezQtDocumentWindow*>(pDock->widget()) == nullptr && !ref_panels.Contains(pDock))
        ref_panels.PushBack(pDock);
    }
  }

  void WidgetToolCollectAllPanels(ezDynamicArray<ads::CDockWidget*>& out_panels)
  {
    for (QWidget* pWidget : QApplication::topLevelWidgets())
    {
      WidgetToolCollectPanels(pWidget, out_panels);
    }
  }

  ezQtDocumentWindow* WidgetToolOwningDocumentWindow(QWidget* pWidget)
  {
    for (QWidget* p = pWidget; p != nullptr; p = p->parentWidget())
    {
      if (ezQtDocumentWindow* pWindow = qobject_cast<ezQtDocumentWindow*>(p))
        return pWindow;
    }
    return nullptr;
  }

  ezQtDocumentWindow* WidgetToolFindDocumentWindow(const ezDocument* pDocument)
  {
    ezQtDocumentWindow* pWindow = ezQtDocumentWindow::FindWindowByDocument(pDocument);

    // layers of a scene are shown in the window of the scene
    if (pWindow == nullptr)
      pWindow = ezQtDocumentWindow::FindWindowByDocument(pDocument->GetMainDocument());

    return pWindow;
  }

  void WidgetToolWriteWidget(ezMcpJsonWriter& ref_writer, ezStringView sTitle, const QWidget* pWidget)
  {
    ref_writer.AddVariableString("title", sTitle);
    ref_writer.AddVariableBool("visible", pWidget->isVisible());
    ref_writer.AddVariableInt32("width", pWidget->width());
    ref_writer.AddVariableInt32("height", pWidget->height());
  }

  void WidgetToolWriteList(ezMcpJsonWriter& ref_writer)
  {
    ezDynamicArray<QWidget*> windows;
    WidgetToolCollectWindows(windows);

    ref_writer.BeginArray("windows");
    for (QWidget* pWindow : windows)
    {
      ref_writer.BeginObject();
      WidgetToolWriteWidget(ref_writer, WidgetToolString(pWindow->windowTitle()), pWindow);
      ref_writer.AddVariableString("class", pWindow->metaObject()->className());
      ref_writer.EndObject();
    }
    ref_writer.EndArray();

    ref_writer.BeginArray("documentWindows");
    for (ezQtDocumentWindow* pWindow : ezQtDocumentWindow::GetAllDocumentWindows())
    {
      ref_writer.BeginObject();
      WidgetToolWriteWidget(ref_writer, pWindow->GetDisplayName(), pWindow);
      if (pWindow->GetDocument() != nullptr)
        ref_writer.AddVariableString("document", pWindow->GetDocument()->GetDocumentPath());
      ref_writer.EndObject();
    }
    ref_writer.EndArray();

    ezDynamicArray<ads::CDockWidget*> panels;
    WidgetToolCollectAllPanels(panels);

    ref_writer.BeginArray("panels");
    for (ads::CDockWidget* pPanel : panels)
    {
      ref_writer.BeginObject();
      WidgetToolWriteWidget(ref_writer, WidgetToolString(pPanel->windowTitle()), pPanel);
      ref_writer.AddVariableString("objectName", WidgetToolString(pPanel->objectName()));
      ref_writer.AddVariableBool("closed", pPanel->isClosed());

      ezQtDocumentWindow* pWindow = WidgetToolOwningDocumentWindow(pPanel);
      if (pWindow != nullptr && pWindow->GetDocument() != nullptr)
        ref_writer.AddVariableString("document", pWindow->GetDocument()->GetDocumentPath());
      ref_writer.EndObject();
    }
    ref_writer.EndArray();
  }

  ads::CDockWidget* WidgetToolFindPanel(const ezDynamicArray<ads::CDockWidget*>& panels, ezStringView sPanel, ezStringBuilder& out_sError)
  {
    ezDynamicArray<ads::CDockWidget*> matches;
    for (ads::CDockWidget* pPanel : panels)
    {
      if (WidgetToolContains(pPanel->windowTitle(), sPanel) || WidgetToolContains(pPanel->objectName(), sPanel))
        matches.PushBack(pPanel);
    }

    // narrow down an ambiguous name, first to exact titles and then to what can be seen
    auto Narrow = [&](auto predicate)
    {
      ezDynamicArray<ads::CDockWidget*> narrowed;
      for (ads::CDockWidget* pPanel : matches)
      {
        if (predicate(pPanel))
          narrowed.PushBack(pPanel);
      }
      if (!narrowed.IsEmpty())
        matches = narrowed;
    };

    const QString sExact = ezMakeQString(sPanel);
    Narrow([&](ads::CDockWidget* p)
      { return p->windowTitle().compare(sExact, Qt::CaseInsensitive) == 0; });
    Narrow([](ads::CDockWidget* p)
      { return !p->isClosed(); });
    Narrow([](ads::CDockWidget* p)
      { return p->isVisible(); });

    if (matches.GetCount() == 1)
      return matches[0];

    if (matches.IsEmpty())
    {
      out_sError.SetFormat("No panel matches '{}'. Call with 'list' true to see the panels.", sPanel);
      return nullptr;
    }

    out_sError.SetFormat("Several panels match '{}', pass a longer name or 'document':", sPanel);
    for (ads::CDockWidget* pPanel : matches)
    {
      ezQtDocumentWindow* pWindow = WidgetToolOwningDocumentWindow(pPanel);
      out_sError.AppendFormat("\n'{}' ({})", WidgetToolString(pPanel->windowTitle()),
        pWindow != nullptr && pWindow->GetDocument() != nullptr ? pWindow->GetDocument()->GetDocumentPath() : ezStringView("application panel"));
    }
    return nullptr;
  }

  struct WidgetToolButton
  {
    QPointer<QAbstractButton> m_pButton;
    ezString m_sText;
    ezString m_sObjectName;
    ezString m_sProperty;
    ezString m_sGroup;
    const ezDocumentObject* m_pObject = nullptr;
    bool m_bCollapsed = false;
  };

  QMenu* WidgetToolMenuOf(QAbstractButton* pButton)
  {
    if (QPushButton* pPush = qobject_cast<QPushButton*>(pButton))
      return pPush->menu();

    if (QToolButton* pTool = qobject_cast<QToolButton*>(pButton))
    {
      if (pTool->menu() != nullptr)
        return pTool->menu();

      if (pTool->defaultAction() != nullptr)
        return pTool->defaultAction()->menu();
    }

    return nullptr;
  }

  bool WidgetToolIsBelow(const ezDocumentObject* pObject, const ezDocumentObject* pAncestor)
  {
    for (; pObject != nullptr; pObject = pObject->GetParent())
    {
      if (pObject == pAncestor)
        return true;
    }
    return false;
  }

  /// Collects the buttons of all property grids in the window that show this document, optionally only those of one component.
  void WidgetToolCollectButtons(QWidget* pWindow, const ezDocument* pDocument, const ezDocumentObject* pOnlyBelow, ezDynamicArray<WidgetToolButton>& out_buttons)
  {
    for (ezQtPropertyGridWidget* pGrid : pWindow->findChildren<ezQtPropertyGridWidget*>())
    {
      if (pGrid->GetDocument() != pDocument)
        continue;

      for (QAbstractButton* pButton : pGrid->findChildren<QAbstractButton*>())
      {
        if (qobject_cast<QPushButton*>(pButton) == nullptr && qobject_cast<QToolButton*>(pButton) == nullptr)
          continue;

        WidgetToolButton info;
        info.m_pButton = pButton;
        info.m_sText = WidgetToolString(pButton->text().remove('&'));
        info.m_sObjectName = WidgetToolString(pButton->objectName());

        // nothing to address it by
        if (info.m_sText.IsEmpty() && info.m_sObjectName.IsEmpty())
          continue;

        bool bHidden = false;
        bool bBelow = pOnlyBelow == nullptr;
        ezStringBuilder sGroup;

        for (QWidget* p = pButton; p != nullptr && p != pGrid; p = p->parentWidget())
        {
          ezQtGroupBoxBase* pParentBox = qobject_cast<ezQtGroupBoxBase*>(p->parentWidget());

          if (pParentBox != nullptr && pParentBox->GetContent() == p && pParentBox->GetCollapseState())
          {
            // collapsed content is hidden, but its buttons work
            info.m_bCollapsed = true;
          }
          else if (p->testAttribute(Qt::WA_WState_Hidden) && p->testAttribute(Qt::WA_WState_ExplicitShowHide))
          {
            // hidden on purpose, e.g. an invisible property or a type widget that is about to be deleted
            bHidden = true;
            break;
          }

          if (ezQtGroupBoxBase* pBox = qobject_cast<ezQtGroupBoxBase*>(p))
          {
            const ezString sTitle = WidgetToolString(pBox->GetTitle());
            if (!sTitle.IsEmpty())
              sGroup.Prepend(sTitle, sGroup.IsEmpty() ? "" : " / ");
          }

          if (ezQtPropertyWidget* pPropWidget = qobject_cast<ezQtPropertyWidget*>(p))
          {
            if (info.m_sProperty.IsEmpty() && pPropWidget->GetProperty() != nullptr)
              info.m_sProperty = pPropWidget->GetProperty()->GetPropertyName();

            for (const ezPropertySelection& selection : pPropWidget->GetSelection())
            {
              if (info.m_pObject == nullptr)
                info.m_pObject = selection.m_pObject;

              bBelow = bBelow || WidgetToolIsBelow(selection.m_pObject, pOnlyBelow);
            }
          }
        }

        if (bHidden || !bBelow)
          continue;

        info.m_sGroup = sGroup;
        out_buttons.PushBack(info);
      }
    }
  }

  void WidgetToolWriteButton(ezMcpJsonWriter& ref_writer, const WidgetToolButton& button)
  {
    ref_writer.BeginObject();
    ref_writer.AddVariableString("text", button.m_sText);
    ref_writer.AddVariableString("objectName", button.m_sObjectName);

    if (!button.m_pButton->toolTip().isEmpty())
      ref_writer.AddVariableString("tooltip", WidgetToolString(button.m_pButton->toolTip()));

    ref_writer.AddVariableBool("enabled", button.m_pButton->isEnabled());

    if (!button.m_sProperty.IsEmpty())
      ref_writer.AddVariableString("property", button.m_sProperty);
    if (!button.m_sGroup.IsEmpty())
      ref_writer.AddVariableString("group", button.m_sGroup);
    if (button.m_bCollapsed)
      ref_writer.AddVariableBool("inCollapsedGroup", true);

    if (button.m_pObject != nullptr)
    {
      ezStringBuilder sGuid;
      ezConversionUtils::ToString(button.m_pObject->GetGuid(), sGuid);
      ref_writer.AddVariableString("object", sGuid);
      if (button.m_pObject->GetType() != nullptr)
        ref_writer.AddVariableString("objectType", button.m_pObject->GetType()->GetTypeName());
    }

    if (WidgetToolMenuOf(button.m_pButton) != nullptr)
      ref_writer.AddVariableBool("opensMenu", true);

    ref_writer.EndObject();
  }

  void WidgetToolDescribeButtons(const ezDynamicArray<WidgetToolButton>& buttons, const ezDynamicArray<ezUInt32>& indices, ezStringBuilder& ref_sText)
  {
    for (ezUInt32 i = 0; i < indices.GetCount(); ++i)
    {
      const WidgetToolButton& b = buttons[indices[i]];
      ref_sText.AppendFormat("\n{}: text '{}', objectName '{}', property '{}', group '{}', {}", i, b.m_sText, b.m_sObjectName, b.m_sProperty,
        b.m_sGroup, b.m_pButton->isEnabled() ? "enabled" : "disabled");
    }
  }

  /// Clicks the button, and closes every dialog or popup the click opens: their nested event loop would block the editor.
  void WidgetToolClick(QAbstractButton* pButton, ezDynamicArray<ezString>& out_closed)
  {
    QWidget* pModalBefore = QApplication::activeModalWidget();
    QWidget* pPopupBefore = QApplication::activePopupWidget();

    // native file dialogs cannot be closed from code, Qt's own ones can
    const bool bNativeBefore = QApplication::testAttribute(Qt::AA_DontUseNativeDialogs);
    QApplication::setAttribute(Qt::AA_DontUseNativeDialogs, true);

    QTimer guard;
    QObject::connect(&guard, &QTimer::timeout, [&]()
      {
        QWidget* pPopup = QApplication::activePopupWidget();
        if (pPopup != nullptr && pPopup != pPopupBefore)
        {
          out_closed.PushBack(ezString(pPopup->metaObject()->className()));
          pPopup->close();
        }

        QDialog* pDialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
        // progress bars belong to the work the button started, closing one would cancel it
        if (pDialog != nullptr && pDialog != pModalBefore && qobject_cast<QProgressDialog*>(pDialog) == nullptr)
        {
          ezStringBuilder s;
          s.SetFormat("{} '{}'", pDialog->metaObject()->className(), WidgetToolString(pDialog->windowTitle()));
          out_closed.PushBack(s);
          pDialog->reject();
        } });
    guard.start(10);

    pButton->click();

    guard.stop();
    QApplication::setAttribute(Qt::AA_DontUseNativeDialogs, bNativeBefore);
  }
} // namespace

void ezMcpWidgetTool::GetSupportedTools(ezDynamicArray<ezMcpToolDesc>& out_tools) const
{
  {
    ezMcpToolDesc& desc = out_tools.ExpandAndGetRef();
    desc.m_sName = "editor_screenshot";
    desc.m_sDescription =
      "Renders the editor's own user interface into a PNG file and returns its absolute path and size, to check what panels, "
      "property grid, dialogs or graphs look like. Works while the editor is in the background. By default the main window is "
      "captured; narrow it down with 'document' (that document's window, which gets focused), 'panel' (one panel, brought to "
      "front if it is a background tab) or 'window' (another top level window or dialog). 'list' only reports what there is. "
      "3D viewports are drawn by the engine process, so they can be black here: use 'app_screenshot' of the engine process to "
      "see those.";
    desc.m_sInputSchema = R"({"type":"object","properties":{)"
                          R"("path":{"type":"string","description":"Absolute path of the file to write. Defaults to a new file in the temp folder."},)"
                          R"("maxWidth":{"type":"number","description":"Wider images are scaled down to this width. Defaults to 1600, 0 keeps the full size."},)"
                          R"("document":{"type":"string","description":"Guid or path of an open document that has a window."},)"
                          R"("panel":{"type":"string","description":"Part of a panel's title or object name, e.g. 'Properties'."},)"
                          R"("window":{"type":"string","description":"Part of the title of a top level window or dialog."},)"
                          R"("list":{"type":"boolean","description":"Only list windows, document windows and panels with title, visibility and size."})"
                          R"(}})";
  }

  {
    ezMcpToolDesc& desc = out_tools.ExpandAndGetRef();
    desc.m_sName = "property_button_click";
    desc.m_sDescription =
      "Presses a button in the property grid of a document window, for functionality that is not available as an action "
      "('action_execute') or property, e.g. the 'bake' or 'generate' button of a component. Without 'button' it only lists the "
      "buttons there are, with text, objectName, tooltip, whether enabled, and the property, group and object they belong to. "
      "With 'object' that object is selected first; for a component its game object is selected and only the component's buttons "
      "are considered. Waits up to two seconds for the button to appear and become enabled. Buttons that open a menu are refused. "
      "A dialog opened by the button is closed again right away and reported. What the button did has to be checked separately, "
      "e.g. with 'log_read' or 'object_properties'. The document needs a window.";
    desc.m_sInputSchema = R"({"type":"object","properties":{)"
                          R"("document":{"type":"string","description":"Guid or path of an open document."},)"
                          R"("object":{"type":"string","description":"Guid of the object whose buttons are meant. Omit to use the current selection."},)"
                          R"("button":{"type":"string","description":"Text or objectName of the button, case insensitive. Omit to list the buttons."},)"
                          R"("occurrence":{"type":"number","description":"Which one to press if several match, starting at 0."})"
                          R"(},"required":["document"]})";
  }
}

void ezMcpWidgetTool::Execute(ezStringView sToolName, const ezVariantDictionary& arguments, ezMcpToolResult& out_result)
{
  // the click itself may run a nested event loop, which can pump the server again
  if (m_bClicking)
  {
    out_result.m_bNotFinished = true;
    return;
  }

  bool bFirst = false;
  if (BeginRequest(sToolName, arguments, bFirst, out_result).Failed())
    return;

  if (sToolName == "editor_screenshot")
    ExecuteScreenshot(arguments, bFirst, out_result);
  else if (sToolName == "property_button_click")
    ExecuteButtonClick(arguments, bFirst, out_result);

  if (!out_result.m_bNotFinished)
    m_Pending = {};
}

ezResult ezMcpWidgetTool::BeginRequest(ezStringView sToolName, const ezVariantDictionary& arguments, bool& out_bFirst, ezMcpToolResult& out_result)
{
  const ezTime now = ezTime::Now();

  // a waiting call is re-run all the time, one that was not for a while has lost its client
  if (m_Pending.m_bActive && now - m_Pending.m_LastAttempt < ezTime::MakeFromSeconds(1))
  {
    if (m_Pending.m_sTool != sToolName || m_Pending.m_Arguments != arguments)
    {
      out_result.SetError("Another editor_screenshot or property_button_click call is still waiting. Try again when it has finished.");
      return EZ_FAILURE;
    }

    out_bFirst = false;
  }
  else
  {
    m_Pending.m_bActive = false;
    m_Pending.m_sTool = sToolName;
    m_Pending.m_Arguments = arguments;
    m_Pending.m_Start = now;
    out_bFirst = true;
  }

  m_Pending.m_LastAttempt = now;
  return EZ_SUCCESS;
}

void ezMcpWidgetTool::Wait(ezMcpToolResult& out_result)
{
  m_Pending.m_bActive = true;
  out_result.m_bNotFinished = true;
}

void ezMcpWidgetTool::ExecuteScreenshot(const ezVariantDictionary& arguments, bool bFirst, ezMcpToolResult& out_result)
{
  if (ezMcpJson::GetBool(arguments, "list", false))
  {
    ezMcpJsonWriter writer;
    writer.BeginObject();
    WidgetToolWriteList(writer);
    writer.EndObject();
    out_result.m_sText = writer.GetResult();
    return;
  }

  const ezStringView sDocument = ezMcpJson::GetString(arguments, "document");
  const ezStringView sPanel = ezMcpJson::GetString(arguments, "panel");
  const ezStringView sWindow = ezMcpJson::GetString(arguments, "window");
  const ezInt64 iMaxWidth = ezMcpJson::GetInt(arguments, "maxWidth", 1600);

  for (const char* szKey : {"path", "document", "panel", "window"})
  {
    if (arguments.Contains(szKey) && ezMcpJson::GetString(arguments, szKey).IsEmpty())
    {
      ezStringBuilder s;
      s.SetFormat("'{}' has to be a non-empty string, or be omitted.", szKey);
      out_result.SetError(s);
      return;
    }
  }

  if (!sDocument.IsEmpty() && !sWindow.IsEmpty())
  {
    out_result.SetError("Pass either 'document' or 'window', not both.");
    return;
  }

  if (iMaxWidth < 0)
  {
    out_result.SetError("'maxWidth' must not be negative.");
    return;
  }

  ezStringBuilder sPath = ezMcpJson::GetString(arguments, "path");
  if (sPath.IsEmpty())
  {
    sPath = ezOSFile::GetTempDataFolder("Screenshots");
    sPath.AppendFormat("/editor_{}_{}_{}.png", ezProcess::GetCurrentProcessID(), static_cast<ezUInt64>(ezTime::Now().GetMilliseconds()),
      m_uiScreenshotCounter++);
  }
  sPath.MakeCleanPath();

  if (!ezPathUtils::IsAbsolutePath(sPath))
  {
    ezStringBuilder s;
    s.SetFormat("'{}' is not an absolute path.", sPath);
    out_result.SetError(s);
    return;
  }

  QWidget* pTarget = ezQtContainerWindow::GetContainerWindow();
  ezQtDocumentWindow* pDocWindow = nullptr;

  if (!sDocument.IsEmpty())
  {
    ezDocument* pDocument = ezMcpDocument::Find(sDocument);
    if (pDocument == nullptr)
    {
      ezMcpDocument::SetNotOpenError(out_result, sDocument);
      return;
    }

    pDocWindow = WidgetToolFindDocumentWindow(pDocument);
    if (pDocWindow == nullptr)
    {
      out_result.SetError("This document has no window. Open it with 'document_open' with 'focus' true.");
      return;
    }

    pTarget = pDocWindow;
  }
  else if (!sWindow.IsEmpty())
  {
    ezDynamicArray<QWidget*> windows;
    WidgetToolCollectWindows(windows);

    pTarget = nullptr;
    for (QWidget* pWindow : windows)
    {
      if (WidgetToolContains(pWindow->windowTitle(), sWindow))
      {
        pTarget = pWindow;
        break;
      }
    }

    if (pTarget == nullptr)
    {
      ezStringBuilder s;
      s.SetFormat("No window title contains '{}'. Call with 'list' true to see the windows.", sWindow);
      out_result.SetError(s);
      return;
    }
  }

  if (bFirst && pDocWindow != nullptr)
    pDocWindow->EnsureVisible();

  if (!sPanel.IsEmpty())
  {
    ezDynamicArray<ads::CDockWidget*> panels;
    if (sDocument.IsEmpty() && sWindow.IsEmpty())
      WidgetToolCollectAllPanels(panels);
    else
      WidgetToolCollectPanels(pTarget, panels);

    ezStringBuilder sError;
    ads::CDockWidget* pPanel = WidgetToolFindPanel(panels, sPanel, sError);
    if (pPanel == nullptr)
    {
      out_result.SetError(sError);
      return;
    }

    if (pPanel->isClosed())
    {
      out_result.SetError("That panel is closed. It can be opened through the view menu of its window ('action_execute').");
      return;
    }

    if (bFirst)
    {
      if (ezQtDocumentWindow* pOwner = WidgetToolOwningDocumentWindow(pPanel))
        pOwner->EnsureVisible();

      if (ezQtApplicationPanel* pAppPanel = qobject_cast<ezQtApplicationPanel*>(pPanel))
        pAppPanel->EnsureVisible();
      else
        pPanel->setAsCurrentTab();
    }

    pTarget = pPanel;
  }

  if (pTarget == nullptr)
  {
    out_result.SetError("The editor has no main window to capture.");
    return;
  }

  // what was just brought to front needs a few event loop iterations to be laid out
  if ((!sDocument.IsEmpty() || !sPanel.IsEmpty()) && ezTime::Now() - m_Pending.m_Start < ezTime::MakeFromSeconds(c_fWidgetToolSettleSeconds))
  {
    Wait(out_result);
    return;
  }

  QPixmap image = pTarget->grab();

  if (image.isNull() || image.width() == 0 || image.height() == 0)
  {
    out_result.SetError("The widget has no size, nothing to capture.");
    return;
  }

  if (iMaxWidth > 0 && image.width() > iMaxWidth)
    image = image.scaledToWidth(static_cast<int>(iMaxWidth), Qt::SmoothTransformation);

  ezStringBuilder sFolder = sPath;
  sFolder.PathParentDirectory();

  if (ezOSFile::CreateDirectoryStructure(sFolder).Failed() || !image.save(ezMakeQString(sPath), "PNG"))
  {
    ezStringBuilder s;
    s.SetFormat("Could not write '{}'.", sPath);
    out_result.SetError(s);
    return;
  }

  ezMcpJsonWriter writer;
  writer.BeginObject();
  writer.AddVariableString("path", sPath);
  writer.AddVariableInt32("width", image.width());
  writer.AddVariableInt32("height", image.height());
  writer.EndObject();
  out_result.m_sText = writer.GetResult();
}

void ezMcpWidgetTool::ExecuteButtonClick(const ezVariantDictionary& arguments, bool bFirst, ezMcpToolResult& out_result)
{
  const ezStringView sObject = ezMcpJson::GetString(arguments, "object");
  const ezStringView sButton = ezMcpJson::GetString(arguments, "button");
  const ezInt64 iOccurrence = ezMcpJson::GetInt(arguments, "occurrence", -1);

  if ((arguments.Contains("object") && sObject.IsEmpty()) || (arguments.Contains("button") && sButton.IsEmpty()))
  {
    out_result.SetError("'object' and 'button' have to be non-empty strings, or be omitted.");
    return;
  }

  if (arguments.Contains("occurrence") && iOccurrence < 0)
  {
    out_result.SetError("'occurrence' has to be a number of at least 0.");
    return;
  }

  ezDocument* pDocument = ezMcpDocument::FindForObjects(ezMcpJson::GetString(arguments, "document"), out_result);
  if (pDocument == nullptr)
    return;

  ezQtDocumentWindow* pWindow = WidgetToolFindDocumentWindow(pDocument);
  if (pWindow == nullptr)
  {
    out_result.SetError("This document has no window, so it has no property grid. Open it with 'document_open' with 'focus' true.");
    return;
  }

  const ezDocumentObject* pComponent = nullptr;

  if (!sObject.IsEmpty())
  {
    ezStringBuilder sError;
    const ezDocumentObject* pObject = ezMcpDocument::ResolveObject(pDocument, sObject, sError);
    if (pObject == nullptr)
    {
      out_result.SetError(sError);
      return;
    }

    // components are shown in the property grid of their game object
    const ezDocumentObject* pSelect = pObject;
    if (pObject->GetParentProperty() == "Components"_ezsv)
    {
      pComponent = pObject;
      pSelect = pObject->GetParent();
    }

    if (bFirst)
    {
      ezDeque<const ezDocumentObject*> selection;
      selection.PushBack(pSelect);
      pDocument->GetSelectionManager()->SetSelection(selection);
    }
  }

  const double fElapsed = (ezTime::Now() - m_Pending.m_Start).GetSeconds();

  if (fElapsed < c_fWidgetToolSettleSeconds)
  {
    Wait(out_result);
    return;
  }

  ezDynamicArray<WidgetToolButton> buttons;
  WidgetToolCollectButtons(pWindow, pDocument, pComponent, buttons);

  if (sButton.IsEmpty())
  {
    // some widgets only update their buttons with a timer
    if (fElapsed < 2 * c_fWidgetToolSettleSeconds)
    {
      Wait(out_result);
      return;
    }

    ezMcpJsonWriter writer;
    writer.BeginObject();
    writer.BeginArray("buttons");
    for (const WidgetToolButton& button : buttons)
    {
      WidgetToolWriteButton(writer, button);
    }
    writer.EndArray();
    writer.EndObject();
    out_result.m_sText = writer.GetResult();
    return;
  }

  const ezString sWanted = sButton;
  ezDynamicArray<ezUInt32> matches;
  ezDynamicArray<ezUInt32> all;

  for (ezUInt32 i = 0; i < buttons.GetCount(); ++i)
  {
    all.PushBack(i);

    if (buttons[i].m_sText.IsEqual_NoCase(sWanted) || buttons[i].m_sObjectName.IsEqual_NoCase(sWanted))
      matches.PushBack(i);
  }

  const bool bKeepWaiting = fElapsed < c_fWidgetToolButtonWaitSeconds;

  if (matches.IsEmpty() || iOccurrence >= static_cast<ezInt64>(matches.GetCount()))
  {
    if (bKeepWaiting)
    {
      Wait(out_result);
      return;
    }

    ezStringBuilder s;
    if (matches.IsEmpty())
    {
      s.SetFormat("No button '{}' in the property grid. The available buttons are:", sButton);
      WidgetToolDescribeButtons(buttons, all, s);
      if (buttons.IsEmpty())
        s.Append(" none. Pass 'object' to select the object that has the button.");
    }
    else
    {
      s.SetFormat("'occurrence' {} is out of range, the matching buttons are:", iOccurrence);
      WidgetToolDescribeButtons(buttons, matches, s);
    }
    out_result.SetError(s);
    return;
  }

  if (iOccurrence < 0 && matches.GetCount() > 1)
  {
    ezStringBuilder s;
    s.SetFormat("Several buttons match '{}', pass 'occurrence' (or 'object') to pick one:", sButton);
    WidgetToolDescribeButtons(buttons, matches, s);
    out_result.SetError(s);
    return;
  }

  const WidgetToolButton& button = buttons[matches[iOccurrence < 0 ? 0 : static_cast<ezUInt32>(iOccurrence)]];

  if (!button.m_pButton->isEnabled())
  {
    if (bKeepWaiting)
    {
      Wait(out_result);
      return;
    }

    ezStringBuilder s;
    s.SetFormat("The button '{}' is disabled, so it cannot be pressed. Its tooltip is: '{}'", sButton, WidgetToolString(button.m_pButton->toolTip()));
    out_result.SetError(s);
    return;
  }

  if (QMenu* pMenu = WidgetToolMenuOf(button.m_pButton))
  {
    ezStringBuilder s, sEntries;
    for (const QAction* pAction : pMenu->actions())
    {
      if (!pAction->isSeparator() && !pAction->text().isEmpty())
        sEntries.AppendWithSeparator(", ", "'", WidgetToolString(pAction->text()), "'");
    }

    s.SetFormat("The button '{}' opens a menu, which would block the editor, so it was not pressed. Menu entries: {}. Use 'object_modify' or "
                "'action_execute' to do what the entry would do.",
      sButton, sEntries.IsEmpty() ? ezStringView("not available before the menu is opened") : ezStringView(sEntries));
    out_result.SetError(s);
    return;
  }

  // copied, the click may delete the widgets and the objects
  const ezString sText = button.m_sText;
  const ezString sObjectName = button.m_sObjectName;
  const ezString sProperty = button.m_sProperty;
  ezDynamicArray<ezString> closed;

  m_bClicking = true;
  WidgetToolClick(button.m_pButton, closed);
  m_bClicking = false;

  ezMcpJsonWriter writer;
  writer.BeginObject();
  writer.AddVariableBool("pressed", true);
  writer.AddVariableString("text", sText);
  writer.AddVariableString("objectName", sObjectName);
  if (!sProperty.IsEmpty())
    writer.AddVariableString("property", sProperty);

  if (!closed.IsEmpty())
  {
    writer.BeginArray("closedDialogs");
    for (const ezString& s : closed)
    {
      writer.WriteString(s);
    }
    writer.EndArray();
  }

  writer.EndObject();
  out_result.m_sText = writer.GetResult();
}
