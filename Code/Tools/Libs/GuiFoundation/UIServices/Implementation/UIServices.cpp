#include <GuiFoundation/GuiFoundationPCH.h>

#include <Foundation/Configuration/Startup.h>
#include <Foundation/IO/FileSystem/FileReader.h>
#include <Foundation/IO/FileSystem/FileWriter.h>
#include <Foundation/Logging/Log.h>
#include <Foundation/Profiling/Profiling.h>
#include <Foundation/Time/Stopwatch.h>
#include <GuiFoundation/UIServices/UIServices.moc.h>
#include <QDesktopServices>
#include <QDir>
#include <QIcon>
#include <QProcess>
#include <QScreen>
#include <QSettings>
#include <QUrl>

EZ_IMPLEMENT_SINGLETON(ezQtUiServices);

ezEvent<const ezQtUiServices::Event&, ezMutex> ezQtUiServices::s_Events;
ezCopyOnBroadcastEvent<const ezQtUiServices::TickEvent&> ezQtUiServices::s_TickEvent;

ezMap<ezString, QIcon> ezQtUiServices::s_IconsCache;
ezMap<ezString, QImage> ezQtUiServices::s_ImagesCache;
ezMap<ezString, QPixmap> ezQtUiServices::s_PixmapsCache;
bool ezQtUiServices::s_bHeadless;
bool ezQtUiServices::s_bUnattended;
ezHybridArray<ezString, 4> ezQtUiServices::s_SuppressedDialogs;
ezHybridArray<ezString, 4> ezQtUiServices::s_FailedAsserts;
ezQtUiServices::TickEvent ezQtUiServices::s_LastTickEvent;

static ezQtUiServices* g_pInstance = nullptr;

// clang-format off
EZ_BEGIN_SUBSYSTEM_DECLARATION(GuiFoundation, QtUiServices)

  ON_CORESYSTEMS_STARTUP
  {
    g_pInstance = EZ_DEFAULT_NEW(ezQtUiServices);
    ezQtUiServices::GetSingleton()->Init();
  }

  ON_CORESYSTEMS_SHUTDOWN
  {
    EZ_DEFAULT_DELETE(g_pInstance);
  }

EZ_END_SUBSYSTEM_DECLARATION;
// clang-format on

ezQtUiServices::ezQtUiServices()
  : m_SingletonRegistrar(this)
{
  qRegisterMetaType<ezUuid>();
  m_pColorDlg = nullptr;
}


bool ezQtUiServices::IsHeadless()
{
  return s_bHeadless;
}


void ezQtUiServices::SetHeadless(bool bHeadless)
{
  s_bHeadless = bHeadless;
}

bool ezQtUiServices::IsUnattended()
{
  // without any window there is nowhere to show a dialog, so headless always implies unattended
  return s_bUnattended || s_bHeadless;
}

void ezQtUiServices::SetUnattended()
{
  s_bUnattended = true;
}

void ezQtUiServices::ReportSuppressedDialog(ezStringView sDescription)
{
  ezLog::Warning("Dialog not shown, because no user is present: {}", sDescription);

  // A suppressed dialog often means an operation didn't do what it was asked to, and code reacting to
  // that may well open the next one. Dropping the excess keeps the first, most relevant entries.
  constexpr ezUInt32 uiMaxEntries = 16;

  if (s_SuppressedDialogs.GetCount() < uiMaxEntries)
  {
    s_SuppressedDialogs.PushBack(sDescription);
  }
}

bool ezQtUiServices::SuppressModalWindow(ezStringView sDescription)
{
  if (!IsUnattended())
    return false;

  ReportSuppressedDialog(sDescription);
  return true;
}

namespace
{
  ezAssertHandler g_PreviousAssertHandler = nullptr;

  bool UnattendedAssertHandler(const char* szSourceFile, ezUInt32 uiLine, const char* szFunction, const char* szExpression, const char* szAssertMsg)
  {
    if (!ezQtUiServices::IsUnattended())
    {
      // A user is sitting in front of this: the normal dialog and debugger break are what they want.
      if (g_PreviousAssertHandler != nullptr)
        return g_PreviousAssertHandler(szSourceFile, uiLine, szFunction, szExpression, szAssertMsg);

      return true;
    }

    ezStringBuilder sReport;
    sReport.SetFormat("{}({}) in {}: '{}' {}", szSourceFile, uiLine, szFunction, szExpression, szAssertMsg);

    ezQtUiServices::ReportFailedAssert(sReport);

    // false means 'do not break'. The assert dialog would block the main thread with nobody there to
    // dismiss it, which is worse than continuing into whatever the assert was guarding against.
    return false;
  }
} // namespace

void ezQtUiServices::ReportFailedAssert(ezStringView sReport)
{
  ezLog::Error("Assert failed with no user present: {}", sReport);

  // One broken invariant tends to trip the next assert immediately, so the list is bounded the same way
  // the dialog list is. The first entry is the one that explains the rest.
  constexpr ezUInt32 uiMaxEntries = 8;

  if (s_FailedAsserts.GetCount() < uiMaxEntries)
  {
    s_FailedAsserts.PushBack(sReport);
  }
}

ezArrayPtr<const ezString> ezQtUiServices::GetFailedAsserts()
{
  return s_FailedAsserts;
}

void ezQtUiServices::ClearFailedAsserts()
{
  s_FailedAsserts.Clear();
}

ezArrayPtr<const ezString> ezQtUiServices::GetSuppressedDialogs()
{
  return s_SuppressedDialogs;
}

void ezQtUiServices::ClearSuppressedDialogs()
{
  s_SuppressedDialogs.Clear();
}

ezQtScopedUnattended::ezQtScopedUnattended()
{
  m_bPrevUnattended = ezQtUiServices::s_bUnattended;
  ezQtUiServices::s_bUnattended = true;
}

ezQtScopedUnattended::~ezQtScopedUnattended()
{
  ezQtUiServices::s_bUnattended = m_bPrevUnattended;
}

void ezQtUiServices::SaveState()
{
  QSettings Settings;
  Settings.beginGroup("EditorGUI");
  {
    Settings.setValue("ColorDlgGeom", m_ColorDlgGeometry);
  }
  Settings.endGroup();
}

ezTime g_Total = ezTime::MakeZero();

const QIcon& ezQtUiServices::GetCachedIconResource(ezStringView sIdentifier, ezColor svgTintColor)
{
  ezStringBuilder sFullIdentifier = sIdentifier;
  auto& map = s_IconsCache;

  const bool bNeedsColoring = svgTintColor != ezColor::MakeZero() && sIdentifier.EndsWith_NoCase(".svg");

  if (bNeedsColoring)
  {
    sFullIdentifier.AppendFormat("-{}", ezColorGammaUB(svgTintColor));
  }

  auto it = map.Find(sFullIdentifier);

  if (it.IsValid())
    return it.Value();

  if (bNeedsColoring)
  {
    ezStopwatch sw;

    // read the icon from the Qt virtual file system (QResource)
    QFile file(ezString(sIdentifier).GetData());
    if (!file.open(QIODeviceBase::OpenModeFlag::ReadOnly))
    {
      // if it doesn't exist, return an empty QIcon

      map[sFullIdentifier] = QIcon();
      return map[sFullIdentifier];
    }

    // get the entire SVG file content
    ezStringBuilder sContent = QString(file.readAll()).toUtf8().data();

    // replace the occurrence of the color white ("#FFFFFF") with the desired target color
    {
      const ezColorGammaUB color8 = svgTintColor;

      ezStringBuilder rep;
      rep.SetFormat("#{}{}{}", ezArgU(color8.r, 2, true, 16), ezArgU(color8.g, 2, true, 16), ezArgU(color8.b, 2, true, 16));

      sContent.ReplaceAll_NoCase("#ffffff", rep);

      rep.Append(";");
      sContent.ReplaceAll_NoCase("#fff;", rep);
      sContent.ReplaceAll_NoCase("white;", rep);
      rep.Shrink(0, 1);

      rep.Prepend("\"");
      rep.Append("\"");
      sContent.ReplaceAll_NoCase("\"#fff\"", rep);
    }

    // hash the content AFTER the color replacement, so it includes the custom color change
    const ezUInt32 uiSrcHash = ezHashingUtils::xxHash32String(sContent);

    // file the path to the temp file, including the source hash
    const ezStringBuilder sTempFolder = ezOSFile::GetTempDataFolder("ezEditor/QIcons");
    ezStringBuilder sTempIconFile(sTempFolder, "/", sIdentifier.GetFileName());
    sTempIconFile.AppendFormat("-{}.svg", uiSrcHash);

    // only write to the file system, if the target file doesn't exist yet, this saves more than half the time
    if (!ezOSFile::ExistsFile(sTempIconFile))
    {
      // now write the new SVG file back to a dummy file
      // yes, this is as stupid as it sounds, we really write the file BACK TO THE FILESYSTEM, rather than doing this stuff in-memory
      // that's because I wasn't able to figure out whether we can somehow read a QIcon from a string rather than from file
      // it doesn't appear to be easy at least, since we can only give it a path, not a memory stream or anything like that
      {
        // necessary for Qt to be able to write to the folder
        ezOSFile::CreateDirectoryStructure(sTempFolder).AssertSuccess();

        QFile fileOut(sTempIconFile.GetData());
        if (fileOut.open(QIODeviceBase::OpenModeFlag::WriteOnly))
        {
          fileOut.write(sContent.GetData(), sContent.GetElementCount());
          fileOut.flush();
          fileOut.close();
        }
      }
    }

    QIcon icon(sTempIconFile.GetData());

    if (!icon.pixmap(QSize(16, 16)).isNull())
      map[sFullIdentifier] = icon;
    else
      map[sFullIdentifier] = QIcon();

    ezTime local = sw.GetRunningTotal();
    g_Total += local;

    // kept here for debug purposes, but don't waste time on logging
    // ezLog::Info("Icon load time: {}, total = {}", local, g_Total);
  }
  else
  {
    const QString sFile = ezString(sIdentifier).GetData();

    if (QFile::exists(sFile)) // prevent Qt from spamming warnings about non-existing files by checking this manually
    {
      QIcon icon(sFile);

      // Workaround for QIcon being stupid and treating failed to load icons as not-null.
      if (!icon.pixmap(QSize(16, 16)).isNull())
        map[sFullIdentifier] = icon;
      else
        map[sFullIdentifier] = QIcon();
    }
    else
      map[sFullIdentifier] = QIcon();
  }

  return map[sFullIdentifier];
}


const QImage& ezQtUiServices::GetCachedImageResource(const char* szIdentifier)
{
  const ezString sIdentifier = szIdentifier;
  auto& map = s_ImagesCache;

  auto it = map.Find(sIdentifier);

  if (it.IsValid())
    return it.Value();

  map[sIdentifier] = QImage(QString::fromUtf8(szIdentifier));

  return map[sIdentifier];
}

const QPixmap& ezQtUiServices::GetCachedPixmapResource(const char* szIdentifier)
{
  const ezString sIdentifier = szIdentifier;
  auto& map = s_PixmapsCache;

  auto it = map.Find(sIdentifier);

  if (it.IsValid())
    return it.Value();

  map[sIdentifier] = QPixmap(QString::fromUtf8(szIdentifier));

  return map[sIdentifier];
}

ezResult ezQtUiServices::AddToGitIgnore(const char* szGitIgnoreFile, const char* szPattern)
{
  ezStringBuilder ignoreFile;

  {
    ezFileReader file;
    if (file.Open(szGitIgnoreFile).Succeeded())
    {
      ignoreFile.ReadAll(file);
    }
  }

  ignoreFile.Trim("\n\r");

  const ezUInt32 len = ezStringUtils::GetStringElementCount(szPattern);

  // pattern already present ?
  if (const char* szFound = ignoreFile.FindSubString(szPattern))
  {
    if (szFound == ignoreFile.GetData() || // right at the start
        *(szFound - 1) == '\n')            // after a new line
    {
      const char end = *(szFound + len);

      if (end == '\0' || end == '\r' || end == '\n') // line does not continue with an extended pattern
      {
        return EZ_SUCCESS;
      }
    }
  }

  ignoreFile.AppendWithSeparator("\n", szPattern);
  ignoreFile.Append("\n\n");

  {
    ezFileWriter file;
    EZ_SUCCEED_OR_RETURN(file.Open(szGitIgnoreFile));

    EZ_SUCCEED_OR_RETURN(file.WriteBytes(ignoreFile.GetData(), ignoreFile.GetElementCount()));
  }

  return EZ_SUCCESS;
}

void ezQtUiServices::CheckForUpdates()
{
  Event e;
  e.m_Type = Event::Type::CheckForUpdates;
  s_Events.Broadcast(e);
}

void ezQtUiServices::GotoLinkTarget(ezStringView sLinkTarget)
{
  Event e;
  e.m_Type = Event::Type::GotoLinkTarget;
  e.m_sText = sLinkTarget;
  s_Events.Broadcast(e);
}

void ezQtUiServices::Init()
{
  // Installed unconditionally, because unattended mode is entered and left again at runtime
  // (ezQtScopedUnattended) - the handler decides per assert, rather than being swapped in and out.
  if (g_PreviousAssertHandler == nullptr)
  {
    g_PreviousAssertHandler = ezGetAssertHandler();
    ezSetAssertHandler(UnattendedAssertHandler);
  }

  s_LastTickEvent.m_fRefreshRate = 60.0;
  if (QScreen* pScreen = QApplication::primaryScreen())
  {
    s_LastTickEvent.m_fRefreshRate = pScreen->refreshRate();
  }
  if (QApplication::instance() == nullptr)
  {
    return;
  }

  QTimer::singleShot((ezInt32)ezMath::Floor(1000.0 / s_LastTickEvent.m_fRefreshRate), this, SLOT(TickEventHandler()));
}

void ezQtUiServices::TickEventHandler()
{
  EZ_PROFILE_SCOPE("TickEvent");

  EZ_ASSERT_DEV(!m_bIsDrawingATM, "Implementation error");
  ezTime startTime = ezTime::Now();
  s_LastTickEvent.m_uiFrame++;
  s_LastTickEvent.m_Time = startTime;

  bool bFrameRequested = false;
  {
    s_LastTickEvent.m_Type = TickEvent::Type::BeforeFrame;
    s_LastTickEvent.m_uiFrameRequest = 0;
    s_LastTickEvent.m_uiForceCancelFrame = 0;
    s_TickEvent.Broadcast(s_LastTickEvent);
    bFrameRequested = s_LastTickEvent.m_uiFrameRequest != 0 && s_LastTickEvent.m_uiForceCancelFrame == 0;
  }

  if (bFrameRequested)
  {
    m_bIsDrawingATM = true;
    s_LastTickEvent.m_Type = TickEvent::Type::StartFrame;
    s_TickEvent.Broadcast(s_LastTickEvent);
    s_LastTickEvent.m_Type = TickEvent::Type::EndFrame;
    s_TickEvent.Broadcast(s_LastTickEvent);
    m_bIsDrawingATM = false;
  }
  const ezTime endTime = ezTime::Now();
  ezTime lastFrameTime = endTime - startTime;

  ezTime delay = ezTime::MakeFromMilliseconds(1000.0 / s_LastTickEvent.m_fRefreshRate);
  delay -= lastFrameTime;
  delay = ezMath::Max(delay, ezTime::MakeZero());

  QTimer::singleShot((ezInt32)ezMath::Floor(delay.GetMilliseconds()), this, SLOT(TickEventHandler()));
}

void ezQtUiServices::LoadState()
{
  EZ_PROFILE_SCOPE("LoadState");
  QSettings Settings;
  Settings.beginGroup("EditorGUI");
  {
    m_ColorDlgGeometry = Settings.value("ColorDlgGeom").toByteArray();
  }
  Settings.endGroup();
}

void ezQtUiServices::ShowAllDocumentsTemporaryStatusBarMessage(const ezFormatString& msg, ezTime timeOut)
{
  ezStringBuilder tmp;

  Event e;
  e.m_Type = Event::ShowDocumentTemporaryStatusBarText;
  e.m_sText = msg.GetText(tmp);
  e.m_Time = timeOut;

  s_Events.Broadcast(e, 1);
}

void ezQtUiServices::ShowAllDocumentsPermanentStatusBarMessage(const ezFormatString& msg, Event::TextType type)
{
  ezStringBuilder tmp;

  Event e;
  e.m_Type = Event::ShowDocumentPermanentStatusBarText;
  e.m_sText = msg.GetText(tmp);
  e.m_TextType = type;

  s_Events.Broadcast(e, 1);
}

void ezQtUiServices::ShowGlobalStatusBarMessage(const ezFormatString& msg)
{
  ezStringBuilder tmp;

  Event e;
  e.m_Type = Event::ShowGlobalStatusBarText;
  e.m_sText = msg.GetText(tmp);
  e.m_Time = ezTime::MakeFromSeconds(0);

  s_Events.Broadcast(e);
}


ezResult ezQtUiServices::OpenFileInDefaultProgram(ezStringView sPath)
{
  return QDesktopServices::openUrl(QUrl::fromLocalFile(ezMakeQString(sPath))) ? EZ_SUCCESS : EZ_FAILURE;
}

ezResult ezQtUiServices::OpenInVisualStudio(ezStringView sPath)
{
  QString sVSExe;
  QSettings settings("\\HKEY_LOCAL_MACHINE\\SOFTWARE\\Classes\\Applications\\VSLauncher.exe\\Shell\\Open\\Command", QSettings::NativeFormat);
  QString sVSKey = settings.value(".", "").value<QString>();

  if (sVSKey.length() > 5)
  {
    // Remove shell parameter and normalize QT Compatible path, QFile expects the file separator to be '/' regardless of operating system
    sVSExe = sVSKey.left(sVSKey.length() - 5).replace("\\", "/").replace("\"", "");
  }

  QStringList arguments;
  arguments.push_back(ezMakeQString(sPath));

  QProcess proc;
  if (proc.startDetached(sVSExe, arguments) == false)
  {
    return EZ_FAILURE;
  }

  return EZ_SUCCESS;
}

ezResult ezQtUiServices::OpenInRider(ezStringView sPath)
{
  QString sRiderPath;

#if EZ_ENABLED(EZ_PLATFORM_WINDOWS)
  QSettings settings("\\HKEY_CURRENT_USER\\SOFTWARE\\JetBrains\\Toolbox\\", QSettings::NativeFormat);
  QString sToolboxKey = settings.value(".", "").value<QString>();

  QString sToolboxPath = sToolboxKey.replace("\\", "/").replace("\"", "");
  if (sToolboxPath.isEmpty())
  {
    sToolboxPath = QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation).split("Local/", Qt::KeepEmptyParts, Qt::CaseInsensitive).first();
    sToolboxPath += "Local/JetBrains/Toolbox/.settings.json";
  }
  else
  {
    sToolboxPath.append("/../.settings.json");
  }

  if (QFile::exists(sToolboxPath))
  {
    QFile file(sToolboxPath);
    if (file.open(QIODevice::ReadOnly))
    {
      QByteArray rawData = file.readAll();
      QJsonDocument doc = QJsonDocument::fromJson(rawData);

      QJsonObject rootObject = doc.object();
      QJsonValue shellPathValue = rootObject.value("shell_scripts");
      QJsonObject shellPathObject = shellPathValue.toObject();
      sRiderPath = shellPathObject.value("location").toString().replace("\\", "/").replace("\"", "");
      sRiderPath.append("/rider.cmd");
      file.close();
    }
  }
  else
  {
    sRiderPath = "rider64.exe";
  }

#elif EZ_ENABLED(EZ_PLATFORM_LINUX)
  if (QFile::exists("/opt/rider/bin/rider.sh"))
  {
    sRiderPath = "/opt/clion/bin/rider.sh";
  }
  else
  {
    // Maybe its in path????
    sRiderPath = "rider.sh";
  }
#else
  return EZ_FAILURE;
#endif

  QStringList arguments;
  arguments.push_back(ezMakeQString(sPath));

  if (!QProcess::startDetached(sRiderPath, arguments))
  {
    return EZ_FAILURE;
  }

  return EZ_SUCCESS;
}

namespace ezQtUtils
{
  bool IsEquivalentQtKey(const QKeyEvent* e, Qt::Key reference)
  {
    // X11 (xcb) keycodes are hardware scan codes + 8. Wayland itself uses the raw codes, but Qt adds the same offset there.
#if EZ_ENABLED(EZ_PLATFORM_LINUX)
    const QString sPlatform = QGuiApplication::platformName();
    const quint32 SC_OFFSET = (sPlatform == "xcb" || sPlatform.startsWith("wayland")) ? 8 : 0;
#else
    constexpr quint32 SC_OFFSET = 0;
#endif

    const quint32 nativeScanCode = e->nativeScanCode();
    switch (reference)
    {
      case Qt::Key_A:
        return nativeScanCode == 30 + SC_OFFSET;
      case Qt::Key_B:
        return nativeScanCode == 48 + SC_OFFSET;
      case Qt::Key_C:
        return nativeScanCode == 46 + SC_OFFSET;
      case Qt::Key_D:
        return nativeScanCode == 32 + SC_OFFSET;
      case Qt::Key_E:
        return nativeScanCode == 18 + SC_OFFSET;
      case Qt::Key_F:
        return nativeScanCode == 33 + SC_OFFSET;
      case Qt::Key_G:
        return nativeScanCode == 34 + SC_OFFSET;
      case Qt::Key_H:
        return nativeScanCode == 35 + SC_OFFSET;
      case Qt::Key_I:
        return nativeScanCode == 23 + SC_OFFSET;
      case Qt::Key_J:
        return nativeScanCode == 36 + SC_OFFSET;
      case Qt::Key_K:
        return nativeScanCode == 37 + SC_OFFSET;
      case Qt::Key_L:
        return nativeScanCode == 38 + SC_OFFSET;
      case Qt::Key_M:
        return nativeScanCode == 50 + SC_OFFSET;
      case Qt::Key_N:
        return nativeScanCode == 49 + SC_OFFSET;
      case Qt::Key_O:
        return nativeScanCode == 24 + SC_OFFSET;
      case Qt::Key_P:
        return nativeScanCode == 25 + SC_OFFSET;
      case Qt::Key_Q:
        return nativeScanCode == 16 + SC_OFFSET;
      case Qt::Key_R:
        return nativeScanCode == 19 + SC_OFFSET;
      case Qt::Key_S:
        return nativeScanCode == 31 + SC_OFFSET;
      case Qt::Key_T:
        return nativeScanCode == 20 + SC_OFFSET;
      case Qt::Key_U:
        return nativeScanCode == 22 + SC_OFFSET;
      case Qt::Key_V:
        return nativeScanCode == 47 + SC_OFFSET;
      case Qt::Key_W:
        return nativeScanCode == 17 + SC_OFFSET;
      case Qt::Key_X:
        return nativeScanCode == 45 + SC_OFFSET;
      case Qt::Key_Y:
        return nativeScanCode == 21 + SC_OFFSET;
      case Qt::Key_Z:
        return nativeScanCode == 44 + SC_OFFSET;

      default:
        ezLog::Dev("IsEquivalentQtKey: Undefined scancode mapping for key: {} (pressed: {})", (int)reference, nativeScanCode);
        break;
    }

    return e->key() == reference;
  }
} // namespace ezQtUtils
