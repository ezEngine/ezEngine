#include <Core/Configuration/PlatformProfile.h>
#include <EditorFramework/Assets/AssetCurator.h>
#include <EditorFramework/CodeGen/CppProject.h>
#include <EditorFramework/CodeGen/CppSettings.h>
#include <EditorFramework/EditorApp/EditorApp.moc.h>
#include <EditorFramework/Project/ProjectExport.h>
#include <Foundation/Application/Config/FileSystemConfig.h>
#include <Foundation/Containers/HybridArray.h>
#include <Foundation/IO/FileSystem/FileSystem.h>
#include <Foundation/IO/FileSystem/FileWriter.h>
#include <Foundation/IO/OSFile.h>
#include <Foundation/System/EnvironmentVariableUtils.h>
#include <Foundation/System/Process.h>
#include <Foundation/Threading/Lock.h>
#include <Foundation/Threading/Mutex.h>
#include <Foundation/Utilities/ConversionUtils.h>
#include <Foundation/Utilities/Progress.h>
#include <ToolsFoundation/Project/ToolsProject.h>
#include <ToolsFoundation/Utilities/PathPatternFilter.h>

#ifdef BUILDSYSTEM_ENABLE_ZSTD_SUPPORT
#  include <zstd/zstd.h>
#endif

namespace
{
  class ExportLogCollector : public ezLogSystemToBuffer
  {
  public:
    virtual void HandleLogMessage(const ezLoggingEventData& le) override
    {
      ezLogSystemToBuffer::HandleLogMessage(le);

      switch (le.m_EventType)
      {
        case ezLogMsgType::ErrorMsg:
          ++m_uiNumErrors;
          m_sProblems.Append("Error: ", le.m_sText, "\n");
          break;
        case ezLogMsgType::SeriousWarningMsg:
        case ezLogMsgType::WarningMsg:
          ++m_uiNumWarnings;
          m_sProblems.Append("Warning: ", le.m_sText, "\n");
          break;
        default:
          break;
      }
    }

    ezStringBuilder m_sProblems;
    ezUInt32 m_uiNumErrors = 0;
    ezUInt32 m_uiNumWarnings = 0;
  };

  /// All GUIDs that were found so far, and which of those still have to be followed.
  struct ReferencedGuids
  {
    void Add(const ezUuid& guid)
    {
      if (!m_Found.Contains(guid))
      {
        m_Found.Insert(guid);
        m_ToVisit.PushBack(guid);
      }
    }

    ezSet<ezUuid> m_Found;
    ezDynamicArray<ezUuid> m_ToVisit;
  };

  /// Finds everything that looks like '{ xxxxxxxx-xxxx-xxxx-xxxx-xxxxxxxxxxxx }'. Works on text and on binary data.
  void FindGuids(ezArrayPtr<const ezUInt8> content, ReferencedGuids& inout_guids)
  {
    constexpr ezUInt32 uiGuidLength = 40;

    const char* szPos = reinterpret_cast<const char*>(content.GetPtr());
    const char* szEnd = szPos + content.GetCount();

    // memchr, because this has to go through all textures as well
    while (szEnd - szPos >= uiGuidLength && (szPos = static_cast<const char*>(memchr(szPos, '{', szEnd - szPos - uiGuidLength + 1))) != nullptr)
    {
      const char* szStart = szPos;
      const ezStringView sGuid(szStart, uiGuidLength);
      ++szPos;

      if (!ezConversionUtils::IsStringUuid(sGuid))
        continue;

      // IsStringUuid() only checks the separators
      bool bIsGuid = true;
      for (ezUInt32 c = 2; c < uiGuidLength - 2 && bIsGuid; ++c)
      {
        const bool bSeparator = c == 10 || c == 15 || c == 20 || c == 25;
        bIsGuid = bSeparator || ezConversionUtils::HexCharacterToIntValue(static_cast<ezUInt8>(szStart[c])) >= 0;
      }

      if (bIsGuid)
      {
        inout_guids.Add(ezConversionUtils::ConvertStringToUuid(sGuid));
        szPos = szStart + uiGuidLength;
      }
    }
  }

#ifdef BUILDSYSTEM_ENABLE_ZSTD_SUPPORT
  /// Decompresses data that was written with ezCompressedStreamWriterZstd.
  ///
  /// Unlike ezCompressedStreamReaderZstd this doesn't assert on invalid data, but returns EZ_FAILURE.
  ezResult DecompressZstdChunks(ZSTD_DStream* pZstdStream, ezArrayPtr<const ezUInt8> chunks, ezDynamicArray<ezUInt8>& out_decompressed)
  {
    out_decompressed.Clear();
    ZSTD_initDStream(pZstdStream);

    ezUInt8 buffer[1024 * 16];

    // each chunk is stored as [ezUInt16 size][data], a size of zero marks the end
    while (chunks.GetCount() >= sizeof(ezUInt16))
    {
      ezUInt16 uiChunkSize = 0;
      memcpy(&uiChunkSize, chunks.GetPtr(), sizeof(ezUInt16));
      chunks = chunks.GetSubArray(sizeof(ezUInt16));

      if (uiChunkSize == 0)
        return EZ_SUCCESS;

      if (uiChunkSize > chunks.GetCount())
        return EZ_FAILURE;

      ZSTD_inBuffer input = {chunks.GetPtr(), uiChunkSize, 0};
      ZSTD_outBuffer output = {buffer, sizeof(buffer), 0};

      // a full output buffer means that there may be more output, even if all input was consumed
      do
      {
        output.pos = 0;

        if (ZSTD_isError(ZSTD_decompressStream(pZstdStream, &output, &input)))
          return EZ_FAILURE;

        out_decompressed.PushBackRange(ezMakeArrayPtr(buffer, static_cast<ezUInt32>(output.pos)));
      } while (input.pos < input.size || output.pos == output.size);

      chunks = chunks.GetSubArray(uiChunkSize);
    }

    return EZ_FAILURE;
  }

  /// Finds the GUIDs inside all data that was written with ezCompressedStreamWriterZstd.
  ///
  /// Asset outputs store an uncompressed header with a varying size in front of the compressed data,
  /// therefore this searches for the start of the compressed data.
  void FindGuidsInCompressedStreams(ezArrayPtr<const ezUInt8> content, ReferencedGuids& inout_guids)
  {
    constexpr ezUInt8 zstdMagic[4] = {0x28, 0xB5, 0x2F, 0xFD};

    ZSTD_DStream* pZstdStream = nullptr;
    EZ_SCOPE_EXIT(ZSTD_freeDStream(pZstdStream));

    ezDynamicArray<ezUInt8> decompressed;

    // the size of the first chunk is stored in front of the magic number
    ezUInt32 uiPos = sizeof(ezUInt16);

    while (uiPos + sizeof(zstdMagic) <= content.GetCount())
    {
      const void* pFound = memchr(content.GetPtr() + uiPos, zstdMagic[0], content.GetCount() - uiPos - sizeof(zstdMagic) + 1);
      if (pFound == nullptr)
        return;

      uiPos = static_cast<ezUInt32>(static_cast<const ezUInt8*>(pFound) - content.GetPtr());

      if (memcmp(pFound, zstdMagic, sizeof(zstdMagic)) == 0)
      {
        if (pZstdStream == nullptr)
        {
          pZstdStream = ZSTD_createDStream();
        }

        // other files, such as DLLs, can contain the magic number as well, so failure is not an error
        if (DecompressZstdChunks(pZstdStream, content.GetSubArray(uiPos - sizeof(ezUInt16)), decompressed).Succeeded())
        {
          FindGuids(decompressed, inout_guids);
        }
      }

      ++uiPos;
    }
  }
#endif

  ezResult FindGuidsInFile(ezStringView sAbsPath, ReferencedGuids& inout_guids)
  {
    ezOSFile file;
    if (file.Open(sAbsPath, ezFileOpenMode::Read).Failed())
      return EZ_FAILURE;

    ezDynamicArray<ezUInt8> content;
    file.ReadAll(content);

    FindGuids(content, inout_guids);

#ifdef BUILDSYSTEM_ENABLE_ZSTD_SUPPORT
    FindGuidsInCompressedStreams(content, inout_guids);
#endif

    return EZ_SUCCESS;
  }

  /// Adds the bundle and all bundles that it requires, directly or indirectly.
  void CollectRequiredBundles(const ezPluginBundleSet& bundles, const ezString& sBundleName, ezSet<ezString, ezCompareString_NoCase>& inout_bundles)
  {
    if (inout_bundles.Contains(sBundleName))
      return;

    auto it = bundles.m_Plugins.Find(sBundleName);
    if (!it.IsValid())
    {
      ezLog::Warning("The required plugin bundle '{}' doesn't exist, the exported project may not work.", sBundleName);
      return;
    }

    inout_bundles.Insert(sBundleName);

    for (const ezString& sRequired : it.Value().m_RequiredBundles)
    {
      CollectRequiredBundles(bundles, sRequired, inout_bundles);
    }
  }
} // namespace

ezResult ezProjectExport::ClearTargetFolder(const char* szAbsFolderPath)
{
  if (ezOSFile::DeleteFolder(szAbsFolderPath).Failed())
  {
    ezLog::Error("Target folder could not be removed:\n'{}'", szAbsFolderPath);
    return EZ_FAILURE;
  }

  if (ezOSFile::CreateDirectoryStructure(szAbsFolderPath).Failed())
  {
    ezLog::Error("Target folder could not be created:\n'{}'", szAbsFolderPath);
    return EZ_FAILURE;
  }

  return EZ_SUCCESS;
}

ezResult ezProjectExport::ScanFolder(ezSet<ezString>& out_Files, const char* szFolder, const ezPathPatternFilter& filter, ezAssetCurator* pCurator, ezDynamicArray<ezString>* pSceneFiles, ezMap<ezUuid, ExportedAsset>* pExportedAssets, const ezPlatformProfile* pPlatformProfile)
{
  ezStringBuilder sRootFolder = szFolder;
  sRootFolder.Trim("/\\");

  const ezUInt32 uiRootFolderLength = sRootFolder.GetElementCount();

  ezStringBuilder sAbsFilePath, sRelFilePath;

  ezFileSystemIterator it;
  for (it.StartSearch(sRootFolder, ezFileSystemIteratorFlags::ReportFilesAndFoldersRecursive); it.IsValid();)
  {
    if (ezProgress::GetGlobalProgressbar()->WasCanceled())
    {
      ezLog::Warning("Folder scanning canceled by user");
      return EZ_FAILURE;
    }

    it.GetStats().GetFullPath(sAbsFilePath);

    sRelFilePath = sAbsFilePath;
    sRelFilePath.Shrink(uiRootFolderLength, 0); // keep the slash at the front -> useful for the pattern filter

    ezStringBuilder filterRule;

    if (!filter.PassesFilters(sRelFilePath, &filterRule))
    {
      if (it.GetStats().m_bIsDirectory)
      {
        ezLog::Info(" Skipping folder '{}' - doesn't pass filter rule '{}'.", sRelFilePath, filterRule);
        it.SkipFolder();
      }
      else
      {
        ezLog::Info(" Skipping file '{}' - doesn't pass filter rule '{}'.", sRelFilePath, filterRule);
        it.Next();
      }

      continue;
    }

    if (it.GetStats().m_bIsDirectory)
    {
      it.Next();
      continue;
    }

    if (pCurator)
    {
      auto asset = pCurator->FindSubAsset(sAbsFilePath);

      if (asset.isValid() && asset->m_bMainAsset)
      {
        const bool bIsScene = asset->m_pAssetInfo->m_pDocumentTypeDescriptor->m_sDocumentTypeName == "Scene";

        ExportedAsset* pExportedAsset = nullptr;
        if (pExportedAssets)
        {
          pExportedAsset = &(*pExportedAssets)[asset->m_pAssetInfo->m_Info->m_DocumentID];
          pExportedAsset->m_sName = sRelFilePath;
          pExportedAsset->m_sDataDir = sRootFolder;
          pExportedAsset->m_bIsScene = bIsScene;
        }

        // redirect to asset output
        ezAssetDocumentManager* pAssetMan = ezStaticCast<ezAssetDocumentManager*>(asset->m_pAssetInfo->m_pDocumentTypeDescriptor->m_pManager);

        sRelFilePath = pAssetMan->GetRelativeOutputFileName(asset->m_pAssetInfo->m_pDocumentTypeDescriptor, sRootFolder, asset->m_pAssetInfo->m_Path, nullptr, pPlatformProfile);

        sRelFilePath.Prepend("AssetCache/");
        out_Files.Insert(sRelFilePath);

        if (pExportedAsset)
        {
          pExportedAsset->m_OutputFiles.PushBack(sRelFilePath);
        }

        if (pSceneFiles && bIsScene)
        {
          pSceneFiles->PushBack(sRelFilePath);
        }

        for (const ezString& outputTag : asset->m_pAssetInfo->m_Info->m_Outputs)
        {
          sRelFilePath = pAssetMan->GetRelativeOutputFileName(asset->m_pAssetInfo->m_pDocumentTypeDescriptor, sRootFolder, asset->m_pAssetInfo->m_Path, outputTag, pPlatformProfile);

          sRelFilePath.Prepend("AssetCache/");
          out_Files.Insert(sRelFilePath);

          if (pExportedAsset)
          {
            pExportedAsset->m_OutputFiles.PushBack(sRelFilePath);
          }
        }

        it.Next();
        continue;
      }
    }

    out_Files.Insert(sRelFilePath);
    it.Next();
  }

  return EZ_SUCCESS;
}

ezResult ezProjectExport::CopyFiles(const char* szSrcFolder, const char* szDstFolder, const ezSet<ezString>& files, ezProgressRange* pProgressRange)
{
  ezLog::Info("Source folder: {}", szSrcFolder);
  ezLog::Info("Destination folder: {}", szDstFolder);

  ezStringBuilder sSrc, sDst;

  for (auto itFile = files.GetIterator(); itFile.IsValid(); ++itFile)
  {
    if (ezProgress::GetGlobalProgressbar()->WasCanceled())
    {
      ezLog::Info("File copy operation canceled by user.");
      return EZ_FAILURE;
    }

    if (pProgressRange)
    {
      pProgressRange->BeginNextStep(itFile.Key());
    }

    sSrc.Set(szSrcFolder, "/", itFile.Key());
    sDst.Set(szDstFolder, "/", itFile.Key());

    if (ezOSFile::CopyFile(sSrc, sDst).Succeeded())
    {
      ezLog::Info(" Copied: {}", itFile.Key());
    }
    else
    {
      ezLog::Error(" Copy failed: {}", itFile.Key());
    }
  }

  ezLog::Success("Finished copying files to destination '{}'", szDstFolder);
  return EZ_SUCCESS;
}

ezResult ezProjectExport::GatherGeneratedAssetManagerFiles(ezSet<ezString>& out_Files)
{
  ezTempHybridArray<ezString, 4> addFiles;

  for (auto pMan : ezDocumentManager::GetAllDocumentManagers())
  {
    if (auto pAssMan = ezDynamicCast<ezAssetDocumentManager*>(pMan))
    {
      pAssMan->GetAdditionalOutputs(addFiles).AssertSuccess();

      for (const auto& file : addFiles)
      {
        out_Files.Insert(file);
      }

      addFiles.Clear();
    }
  }

  return EZ_SUCCESS;
}

ezResult ezProjectExport::CreateExportFilterFile(const char* szExpectedFile, const char* szFallbackFile)
{
  if (ezFileSystem::ExistsFile(szExpectedFile))
    return EZ_SUCCESS;

  ezStringBuilder src;
  src.Set("#include <", szFallbackFile, ">\n\n\n[EXCLUDE]\n\n// TODO: add exclude patterns\n\n\n[INCLUDE]\n\n//TODO: add include patterns\n\n\n");

  ezFileWriter file;
  if (file.Open(szExpectedFile).Failed())
  {
    ezLog::Error("Failed to open '{}' for writing.", szExpectedFile);
    return EZ_FAILURE;
  }

  file.WriteBytes(src.GetData(), src.GetElementCount()).AssertSuccess();
  return EZ_SUCCESS;
}

ezResult ezProjectExport::ReadExportFilters(ezPathPatternFilter& out_DataFilter, ezPathPatternFilter& out_BinariesFilter, const ezPlatformProfile* pPlatformProfile)
{
  ezStringBuilder sDefine;
  sDefine.SetFormat("PLATFORM_PROFILE_{} 1", pPlatformProfile->GetConfigName());
  sDefine.ToUpper();

  ezTempHybridArray<ezString, 1> ppDefines;
  ppDefines.PushBack(sDefine);

  if (ezProjectExport::CreateExportFilterFile(":project/ProjectData.ezExportFilter", "CommonData.ezExportFilter").Failed())
  {
    ezLog::Error("The file 'ProjectData.ezExportFilter' could not be created.");
    return EZ_FAILURE;
  }

  if (ezProjectExport::CreateExportFilterFile(":project/ProjectBinaries.ezExportFilter", "CommonBinaries.ezExportFilter").Failed())
  {
    ezLog::Error("The file 'ProjectBinaries.ezExportFilter' could not be created.");
    return EZ_FAILURE;
  }

  if (out_DataFilter.ReadConfigFile("ProjectData.ezExportFilter", ppDefines).Failed())
  {
    ezLog::Error("The file 'ProjectData.ezExportFilter' could not be read.");
    return EZ_FAILURE;
  }

  if (out_BinariesFilter.ReadConfigFile("ProjectBinaries.ezExportFilter", ppDefines).Failed())
  {
    ezLog::Error("The file 'ProjectBinaries.ezExportFilter' could not be read.");
    return EZ_FAILURE;
  }

  return EZ_SUCCESS;
}

ezResult ezProjectExport::CreateDataDirectoryDDL(const DirectoryMapping& mapping, const char* szTargetDirectory)
{
  ezApplicationFileSystemConfig cfg;

  ezStringBuilder sPath;

  for (auto itDir = mapping.GetIterator(); itDir.IsValid(); ++itDir)
  {
    const auto& info = itDir.Value();

    if (info.m_sTargetDirRootName == "-")
      continue;

    sPath.Set(">sdk/", info.m_sTargetDirPath);

    auto& ddc = cfg.m_DataDirs.ExpandAndGetRef();
    ddc.m_sDataDirSpecialPath = sPath;
    ddc.m_sRootName = info.m_sTargetDirRootName;
  }

  sPath.Set(szTargetDirectory, "/Data/project/RuntimeConfigs/DataDirectories.ddl");

  if (cfg.Save(sPath).Failed())
  {
    ezLog::Error("Failed to write DataDirectories.ddl file.");
    return EZ_FAILURE;
  }

  return EZ_SUCCESS;
}

ezResult ezProjectExport::GatherAssetLookupTableFiles(DirectoryMapping& mapping, const ezApplicationFileSystemConfig& dirConfig, const ezPlatformProfile* pPlatformProfile)
{
  ezStringBuilder sDataDirPath;

  for (const auto& dataDir : dirConfig.m_DataDirs)
  {
    if (ezFileSystem::ResolveSpecialDirectory(dataDir.m_sDataDirSpecialPath, sDataDirPath).Failed())
    {
      ezLog::Error("Failed to resolve data directory path '{}'", dataDir.m_sDataDirSpecialPath);
      return EZ_FAILURE;
    }

    sDataDirPath.Trim("/\\");

    ezStringBuilder sAidltPath("AssetCache/", pPlatformProfile->GetConfigName(), ".ezAidlt");

    mapping[sDataDirPath].m_Files.Insert(sAidltPath);
  }

  return EZ_SUCCESS;
}

ezResult ezProjectExport::ScanDataDirectories(DirectoryMapping& mapping, const ezApplicationFileSystemConfig& dirConfig, const ezPathPatternFilter& dataFilter, ezDynamicArray<ezString>* pSceneFiles, ezMap<ezUuid, ExportedAsset>* pExportedAssets, const ezPlatformProfile* pPlatformProfile)
{
  ezProgressRange progress("Scanning data directories", dirConfig.m_DataDirs.GetCount(), true);

  ezUInt32 uiDataDirNumber = 1;

  ezStringBuilder sDataDirPath, sDstPath;

  for (const auto& dataDir : dirConfig.m_DataDirs)
  {
    progress.BeginNextStep(dataDir.m_sDataDirSpecialPath);

    if (ezFileSystem::ResolveSpecialDirectory(dataDir.m_sDataDirSpecialPath, sDataDirPath).Failed())
    {
      ezLog::Error("Failed to get special directory '{0}'", dataDir.m_sDataDirSpecialPath);
      return EZ_FAILURE;
    }

    sDataDirPath.Trim("/\\");

    ezProjectExport::DataDirectory& ddInfo = mapping[sDataDirPath];

    if (!dataDir.m_sRootName.IsEmpty())
    {
      sDstPath.Set("Data/", dataDir.m_sRootName);

      ddInfo.m_sTargetDirRootName = dataDir.m_sRootName;
      ddInfo.m_sTargetDirPath = sDstPath;
    }
    else
    {
      sDstPath.SetFormat("Data/Extra{}", uiDataDirNumber);
      ++uiDataDirNumber;

      ddInfo.m_sTargetDirPath = sDstPath;
    }

    EZ_SUCCEED_OR_RETURN(ezProjectExport::ScanFolder(ddInfo.m_Files, sDataDirPath, dataFilter, ezAssetCurator::GetSingleton(), pSceneFiles, pExportedAssets, pPlatformProfile));
  }

  return EZ_SUCCESS;
}

ezResult ezProjectExport::CopyAllFiles(DirectoryMapping& mapping, const char* szTargetDirectory)
{
  ezUInt32 uiTotalFiles = 0;
  for (auto itDir = mapping.GetIterator(); itDir.IsValid(); ++itDir)
    uiTotalFiles += itDir.Value().m_Files.GetCount();

  ezProgressRange range("Copying files", uiTotalFiles, true);

  ezLog::Info("Copying files to target directory '{}'", szTargetDirectory);

  ezStringBuilder sTargetFolder;

  for (auto itDir = mapping.GetIterator(); itDir.IsValid(); ++itDir)
  {
    sTargetFolder.Set(szTargetDirectory, "/", itDir.Value().m_sTargetDirPath);

    if (ezProjectExport::CopyFiles(itDir.Key(), sTargetFolder, itDir.Value().m_Files, &range).Failed())
      return EZ_FAILURE;
  }

  ezLog::Success("Finished copying all files.");
  return EZ_SUCCESS;
}

ezResult ezProjectExport::GatherBinaries(DirectoryMapping& mapping, const ezPathPatternFilter& filter)
{
  ezStringBuilder sAppDir;
  sAppDir = ezOSFile::GetApplicationDirectory();
  sAppDir.MakeCleanPath();
  sAppDir.Trim("/\\");

  ezProjectExport::DataDirectory& ddInfo = mapping[sAppDir];
  ddInfo.m_sTargetDirPath = "Bin";
  ddInfo.m_sTargetDirRootName = "-"; // don't add to data dir config

  if (ezProjectExport::ScanFolder(ddInfo.m_Files, sAppDir, filter, nullptr, nullptr, nullptr, nullptr).Failed())
    return EZ_FAILURE;

  return EZ_SUCCESS;
}

ezString ezProjectExport::FindCustomGameExecutable()
{
  if (!ezFileSystem::ExistsFile(":project/Editor/CppProject.ddl"))
    return {};

  ezCppSettings cppSettings;
  if (cppSettings.Load().Failed() || cppSettings.m_sPluginName.IsEmpty())
    return {};

  // this has to match the name of the application target that the C++ project generation creates
  ezStringBuilder sExeName(cppSettings.m_sPluginName, "Game");

#if EZ_ENABLED(EZ_PLATFORM_WINDOWS)
  sExeName.Append(".exe");
#endif

  ezStringBuilder sExePath = ezOSFile::GetApplicationDirectory();
  sExePath.AppendPath(sExeName);
  sExePath.MakeCleanPath();

  if (!ezOSFile::ExistsFile(sExePath))
  {
    ezLog::Info("The project's game executable '{}' hasn't been built, exporting ezPlayer instead.", sExeName);
    return {};
  }

  return sExeName;
}

ezResult ezProjectExport::CreateLaunchConfig(const ezDynamicArray<ezString>& sceneFiles, const char* szTargetDirectory, ezStringView sCustomGameExecutable)
{
  auto WriteScript = [szTargetDirectory](ezStringView sScriptName, ezStringView sCommand) -> ezResult
  {
    ezStringBuilder sScriptPath;
    sScriptPath.SetFormat("{}/{}.bat", szTargetDirectory, sScriptName);

    ezOSFile file;
    if (file.Open(sScriptPath, ezFileOpenMode::Write).Failed())
    {
      ezLog::Error("Couldn't create '{}'", sScriptPath);
      return EZ_FAILURE;
    }

    return file.Write(sCommand.GetStartPointer(), sCommand.GetElementCount());
  };

  if (!sCustomGameExecutable.IsEmpty())
  {
    // the game executable decides itself which scene to load (see ezGameState::GetStartupOptions()),
    // so a script per scene would be pointless here
    ezStringBuilder cmd;
    cmd.SetFormat("start Bin/{} -project \"Data/project\"", sCustomGameExecutable);

    ezStringBuilder sScriptName("Launch ", ezPathUtils::GetFileName(sCustomGameExecutable));
    return WriteScript(sScriptName, cmd);
  }

  for (const auto& sf : sceneFiles)
  {
    ezStringBuilder cmd;
    cmd.SetFormat("start Bin/ezPlayer.exe -project \"Data/project\" -scene \"{}\"", sf);

    ezStringBuilder sScriptName("Launch ", ezPathUtils::GetFileName(sf));
    EZ_SUCCEED_OR_RETURN(WriteScript(sScriptName, cmd));
  }

  return EZ_SUCCESS;
}

ezResult ezProjectExport::GatherGeneratedAssetFiles(ezSet<ezString>& out_Files, const char* szProjectDirectory)
{
  ezStringBuilder sRoot(szProjectDirectory, "/AssetCache/Generated");

  ezPathPatternFilter filter;
  ezSet<ezString> files;
  EZ_SUCCEED_OR_RETURN(ScanFolder(files, sRoot, filter, nullptr, nullptr, nullptr, nullptr));

  ezStringBuilder sFilePath;

  for (const auto& file : files)
  {
    sFilePath.Set("/AssetCache/Generated", file);
    out_Files.Insert(sFilePath);
  }

  return EZ_SUCCESS;
}

void ezProjectExport::AddPackageDependenciesToFileList(DirectoryMapping& ref_fileList, const ezMap<ezUuid, ExportedAsset>& exportedAssets)
{
  auto knownAssets = ezAssetCurator::GetSingleton()->GetKnownAssets();

  ezStringBuilder sAbsPath, sRelPath;

  for (auto it = knownAssets->GetIterator(); it.IsValid(); ++it)
  {
    const ezAssetInfo* pAssetInfo = it.Value();
    if (pAssetInfo->m_Info == nullptr)
      continue;

    // the export filter excluded this asset, so its dependencies aren't needed either
    if (!exportedAssets.Contains(it.Key()))
      continue;

    for (const ezString& dep : pAssetInfo->m_Info->m_PackageDependencies)
    {
      // GUIDs reference other assets which ScanFolder already handles via the asset curator
      if (ezConversionUtils::IsStringUuid(dep))
        continue;

      if (ezFileSystem::ResolvePath(dep, &sAbsPath, nullptr).Failed())
        continue;

      sAbsPath.MakeCleanPath();

      // Find which data directory this file belongs to and add it directly to that directory's file list
      for (auto itDir = ref_fileList.GetIterator(); itDir.IsValid(); ++itDir)
      {
        if (sAbsPath.StartsWith_NoCase(itDir.Key()))
        {
          sRelPath = sAbsPath;
          sRelPath.Shrink(itDir.Key().GetElementCount(), 0); // keeps the leading slash
          itDir.Value().m_Files.Insert(sRelPath);
          break;
        }
      }
    }
  }
}

ezResult ezProjectExport::RemoveUnusedAssets(DirectoryMapping& ref_fileList, ezMap<ezUuid, ExportedAsset>& ref_exportedAssets, const ezPlatformProfile* pPlatformProfile)
{
  if (!ezFileSystem::ExistsFile(":project/ProjectRoots.ezExportFilter"))
  {
    ezLog::Info("The project has no 'ProjectRoots.ezExportFilter', exporting all assets, whether they are used or not.");
    return EZ_SUCCESS;
  }

  ezPathPatternFilter rootFilter;
  {
    ezStringBuilder sDefine;
    sDefine.SetFormat("PLATFORM_PROFILE_{} 1", pPlatformProfile->GetConfigName());
    sDefine.ToUpper();

    ezTempHybridArray<ezString, 1> ppDefines;
    ppDefines.PushBack(sDefine);

    if (rootFilter.ReadConfigFile("ProjectRoots.ezExportFilter", ppDefines).Failed())
    {
      ezLog::Error("The file 'ProjectRoots.ezExportFilter' could not be read.");
      return EZ_FAILURE;
    }
  }

  // GUIDs of assets and sub-assets that are referenced from anywhere
  ReferencedGuids referenced;

  auto knownSubAssets = ezAssetCurator::GetSingleton()->GetKnownSubAssets();

  // roots from the manual list
  for (const ezPathPattern& pattern : rootFilter.m_IncludePatterns)
  {
    // the filter puts a slash in front of everything that doesn't start with a wildcard
    ezStringView sGuid = pattern.m_sString;
    sGuid.TrimWordStart("/");

    if (ezConversionUtils::IsStringUuid(sGuid))
    {
      const ezUuid guid = ezConversionUtils::ConvertStringToUuid(sGuid);

      if (!knownSubAssets->Contains(guid))
      {
        ezLog::Warning("'ProjectRoots.ezExportFilter': There is no asset with the GUID '{}'.", sGuid);
      }

      referenced.Add(guid);
      continue;
    }

    bool bAnyMatch = false;
    for (auto it : ref_exportedAssets)
    {
      if (pattern.Matches(it.Value().m_sName))
      {
        referenced.Add(it.Key());
        bAnyMatch = true;
      }
    }

    if (!bAnyMatch)
    {
      ezLog::Warning("'ProjectRoots.ezExportFilter': No exported asset matches '{}'.", pattern.m_sString);
    }
  }

  for (auto it : ref_exportedAssets)
  {
    if (it.Value().m_bIsScene)
    {
      referenced.Add(it.Key());
    }
  }

  // roots from the exported files that are not assets: DLLs, configs, scripts, ...
  ezSet<ezString> scannedFiles;
  ezStringBuilder sAbsPath;

  auto ScanFile = [&](ezStringView sPath) -> ezResult
  {
    if (ezProgress::GetGlobalProgressbar()->WasCanceled())
    {
      ezLog::Warning("Searching for used assets canceled by user");
      return EZ_FAILURE;
    }

    if (scannedFiles.Contains(sPath))
      return EZ_SUCCESS;

    scannedFiles.Insert(sPath);

    if (FindGuidsInFile(sPath, referenced).Failed())
    {
      ezLog::Error("Failed to read '{}' to look for used assets.", sPath);
      return EZ_FAILURE;
    }

    return EZ_SUCCESS;
  };

  for (auto itDir : ref_fileList)
  {
    for (const ezString& sFile : itDir.Value().m_Files)
    {
      ezStringView sRelPath = sFile;
      sRelPath.Trim("/");

      // The lookup tables contain the GUIDs of all assets, and the outputs of the assets are only scanned once an asset is known to be used.
      // Generated files don't belong to an asset and are always exported.
      if (sRelPath.StartsWith_NoCase("AssetCache/") && !sRelPath.StartsWith_NoCase("AssetCache/Generated/"))
        continue;

      sAbsPath.Set(itDir.Key(), "/", sRelPath);
      EZ_SUCCEED_OR_RETURN(ScanFile(sAbsPath));
    }
  }

  // follow the package dependencies
  ezSet<ezUuid> usedAssets;
  {
    while (!referenced.m_ToVisit.IsEmpty())
    {
      const ezUuid guid = referenced.m_ToVisit.PeekBack();
      referenced.m_ToVisit.PopBack();

      const ezSubAsset* pSubAsset = nullptr;
      if (!knownSubAssets->TryGetValue(guid, pSubAsset))
        continue; // some other GUID

      const ezAssetInfo* pAssetInfo = pSubAsset->m_pAssetInfo;
      if (pAssetInfo == nullptr || pAssetInfo->m_Info == nullptr)
        continue;

      // a sub-asset is stored in the output of its main asset
      const ezUuid mainGuid = pAssetInfo->m_Info->m_DocumentID;

      if (usedAssets.Contains(mainGuid))
        continue;

      if (!ref_exportedAssets.Contains(mainGuid))
      {
        ezLog::Info("Asset '{}' is referenced, but the export filter excludes it.", pAssetInfo->m_Path.GetDataDirParentRelativePath());
        usedAssets.Insert(mainGuid); // only to report it once
        continue;
      }

      usedAssets.Insert(mainGuid);

      // The dependencies in the asset header can be outdated, if the document wasn't saved since the code that gathers them has changed.
      // They also don't include assets that are only mentioned in code, for example in an AngelScript asset.
      // Therefore also use what the output references.
      const ExportedAsset& exportedAsset = ref_exportedAssets[mainGuid];
      for (const ezString& sFile : exportedAsset.m_OutputFiles)
      {
        sAbsPath.Set(exportedAsset.m_sDataDir, "/", sFile);

        // copying the file reports an error, if it is missing
        if (ezOSFile::ExistsFile(sAbsPath))
        {
          EZ_SUCCEED_OR_RETURN(ScanFile(sAbsPath));
        }
      }

      for (const ezString& dep : pAssetInfo->m_Info->m_PackageDependencies)
      {
        if (ezConversionUtils::IsStringUuid(dep))
        {
          referenced.Add(ezConversionUtils::ConvertStringToUuid(dep));
        }
        else if (ezFileSystem::ResolvePath(dep, &sAbsPath, nullptr).Succeeded() && ezOSFile::ExistsFile(sAbsPath))
        {
          // AddPackageDependenciesToFileList() exports this file, even if the filter excludes it
          sAbsPath.MakeCleanPath();
          EZ_SUCCEED_OR_RETURN(ScanFile(sAbsPath));
        }
      }
    }
  }

  // remove everything else
  ezUInt32 uiNumRemoved = 0;
  ezUInt64 uiBytesRemoved = 0;

  for (auto it = ref_exportedAssets.GetIterator(); it.IsValid();)
  {
    if (usedAssets.Contains(it.Key()))
    {
      ++it;
      continue;
    }

    const ExportedAsset& asset = it.Value();
    ezUInt64 uiAssetSize = 0;

    for (const ezString& sFile : asset.m_OutputFiles)
    {
      sAbsPath.Set(asset.m_sDataDir, "/", sFile);

      ezFileStats stats;
      if (ezOSFile::GetFileStats(sAbsPath, stats).Succeeded())
      {
        uiAssetSize += stats.m_uiFileSize;
      }

      ref_fileList[asset.m_sDataDir].m_Files.Remove(sFile);
    }

    ezLog::Info(" Skipping unused asset '{}' ({}).", asset.m_sName, ezArgFileSize(uiAssetSize));

    ++uiNumRemoved;
    uiBytesRemoved += uiAssetSize;

    it = ref_exportedAssets.Remove(it);
  }

  ezLog::Info("Skipped {} unused assets ({}), {} assets are used.", uiNumRemoved, ezArgFileSize(uiBytesRemoved), ref_exportedAssets.GetCount());
  return EZ_SUCCESS;
}

ezStatus ezProjectExport::FindPostExportScript(ezString& out_sScriptFile)
{
  out_sScriptFile.Clear();

#if EZ_ENABLED(EZ_PLATFORM_WINDOWS)
  const char* extensions[] = {"py", "ps1"};
#else
  const char* extensions[] = {"sh", "py", "ps1"};
#endif

  ezStringBuilder sScriptFile;

  for (const char* szExtension : extensions)
  {
    sScriptFile.Set(ezToolsProject::GetSingleton()->GetProjectDirectory(), "/Editor/PostExport.", szExtension);
    sScriptFile.MakeCleanPath();

    if (!ezOSFile::ExistsFile(sScriptFile))
      continue;

    if (!out_sScriptFile.IsEmpty())
    {
      return ezStatus(ezFmt("There are multiple post-export scripts: '{}' and '{}'. Only one may exist per platform.", out_sScriptFile, sScriptFile));
    }

    out_sScriptFile = sScriptFile;
  }

  return ezStatus(EZ_SUCCESS);
}

ezResult ezProjectExport::RunPostExportScript(ezStringView sScriptFile, ezStringView sTargetDirectory)
{
  ezProgressRange progress("Running post-export script", 1, false);
  progress.BeginNextStep(ezPathUtils::GetFileNameAndExtension(sScriptFile));

  ezStringBuilder sScript = sScriptFile;
  sScript.MakePathSeparatorsNative();

  ezStringBuilder sTargetDir = sTargetDirectory;
  sTargetDir.MakePathSeparatorsNative();

  ezStringBuilder sProjectDir = ezToolsProject::GetSingleton()->GetProjectDirectory();
  sProjectDir.MakePathSeparatorsNative();

  ezProcessOptions po;
  po.m_sWorkingDirectory = sTargetDir;

  const ezStringView sExtension = ezPathUtils::GetFileExtension(sScript);

#if EZ_ENABLED(EZ_PLATFORM_WINDOWS)
  if (sExtension.IsEqual_NoCase("ps1"))
  {
    po.m_sProcess = "powershell.exe";
    po.m_Arguments.PushBack("-NoProfile");
    po.m_Arguments.PushBack("-NonInteractive");
    po.m_Arguments.PushBack("-ExecutionPolicy");
    po.m_Arguments.PushBack("Bypass");
    po.m_Arguments.PushBack("-File");
  }
  else if (sExtension.IsEqual_NoCase("py"))
  {
    po.m_sProcess = "python";
  }
#else
  if (sExtension.IsEqual_NoCase("ps1"))
  {
    po.m_sProcess = "pwsh";
    po.m_Arguments.PushBack("-NoProfile");
    po.m_Arguments.PushBack("-NonInteractive");
    po.m_Arguments.PushBack("-File");
  }
  else if (sExtension.IsEqual_NoCase("py"))
  {
    po.m_sProcess = "python3";
  }
  else
  {
    po.m_sProcess = "bash";
  }
#endif

  po.m_Arguments.PushBack(sScript);

  struct OutputLine
  {
    ezString m_sText;
    bool m_bIsError = false;
  };

  // The callbacks run on separate threads, where a log message wouldn't end up in the thread-local export log.
  ezMutex outputMutex;
  ezDynamicArray<OutputLine> output;

  auto AddLine = [&](ezStringView sLine, bool bIsError)
  {
    ezStringBuilder sText = sLine;
    sText.Trim("\r\n");

    if (sText.IsEmpty())
      return;

    EZ_LOCK(outputMutex);
    auto& line = output.ExpandAndGetRef();
    line.m_sText = sText;
    line.m_bIsError = bIsError;
  };

  po.m_onStdOut = [&](ezStringView sLine)
  { AddLine(sLine, false); };
  po.m_onStdError = [&](ezStringView sLine)
  { AddLine(sLine, true); };

  ezLog::Info("Running post-export script '{}'", sScript);

  // ezProcessOptions can't specify the environment of the process, it inherits the one from this process
  ezEnvironmentVariableUtils::SetValueString("EZ_EXPORT_DIR", sTargetDir).IgnoreResult();
  ezEnvironmentVariableUtils::SetValueString("EZ_PROJECT_DIR", sProjectDir).IgnoreResult();
  ezEnvironmentVariableUtils::SetValueString("EZ_ASSET_PROFILE", ezAssetCurator::GetSingleton()->GetActiveAssetProfile()->GetConfigName()).IgnoreResult();

  ezInt32 iExitCode = 0;
  const ezResult launchResult = ezProcess::Execute(po, &iExitCode);

  ezEnvironmentVariableUtils::UnsetVariable("EZ_EXPORT_DIR").IgnoreResult();
  ezEnvironmentVariableUtils::UnsetVariable("EZ_PROJECT_DIR").IgnoreResult();
  ezEnvironmentVariableUtils::UnsetVariable("EZ_ASSET_PROFILE").IgnoreResult();

  for (const OutputLine& line : output)
  {
    if (line.m_bIsError)
      ezLog::Warning("{}", line.m_sText);
    else
      ezLog::Info("{}", line.m_sText);
  }

  if (launchResult.Failed())
  {
    ezLog::Error("Failed to start '{}' for the post-export script.", po.m_sProcess);
    return EZ_FAILURE;
  }

  if (iExitCode != 0)
  {
    ezLog::Error("The post-export script failed with exit code {}.", iExitCode);
    return EZ_FAILURE;
  }

  return EZ_SUCCESS;
}

ezStatus ezProjectExport::ExportProjectComplete(ezStringView sTargetDirectory, const ezProjectExportOptions& options, ezProjectExportReport* out_pReport)
{
  if (sTargetDirectory.IsEmpty())
    return ezStatus("No target directory given.");

  if (!ezPathUtils::IsAbsolutePath(sTargetDirectory))
    return ezStatus(ezFmt("The target directory '{}' is not an absolute path.", sTargetDirectory));

  const ezString sTargetDir = sTargetDirectory;

  ExportLogCollector logCollector;
  ezStatus result = ezStatus(EZ_SUCCESS);
  ezUInt32 uiNumFiles = 0;
  ezUInt64 uiTotalBytes = 0;

  {
    ezLogSystemScope logScope(out_pReport != nullptr ? static_cast<ezLogInterface*>(&logCollector) : ezLog::GetThreadLocalLogSystem());

    // checked first, so that an invalid setup is reported before anything was built or deleted
    ezString sPostExportScript;
    if (options.m_bRunPostExportScript)
    {
      result = FindPostExportScript(sPostExportScript);
    }

    if (result.Succeeded() && options.m_bCompileCppPlugin)
    {
      // Does nothing if the project has no C++ code at all. Failing here would leave the export with
      // binaries that don't match the code, so it is not something to continue past.
      if (ezCppProject::EnsureCppPluginReady().Failed())
      {
        result = ezStatus("Building the project's C++ plugin failed.");
      }
    }

    if (result.Succeeded() && options.m_bTransformAssets)
    {
      const ezStatus stat = ezAssetCurator::GetSingleton()->TransformAllAssets();

      if (stat.Failed())
      {
        result = ezStatus(ezFmt("Transforming all assets failed: {}", stat.GetMessageString()));
      }
    }

    if (result.Succeeded())
    {
      if (ezProjectExport::ExportProject(sTargetDir, ezAssetCurator::GetSingleton()->GetActiveAssetProfile(), ezQtEditorApp::GetSingleton()->GetFileSystemConfig()).Failed())
      {
        result = ezStatus("Project export failed.");
      }
    }

    if (result.Succeeded() && !sPostExportScript.IsEmpty())
    {
      if (RunPostExportScript(sPostExportScript, sTargetDir).Failed())
      {
        result = ezStatus("The post-export script failed. The exported files are still in the target directory.");
      }
    }

    // done after the post-export script, which may have removed or added files
    if (result.Succeeded())
    {
      ezFileSystemIterator it;
      for (it.StartSearch(sTargetDir, ezFileSystemIteratorFlags::ReportFilesRecursive); it.IsValid(); it.Next())
      {
        ++uiNumFiles;
        uiTotalBytes += it.GetStats().m_uiFileSize;
      }

      ezLog::Success("Exported {} files, {}.", uiNumFiles, ezArgFileSize(uiTotalBytes));
    }
  }

  if (out_pReport != nullptr)
  {
    out_pReport->m_sLog = logCollector.m_sBuffer;
    out_pReport->m_sProblems = logCollector.m_sProblems;
    out_pReport->m_uiNumErrors = logCollector.m_uiNumErrors;
    out_pReport->m_uiNumWarnings = logCollector.m_uiNumWarnings;
    out_pReport->m_uiNumFiles = uiNumFiles;
    out_pReport->m_uiTotalBytes = uiTotalBytes;
  }

  return result;
}

ezResult ezProjectExport::ExportProject(const char* szTargetDirectory, const ezPlatformProfile* pPlatformProfile, const ezApplicationFileSystemConfig& dataDirs)
{
  ezProgressRange mainProgress("Export Project", 8, true);
  mainProgress.SetStepWeighting(0, 0.05f); // Preparing output folder
  mainProgress.SetStepWeighting(1, 0.05f); // Generating special files
  mainProgress.SetStepWeighting(2, 0.10f); // Scanning data directories
  mainProgress.SetStepWeighting(3, 0.05f); // Gathering binaries
  mainProgress.SetStepWeighting(4, 0.05f); // Removing unused assets
  mainProgress.SetStepWeighting(5, 1.0f);  // Copying files
  mainProgress.SetStepWeighting(6, 0.01f); // Writing data directory config
  mainProgress.SetStepWeighting(7, 0.01f); // Finish up

  ezStringBuilder sProjectRootDir;
  ezTempHybridArray<ezString, 16> sceneFiles;
  ezMap<ezUuid, ExportedAsset> exportedAssets;
  ezProjectExport::DirectoryMapping fileList;

  ezPathPatternFilter dataFilter;
  ezPathPatternFilter binariesFilter;

  const ezString sCustomGameExecutable = ezProjectExport::FindCustomGameExecutable();

  // 0
  {
    mainProgress.BeginNextStep("Preparing output folder");
    EZ_SUCCEED_OR_RETURN(ezProjectExport::ClearTargetFolder(szTargetDirectory));
  }

  // 0
  {
    ezFileSystem::ResolveSpecialDirectory(">project", sProjectRootDir).AssertSuccess();
    sProjectRootDir.Trim("/\\");

    EZ_SUCCEED_OR_RETURN(ezProjectExport::GatherAssetLookupTableFiles(fileList, dataDirs, pPlatformProfile));
    EZ_SUCCEED_OR_RETURN(ezProjectExport::ReadExportFilters(dataFilter, binariesFilter, pPlatformProfile));
    EZ_SUCCEED_OR_RETURN(ezProjectExport::GatherGeneratedAssetFiles(fileList[sProjectRootDir].m_Files, sProjectRootDir));
  }

  // 1
  {
    mainProgress.BeginNextStep("Generating special files");
    EZ_SUCCEED_OR_RETURN(ezProjectExport::GatherGeneratedAssetManagerFiles(fileList[sProjectRootDir].m_Files));
  }

  // 2
  {
    mainProgress.BeginNextStep("Scanning data directories");
    EZ_SUCCEED_OR_RETURN(ezProjectExport::ScanDataDirectories(fileList, dataDirs, dataFilter, &sceneFiles, &exportedAssets, pPlatformProfile));
  }

  // 3
  {
    // by default all DLLs are excluded by CommonBinaries.ezExportFilter
    // we want to override this for all the runtime DLLs and indirect DLL dependencies
    // so we add those to the 'include filter'

    const ezPluginBundleSet& bundles = ezQtEditorApp::GetSingleton()->GetPluginBundles();

    // the project's plugin selection only stores what the user selected, not what those bundles require
    ezSet<ezString, ezCompareString_NoCase> usedBundles;
    for (auto it : bundles.m_Plugins)
    {
      if (it.Value().m_bSelected)
      {
        CollectRequiredBundles(bundles, it.Key(), usedBundles);
      }
    }

    for (auto it : bundles.m_Plugins)
    {
      if (!usedBundles.Contains(it.Key()))
        continue;

      for (const auto& dep : it.Value().m_PackageDependencies)
      {
        binariesFilter.AddFilter(dep, true);
      }

#if EZ_ENABLED(EZ_COMPILE_FOR_DEBUG)
      for (const auto& dep : it.Value().m_PackageDependenciesDebug)
      {
        binariesFilter.AddFilter(dep, true);
      }
#elif EZ_ENABLED(EZ_COMPILE_FOR_DEVELOPMENT)
      for (const auto& dep : it.Value().m_PackageDependenciesDev)
      {
        binariesFilter.AddFilter(dep, true);
      }
#else
      for (const auto& dep : it.Value().m_PackageDependenciesShipping)
      {
        binariesFilter.AddFilter(dep, true);
      }
#endif
      for (const auto& dep : it.Value().m_RuntimePlugins)
      {
        ezStringBuilder tmp = dep;

#if EZ_ENABLED(EZ_PLATFORM_WINDOWS)
        tmp.Append(".dll");
#elif EZ_ENABLED(EZ_PLATFORM_LINUX)
        tmp.Append(".so");
#else
#  error "Platform not implemented"
#endif

        binariesFilter.AddFilter(tmp, true);
      }
    }

    if (!sCustomGameExecutable.IsEmpty())
    {
      // the export filters exclude all executables by default, so the project's own game executable
      // has to be added explicitly, and ezPlayer isn't needed anymore
      ezStringBuilder sPattern("/", sCustomGameExecutable);
      binariesFilter.AddFilter(sPattern, true);

      for (ezUInt32 i = binariesFilter.m_IncludePatterns.GetCount(); i > 0; --i)
      {
        if (binariesFilter.m_IncludePatterns[i - 1].m_sString.IsEqual_NoCase("/ezPlayer.exe"))
        {
          binariesFilter.m_IncludePatterns.RemoveAtAndCopy(i - 1);
        }
      }

      ezLog::Info("Exporting '{}' as the game executable, ezPlayer is not exported.", sCustomGameExecutable);
    }

    mainProgress.BeginNextStep("Gathering binaries");
    EZ_SUCCEED_OR_RETURN(ezProjectExport::GatherBinaries(fileList, binariesFilter));
  }

  // 4
  {
    // needs the final list of binaries, because those reference assets as well
    mainProgress.BeginNextStep("Removing unused assets");
    EZ_SUCCEED_OR_RETURN(ezProjectExport::RemoveUnusedAssets(fileList, exportedAssets, pPlatformProfile));
    ezProjectExport::AddPackageDependenciesToFileList(fileList, exportedAssets);
  }

  // 5
  {
    mainProgress.BeginNextStep("Copying files");
    EZ_SUCCEED_OR_RETURN(ezProjectExport::CopyAllFiles(fileList, szTargetDirectory));
  }

  // 6
  {
    mainProgress.BeginNextStep("Writing data directory config");
    EZ_SUCCEED_OR_RETURN(ezProjectExport::CreateDataDirectoryDDL(fileList, szTargetDirectory));
  }

  // 7
  {
    mainProgress.BeginNextStep("Finishing up");

    EZ_SUCCEED_OR_RETURN(ezProjectExport::CreateLaunchConfig(sceneFiles, szTargetDirectory, sCustomGameExecutable));
  }

  return EZ_SUCCESS;
}
