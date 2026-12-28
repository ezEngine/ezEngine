#include <EditorFramework/EditorFrameworkPCH.h>

#include <EditorFramework/Assets/AssetCurator.h>
#include <EditorFramework/Document/GameObjectDocument.h>
#include <EditorFramework/EditorApp/CheckVersion.moc.h>
#include <EditorFramework/EditorApp/EditorApp.moc.h>
#include <EditorFramework/Preferences/EditorPreferences.h>
#include <Foundation/IO/FileSystem/FileReader.h>
#include <Foundation/IO/OSFile.h>
#include <Foundation/IO/OpenDdlReader.h>
#include <Foundation/IO/OpenDdlWriter.h>
#include <Foundation/Utilities/CommandLineOptions.h>
#include <Foundation/Utilities/CommandLineUtils.h>
#include <GuiFoundation/UIServices/DynamicStringEnum.h>
#include <GuiFoundation/UIServices/QtProgressbar.h>
#include <QFileDialog>
#include <ToolsFoundation/Application/ApplicationServices.h>

ezCommandLineOptionPath opt_RemoteProjectDir("_Editor", "-remoteProjectDir",
  "Directory into which a 'remote' project is downloaded, instead of asking the user for one.\n"
  "\n"
  "The project ends up in a subfolder named after the project. Opening a remote project needs a download\n"
  "location, which is normally picked in a folder dialog - without this option, opening one from a script\n"
  "fails. A project that was downloaded before is opened from wherever it was put, this option has no\n"
  "effect then.\n"
  "\n"
  "Example:\n"
  "  -project \"Data/Samples/Bistro\" -remoteProjectDir \"C:/Projects\"\n",
  "");

EZ_IMPLEMENT_SINGLETON(ezQtEditorApp);

ezEvent<const ezEditorAppEvent&> ezQtEditorApp::m_Events;

ezQtEditorApp::ezQtEditorApp()
  : m_SingletonRegistrar(this)
  , m_RecentProjects(20)
  , m_RecentDocuments(100)
{
  m_bSavePreferencesAfterOpenProject = false;
  m_pVersionChecker = EZ_DEFAULT_NEW(ezQtVersionChecker);

  m_pTimer = new QTimer(nullptr);
  m_pAutoSaveTimer = new QTimer(nullptr);
}

ezQtEditorApp::~ezQtEditorApp()
{
  delete m_pTimer;
  m_pTimer = nullptr;

  delete m_pAutoSaveTimer;
  m_pAutoSaveTimer = nullptr;

  CloseSplashScreen();
}

ezInt32 ezQtEditorApp::RunEditor()
{
  ezInt32 ret = m_pQtApplication->exec();
  return ret;
}

void ezQtEditorApp::SlotTimedUpdate()
{
  ++m_iTimedUpdateDepth;
  EZ_SCOPE_EXIT(--m_iTimedUpdateDepth);

  if (ezToolsProject::IsProjectOpen())
  {
    if (ezEditorEngineProcessConnection::GetSingleton())
      ezEditorEngineProcessConnection::GetSingleton()->Update();

    ezAssetCurator::GetSingleton()->MainThreadTick(true);
  }
  ezTaskSystem::FinishFrameTasks();

  // Close the splash screen when we get to the first idle event
  CloseSplashScreen();

  Q_EMIT IdleEvent();

  RestartEngineProcessIfPluginsChanged(false);

  m_pTimer->start(1);
}

void ezQtEditorApp::SlotSaveSettings()
{
  SaveSettings();
}

void ezQtEditorApp::SlotAutoSave()
{
  const auto* pPreferences = ezPreferences::QueryPreferences<ezEditorPreferencesUser>();
  if (!pPreferences || pPreferences->m_uiAutoSaveMinutes == 0)
    return;

  const ezTime tAutoSaveThreshold = ezTime::MakeFromMinutes(pPreferences->m_uiAutoSaveMinutes);
  const ezTime tNow = ezTime::Now();

  // Find the oldest modified document that exceeds the auto-save threshold.
  ezDocument* pOldestDoc = nullptr;
  ezTime tOldestTime = tNow;

  for (auto pMan : ezDocumentManager::GetAllDocumentManagers())
  {
    for (auto pDoc : pMan->ezDocumentManager::GetAllOpenDocuments())
    {
      // Skip documents with an active transaction or undo/redo in progress (e.g. user is dragging something).
      // The auto-save timer will retry on the next tick.
      const ezCommandHistory* pHistory = pDoc->GetCommandHistory();
      if (pHistory && (pHistory->IsInTransaction() || pHistory->IsInUndoRedo()))
        continue;

      // Documents without a window are not being edited by the user - they are opened programmatically, e.g. by the asset curator during a transform.
      // Auto-saving those would write changes to disk that whoever opened the document has not asked to save yet.
      if (!pDoc->HasWindowBeenRequested())
        continue;

      const ezTime tModified = pDoc->GetModifiedTime();
      if (tModified.IsPositive() && (tNow - tModified) >= tAutoSaveThreshold && tModified < tOldestTime)
      {
        pOldestDoc = pDoc;
        tOldestTime = tModified;
      }
    }
  }

  if (pOldestDoc == nullptr)
    return;

  ezQtDocumentWindow* pWnd = ezQtDocumentWindow::FindWindowByDocument(pOldestDoc);
  if (pWnd && pWnd->GetDocument() == pOldestDoc)
  {
    pWnd->SaveDocument().IgnoreResult();
  }
  else
  {
    pOldestDoc->SaveDocument().IgnoreResult();
  }
}

void ezQtEditorApp::SlotVersionCheckCompleted(bool bNewVersionReleased, bool bForced)
{
  // Close the splash screen so it doesn't become the parent window of our message boxes.
  CloseSplashScreen();

  if (bForced || bNewVersionReleased)
  {
    if (m_pVersionChecker->IsLatestNewer())
    {
      ezQtUiServices::GetSingleton()->MessageBoxInformation(
        ezFmt("<html>A new version is available: {}<br><br>Your version is: {}<br><br>Please check the <A "
              "href=\"https://github.com/ezEngine/ezEngine/releases\">Releases</A> for details.</html>",
          m_pVersionChecker->GetKnownLatestVersion(), m_pVersionChecker->GetOwnVersion()));
    }
    else
    {
      ezStringBuilder tmp("You have the latest version: \n");
      tmp.Append(m_pVersionChecker->GetOwnVersion());

      ezQtUiServices::GetSingleton()->MessageBoxInformation(tmp);
    }
  }

  if (m_pVersionChecker->IsLatestNewer())
  {
    ezQtUiServices::GetSingleton()->ShowGlobalStatusBarMessage(
      ezFmt("New version '{}' available, please update.", m_pVersionChecker->GetKnownLatestVersion()));
  }
}

void ezQtEditorApp::EngineProcessMsgHandler(const ezEditorEngineProcessConnection::Event& e)
{
  switch (e.m_Type)
  {
    case ezEditorEngineProcessConnection::Event::Type::ProcessMessage:
    {
      if (auto pTypeMsg = ezDynamicCast<const ezUpdateReflectionTypeMsgToEditor*>(e.m_pMsg))
      {
        ezPhantomRttiManager::RegisterType(pTypeMsg->m_desc);
      }
      if (auto pDynEnumMsg = ezDynamicCast<const ezDynamicStringEnumMsgToEditor*>(e.m_pMsg))
      {
        auto& dynEnum = ezDynamicStringEnum::CreateDynamicEnum(pDynEnumMsg->m_sEnumName);
        for (auto& sEnumValue : pDynEnumMsg->m_EnumValues)
        {
          dynEnum.AddValidValue(sEnumValue);
        }
        dynEnum.SortValues();
      }
      else if (e.m_pMsg->GetDynamicRTTI()->IsDerivedFrom<ezProjectReadyMsgToEditor>())
      {
        // This message is waited upon (blocking) but does not contain any data.
      }
    }
    break;

    case ezEditorEngineProcessConnection::Event::Type::ProcessRestarted:
      StoreEnginePluginModificationTimes();
      break;

    default:
      return;
  }
}

void ezQtEditorApp::UiServicesEvents(const ezQtUiServices::Event& e)
{
  if (e.m_Type == ezQtUiServices::Event::Type::CheckForUpdates)
  {
    m_pVersionChecker->Check(true);
  }

  if (e.m_Type == ezQtUiServices::Event::Type::GotoLinkTarget)
  {
    ezStringView sTarget = e.m_sText;

    if (sTarget.TrimWordStart("asset:"))
    {
      ezStringView sObjRef;

      if (const char* szRef = sTarget.FindSubString("#"))
      {
        sObjRef = ezStringView(szRef + 1, sTarget.GetEndPointer());
        sTarget = ezStringView(sTarget.GetStartPointer(), szRef);
      }

      if (ezConversionUtils::IsStringUuid(sTarget))
      {
        const ezUuid guid = ezConversionUtils::ConvertStringToUuid(sTarget);

        ezStringBuilder path;

        if (auto pAsset = ezAssetCurator::GetSingleton()->GetSubAsset(guid))
        {
          path = pAsset->m_pAssetInfo->m_Path;
        }

        if (!path.IsEmpty())
        {
          if (ezDocument* pDoc = OpenDocument(path, ezDocumentFlags::RequestWindow | ezDocumentFlags::AddToRecentFilesList))
          {
            ezStringView sFilter = sObjRef;
            if (sFilter.TrimWordStart("filter:"))
            {
              // Strip surrounding quotes, if present.
              sFilter.TrimWordStart("\"");
              sFilter.TrimWordEnd("\"");

              if (ezGameObjectDocument* pGameObjDoc = ezDynamicCast<ezGameObjectDocument*>(pDoc))
              {
                ezGameObjectEvent filterEvent;
                filterEvent.m_Type = ezGameObjectEvent::Type::TriggerSetScenegraphFilter;
                filterEvent.m_sPayload = sFilter;
                pGameObjDoc->m_GameObjectEvents.Broadcast(filterEvent);
              }
            }
            else if (ezConversionUtils::IsStringUuid(sObjRef))
            {
              const ezUuid objGuid = ezConversionUtils::ConvertStringToUuid(sObjRef);

              const ezDocumentObjectManager* pMan = pDoc->GetObjectManager();
              const ezDocumentObject* pSelObj = pMan->GetObject(objGuid);

              // Walk up to the nearest selectable ancestor, e.g. a component's owning game object.
              while (pSelObj != nullptr && pMan->CanSelect(pSelObj).Failed())
              {
                pSelObj = pSelObj->GetParent();
              }

              if (pSelObj != nullptr)
              {
                pDoc->GetSelectionManager()->SetSelection(pSelObj);
              }
            }
          }
        }
      }
    }
  }
}

void ezQtEditorApp::SaveAllOpenDocuments()
{
  for (auto pMan : ezDocumentManager::GetAllDocumentManagers())
  {
    for (auto pDoc : pMan->ezDocumentManager::GetAllOpenDocuments())
    {
      ezQtDocumentWindow* pWnd = ezQtDocumentWindow::FindWindowByDocument(pDoc);
      // Layers for example will share a window with the scene document and the window will always save the scene.
      if (pWnd && pWnd->GetDocument() == pDoc)
      {
        if (pWnd->SaveDocument().Failed())
          return;
      }
      // There might be no window for this document.
      else
      {
        pDoc->SaveDocument().LogFailure();
      }
    }
  }
}

bool ezQtEditorApp::IsProgressBarProcessingEvents() const
{
  return m_pQtProgressbar != nullptr && m_pQtProgressbar->IsProcessingEvents();
}

void ezQtEditorApp::OnDemandDynamicStringEnumLoad(ezStringView sEnumName, ezDynamicStringEnum& e)
{
  ezStringBuilder sFile;
  sFile.SetFormat(":project/Editor/{}.txt", sEnumName);

  // enums loaded this way are user editable
  e.SetStorageFile(sFile);
  e.ReadFromStorage();

  m_DynamicEnumStringsToClear.Insert(sEnumName);
}

bool ContainsPlugin(const ezDynamicArray<ezApplicationPluginConfig::PluginConfig>& all, const char* szPlugin)
{
  for (const ezApplicationPluginConfig::PluginConfig& one : all)
  {
    if (one.m_sAppDirRelativePath == szPlugin)
      return true;
  }

  return false;
}

ezResult ezQtEditorApp::AddBundlesInOrder(ezDynamicArray<ezApplicationPluginConfig::PluginConfig>& order, const ezPluginBundleSet& bundles, const ezString& start, bool bEditor, bool bEditorEngine, bool bRuntime) const
{
  const ezPluginBundle& bundle = bundles.m_Plugins.Find(start).Value();

  for (const ezString& req : bundle.m_RequiredBundles)
  {
    auto it = bundles.m_Plugins.Find(req);

    if (!it.IsValid())
    {
      ezLog::Error("Plugin bundle '{}' has a dependency on bundle '{}' which does not exist.", start, req);
      return EZ_FAILURE;
    }

    EZ_SUCCEED_OR_RETURN(AddBundlesInOrder(order, bundles, req, bEditor, bEditorEngine, bRuntime));
  }

  if (bRuntime)
  {
    for (const ezString& dll : bundle.m_RuntimePlugins)
    {
      if (!ContainsPlugin(order, dll))
      {
        ezApplicationPluginConfig::PluginConfig& p = order.ExpandAndGetRef();
        p.m_sAppDirRelativePath = dll;
        p.m_bLoadCopy = bundle.m_bLoadCopy;
      }
    }
  }

  if (bEditorEngine)
  {
    for (const ezString& dll : bundle.m_EditorEnginePlugins)
    {
      if (!ContainsPlugin(order, dll))
      {
        ezApplicationPluginConfig::PluginConfig& p = order.ExpandAndGetRef();
        p.m_sAppDirRelativePath = dll;
        p.m_bLoadCopy = bundle.m_bLoadCopy;
      }
    }
  }

  if (bEditor)
  {
    for (const ezString& dll : bundle.m_EditorPlugins)
    {
      if (!ContainsPlugin(order, dll))
      {
        ezApplicationPluginConfig::PluginConfig& p = order.ExpandAndGetRef();
        p.m_sAppDirRelativePath = dll;
        p.m_bLoadCopy = bundle.m_bLoadCopy;
      }
    }
  }

  return EZ_SUCCESS;
}

static void NormalizeDataDirPath(const ezString& sPath, ezStringBuilder& out_sClean)
{
  out_sClean = sPath;
  out_sClean.MakeCleanPath();

  while (out_sClean.EndsWith("/"))
    out_sClean.Shrink(0, 1);
}

static void CollectBundleDataDirsRecursive(const ezPluginBundleSet& bundles, const ezString& sBundleName, ezSet<ezString>& inout_visited, ezSet<ezString>& out_dirs)
{
  if (inout_visited.Contains(sBundleName))
    return;

  inout_visited.Insert(sBundleName);

  auto it = bundles.m_Plugins.Find(sBundleName);
  if (!it.IsValid())
    return;

  const ezPluginBundle& bundle = it.Value();

  ezStringBuilder sClean;
  for (const ezString& sDir : bundle.m_DataDirectories)
  {
    NormalizeDataDirPath(sDir, sClean);
    out_dirs.Insert(sClean);
  }

  for (const ezString& sReq : bundle.m_RequiredBundles)
  {
    CollectBundleDataDirsRecursive(bundles, sReq, inout_visited, out_dirs);
  }
}

void ezQtEditorApp::GetActiveBundleDataDirectories(ezSet<ezString>& out_dirs) const
{
  ezSet<ezString> visited;
  for (auto it : m_PluginBundles.m_Plugins)
  {
    if (it.Value().m_bMandatory || it.Value().m_bSelected)
    {
      CollectBundleDataDirsRecursive(m_PluginBundles, it.Key(), visited, out_dirs);
    }
  }
}

void ezQtEditorApp::GetAllKnownBundleDataDirectories(ezSet<ezString>& out_dirs) const
{
  ezStringBuilder sClean;
  for (auto it : m_PluginBundles.m_Plugins)
  {
    for (const ezString& sDir : it.Value().m_DataDirectories)
    {
      NormalizeDataDirPath(sDir, sClean);
      out_dirs.Insert(sClean);
    }
  }
}

static ezStatus ExtractArchive(const ezString& sArchivePath)
{
  ezStringBuilder sArchiveDir = sArchivePath;
  sArchiveDir.PathParentDirectory();
  sArchiveDir.TrimWordEnd("/");

  QStringList args;
  args << "x"
       << "-y" << ezMakeQString(sArchivePath);

  return ezQtEditorApp::GetSingleton()->ExecuteTool("7z", args, 30 * 60, nullptr, ezLogMsgType::WarningMsg, sArchiveDir);
}

static ezStatus ExtractArchivesInDirectory(const ezStringBuilder& sDirectory)
{
  ezDynamicArray<ezString> archiveFiles;
  ezFileSystemIterator it;
  for (it.StartSearch(sDirectory, ezFileSystemIteratorFlags::ReportFilesRecursive); it.IsValid(); it.Next())
  {
    if (it.GetStats().m_sName.HasExtension("7z"))
    {
      ezStringBuilder sFullPath;
      it.GetStats().GetFullPath(sFullPath);
      archiveFiles.PushBack(sFullPath);
    }
  }

  if (archiveFiles.IsEmpty())
    return EZ_SUCCESS;

  ezProgressRange unpackProgress("Unpacking Archives", archiveFiles.GetCount(), true);

  for (const ezString& sArchive : archiveFiles)
  {
    unpackProgress.BeginNextStep(ezPathUtils::GetFileNameAndExtension(sArchive));

    if (unpackProgress.WasCanceled())
    {
      return ezStatus("User canceled");
    }

    EZ_SUCCEED_OR_RETURN(ExtractArchive(sArchive));

    ezLog::Success("Extracted archive '{}'", sArchive);
  }

  return EZ_SUCCESS;
}

ezStatus ezQtEditorApp::MakeRemoteProjectLocal(ezStringBuilder& inout_sFilePath)
{
  // already a local project?
  if (inout_sFilePath.EndsWith_NoCase("ezProject"))
    return ezStatus(EZ_SUCCESS);

  {
    ezStringBuilder tmp = inout_sFilePath;
    tmp.AppendPath("ezProject");

    if (ezOSFile::ExistsFile(tmp))
    {
      inout_sFilePath = tmp;
      return ezStatus(EZ_SUCCESS);
    }
  }

  EZ_LOG_BLOCK("Open Remote Project", inout_sFilePath.GetData());

  ezStringBuilder sRedirFile = ezApplicationServices::GetSingleton()->GetProjectPreferencesFolder(inout_sFilePath);
  sRedirFile.AppendPath("LocalCheckout.txt");

  // read redirection file, if available
  {
    ezOSFile file;
    if (file.Open(sRedirFile, ezFileOpenMode::Read).Succeeded())
    {
      ezDataBuffer content;
      file.ReadAll(content);

      const ezStringView sContent((const char*)content.GetData(), content.GetCount());

      if (sContent.EndsWith_NoCase("ezProject") && ezOSFile::ExistsFile(sContent))
      {
        inout_sFilePath = sContent;
        return ezStatus(EZ_SUCCESS);
      }
    }
  }

  ezString sName;
  ezString sType;
  ezString sUrl;
  ezString sProjectFile;

  // read the info about the remote project from the OpenDDL config file
  {
    ezOSFile file;
    if (file.Open(inout_sFilePath, ezFileOpenMode::Read).Failed())
    {
      return ezStatus(ezFmt("Remote project file '{}' doesn't exist.", inout_sFilePath));
    }

    ezDataBuffer content;
    file.ReadAll(content);

    ezMemoryStreamContainerWrapperStorage<ezDataBuffer> storage(&content);
    ezMemoryStreamReader reader(&storage);

    ezOpenDdlReader ddl;
    if (ddl.ParseDocument(reader).Failed())
    {
      return ezStatus("Error in remote project DDL config file");
    }

    if (auto pRoot = ddl.GetRootElement())
    {
      if (auto pProject = pRoot->FindChildOfType("RemoteProject"))
      {
        if (auto pName = pProject->FindChildOfType(ezOpenDdlPrimitiveType::String, "Name"))
        {
          sName = pName->GetPrimitivesString()[0];
        }
        if (auto pType = pProject->FindChildOfType(ezOpenDdlPrimitiveType::String, "Type"))
        {
          sType = pType->GetPrimitivesString()[0];
        }
        if (auto pUrl = pProject->FindChildOfType(ezOpenDdlPrimitiveType::String, "Url"))
        {
          sUrl = pUrl->GetPrimitivesString()[0];
        }
        if (auto pProjectFile = pProject->FindChildOfType(ezOpenDdlPrimitiveType::String, "ProjectFile"))
        {
          sProjectFile = pProjectFile->GetPrimitivesString()[0];
        }
      }
    }
  }

  if (sType.IsEmpty() || sName.IsEmpty())
  {
    return ezStatus(ezFmt("Remote project '{}' DDL configuration is invalid.", inout_sFilePath));
  }

  ezStringBuilder sTargetDir = opt_RemoteProjectDir.GetOptionValue(ezCommandLineOption::LogMode::AlwaysIfSpecified);

  if (sTargetDir.IsEmpty())
  {
    ezQtUiServices::GetSingleton()->MessageBoxInformation("This is a 'remote' project, meaning the data is not yet available on your machine.\n\nPlease select a folder where the project should be downloaded to.");

    static QString sPreviousFolder = ezOSFile::GetUserDocumentsFolder().GetData();

    // native window, so not covered by ezQtDialog - without '-remoteProjectDir' the target folder
    // has to come from a user
    if (ezQtUiServices::SuppressModalWindow("Remote project download folder (file picker)"))
      return ezStatus("A remote project needs a download folder. Pass '-remoteProjectDir' to give one without a user present.");

    QString sSelectedDir = QFileDialog::getExistingDirectory(QApplication::activeWindow(), QLatin1String("Choose Folder"), sPreviousFolder, QFileDialog::Option::ShowDirsOnly | QFileDialog::Option::DontResolveSymlinks);

    if (sSelectedDir.isEmpty())
    {
      return ezStatus("");
    }

    sPreviousFolder = sSelectedDir;
    sTargetDir = sSelectedDir.toUtf8().data();
  }
  else
  {
    sTargetDir.MakeCleanPath();

    if (ezOSFile::CreateDirectoryStructure(sTargetDir).Failed())
    {
      return ezStatus(ezFmt("Could not create the download directory '{}'.", sTargetDir));
    }
  }

  // if it is a git repository, clone it
  if (sType == "git" && !sUrl.IsEmpty())
  {
    {
      QStringList args;
      args << "clone";
      args << "--progress"; // it appears that this flag forces non-buffered I/O so it flushes output immediately after each write
      args << ezMakeQString(sUrl);
      args << ezMakeQString(sName);

      ezProgressRange cloneProgress("Downloading Project", true);

      ezProcessOptions po;
      po.m_sWorkingDirectory = sTargetDir.GetData();
#if EZ_ENABLED(EZ_PLATFORM_WINDOWS_DESKTOP)
      po.m_sProcess = "git.exe";
#else
      po.m_sProcess = "git";
#endif
      po.AddArgument("clone");
      po.AddArgument("--progress"); // it appears that this flag forces non-buffered I/O so it flushes output immediately after each write
      po.AddArgument(sUrl);
      po.AddArgument(sName);

      ezProcessGroup pgroup;

      ezString s_last_stderr_line;

      ezDeque<ezString> strings = {};
      ezMutex mutex;

      // this function called on a separate thread
      po.m_onStdError = [&](ezStringView out)
      {
        EZ_LOCK(mutex);
        strings.PushBack(out);
      };

      QApplication::setOverrideCursor(Qt::WaitCursor);
      EZ_SCOPE_EXIT(QApplication::restoreOverrideCursor());

      ezResult res = pgroup.Launch(po);
      if (res.Failed())
      {
        pgroup.TerminateAll().IgnoreResult();
        return ezStatus(ezFmt("Running 'git' to download the remote project failed."));
      }

      // Without a user there is no progress bar to cancel, and its 'was canceled' state would end the
      // clone right away, so just wait for git to finish.
      const bool bHeadless = ezQtUiServices::IsHeadless();

      while (!bHeadless)
      {
        // Process stderr output from git to update the progress bar.
        if (strings.GetCount() > 0)
        {
          EZ_LOCK(mutex);
          for (const auto& line : strings)
          {
            ezString data = line;
            ezStringBuilder str = data.GetData();

            if (const char* szPercent = str.FindLastSubString("%"))
            {
              str.SetSubString_FromTo(szPercent - 3, szPercent);
              str.Trim();

              ezInt32 p;
              if (ezConversionUtils::StringToInt(str, p).Succeeded())
              {
                double f_completion = p / 100.0;
                if (f_completion < cloneProgress.GetProgressbar()->GetCompletion())
                {
                  cloneProgress.GetProgressbar()->Reset();
                }
                cloneProgress.SetCompletion(f_completion);
              }
            }
            s_last_stderr_line = line;
          }
          strings.Clear();
        }

        if (cloneProgress.WasCanceled())
        {
          pgroup.TerminateAll().IgnoreResult();
          break;
        }

        qApp->processEvents();

        if (pgroup.GetProcesses()[0].GetState() == ezProcessState::Finished)
          break;
      }

      res = pgroup.WaitToFinish();

      if (!bHeadless && cloneProgress.WasCanceled())
      {
        return ezStatus("Project downloading cancelled by user. Please remove the incomplete project directory manually.");
      }
      else if (pgroup.GetProcesses()[0].GetExitCode() != 0)
      {
        return ezStatus(ezFmt("Failed to git clone the remote project '{}' from '{}'\n{}", sName, sUrl, s_last_stderr_line));
      }

      ezLog::Success("Cloned remote project '{}' from '{}' to '{}'", sName, sUrl, sTargetDir);
    }

    // Find and extract any 7z archives in the cloned directory
    {
      ezStringBuilder sClonedDir;
      sClonedDir.SetFormat("{}/{}", sTargetDir, sName);

      EZ_SUCCEED_OR_RETURN(ExtractArchivesInDirectory(sClonedDir));
    }

    inout_sFilePath.SetFormat("{}/{}/{}", sTargetDir, sName, sProjectFile);

    // write redirection file
    {
      ezOSFile file;
      if (file.Open(sRedirFile, ezFileOpenMode::Write).Succeeded())
      {
        file.Write(inout_sFilePath.GetData(), inout_sFilePath.GetElementCount()).AssertSuccess();
      }
    }

    return EZ_SUCCESS;
  }

  return ezStatus(ezFmt("Unknown remote project type '{}' or invalid URL '{}'", sType, sUrl));
}

bool ezQtEditorApp::ExistsPluginSelectionStateDDL(const char* szProjectDir /*= ":project"*/)
{
  ezStringBuilder path = szProjectDir;
  path.MakeCleanPath();

  if (path.EndsWith_NoCase("/ezProject"))
    path.PathParentDirectory();

  path.AppendPath("Editor/PluginSelection.ddl");

  return ezOSFile::ExistsFile(path);
}

void ezQtEditorApp::WritePluginSelectionStateDDL(const char* szProjectDir /*= ":project"*/)
{
  if (m_StartupFlags.IsAnySet(StartupFlags::Background | StartupFlags::Headless | StartupFlags::UnitTest))
    return;

  ezStringBuilder path = szProjectDir;
  path.AppendPath("Editor/PluginSelection.ddl");

  ezFileWriter file;
  file.Open(path).AssertSuccess();

  ezOpenDdlWriter ddl;
  ddl.SetOutputStream(&file);

  m_PluginBundles.WriteStateToDDL(ddl);
}

void ezQtEditorApp::CreatePluginSelectionDDL(const char* szProjectFile, const char* szTemplate)
{
  if (m_StartupFlags.IsAnySet(StartupFlags::Background | StartupFlags::Headless | StartupFlags::UnitTest))
    return;

  ezStringBuilder sPath = szProjectFile;
  sPath.PathParentDirectory();

  for (auto it : m_PluginBundles.m_Plugins)
  {
    ezPluginBundle& bundle = it.Value();

    bundle.m_bSelected = bundle.m_EnabledInTemplates.Contains(szTemplate);
  }

  WritePluginSelectionStateDDL(sPath);
}

void ezQtEditorApp::LoadPluginBundleDlls(const char* szProjectFile)
{
  EZ_PROFILE_SCOPE("LoadPluginBundleDlls");
  ezStringBuilder sPath = szProjectFile;
  sPath.PathParentDirectory();
  sPath.AppendPath("Editor/PluginSelection.ddl");

  ezFileReader file;
  if (file.Open(sPath).Succeeded())
  {
    ezOpenDdlReader ddl;
    if (ddl.ParseDocument(file).Failed())
    {
      ezLog::Error("Syntax error in plugin bundle file '{}'", sPath);
    }
    else
    {
      auto pState = ddl.GetRootElement()->FindChildOfType("PluginState");
      while (pState)
      {
        if (auto pName = pState->FindChildOfType(ezOpenDdlPrimitiveType::String, "ID"))
        {
          const ezString sID = pName->GetPrimitivesString()[0];

          bool bExisted = false;
          auto itPlug = m_PluginBundles.m_Plugins.FindOrAdd(sID, &bExisted);

          if (!bExisted)
          {
            ezPluginBundle& bundle = itPlug.Value();
            bundle.m_bMissing = true;
            bundle.m_sDisplayName = sID;
            bundle.m_sDescription = "This plugin bundle is referenced by the project, but doesn't exist. Please check that all plugins are built correctly and their respective *.ezPluginBundle files are copied to the binary directory.";
            bundle.m_LastModificationTime = ezTimestamp::CurrentTimestamp();
          }
        }

        pState = pState->GetSibling();
      }

      m_PluginBundles.ReadStateFromDDL(ddl);
    }
  }

  ezDynamicArray<ezApplicationPluginConfig::PluginConfig> order;

  // first all the mandatory bundles
  for (auto it : m_PluginBundles.m_Plugins)
  {
    if (!it.Value().m_bMandatory)
      continue;

    if (AddBundlesInOrder(order, m_PluginBundles, it.Key(), true, false, false).Failed())
    {
      ezQtUiServices::MessageBoxWarning("The mandatory plugin bundles have non-existing dependencies. Please make sure all plugins are properly built and the ezPluginBundle files correctly reference each other.");

      return;
    }
  }

  // now the non-mandatory bundles
  for (auto it : m_PluginBundles.m_Plugins)
  {
    if (it.Value().m_bMandatory || !it.Value().m_bSelected)
      continue;

    if (AddBundlesInOrder(order, m_PluginBundles, it.Key(), true, false, false).Failed())
    {
      ezQtUiServices::MessageBoxWarning("The plugin bundles have non-existing dependencies. Please make sure all plugins are properly built and the ezPluginBundle files correctly reference each other.");

      return;
    }
  }

  ezSet<ezString> NotLoaded;
  for (const ezApplicationPluginConfig::PluginConfig& it : order)
  {
    EZ_PROFILE_SCOPE(it.m_sAppDirRelativePath.GetData());
    if (ezPlugin::LoadPlugin(it.m_sAppDirRelativePath, it.m_bLoadCopy ? ezPluginLoadFlags::LoadCopy : ezPluginLoadFlags::Default).Failed())
    {
      NotLoaded.Insert(it.m_sAppDirRelativePath);
    }
  }

  if (!NotLoaded.IsEmpty())
  {
    ezStringBuilder s = "The following plugins could not be loaded. Scenes may not load correctly.\n\n";

    for (auto it = NotLoaded.GetIterator(); it.IsValid(); ++it)
    {
      s.AppendFormat(" '{0}' \n", it.Key());
    }

    ezQtUiServices::MessageBoxWarning(s);
  }
}

void ezQtEditorApp::LaunchEditor(const char* szProject, bool bCreate)
{
  if (m_bWroteCrashIndicatorFile)
  {
    // orderly shutdown -> make sure the crash indicator file is gone
    ezStringBuilder sTemp = ezOSFile::GetTempDataFolder("ezEditor");
    sTemp.AppendPath("ezEditorCrashIndicator");
    ezOSFile::DeleteFile(sTemp).IgnoreResult();
    m_bWroteCrashIndicatorFile = false;
  }

  ezStringBuilder app;
  app = ezOSFile::GetApplicationDirectory();
  app.AppendPath("ezEditor");
#if EZ_ENABLED(EZ_PLATFORM_WINDOWS)
  app.Append(".exe");
#endif
  app.MakeCleanPath();

  // TODO: pass through all command line arguments ?

  QStringList args;
  args << "-nosplash";
  args << (bCreate ? "-newproject" : "-project");
  args << QString::fromUtf8(szProject);

  if (m_StartupFlags.IsSet(StartupFlags::SafeMode))
    args << "-safe";
  if (m_StartupFlags.IsSet(StartupFlags::Dashboard))
    args << "-dashboard";

  if (ezCommandLineUtils::GetGlobalInstance()->HasOption("-renderer"))
  {
    ezStringBuilder sRenderer = ezCommandLineUtils::GetGlobalInstance()->GetStringOption("-renderer");
    args << "-renderer";
    args << sRenderer.GetData();
  }

  QProcess proc;
  proc.startDetached(QString::fromUtf8(app, app.GetElementCount()), args);
}

const ezApplicationPluginConfig ezQtEditorApp::GetRuntimePluginConfig(bool bIncludeEditorPlugins) const
{
  ezApplicationPluginConfig cfg;

  ezTempHybridArray<ezString, 16> order;
  for (auto it : m_PluginBundles.m_Plugins)
  {
    if (it.Value().m_bMandatory || it.Value().m_bSelected)
    {
      AddBundlesInOrder(cfg.m_Plugins, m_PluginBundles, it.Key(), false, bIncludeEditorPlugins, true).IgnoreResult();
    }
  }

  return cfg;
}

void ezQtEditorApp::ReloadEngineResources()
{
  ezSimpleConfigMsgToEngine msg;
  msg.m_sWhatToDo = "ReloadResources";
  msg.m_sPayload = "ReloadAllResources";
  ezEditorEngineProcessConnection::GetSingleton()->SendMessage(&msg);

  ezEditorAppEvent e;
  e.m_Type = ezEditorAppEvent::Type::ReloadResources;
  m_Events.Broadcast(e);
}

void ezQtEditorApp::OpenOrCreateMainScene()
{
  const ezBitflags<ezDocumentFlags> flags = ezDocumentFlags::RequestWindow | ezDocumentFlags::AddToRecentFilesList;
  const ezString sProjectDir = ezToolsProject::GetSingleton()->GetProjectDirectory();

  ezStringBuilder sMainScene(sProjectDir, "/Scenes/Main.ezScene");

  if (ezOSFile::ExistsFile(sMainScene))
  {
    OpenDocument(sMainScene, flags);
    return;
  }

  // Not every project keeps it in 'Scenes'. Prefer the one closest to the project root and sort
  // alphabetically after that, so that the result doesn't depend on the order of the asset table.
  ezStringBuilder sProjectDirPrefix(sProjectDir, "/");
  sMainScene.Clear();

  {
    auto assets = ezAssetCurator::GetSingleton()->GetKnownAssets();

    for (auto it = assets->GetIterator(); it.IsValid(); ++it)
    {
      const ezStringView sPath = it.Value()->m_Path.GetAbsolutePath();

      if (!sPath.GetFileName().IsEqual_NoCase("Main") || !sPath.GetFileExtension().IsEqual_NoCase("ezScene") || !sPath.StartsWith_NoCase(sProjectDirPrefix))
        continue;

      if (sMainScene.IsEmpty() || sPath.GetElementCount() < sMainScene.GetElementCount() || (sPath.GetElementCount() == sMainScene.GetElementCount() && sPath.Compare(sMainScene) < 0))
      {
        sMainScene = sPath;
      }
    }
  }

  if (!sMainScene.IsEmpty())
  {
    OpenDocument(sMainScene, flags);
    return;
  }

  // an automated session should only have the changes that it asked for
  if (IsInUnattendedMode())
    return;

  sMainScene.Set(sProjectDir, "/Scenes/Main.ezScene");

  const ezDocumentTypeDescriptor* pTypeDesc = nullptr;
  if (ezDocumentManager::FindDocumentTypeFromPath(sMainScene, true, pTypeDesc).Failed())
  {
    ezLog::Warning("Can't create '{}', the scene plugin is not loaded.", sMainScene);
    return;
  }

  ezToolsProject::GetSingleton()->CreateSubFolder("Scenes");

  if (CreateDocument(sMainScene, flags) != nullptr)
  {
    ezLog::Info("The project has no main scene, created '{}'.", sMainScene);
  }
}
