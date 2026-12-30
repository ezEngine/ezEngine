#include <EditorFramework/EditorFrameworkPCH.h>

#include <Core/Scripting/LuaWrapper.h>
#include <EditorFramework/EditorApp/EditorApp.moc.h>
#include <Foundation/Logging/Log.h>
#include <GuiFoundation/GuiFoundationDLL.h>
#include <Texture/Image/Image.h>
#include <Texture/Image/ImageUtils.h>

#if EZ_ENABLED(EZ_PLATFORM_LINUX)
#  include <GuiFoundation/UIServices/WaylandUtils_Linux.h>
#endif

#ifdef BUILDSYSTEM_ENABLE_LUA_SUPPORT

int lua_SetColor(lua_State* s)
{
  ezLuaWrapper lua(s);

  QPalette* palette = (QPalette*)lua.GetFunctionLightUserData();

  const int iColor = lua.GetIntParameter(0);
  const int r = lua.GetIntParameter(1);
  const int g = lua.GetIntParameter(2);
  const int b = lua.GetIntParameter(3);

  const QPalette::ColorRole role = (QPalette::ColorRole)iColor;

  palette->setColor(role, QColor(r, g, b));

  return lua.ReturnToScript();
}

int lua_SetDisabledColor(lua_State* s)
{
  ezLuaWrapper lua(s);

  QPalette* palette = (QPalette*)lua.GetFunctionLightUserData();

  const int iColor = lua.GetIntParameter(0);
  const int r = lua.GetIntParameter(1);
  const int g = lua.GetIntParameter(2);
  const int b = lua.GetIntParameter(3);

  const QPalette::ColorRole role = (QPalette::ColorRole)iColor;

  palette->setColor(QPalette::Disabled, role, QColor(r, g, b));

  return lua.ReturnToScript();
}

#endif

void ezQtEditorApp::SetStyleSheet()
{
  QPalette palette = ezQtUtils::CreateEditorPalette();

  QApplication::setStyle(QStyleFactory::create("fusion"));

#ifdef BUILDSYSTEM_ENABLE_LUA_SUPPORT
  if (false)
  {
    // when enabled, you can edit the palette with a Lua file
    // see ezProjectAction::Execute(), case ezProjectAction::ButtonType::ReloadResources:
    // to enable reloading on "reload resources"
    // Example Lua file:
    // SetColor(Base, 24, 24, 24)
    // SetDisabledColor(Base, 5, 5, 5)

    ezOSFile file;
    if (file.Open("D:\\Style.lua", ezFileOpenMode::Read).Succeeded())
    {
      ezDataBuffer content;
      file.ReadAll(content);
      content.PushBack('\0');

      ezLuaWrapper lua;
      lua.SetVariable("WindowText", QPalette::WindowText);
      lua.SetVariable("Button", QPalette::Button);
      lua.SetVariable("Light", QPalette::Light);
      lua.SetVariable("Midlight", QPalette::Midlight);
      lua.SetVariable("Dark", QPalette::Dark);
      lua.SetVariable("Mid", QPalette::Mid);
      lua.SetVariable("Text", QPalette::Text);
      lua.SetVariable("BrightText", QPalette::BrightText);
      lua.SetVariable("ButtonText", QPalette::ButtonText);
      lua.SetVariable("Base", QPalette::Base);
      lua.SetVariable("Window", QPalette::Window);
      lua.SetVariable("Shadow", QPalette::Shadow);
      lua.SetVariable("Highlight", QPalette::Highlight);
      lua.SetVariable("HighlightedText", QPalette::HighlightedText);
      lua.SetVariable("Link", QPalette::Link);
      lua.SetVariable("LinkVisited", QPalette::LinkVisited);
      lua.SetVariable("AlternateBase", QPalette::AlternateBase);
      lua.SetVariable("ToolTipBase", QPalette::ToolTipBase);
      lua.SetVariable("ToolTipText", QPalette::ToolTipText);
      lua.SetVariable("PlaceholderText", QPalette::PlaceholderText);
      lua.RegisterCFunction("SetColor", lua_SetColor, &palette);
      lua.RegisterCFunction("SetDisabledColor", lua_SetDisabledColor, &palette);

      lua.ExecuteString((const char*)content.GetData(), "", ezLog::GetThreadLocalLogSystem()).IgnoreResult();
    }
  }
#endif

  QApplication::setPalette(palette);
}

static void QtDebugMessageHandler(QtMsgType type, const QMessageLogContext& context, const QString& sQMsg)
{
  QByteArray localMsg = sQMsg.toUtf8();
  ezStringBuilder sMsg = localMsg.constData();

  switch (type)
  {
    case QtDebugMsg:
      ezLog::Debug("|Qt| {0} ({1}:{2}, {3})", sMsg, context.file, context.line, context.function);
      break;
#if QT_VERSION >= 0x050500
    case QtInfoMsg:
      ezLog::Info("|Qt| {0} ({1}:{2}, {3})", sMsg, context.file, context.line, context.function);
      break;
#endif
    case QtWarningMsg:
    {
      // pointless Qt warnings that we shouldn't forward to our log
      if (sMsg.FindSubString("iCCP") != nullptr)
        return;
      if (sMsg.FindSubString("Unable to set geometry") != nullptr)
        return;
      if (sMsg.FindSubString("The cached device pixel ratio value was stale") != nullptr)
        return;

      ezLog::Warning("|Qt| {0} ({1}:{2}, {3})", sMsg, context.file, context.line, context.function);
      break;
    }
    case QtCriticalMsg:
      // BUG in Qt 6 on Windows. Window classes are not properly unregistered so they leak into the next session and cause a warning.
      if (!sMsg.StartsWith("QApplication::regClass: Registering window class"))
      {
        ezLog::Error("|Qt| {0} ({1}:{2}, {3})", sMsg, context.file, context.line, context.function);
      }
      break;
    case QtFatalMsg:
      // Qt calls abort() after this returns, so this is the only chance to get the message into the log.
      EZ_REPORT_FAILURE("|Qt| {0} ({1}:{2} {3})", sMsg, context.file, context.line, context.function);
      break;
  }
}

void ezQtEditorApp::InitQt(int iArgc, char** pArgv)
{
  qInstallMessageHandler(QtDebugMessageHandler);

  if (qApp != nullptr)
  {
    m_pQtApplication = qApp;
    bool ok = false;
    const int iCount = m_pQtApplication->property("Shared").toInt(&ok);
    EZ_ASSERT_DEV(ok, "Existing QApplication was not constructed by EZ!");
    m_pQtApplication->setProperty("Shared", QVariant::fromValue(iCount + 1));
  }
  else
  {
#if EZ_ENABLED(EZ_PLATFORM_LINUX)
    // Qt chooses the platform by the type of the desktop session, but it has to be the one that the engine is built for.
    // An X11 build also works in a Wayland session, through XWayland.
#  if defined(BUILDSYSTEM_EDITOR_USES_WAYLAND)
    constexpr const char* szDisplayVariable = "WAYLAND_DISPLAY";
    constexpr const char* szPlatform = "wayland";
#  else
    constexpr const char* szDisplayVariable = "DISPLAY";
    constexpr const char* szPlatform = "xcb";
#  endif
    if (!qEnvironmentVariableIsSet("QT_QPA_PLATFORM") && qEnvironmentVariableIsSet(szDisplayVariable))
    {
      qputenv("QT_QPA_PLATFORM", szPlatform);
    }
#endif

    m_iArgc = iArgc;
    m_pQtApplication = new QApplication(m_iArgc, pArgv);
    m_pQtApplication->setProperty("Shared", QVariant::fromValue((int)1));

#if EZ_ENABLED(EZ_PLATFORM_LINUX) && defined(BUILDSYSTEM_EDITOR_USES_WAYLAND)
    if (ezQtWaylandUtils::IsWayland())
    {
      // By default Qt also gives all siblings of a native widget their own native window, including all of their parents.
      // On Wayland each one is a separate surface and Qt places them incorrectly, if the window has client side decorations.
      QCoreApplication::setAttribute(Qt::AA_DontCreateNativeWidgetSiblings);
    }
#endif

    // Locale fixes required by various third party libraries like RmlGui.
    QLocale::setDefault(QLocale::C);
    const char* locales[] = {"C.UTF-8", "C.utf8", "UTF-8"};
    for (const char* szLocale : locales)
    {
      if (setlocale(LC_ALL, szLocale) != nullptr)
        break;
    }
  }
}

void ezQtEditorApp::DeInitQt()
{
  const int iCount = m_pQtApplication->property("Shared").toInt();
  if (iCount == 1)
  {
    delete m_pQtApplication;
  }
  else
  {
    m_pQtApplication->setProperty("Shared", QVariant::fromValue(iCount - 1));
  }
}
