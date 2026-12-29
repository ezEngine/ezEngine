#include <EditorProcessor/EditorProcessorPCH.h>

#include <Foundation/Platform/Win/Utils/IncludeWindows.h>

#include <EditorEngineProcessFramework/EngineProcess/EngineProcessApp.h>
#include <EditorEngineProcessFramework/EngineProcess/EngineProcessCommunicationChannel.h>
#include <EditorFramework/Assets/AssetCurator.h>
#include <EditorFramework/Assets/AssetProcessorMessages.h>
#include <EditorFramework/CodeGen/CppProject.h>
#include <EditorFramework/CodeGen/CppSettings.h>
#include <EditorFramework/EditorApp/EditorApp.moc.h>
#include <EditorFramework/Project/ProjectExport.h>
#include <Foundation/Application/Application.h>
#include <Foundation/System/CrashHandler.h>
#include <Foundation/Utilities/CommandLineOptions.h>
#include <GuiFoundation/Action/ActionManager.h>
#include <ToolsFoundation/Application/ApplicationServices.h>

ezCommandLineOptionPath opt_OutputDir("_EditorProcessor", "-outputDir", "Output directory", "");
ezCommandLineOptionBool opt_SaveProfilingData("_EditorProcessor", "-profiling", "Saves performance profiling information into the output folder.", false);
ezCommandLineOptionPath opt_Project("_EditorProcessor", "-project", "Path to the project folder.", "");
ezCommandLineOptionBool opt_Resave("_EditorProcessor", "-resave", "If specified, assets will be resaved.", false);
ezCommandLineOptionString opt_Transform("_EditorProcessor", "-transform", "If specified, assets will be transformed for the given platform profile.\n\
\n\
Example:\n\
  -transform Default\n\
",
  "");
ezCommandLineOptionBool opt_Compile("_EditorProcessor", "-compile", "If specified, the C++ project will be generated and compiled.", false);
ezCommandLineOptionBool opt_Recompile("_EditorProcessor", "-recompile", "Like -compile, but re-runs CMake and compiles unconditionally.\n\
\n\
Use this when files were added to or removed from the C++ source directory, which -compile does not notice.\n\
",
  false);
ezCommandLineOptionBool opt_FailOnError("_EditorProcessor", "-failonerror",
  "Set the return code to 1 if any error was logged during the run.\n\
\n\
Without this, an operation that logged errors but still completed exits with 0, which a script cannot\n\
tell apart from a clean run.\n\
",
  false);
ezCommandLineOptionPath opt_Export("_EditorProcessor", "-export", "If specified, the project is exported to the given (absolute) directory.\n\
\n\
The target directory is deleted first. The C++ project is built and all assets are transformed beforehand,\n\
the latter unless -transform already did so in the same run.\n\
\n\
Example:\n\
  -export \"C:/Temp/MyGame\"\n\
",
  "");

class ezEditorProcessorApplication : public ezApplication
{
public:
  using SUPER = ezApplication;

  ezEditorProcessorApplication()
    : ezApplication("ezEditor")
  {
    EnableMemoryLeakReporting(true);
    m_pEditorEngineProcessAppDummy = EZ_DEFAULT_NEW(ezEditorEngineProcessApp);

    m_pEditorApp = new ezQtEditorApp;
  }

  virtual ezResult BeforeCoreSystemsStartup() override
  {
    ezStartup::AddApplicationTag("tool");
    ezStartup::AddApplicationTag("editor");
    ezStartup::AddApplicationTag("editorprocessor");

    ezQtEditorApp::GetSingleton()->InitQt(GetArgumentCount(), (char**)GetArgumentsArray());

    ezString sUserDataFolder = ezApplicationServices::GetSingleton()->GetApplicationUserDataFolder();
    ezString sOutputFolder = opt_OutputDir.GetOptionValue(ezCommandLineOption::LogMode::Never);
    ezCrashHandler_WriteMiniDump::g_Instance.SetDumpFilePath(sOutputFolder.IsEmpty() ? sUserDataFolder : sOutputFolder, "EditorProcessor");
    ezCrashHandler::SetCrashHandler(&ezCrashHandler_WriteMiniDump::g_Instance);

    m_bFailOnError = opt_FailOnError.GetOptionValue(ezCommandLineOption::LogMode::AlwaysIfSpecified);

    if (m_bFailOnError)
    {
      m_LogErrorCounterID = ezGlobalLog::AddLogWriter(ezMakeDelegate(&ezEditorProcessorApplication::OnLogEvent, this));
    }

    return EZ_SUCCESS;
  }

  virtual void BeforeCoreSystemsShutdown() override
  {
    if (m_bFailOnError && m_iLoggedErrors > 0)
    {
      ezLog::Info("{} errors were logged.", (ezInt32)m_iLoggedErrors);

      // an explicitly reported failure is more specific than 'something was logged', so it wins
      if (GetReturnCode() == 0)
      {
        SetReturnCode(1);
      }
    }

    SUPER::BeforeCoreSystemsShutdown();

    if (m_LogErrorCounterID != 0)
    {
      ezGlobalLog::RemoveLogWriter(m_LogErrorCounterID);
      m_LogErrorCounterID = 0;
    }
  }

  void OnLogEvent(const ezLoggingEventData& e)
  {
    if (e.m_EventType == ezLogMsgType::ErrorMsg || e.m_EventType == ezLogMsgType::SeriousWarningMsg)
    {
      m_iLoggedErrors.Increment();
    }
  }

  virtual void AfterCoreSystemsShutdown() override
  {
    m_pEditorEngineProcessAppDummy = nullptr;

    ezQtEditorApp::GetSingleton()->DeInitQt();

    delete m_pEditorApp;
    m_pEditorApp = nullptr;
  }

  void EventHandlerIPC(const ezProcessCommunicationChannel::Event& e)
  {
    if (const ezProcessAssetMsg* pMsg = ezDynamicCast<const ezProcessAssetMsg*>(e.m_pMessage))
    {
      if (pMsg->m_sAssetPath.HasExtension("ezPrefab") || pMsg->m_sAssetPath.HasExtension("ezScene"))
      {
        ezQtEditorApp::GetSingleton()->RestartEngineProcessIfPluginsChanged(true);
      }

      ezProcessAssetResponseMsg msg;
      msg.m_StartedProcessing = ezTime::Now();
      {
        ezLogEntryDelegate logger([&msg](ezLogEntry& ref_entry) -> void
          { msg.m_LogEntries.PushBack(std::move(ref_entry)); },
          ezLogMsgType::WarningMsg);
        ezLogSystemScope logScope(&logger);

        const ezUInt32 uiPlatform = ezAssetCurator::GetSingleton()->FindAssetProfileByName(pMsg->m_sPlatform);

        if (uiPlatform == ezInvalidIndex)
        {
          ezLog::Error("Asset platform config '{0}' is unknown", pMsg->m_sPlatform);
        }
        else
        {
          ezUInt64 uiAssetHash = 0;
          ezUInt64 uiThumbHash = 0;
          ezUInt64 uiPackageHash = 0;

          // TODO: there is currently no 'nice' way to switch the active platform for the asset processors
          // it is also not clear whether this is actually safe to execute here
          ezAssetCurator::GetSingleton()->SetActiveAssetProfileByIndex(uiPlatform);
          // First, force checking for file system changes for the asset and the transitive hull of all dependencies and runtime references. This needs to be done as this EditorProcessor instance might not know all the files yet as some might just have been written. We can't rely on the filesystem watcher as it is not instant and also might just miss some events.
          for (const ezString& sDepOrRef : pMsg->m_DepRefHull)
          {
            if (sDepOrRef.IsAbsolutePath())
            {
              ezAssetCurator::GetSingleton()->NotifyOfFileChange(sDepOrRef);
            }
            else
            {
              ezStringBuilder sTemp = sDepOrRef;
              if (ezQtEditorApp::GetSingleton()->MakeDataDirectoryRelativePathAbsolute(sTemp))
              {
                ezAssetCurator::GetSingleton()->NotifyOfFileChange(sTemp);
              }
            }
          }
          ezAssetCurator::GetSingleton()->NotifyOfFileChange(pMsg->m_sAssetPath);

          // Next, we force checking that the asset is up to date. This EditorProcessor instance might not have observed the generation of the output files of various dependencies yet and incorrectly assume that some dependencies still need to be transformed. To prevent this, we force checking the asset and all its dependencies via the filesystem, ignoring the caching.
          ezAssetInfo::TransformState state = ezAssetCurator::GetSingleton()->IsAssetUpToDate(pMsg->m_AssetGuid, ezAssetCurator::GetSingleton()->GetAssetProfile(uiPlatform), nullptr, uiAssetHash, uiThumbHash, uiPackageHash, true);
          msg.m_StartedTransform = ezTime::Now();

          if ((uiAssetHash != pMsg->m_AssetHash) || (uiThumbHash != pMsg->m_ThumbHash))
          {
            ezLog::Warning("Asset '{}' of state '{}' in processor with hashes '{}|{}' differs from the state in the editor with hashes '{}|{}'", pMsg->m_sAssetPath, (int)state, uiAssetHash, uiThumbHash, pMsg->m_AssetHash, pMsg->m_ThumbHash);
            msg.m_uiMissmatchAssetHash = uiAssetHash;
            msg.m_uiMissmatchThumbHash = uiThumbHash;

            ezSet<ezString> dependencies;
            ezAssetCurator::GetSingleton()->GenerateTransitiveHull(pMsg->m_sAssetPath, dependencies, ezDependencyFlags::Transform);
            ezAssetCurator::GetSingleton()->GenerateSettingsHashMap(dependencies, ezDependencyFlags::Transform, msg.m_MissmatchTransformDependencies);

            dependencies.Clear();
            ezAssetCurator::GetSingleton()->GenerateTransitiveHull(pMsg->m_sAssetPath, dependencies, ezDependencyFlags::Thumbnail);
            ezAssetCurator::GetSingleton()->GenerateSettingsHashMap(dependencies, ezDependencyFlags::Thumbnail, msg.m_MissmatchThumbnailDependencies);
          }

          if (state == ezAssetInfo::NeedsThumbnail || state == ezAssetInfo::NeedsTransform)
          {
            ezBitflags<ezTransformFlags> transformFlags = ezTransformFlags::BackgroundProcessing;
            transformFlags.AddOrRemove(ezTransformFlags::SkipThumbnail, pMsg->m_bSkipThumbnail);

            msg.m_Status = ezAssetCurator::GetSingleton()->TransformAsset(pMsg->m_AssetGuid, transformFlags, ezAssetCurator::GetSingleton()->GetAssetProfile(uiPlatform));

            if (msg.m_Status.Failed())
            {
              // make sure the result message ends up in the log
              ezLog::Error("{}", msg.m_Status.m_sMessage);
            }

            // As there is no game loop that would progress frames in the engine process as it only waits for messages, we have to forcefully destroy pending deletion in the GAL after each transform or the process might never free those resources if it doesn't get a thumbnail job to do which has to tick the render loop.
            ezSimpleConfigMsgToEngine msg;
            msg.m_sWhatToDo = "FreeGalResources";
            ezEditorEngineProcessConnection::GetSingleton()->SendMessage(&msg);
          }
          else if (state == ezAssetInfo::UpToDate)
          {
            msg.m_Status = ezTransformStatus();
            ezLog::Warning("Asset already up to date: '{}'", pMsg->m_sAssetPath);
          }
          else
          {
            msg.m_Status = ezTransformStatus(ezFmt("Asset {} is in state {}, can't process asset.", pMsg->m_sAssetPath, (int)state)); // TODO nicer state to string
            ezLog::Error("{}", msg.m_Status.m_sMessage);
          }
        }
      }
      msg.m_FinishedProcessing = ezTime::Now();
      m_IPC.SendMessage(&msg);
    }
    else if (const ezFreeAllResourcesMsg* pMsg = ezDynamicCast<const ezFreeAllResourcesMsg*>(e.m_pMessage))
    {
      // We have no more jobs for this processor so let's tell the engine process to free up resources.
      ezSimpleConfigMsgToEngine msg;
      msg.m_sWhatToDo = "FreeAllResources";
      ezEditorEngineProcessConnection::GetSingleton()->SendMessage(&msg);
    }
  }

  virtual void Run() override
  {
    {
      ezStringBuilder cmdHelp;
      // '_Editor' is included because the editor's own startup options - '-createProject' among them - are
      // handled by ezQtEditorApp::StartupEditor(), which this application runs as well
      if (ezCommandLineOption::LogAvailableOptionsToBuffer(cmdHelp, ezCommandLineOption::LogAvailableModes::IfHelpRequested, "_EditorProcessor;_Editor;cvar"))
      {
        ezQtUiServices::GetSingleton()->MessageBoxInformation(cmdHelp);
        QuitApplication();
        return;
      }
    }

#if EZ_ENABLED(EZ_PLATFORM_WINDOWS)
    // Setting this flags prevents Windows from showing a dialog when the Engine process crashes
    // this also speeds up process termination significantly (down to less than a second)
    DWORD dwMode = SetErrorMode(SEM_NOGPFAULTERRORBOX);
    SetErrorMode(dwMode | SEM_NOGPFAULTERRORBOX);
#endif
    const ezString sTransformProfile = opt_Transform.GetOptionValue(ezCommandLineOption::LogMode::AlwaysIfSpecified);
    const bool bRecompile = opt_Recompile.GetOptionValue(ezCommandLineOption::LogMode::AlwaysIfSpecified);
    const bool bCompile = opt_Compile.GetOptionValue(ezCommandLineOption::LogMode::AlwaysIfSpecified) || bRecompile;
    const bool bResave = opt_Resave.GetOptionValue(ezCommandLineOption::LogMode::AlwaysIfSpecified);
    const ezString sExportDir = opt_Export.GetOptionValue(ezCommandLineOption::LogMode::AlwaysIfSpecified);
    // '-createProject' belongs to the editor application, which handles it during StartupEditor() - it is only
    // read here to tell "this run has work to do" from "this run waits for IPC jobs"
    const bool bCreateProject = !ezCommandLineUtils::GetGlobalInstance()->GetStringOption("-createProject").IsEmpty();
    const bool bBackgroundMode = sTransformProfile.IsEmpty() && !bResave && !bCompile && sExportDir.IsEmpty() && !bCreateProject;
    const ezString sOutputDir = opt_OutputDir.GetOptionValue(ezCommandLineOption::LogMode::Always);
    const ezBitflags<ezQtEditorApp::StartupFlags> startupFlags = bBackgroundMode ? ezQtEditorApp::StartupFlags::Headless | ezQtEditorApp::StartupFlags::Background : ezQtEditorApp::StartupFlags::Headless;
    ezQtEditorApp::GetSingleton()->StartupEditor(startupFlags, sOutputDir);
    ezQtUiServices::SetHeadless(true);

    QCoreApplication::sendPostedEvents();
    qApp->processEvents();

    EZ_SCOPE_EXIT(ezQtEditorApp::GetSingleton()->ShutdownEditor(); QuitApplication(););

    const ezStringBuilder sProject = opt_Project.GetOptionValue(ezCommandLineOption::LogMode::Always);

    // Project is opened by StartupEditor
    if (!sProject.IsEmpty() && !ezToolsProject::IsProjectOpen())
    {
      ezLog::Error("Failed to open project: {}", sProject);
      SetReturnCode(2);
      return;
    }

    // same for a newly created one - StartupEditor() creates and opens it, so a closed project means it failed
    if (bCreateProject && !ezToolsProject::IsProjectOpen())
    {
      SetReturnCode(5);
      return;
    }

    if (!sTransformProfile.IsEmpty() || bCompile || !sExportDir.IsEmpty() || bCreateProject)
    {
      // before we transform any assets or if specifically asked, make sure the C++ code is built
      {
        ezCppSettings cppSettings;
        if (cppSettings.Load().Succeeded())
        {
          // -recompile exists because BuildCodeIfNecessary() only runs CMake when the solution is missing
          // or its cache is outdated, which does not cover source files being added or removed.
          ezResult res = EZ_SUCCESS;

          if (bRecompile)
          {
            res = ezCppProject::RunCMake(cppSettings);

            if (res.Succeeded())
            {
              res = ezCppProject::CompileSolution(cppSettings);
            }
          }
          else
          {
            res = ezCppProject::BuildCodeIfNecessary(cppSettings);
          }

          if (res.Failed())
          {
            SetReturnCode(3);
            return;
          }

          ezQtEditorApp::GetSingleton()->RestartEngineProcessIfPluginsChanged(true);
        }
      }

      if (!sTransformProfile.IsEmpty() || !sExportDir.IsEmpty())
      {
        // Both steps need the editor to be idle, so they share one handler - and they have to run in this
        // order, because an export picks up whatever the last transform produced.
        bool bWorkPending = true;

        ezQtEditorApp::GetSingleton()->connect(ezQtEditorApp::GetSingleton(), &ezQtEditorApp::IdleEvent, ezQtEditorApp::GetSingleton(), [this, &bWorkPending, &sTransformProfile, &sExportDir]()
          {
          if (!bWorkPending)
            return;

          bWorkPending = false;

          bool bTransformed = false;

          if (!sTransformProfile.IsEmpty())
          {
            const ezUInt32 uiPlatform = ezAssetCurator::GetSingleton()->FindAssetProfileByName(sTransformProfile);

            if (uiPlatform == ezInvalidIndex)
            {
              ezLog::Error("Asset platform config '{0}' is unknown", sTransformProfile);
              SetReturnCode(1);
            }
            else
            {
              // so that a following export writes the assets of the profile that was just transformed,
              // rather than those of whatever profile the project happens to start up with
              ezAssetCurator::GetSingleton()->SetActiveAssetProfileByIndex(uiPlatform);

              ezStatus status = ezAssetCurator::GetSingleton()->TransformAllAssets(ezTransformFlags::TriggeredManually, ezAssetCurator::GetSingleton()->GetAssetProfile(uiPlatform));
              if (status.Failed())
              {
                status.LogFailure();
                SetReturnCode(1);
              }

              bTransformed = true;
            }

            if (opt_SaveProfilingData.GetOptionValue(ezCommandLineOption::LogMode::Always))
            {
              ezActionContext context;
              ezActionManager::ExecuteAction("Engine", "Editor.SaveProfiling", context).IgnoreResult();
            }
          }

          if (!sExportDir.IsEmpty() && GetReturnCode() == 0)
          {
            ezProjectExportOptions options;
            // both already done above: the C++ plugin by the block before the event loop, the assets by
            // the transform step, for the explicitly requested profile
            options.m_bCompileCppPlugin = false;
            options.m_bTransformAssets = !bTransformed;

            const ezStatus status = ezProjectExport::ExportProjectComplete(sExportDir, options);

            if (status.Failed())
            {
              status.LogFailure();
              SetReturnCode(4);
            }
            else
            {
              ezLog::Success("Exported project to '{}'.", sExportDir);
            }
          }

          QApplication::quit(); });
      }
      else
      {
        ezQtEditorApp::GetSingleton()->connect(ezQtEditorApp::GetSingleton(), &ezQtEditorApp::IdleEvent, ezQtEditorApp::GetSingleton(), [this]()
          { QApplication::quit(); });
      }

      const ezInt32 iReturnCode = ezQtEditorApp::GetSingleton()->RunEditor();
      if (iReturnCode != 0)
        SetReturnCode(iReturnCode);
    }
    else if (opt_Resave.GetOptionValue(ezCommandLineOption::LogMode::AlwaysIfSpecified))
    {
      ezQtEditorApp::GetSingleton()->connect(ezQtEditorApp::GetSingleton(), &ezQtEditorApp::IdleEvent, ezQtEditorApp::GetSingleton(), [this]()
        {
        ezAssetCurator::GetSingleton()->ResaveAllAssets("");

        if (opt_SaveProfilingData.GetOptionValue(ezCommandLineOption::LogMode::Always))
        {
          ezActionContext context;
          ezActionManager::ExecuteAction("Engine", "Editor.SaveProfiling", context).IgnoreResult();
          }

        QApplication::quit(); });

      const ezInt32 iReturnCode = ezQtEditorApp::GetSingleton()->RunEditor();
      if (iReturnCode != 0)
        SetReturnCode(iReturnCode);
    }
    else
    {
      ezResult res = m_IPC.ConnectToHostProcess();
      if (res.Succeeded())
      {
        m_IPC.m_Events.AddEventHandler(ezMakeDelegate(&ezEditorProcessorApplication::EventHandlerIPC, this));
        ezQtEditorApp::GetSingleton()->connect(ezQtEditorApp::GetSingleton(), &ezQtEditorApp::IdleEvent, ezQtEditorApp::GetSingleton(), [this]()
          {
          static bool bRecursionBlock = false;
          if (bRecursionBlock)
            return;
          bRecursionBlock = true;

          if (!m_IPC.IsHostAlive())
            QApplication::quit();

          m_IPC.WaitForMessages();

          bRecursionBlock = false; });

        const ezInt32 iReturnCode = ezQtEditorApp::GetSingleton()->RunEditor();
        SetReturnCode(iReturnCode);
      }
      else
      {
        ezLog::Error("Failed to connect with host process");
        this->SetReturnCode(200);
      }
    }
  }

private:
  ezQtEditorApp* m_pEditorApp;
  ezEngineProcessCommunicationChannel m_IPC;
  ezUniquePtr<ezEditorEngineProcessApp> m_pEditorEngineProcessAppDummy;

  bool m_bFailOnError = false;
  // written from every thread that logs
  ezAtomicInteger32 m_iLoggedErrors = 0;
  ezEventSubscriptionID m_LogErrorCounterID = 0;
};

EZ_APPLICATION_ENTRY_POINT(ezEditorProcessorApplication);
