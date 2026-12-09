#include <Player/Player.h>

#include <Core/Input/DeviceTypes/MouseKeyboard.h>
#include <Core/Input/InputManager.h>
#include <Foundation/Configuration/Startup.h>
#include <Foundation/IO/OSFile.h>
#include <Foundation/Logging/Log.h>
#include <Foundation/Utilities/CommandLineOptions.h>

// this injects the main function
EZ_APPLICATION_ENTRY_POINT(ezPlayerApplication);

// these command line options may not all be directly used in ezPlayer, but the ezFallbackGameState reads those options to determine which scene to load
ezCommandLineOptionString opt_Project("_Player", "-project", "Path to the project folder.\nUsually an absolute path, though relative paths will work for projects that are located inside the EZ SDK directory.", "");
ezCommandLineOptionString opt_Scene("_Player", "-scene", "Path to a scene file.\nUsually given relative to the corresponding project data directory where it resides, but can also be given as an absolute path.", "");


ezPlayerApplication::ezPlayerApplication()
  : ezGameApplication("ezPlayer", nullptr) // we don't have a fixed project path in this app, so we need to pass that in a bit later
{
}

ezResult ezPlayerApplication::BeforeCoreSystemsStartup()
{
  // show the command line options, if help is requested
  {
    // since this is a GUI application (not a console app), printf has no effect
    // therefore we have to show the command line options with a message box

    ezStringBuilder cmdHelp;
    if (ezCommandLineOption::LogAvailableOptionsToBuffer(cmdHelp, ezCommandLineOption::LogAvailableModes::IfHelpRequested))
    {
      ezLog::OsMessageBox(cmdHelp);
      SetReturnCode(-1);
      return EZ_FAILURE;
    }
  }

  ezStartup::AddApplicationTag("player");

  EZ_SUCCEED_OR_RETURN(SUPER::BeforeCoreSystemsStartup());

  if (DetermineProjectPath().Succeeded())
  {
    MakeApplicationNameProjectSpecific();
  }

  return EZ_SUCCESS;
}

void ezPlayerApplication::MakeApplicationNameProjectSpecific()
{
  // ":appdata" is ">user/<application name>", so without this every project that ezPlayer runs would
  // share one folder for CVars, window configuration, log and screenshots
  const ezStringView sProjectName = ezPathUtils::GetFileName(m_sAppProjectPath);

  // ">project" (fileserve) has no project name to use
  if (sProjectName.IsEmpty() || m_sAppProjectPath.StartsWith(">"))
    return;

  ezStringBuilder sAppName(GetApplicationName(), "/", sProjectName);
  SetApplicationName(sAppName);
}

ezResult ezPlayerApplication::DetermineProjectPath()
{
  ezStringBuilder sProjectPath = opt_Project.GetOptionValue(ezCommandLineOption::LogMode::FirstTime);

#if EZ_DISABLED(EZ_SUPPORTS_UNRESTRICTED_FILE_ACCESS)
  // We can't specify command line arguments on many platforms so the project must be defined by ezFileserve.
  // ezFileserve must be started with the project special dir set. For example:
  // -specialdirs project ".../ezEngine/Data/Samples/Testing Chambers

  if (sProjectPath.IsEmpty())
  {
    m_sAppProjectPath = ">project";
    return EZ_SUCCESS;
  }
#endif

  if (sProjectPath.IsEmpty() && opt_Scene.GetOptionValue(ezCommandLineOption::LogMode::Never).IsEmpty())
  {
    // An exported project has the binaries in 'Bin' and the project in 'Data/project'.
    // Thus ezPlayer can be started without any options there.
    ezStringBuilder sExportedProject = ezOSFile::GetApplicationDirectory();
    sExportedProject.AppendPath("../Data/project/ezProject");
    sExportedProject.MakeCleanPath();

    if (ezOSFile::ExistsFile(sExportedProject))
    {
      sProjectPath = sExportedProject;
    }
  }

  if (sProjectPath.IsEmpty())
  {
    const ezStringBuilder sScenePath = opt_Scene.GetOptionValue(ezCommandLineOption::LogMode::FirstTime);

    // project path is empty, need to extract it from the scene path

    if (!sScenePath.IsAbsolutePath())
    {
      // scene path is not absolute -> can't extract project path
      m_sAppProjectPath = ezFileSystem::GetSdkRootDirectory();
      SetReturnCode(1);
      return EZ_FAILURE;
    }

    if (ezFileSystem::FindFolderWithSubPath(sProjectPath, sScenePath, "ezProject", "ezSdkRoot.txt").Failed())
    {
      // couldn't find the 'ezProject' file in any parent folder of the scene
      m_sAppProjectPath = ezFileSystem::GetSdkRootDirectory();
      SetReturnCode(1);
      return EZ_FAILURE;
    }
  }
  else if (!ezPathUtils::IsAbsolutePath(sProjectPath))
  {
    // project path is not absolute, so must be relative to the SDK directory
    sProjectPath.Prepend(ezFileSystem::GetSdkRootDirectory(), "/");
  }

  sProjectPath.MakeCleanPath();
  sProjectPath.TrimWordEnd("/ezProject");

  if (sProjectPath.IsEmpty())
  {
    m_sAppProjectPath = ezFileSystem::GetSdkRootDirectory();
    SetReturnCode(1);
    return EZ_FAILURE;
  }

  // store it now, even if it fails, for error reporting
  m_sAppProjectPath = sProjectPath;
  return EZ_SUCCESS;
}
