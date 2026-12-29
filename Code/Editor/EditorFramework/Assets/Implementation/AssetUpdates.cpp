#include <EditorFramework/EditorFrameworkPCH.h>

#include <EditorFramework/Assets/AssetCurator.h>
#include <EditorFramework/EditorApp/EditorApp.moc.h>
#include <Foundation/Algorithm/HashStream.h>
#include <Foundation/IO/FileSystem/FileReader.h>
#include <Foundation/IO/OSFile.h>
#include <GuiFoundation/UIServices/ImageCache.moc.h>
#include <ToolsFoundation/FileSystem/FileSystemModel.h>

////////////////////////////////////////////////////////////////////////
// ezAssetCurator Asset Hashing and Status Updates
////////////////////////////////////////////////////////////////////////

ezAssetInfo::TransformState ezAssetCurator::HashAsset(ezUInt64 uiSettingsHash, const ezHybridArray<ezString, 16>& assetTransformDeps, const ezHybridArray<ezString, 16>& assetThumbnailDeps, const ezHybridArray<ezString, 16>& assetPackageDeps, ezSet<ezString>& missingTransformDeps, ezSet<ezString>& missingThumbnailDeps, ezSet<ezString>& missingPackageDeps, ezUInt64& out_AssetHash, ezUInt64& out_ThumbHash, ezUInt64& out_PackageHash, bool bForce, const HashingStack* pHashingStack)
{
  CURATOR_PROFILE("HashAsset");
  ezStringBuilder tmp;
  ezAssetInfo::TransformState state = ezAssetInfo::Unknown;
  {
    // hash of the main asset file
    out_AssetHash = uiSettingsHash;
    out_ThumbHash = uiSettingsHash;
    out_PackageHash = uiSettingsHash;

    // Iterate dependencies
    for (const auto& dep : assetTransformDeps)
    {
      ezString sPath = dep;
      if (!AddAssetHash(sPath, ezDependencyFlags::Transform, out_AssetHash, out_ThumbHash, out_PackageHash, bForce, pHashingStack))
      {
        missingTransformDeps.Insert(sPath);
      }
    }

    for (const auto& dep : assetThumbnailDeps)
    {
      ezString sPath = dep;
      if (!AddAssetHash(sPath, ezDependencyFlags::Thumbnail, out_AssetHash, out_ThumbHash, out_PackageHash, bForce, pHashingStack))
      {
        missingThumbnailDeps.Insert(sPath);
      }
    }

    for (const auto& dep : assetPackageDeps)
    {
      ezString sPath = dep;
      if (!AddAssetHash(sPath, ezDependencyFlags::Package, out_AssetHash, out_ThumbHash, out_PackageHash, bForce, pHashingStack))
      {
        missingPackageDeps.Insert(sPath);
      }
    }
  }

  // The checks are ordered by priority, the last one that applies determines the state. A missing transform dependency comes last,
  // as it prevents the transform and is often also a package dependency (e.g. a base material).
  if (!missingThumbnailDeps.IsEmpty())
  {
    out_ThumbHash = 0;
    state = ezAssetInfo::MissingThumbnailDependency;
  }
  if (!missingPackageDeps.IsEmpty())
  {
    out_AssetHash = 0;
    out_ThumbHash = 0;
    state = ezAssetInfo::MissingPackageDependency;
  }
  if (!missingTransformDeps.IsEmpty())
  {
    out_AssetHash = 0;
    out_ThumbHash = 0;
    state = ezAssetInfo::MissingTransformDependency;
  }

  return state;
}

bool ezAssetCurator::HashingStack::Contains(const ezUuid& assetGuid) const
{
  for (const HashingStack* pEntry = this; pEntry != nullptr; pEntry = pEntry->m_pParent)
  {
    if (pEntry->m_AssetGuid == assetGuid)
      return true;
  }

  return false;
}

bool ezAssetCurator::AddAssetHash(ezString& sPath, ezBitflags<ezDependencyFlags> dependencyType, ezUInt64& out_AssetHash, ezUInt64& out_ThumbHash, ezUInt64& out_PackageHash, bool bForce, const HashingStack* pHashingStack)
{
  if (sPath.IsEmpty())
    return true;

  if (ezConversionUtils::IsStringUuid(sPath))
  {
    const ezUuid guid = ezConversionUtils::ConvertStringToUuid(sPath);

    // Package dependencies are allowed to form cycles (e.g. two scenes that transition into each other, or a prefab that spawns itself),
    // whereas cycles through transform and thumbnail dependencies are rejected by CheckForCircularDependencies.
    // If a package dependency leads back to an asset that is currently being hashed, it is skipped and counted as present.
    // This only affects the package hash of the assets in the cycle, which is never written to disk. The asset and thumbnail hashes
    // don't include package hashes, so they stay deterministic.
    if (dependencyType == ezDependencyFlags::Package && pHashingStack != nullptr)
    {
      // The stack contains main assets, the dependency may be a sub-asset.
      ezUuid mainAssetGuid = guid;
      {
        EZ_LOCK(m_CuratorMutex);
        if (auto it = m_KnownSubAssets.Find(guid); it.IsValid())
        {
          mainAssetGuid = it.Value().m_pAssetInfo->m_Info->m_DocumentID;
        }
      }

      if (pHashingStack->Contains(mainAssetGuid))
        return true;
    }

    ezUInt64 assetHash = 0;
    ezUInt64 thumbHash = 0;
    ezUInt64 packageHash = 0;
    ezAssetInfo::TransformState state = UpdateAssetTransformState(guid, assetHash, thumbHash, packageHash, bForce, pHashingStack);
    if (state == ezAssetInfo::Unknown || state == ezAssetInfo::MissingTransformDependency || state == ezAssetInfo::MissingThumbnailDependency || state == ezAssetInfo::MissingPackageDependency || state == ezAssetInfo::CircularDependency)
    {
      ezLog::Error("Failed to hash dependency asset '{0}'", sPath);
      return false;
    }

    for (ezDependencyFlags::Enum dep : dependencyType)
    {
      switch (dep)
      {
        case ezDependencyFlags::Thumbnail:
          out_ThumbHash += thumbHash;
          break;
        case ezDependencyFlags::Transform:
          out_AssetHash += assetHash;
          break;
        case ezDependencyFlags::Package:
          out_PackageHash += packageHash;
          break;
        default:
          break;
      }
    }
    return true;
  }

  if (!ezQtEditorApp::GetSingleton()->MakeDataDirectoryRelativePathAbsolute(sPath))
  {
    if (sPath.EndsWith(".color"))
    {
      // TODO: detect non-file assets and skip already in dependency gather function.
      return true;
    }
    ezLog::Error("Failed to make path absolute '{0}'", sPath);
    return false;
  }

  ezFileStatus fileStatus;
  ezResult res = ezFileSystemModel::GetSingleton()->HashFile(sPath, fileStatus);
  if (res.Failed())
  {
    return false;
  }

  for (ezDependencyFlags::Enum dep : dependencyType)
  {
    switch (dep)
    {
      case ezDependencyFlags::Thumbnail:
        out_ThumbHash += fileStatus.m_uiHash;
        break;
      case ezDependencyFlags::Transform:
        out_AssetHash += fileStatus.m_uiHash;
        break;
      case ezDependencyFlags::Package:
        out_PackageHash += fileStatus.m_uiHash;
        break;
      default:
        break;
    }
  }
  return true;
}

static ezResult PatchAssetGuid(ezStringView sAbsFilePath, ezUuid oldGuid, ezUuid newGuid)
{
  const ezDocumentTypeDescriptor* pTypeDesc = nullptr;
  if (ezDocumentManager::FindDocumentTypeFromPath(sAbsFilePath, true, pTypeDesc).Failed())
    return EZ_FAILURE;

  ezUInt32 uiTries = 0;

  ezStringBuilder sTemp;
  ezStringBuilder sTempTarget = ezOSFile::GetTempDataFolder();
  sTempTarget.AppendPath(ezPathUtils::GetFileNameAndExtension(sAbsFilePath));
  sTempTarget.ChangeFileName(ezConversionUtils::ToString(newGuid, sTemp));

  sTemp = sAbsFilePath;
  while (pTypeDesc->m_pManager->CloneDocument(sTemp, sTempTarget, newGuid).Failed())
  {
    if (uiTries >= 5)
      return EZ_FAILURE;

    ezThreadUtils::Sleep(ezTime::MakeFromMilliseconds(50 * (uiTries + 1)));
    uiTries++;
  }

  ezResult res = ezOSFile::CopyFile(sTempTarget, sAbsFilePath);
  ezOSFile::DeleteFile(sTempTarget).IgnoreResult();
  return res;
}

ezResult ezAssetCurator::EnsureAssetInfoUpdated(const ezDataDirPath& absFilePath, const ezFileStatus& stat, bool bForce)
{
  CURATOR_PROFILE(absFilePath);

  ezFileSystemModel* pFiles = ezFileSystemModel::GetSingleton();

  // Read document info outside the lock
  ezUniquePtr<ezAssetInfo> pNewAssetInfo;
  EZ_SUCCEED_OR_RETURN(ReadAssetDocumentInfo(absFilePath, stat, pNewAssetInfo));
  EZ_ASSERT_DEV(pNewAssetInfo != nullptr && pNewAssetInfo->m_Info != nullptr, "Info should be valid on success.");


  EZ_LOCK(m_CuratorMutex);
  const ezUuid oldGuid = stat.m_DocumentID;
  // if it already has a valid GUID, an ezAssetInfo object must exist
  const bool bNewAssetFile = !stat.m_DocumentID.IsValid(); // Under this current location the asset is not known.
  ezUuid newGuid = pNewAssetInfo->m_Info->m_DocumentID;

  ezAssetInfo* pCurrentAssetInfo = nullptr;
  // Was the asset already known? Decide whether it was moved (ok) or duplicated (bad)
  m_KnownAssets.TryGetValue(pNewAssetInfo->m_Info->m_DocumentID, pCurrentAssetInfo);

  ezEnum<ezAssetExistanceState> newExistanceState = ezAssetExistanceState::FileUnchanged;
  if (bNewAssetFile && pCurrentAssetInfo != nullptr)
  {
    ezFileStats fsOldLocation;
    const bool IsSameFile = ezFileSystemModel::IsSameFile(pNewAssetInfo->m_Path, pCurrentAssetInfo->m_Path);
    const ezResult statCheckOldLocation = ezOSFile::GetFileStats(pCurrentAssetInfo->m_Path, fsOldLocation);

    if (statCheckOldLocation.Succeeded() && !IsSameFile)
    {
      // DUPLICATED
      // Unfortunately we only know about duplicates in the order in which the filesystem tells us about files
      // That means we currently always adjust the GUID of the second, third, etc. file that we look at
      // even if we might know that changing another file makes more sense
      // This works well for when the editor is running and someone copies a file.

      ezLog::Error("Two assets have identical GUIDs: '{0}' and '{1}'", pNewAssetInfo->m_Path.GetAbsolutePath(), pCurrentAssetInfo->m_Path.GetAbsolutePath());

      const ezUuid mod = ezUuid::MakeStableUuidFromString(absFilePath);
      ezUuid replacementGuid = pNewAssetInfo->m_Info->m_DocumentID;
      replacementGuid.CombineWithSeed(mod);

      if (PatchAssetGuid(absFilePath, pNewAssetInfo->m_Info->m_DocumentID, replacementGuid).Failed())
      {
        ezLog::Error("Failed to adjust GUID of asset: '{0}'", absFilePath);
        pFiles->NotifyOfChange(absFilePath);
        return EZ_FAILURE;
      }

      ezLog::Warning("Adjusted GUID of asset to make it unique: '{0}'", absFilePath);

      // now let's try that again
      pFiles->NotifyOfChange(absFilePath);
      return EZ_SUCCESS;
    }
    else
    {
      // MOVED
      // Notify old location to removed stale entry.
      pFiles->UnlinkDocument(pCurrentAssetInfo->m_Path).IgnoreResult();
      pFiles->NotifyOfChange(pCurrentAssetInfo->m_Path);
      newExistanceState = ezAssetExistanceState::FileMoved;
    }
  }

  // Guid changed, different asset found, mark old as deleted and add new one.
  if (!bNewAssetFile && oldGuid != pNewAssetInfo->m_Info->m_DocumentID)
  {
    // OVERWRITTEN
    SetAssetExistanceState(*m_KnownAssets[oldGuid], ezAssetExistanceState::FileRemoved);
    RemoveAssetTransformState(oldGuid);
    newExistanceState = ezAssetExistanceState::FileAdded;
  }

  if (pCurrentAssetInfo)
  {
    UntrackDependencies(pCurrentAssetInfo);
    pCurrentAssetInfo->Update(pNewAssetInfo);
    // Only update if it was not already set to not overwrite, e.g. FileMoved.
    if (newExistanceState == ezAssetExistanceState::FileUnchanged)
      newExistanceState = ezAssetExistanceState::FileModified;
  }
  else
  {
    pCurrentAssetInfo = pNewAssetInfo.Release();
    m_KnownAssets[newGuid] = pCurrentAssetInfo;
    newExistanceState = ezAssetExistanceState::FileAdded;
  }

  TrackDependencies(pCurrentAssetInfo);
  CheckForCircularDependencies(pCurrentAssetInfo).IgnoreResult();
  UpdateAssetTransformState(newGuid, ezAssetInfo::TransformState::Unknown);
  // Don't call SetAssetExistanceState on newly created assets as their data structure is initialized in UpdateSubAssets for the first time.
  if (newExistanceState != ezAssetExistanceState::FileAdded)
  {
    SetAssetExistanceState(*pCurrentAssetInfo, newExistanceState);
  }

  if (UpdateSubAssets(*pCurrentAssetInfo).Succeeded())
  {
    InvalidateAssetTransformState(newGuid);
  }
  else
  {
    UpdateAssetTransformState(newGuid, ezAssetInfo::TransformState::TransformError);
  }

  pFiles->LinkDocument(absFilePath, pCurrentAssetInfo->m_Info->m_DocumentID).AssertSuccess("Failed to link document in file system model");
  return EZ_SUCCESS;
}

void ezAssetCurator::TrackDependencies(ezAssetInfo* pAssetInfo)
{
  m_bOpenDocumentAssetsOutdated = true;

  bool bAllTracked = true;
  bAllTracked &= UpdateTrackedFiles(pAssetInfo->m_Info->m_DocumentID, pAssetInfo->m_Info->m_TransformDependencies, m_InverseTransformDeps, m_UnresolvedTransformDeps, true);
  bAllTracked &= UpdateTrackedFiles(pAssetInfo->m_Info->m_DocumentID, pAssetInfo->m_Info->m_ThumbnailDependencies, m_InverseThumbnailDeps, m_UnresolvedThumbnailDeps, true);
  bAllTracked &= UpdateTrackedFiles(pAssetInfo->m_Info->m_DocumentID, pAssetInfo->m_Info->m_PackageDependencies, m_InversePackageDeps, m_UnresolvedPackageDeps, true);
  pAssetInfo->m_bHasUntrackedDependencies = !bAllTracked;

  const ezString sTargetFile = pAssetInfo->GetManager()->GetAbsoluteOutputFileName(pAssetInfo->m_pDocumentTypeDescriptor, pAssetInfo->m_Path, "");
  auto it = m_InverseThumbnailDeps.FindOrAdd(sTargetFile);
  it.Value().PushBack(pAssetInfo->m_Info->m_DocumentID);
  for (auto outputIt = pAssetInfo->m_Info->m_Outputs.GetIterator(); outputIt.IsValid(); ++outputIt)
  {
    const ezString sTargetFile2 = pAssetInfo->GetManager()->GetAbsoluteOutputFileName(pAssetInfo->m_pDocumentTypeDescriptor, pAssetInfo->m_Path, outputIt.Key());
    it = m_InverseThumbnailDeps.FindOrAdd(sTargetFile2);
    it.Value().PushBack(pAssetInfo->m_Info->m_DocumentID);
  }

  // Depending on the order of loading, dependencies might be unresolved until the dependency itself is loaded into the curator.
  // If pAssetInfo was previously an unresolved dependency, these two calls will update the inverse dep tables now that it can be resolved.
  UpdateUnresolvedTrackedFiles(pAssetInfo, m_InverseTransformDeps, m_UnresolvedTransformDeps);
  UpdateUnresolvedTrackedFiles(pAssetInfo, m_InverseThumbnailDeps, m_UnresolvedThumbnailDeps);
  UpdateUnresolvedTrackedFiles(pAssetInfo, m_InversePackageDeps, m_UnresolvedPackageDeps);
}

void ezAssetCurator::UntrackDependencies(ezAssetInfo* pAssetInfo)
{
  UpdateTrackedFiles(pAssetInfo->m_Info->m_DocumentID, pAssetInfo->m_Info->m_TransformDependencies, m_InverseTransformDeps, m_UnresolvedTransformDeps, false);
  UpdateTrackedFiles(pAssetInfo->m_Info->m_DocumentID, pAssetInfo->m_Info->m_ThumbnailDependencies, m_InverseThumbnailDeps, m_UnresolvedThumbnailDeps, false);
  UpdateTrackedFiles(pAssetInfo->m_Info->m_DocumentID, pAssetInfo->m_Info->m_PackageDependencies, m_InversePackageDeps, m_UnresolvedPackageDeps, false);

  const ezString sTargetFile = pAssetInfo->GetManager()->GetAbsoluteOutputFileName(pAssetInfo->m_pDocumentTypeDescriptor, pAssetInfo->m_Path, "");
  auto it = m_InverseThumbnailDeps.FindOrAdd(sTargetFile);
  it.Value().RemoveAndCopy(pAssetInfo->m_Info->m_DocumentID);
  for (auto outputIt = pAssetInfo->m_Info->m_Outputs.GetIterator(); outputIt.IsValid(); ++outputIt)
  {
    const ezString sTargetFile2 = pAssetInfo->GetManager()->GetAbsoluteOutputFileName(pAssetInfo->m_pDocumentTypeDescriptor, pAssetInfo->m_Path, outputIt.Key());
    it = m_InverseThumbnailDeps.FindOrAdd(sTargetFile2);
    it.Value().RemoveAndCopy(pAssetInfo->m_Info->m_DocumentID);
  }
}

ezResult ezAssetCurator::CheckForCircularDependencies(ezAssetInfo* pAssetInfo)
{
  // Cycles through package dependencies are allowed, AddAssetHash breaks them while hashing.
  ezSet<ezUuid> inverseHull;
  GenerateInverseTransitiveHull(pAssetInfo, inverseHull, true, true);

  ezResult res = EZ_SUCCESS;
  auto CheckDeps = [&](const ezSet<ezString>& deps)
  {
    for (const auto& sDep : deps)
    {
      if (ezConversionUtils::IsStringUuid(sDep))
      {
        const ezUuid guid = ezConversionUtils::ConvertStringToUuid(sDep);
        if (inverseHull.Contains(guid))
        {
          pAssetInfo->m_CircularDependencies.Insert(sDep);
          res = EZ_FAILURE;
        }
      }
    }
  };

  CheckDeps(pAssetInfo->m_Info->m_TransformDependencies);
  CheckDeps(pAssetInfo->m_Info->m_ThumbnailDependencies);
  return res;
}

bool ezAssetCurator::UpdateTrackedFiles(const ezUuid& assetGuid, const ezSet<ezString>& files, ezMap<ezString, ezHybridArray<ezUuid, 1>>& inverseTracker, ezSet<std::tuple<ezUuid, ezUuid>>& unresolved, bool bAdd)
{
  bool bAllTracked = true;

  for (const auto& dep : files)
  {
    ezString sPath = dep;

    if (sPath.IsEmpty())
      continue;

    if (ezConversionUtils::IsStringUuid(sPath))
    {
      const ezUuid guid = ezConversionUtils::ConvertStringToUuid(sPath);
      const ezAssetInfo* pInfo = GetAssetInfo(guid);

      if (!bAdd)
      {
        unresolved.Remove(std::tuple<ezUuid, ezUuid>(guid, assetGuid));
        if (pInfo == nullptr)
          continue;
      }

      if (pInfo == nullptr && bAdd)
      {
        unresolved.Insert(std::tuple<ezUuid, ezUuid>(guid, assetGuid));
        continue;
      }

      sPath = pInfo->m_Path.GetAbsolutePath();
    }
    else if (!m_bInitialized)
    {
      // Resolving a path checks every data directory on disk and many assets have the same dependencies (e.g. shaders).
      bool bExisted = false;
      auto itResolved = m_ResolvedDependencyPaths.FindOrAdd(dep, &bExisted);
      if (!bExisted && ezQtEditorApp::GetSingleton()->MakeDataDirectoryRelativePathAbsolute(sPath))
      {
        itResolved.Value() = sPath;
      }

      if (itResolved.Value().IsEmpty())
      {
        bAllTracked = false;
        continue;
      }

      sPath = itResolved.Value();
    }
    else
    {
      if (!ezQtEditorApp::GetSingleton()->MakeDataDirectoryRelativePathAbsolute(sPath))
      {
        bAllTracked = false;
        continue;
      }
    }
    auto it = inverseTracker.FindOrAdd(sPath);
    if (bAdd)
    {
      it.Value().PushBack(assetGuid);
    }
    else
    {
      it.Value().RemoveAndCopy(assetGuid);
    }
  }

  return bAllTracked;
}

void ezAssetCurator::UpdateUnresolvedTrackedFiles(const ezAssetInfo* pAssetInfo, ezMap<ezString, ezHybridArray<ezUuid, 1>>& inverseTracker, ezSet<std::tuple<ezUuid, ezUuid>>& unresolved)
{
  const ezUuid& depGuid = pAssetInfo->m_Info->m_DocumentID;

  // The set is sorted by the dependency first, so all assets that wait for this one are next to each other.
  auto it = unresolved.LowerBound(std::tuple<ezUuid, ezUuid>(depGuid, ezUuid::MakeInvalid()));
  if (!it.IsValid() || std::get<0>(*it) != depGuid)
    return;

  auto itTracker = inverseTracker.FindOrAdd(pAssetInfo->m_Path.GetAbsolutePath());

  while (it.IsValid() && std::get<0>(*it) == depGuid)
  {
    itTracker.Value().PushBack(std::get<1>(*it));
    it = unresolved.Remove(it);
  }
}

ezResult ezAssetCurator::ReadAssetDocumentInfo(const ezDataDirPath& absFilePath, const ezFileStatus& stat, ezUniquePtr<ezAssetInfo>& out_assetInfo)
{
  CURATOR_PROFILE(szAbsFilePath);
  ezFileSystemModel* pFiles = ezFileSystemModel::GetSingleton();

  out_assetInfo = EZ_DEFAULT_NEW(ezAssetInfo);
  out_assetInfo->m_Path = absFilePath;
  out_assetInfo->m_InfoTimestamp = stat.m_LastModified;

  // figure out which manager should handle this asset type
  {
    const ezDocumentTypeDescriptor* pTypeDesc = nullptr;
    if (out_assetInfo->m_pDocumentTypeDescriptor == nullptr)
    {
      if (ezDocumentManager::FindDocumentTypeFromPath(absFilePath, false, pTypeDesc).Failed())
      {
        EZ_REPORT_FAILURE("Invalid asset setup");
      }

      out_assetInfo->m_pDocumentTypeDescriptor = static_cast<const ezAssetDocumentTypeDescriptor*>(pTypeDesc);
    }
  }

  // Try cache first
  {
    ezFileStatus cacheStat;
    ezUniquePtr<ezAssetDocumentInfo> docInfo;
    {
      EZ_LOCK(m_CachedAssetsMutex);
      auto itFile = m_CachedFiles.Find(absFilePath);
      auto itAsset = m_CachedAssets.Find(absFilePath);
      if (itAsset.IsValid() && itFile.IsValid())
      {
        docInfo = std::move(itAsset.Value());
        cacheStat = itFile.Value();
        m_CachedAssets.Remove(itAsset);
        m_CachedFiles.Remove(itFile);
      }
    }

    if (docInfo && cacheStat.m_LastModified.Compare(stat.m_LastModified, ezTimestamp::CompareMode::Identical))
    {
      out_assetInfo->m_Info = std::move(docInfo);
      return EZ_SUCCESS;
    }
  }

  m_bCachesOutdated = true;

  // try to read the asset file
  ezStatus infoStatus(EZ_SUCCESS);
  ezResult res = pFiles->ReadDocument(absFilePath, [&out_assetInfo, &infoStatus](const ezFileStatus& stat, ezStreamReader& ref_reader)
    { infoStatus = out_assetInfo->GetManager()->ReadAssetDocumentInfo(out_assetInfo->m_Info, ref_reader); });

  if (infoStatus.Failed())
  {
    ezLog::Error("Failed to read asset document info for asset file '{0}'", absFilePath);
    return EZ_FAILURE;
  }

  EZ_ASSERT_DEV(out_assetInfo->m_Info != nullptr, "Info should be valid on suceess.");
  return res;
}

bool ezAssetCurator::IsAssetInfoOutdated(const ezDataDirPath& absFilePath, const ezFileStatus& stat) const
{
  EZ_LOCK(m_CuratorMutex);

  const ezAssetInfo* pAssetInfo = GetAssetInfo(stat.m_DocumentID);

  if (pAssetInfo == nullptr || pAssetInfo->m_ExistanceState == ezAssetExistanceState::FileRemoved || pAssetInfo->m_Path != absFilePath)
    return true;

  // Dependencies on files that don't exist are not tracked. They may exist by now, so the dependencies have to be set up again.
  // m_MissingTransformDeps etc. can't be used for this, they are cleared when the state is computed again after the file was added.
  if (pAssetInfo->m_bHasUntrackedDependencies)
    return true;

  return !stat.m_LastModified.Compare(pAssetInfo->m_InfoTimestamp, ezTimestamp::CompareMode::Identical);
}

void ezAssetCurator::PrefetchAssetDocuments()
{
  EZ_PROFILE_SCOPE("PrefetchAssetDocuments");

  ezDynamicArray<ezString> documents;

  ezStringBuilder sPath, sExt;
  for (const auto& dd : m_FileSystemConfig.m_DataDirs)
  {
    if (ezFileSystem::ResolveSpecialDirectory(dd.m_sDataDirSpecialPath, sPath).Failed())
      continue;

    sPath.MakeCleanPath();
    sPath.Trim(nullptr, "/");

    ezFileSystemIterator it;
    it.StartSearch(sPath, ezFileSystemIteratorFlags::ReportFilesAndFoldersRecursive);

    while (it.IsValid())
    {
      const ezFileStats& stats = it.GetStats();

      if (stats.m_bIsDirectory)
      {
        // Assets should never be in an AssetCache folder.
        if (stats.m_sName == "AssetCache")
          it.SkipFolder();
        else
          it.Next();

        continue;
      }

      sExt = ezPathUtils::GetFileExtension(stats.m_sName);
      sExt.ToLower();

      if (m_ValidAssetExtensions.Contains(sExt))
      {
        // Has to be the same string that ezFileSystemModel uses, as it is the key in m_CachedAssets.
        sPath = it.GetCurrentPath();
        sPath.AppendPath(stats.m_sName);
        sPath.MakeCleanPath();
        ezPathUtils::NormalizeWindowsDriveLetter(sPath);

        bool bCached = false;
        {
          EZ_LOCK(m_CachedAssetsMutex);
          auto itFile = m_CachedFiles.Find(sPath);
          bCached = itFile.IsValid() && m_CachedAssets.Contains(sPath) && itFile.Value().m_LastModified.Compare(stats.m_LastModificationTime, ezTimestamp::CompareMode::Identical);
        }

        if (!bCached)
        {
          documents.PushBack(sPath);
        }
      }

      it.Next();
    }
  }

  if (documents.IsEmpty())
    return;

  // The files are opened in parallel, because a virus scanner may check each file when it is opened for the first time.
  ezTaskSystem::ParallelForSingle(documents.GetArrayPtr(), [](const ezString& sDocument)
    {
      // Failures are ignored, ReadAssetDocumentInfo() opens the file again and reports them.
      ezOSFile file;
      if (file.Open(sDocument, ezFileOpenMode::Read).Failed())
        return;

      ezUInt8 buffer[1024 * 16];
      while (file.Read(buffer, sizeof(buffer)) == sizeof(buffer))
      {
      }
      //
    },
    "Prefetch Asset Documents");
}

ezResult ezAssetCurator::UpdateSubAssets(ezAssetInfo& assetInfo)
{
  CURATOR_PROFILE("UpdateSubAssets");
  if (assetInfo.m_ExistanceState == ezAssetExistanceState::FileRemoved)
  {
    return EZ_SUCCESS;
  }

  if (assetInfo.m_ExistanceState == ezAssetExistanceState::FileAdded)
  {
    auto& mainSub = m_KnownSubAssets[assetInfo.m_Info->m_DocumentID];
    mainSub.m_bMainAsset = true;
    mainSub.m_ExistanceState = ezAssetExistanceState::FileAdded;
    mainSub.m_pAssetInfo = &assetInfo;
    mainSub.m_Data.m_Guid = assetInfo.m_Info->m_DocumentID;
    mainSub.m_Data.m_sSubAssetsDocumentTypeName = assetInfo.m_Info->m_sAssetsDocumentTypeName;

    // Treat assets that show up while the project is open as recently used, so that new assets are easy to find.
    if (m_bInitialized)
    {
      mainSub.m_LastAccess = ezTime::Now();
    }
  }

  ezStringBuilder tmp;
  ezTempHybridArray<ezLogEntry, 2> logEntries;

  {
    ezTempHybridArray<ezSubAssetData, 4> subAssets;
    {
      CURATOR_PROFILE("FillOutSubAssetList");
      assetInfo.GetManager()->FillOutSubAssetList(*assetInfo.m_Info.Borrow(), subAssets);
    }

    for (const ezUuid& sub : assetInfo.m_SubAssets)
    {
      m_KnownSubAssets[sub].m_ExistanceState = ezAssetExistanceState::FileRemoved;
      m_SubAssetChanged.Insert(sub);
    }

    for (const ezSubAssetData& data : subAssets)
    {
      const auto itSub = m_KnownSubAssets.Find(data.m_Guid);
      const bool bExisted = itSub.IsValid();
      if (bExisted == assetInfo.m_SubAssets.Contains(data.m_Guid))
      {
        ezSubAsset sub;
        sub.m_bMainAsset = false;
        sub.m_ExistanceState = bExisted ? ezAssetExistanceState::FileModified : ezAssetExistanceState::FileAdded;
        sub.m_pAssetInfo = &assetInfo;
        sub.m_Data = data;
        m_KnownSubAssets.Insert(data.m_Guid, sub);

        if (!bExisted)
        {
          assetInfo.m_SubAssets.Insert(sub.m_Data.m_Guid);
          m_SubAssetChanged.Insert(sub.m_Data.m_Guid);
        }
      }
      else
      {
        tmp.SetFormat("Sub-asset '{}' with GUID '{}' already exists in '{}'", data.m_sName, data.m_Guid, itSub.Value().m_pAssetInfo->m_Path.GetDataDirParentRelativePath());

        auto& log = logEntries.ExpandAndGetRef();
        log.m_Type = ezLogMsgType::ErrorMsg;
        log.m_sMsg = tmp;
      }
    }

    for (auto it = assetInfo.m_SubAssets.GetIterator(); it.IsValid();)
    {
      if (m_KnownSubAssets[it.Key()].m_ExistanceState == ezAssetExistanceState::FileRemoved)
      {
        it = assetInfo.m_SubAssets.Remove(it);
      }
      else
      {
        ++it;
      }
    }
  }

  if (logEntries.IsEmpty())
    return EZ_SUCCESS;

  assetInfo.m_LogEntries = logEntries;

  return EZ_FAILURE;
}

void ezAssetCurator::RemoveAssetTransformState(const ezUuid& assetGuid)
{
  EZ_LOCK(m_CuratorMutex);

  RemoveFromTransformStateSets(assetGuid);
  m_TransformStateStale.Remove(assetGuid);
}

void ezAssetCurator::RemoveFromTransformStateSets(const ezUuid& assetGuid)
{
  for (auto& assets : m_TransformState)
  {
    assets.Remove(assetGuid);
  }

  for (auto& assets : m_NeedsTransformByPriority)
  {
    assets.Remove(assetGuid);
  }
}


void ezAssetCurator::InvalidateAssetTransformState(const ezUuid& assetGuid)
{
  ezSet<ezUuid> assetGuids;
  assetGuids.Insert(assetGuid);
  InvalidateAssetTransformStates(assetGuids);
}

void ezAssetCurator::InvalidateAssetTransformStates(const ezSet<ezUuid>& assetGuids)
{
  EZ_LOCK(m_CuratorMutex);

  ezSet<ezUuid> hull;
  for (const ezUuid& assetGuid : assetGuids)
  {
    // everything that is already in the hull has been visited, including its dependents
    if (hull.Contains(assetGuid))
      continue;

    ezAssetInfo* pAssetInfo = nullptr;
    if (m_KnownAssets.TryGetValue(assetGuid, pAssetInfo))
    {
      GenerateInverseTransitiveHull(pAssetInfo, hull, true, true);
    }
  }

  for (const ezUuid& guid : hull)
  {
    ezAssetInfo* pAssetInfo = nullptr;
    if (m_KnownAssets.TryGetValue(guid, pAssetInfo))
    {
      // We do not set pAssetInfo->m_TransformState because that is user facing and
      // as after updating the state it might just be the same as before we instead add
      // it to the queue here to prevent flickering in the GUI.
      m_TransformStateStale.Insert(guid);
      // Increasing m_LastStateUpdate will ensure that asset hash/state computations
      // that are in flight will not be written back to the asset.
      pAssetInfo->m_LastStateUpdate++;
      pAssetInfo->m_AssetHash = 0;
      pAssetInfo->m_ThumbHash = 0;
      pAssetInfo->m_PackageHash = 0;
      pAssetInfo->ClearTransformInfoCache();
    }
  }
}

void ezAssetCurator::UpdateAssetTransformState(const ezUuid& assetGuid, ezAssetInfo::TransformState state)
{
  EZ_LOCK(m_CuratorMutex);

  ezAssetInfo* pAssetInfo = nullptr;
  if (m_KnownAssets.TryGetValue(assetGuid, pAssetInfo))
  {
    if (state == ezAssetInfo::TransformState::TransformError)
    {
      // A failed transform is reported after the fact, usually after the asset was invalidated (ezAssetDocument::TransformAsset
      // calls NotifyOfAssetChange), which resets its cached hashes. The error state below removes the asset from
      // m_TransformStateStale, so without recomputing them here, the zero hashes would be treated as valid and every
      // following transform of this asset would fail with "Computing the hash for this asset or any dependency failed".
      if (m_TransformStateStale.Contains(assetGuid))
      {
        ezUInt64 uiAssetHash = 0;
        ezUInt64 uiThumbHash = 0;
        ezUInt64 uiPackageHash = 0;
        UpdateAssetTransformState(assetGuid, uiAssetHash, uiThumbHash, uiPackageHash, false);
      }

      // A missing or circular dependency is the cause of the failed transform and more specific, keep reporting that.
      if (!pAssetInfo->m_CircularDependencies.IsEmpty())
      {
        state = ezAssetInfo::TransformState::CircularDependency;
      }
      else if (pAssetInfo->m_TransformState == ezAssetInfo::TransformState::MissingTransformDependency || pAssetInfo->m_TransformState == ezAssetInfo::TransformState::MissingThumbnailDependency || pAssetInfo->m_TransformState == ezAssetInfo::TransformState::MissingPackageDependency)
      {
        state = pAssetInfo->m_TransformState;
      }
    }

    m_TransformStateStale.Remove(assetGuid);
    RemoveFromTransformStateSets(assetGuid);
    m_TransformState[state].Insert(assetGuid);

    if (state == ezAssetInfo::TransformState::NeedsTransform)
    {
      m_NeedsTransformByPriority[(int)pAssetInfo->m_pDocumentTypeDescriptor->m_TransformPriority].Insert(assetGuid);
    }

    const ezAssetInfo::TransformState previousState = pAssetInfo->m_TransformState;
    const bool bStateChanged = previousState != state;

    if (bStateChanged)
    {
      pAssetInfo->m_TransformState = state;
      m_SubAssetChanged.Insert(assetGuid);
      for (const auto& key : pAssetInfo->m_SubAssets)
      {
        m_SubAssetChanged.Insert(key);
      }
    }

    // Assets that reference this one through package dependencies are not invalidated when it changes, as that would re-hash
    // everything that references a modified asset. Whether this asset can be hashed at all does affect their state though
    // (see AddAssetHash), so they are invalidated when that changes. A modified file is first set to Unknown, which counts as
    // hashable, so a broken asset invalidates them when it is modified and again if it is still broken afterwards. Assets that
    // can be hashed don't cause any invalidations.
    auto IsUnhashable = [](ezAssetInfo::TransformState s)
    {
      return s == ezAssetInfo::MissingTransformDependency || s == ezAssetInfo::MissingThumbnailDependency || s == ezAssetInfo::MissingPackageDependency || s == ezAssetInfo::CircularDependency;
    };

    if (IsUnhashable(previousState) != IsUnhashable(state))
    {
      if (auto it = m_InversePackageDeps.Find(pAssetInfo->m_Path); it.IsValid())
      {
        for (const ezUuid& guid : it.Value())
        {
          InvalidateAssetTransformState(guid);
        }
      }
    }

    switch (state)
    {
      case ezAssetInfo::TransformState::TransformError:
      {
        // Transform errors are unexpected and invalidate any previously computed
        // state of assets depending on this one.
        auto it = m_InverseTransformDeps.Find(pAssetInfo->m_Path);
        if (it.IsValid())
        {
          for (const ezUuid& guid : it.Value())
          {
            InvalidateAssetTransformState(guid);
          }
        }

        auto it2 = m_InverseThumbnailDeps.Find(pAssetInfo->m_Path);
        if (it2.IsValid())
        {
          for (const ezUuid& guid : it2.Value())
          {
            InvalidateAssetTransformState(guid);
          }
        }

        // Invalidating a dependent also invalidates everything that dependent transitively depends on,
        // which can lead back to this asset. Being stale would make the update task recompute the state
        // we just recorded, and since the error is only known to the code that ran the transform, that
        // recomputation would silently drop it - the asset would fall back to NeedsTransform and the
        // curator would stop reporting it. Keep the error until something actually changes on disk.
        m_TransformStateStale.Remove(assetGuid);

        break;
      }

      case ezAssetInfo::TransformState::Unknown:
      {
        InvalidateAssetTransformState(assetGuid);
        break;
      }

      case ezAssetInfo::TransformState::UpToDate:
      {
        if (bStateChanged)
        {
          ezString sThumbPath = pAssetInfo->GetManager()->GenerateResourceThumbnailPath(pAssetInfo->m_Path);
          ezQtImageCache::GetSingleton()->InvalidateCache(sThumbPath);

          for (auto& subAssetUuid : pAssetInfo->m_SubAssets)
          {
            ezSubAsset* pSubAsset;
            if (m_KnownSubAssets.TryGetValue(subAssetUuid, pSubAsset))
            {
              sThumbPath = pAssetInfo->GetManager()->GenerateResourceThumbnailPath(pAssetInfo->m_Path, pSubAsset->m_Data.m_sName);
              ezQtImageCache::GetSingleton()->InvalidateCache(sThumbPath);
            }
          }
        }
        break;
      }

      default:
        break;
    }
  }
}

void ezAssetCurator::UpdateAssetTransformLog(const ezUuid& assetGuid, ezDynamicArray<ezLogEntry>& logEntries)
{
  ezAssetInfo* pAssetInfo = nullptr;
  if (m_KnownAssets.TryGetValue(assetGuid, pAssetInfo))
  {
    pAssetInfo->m_LogEntries.Clear();
    pAssetInfo->m_LogEntries.Swap(logEntries);
  }
}


void ezAssetCurator::SetAssetExistanceState(ezAssetInfo& assetInfo, ezAssetExistanceState::Enum state)
{
  EZ_ASSERT_DEBUG(m_CuratorMutex.IsLocked(), "");

  // Only the main thread tick function is allowed to change from FileAdded / FileRenamed to FileModified to inform views.
  // A modified 'added' file is still added until the added state was addressed.
  auto IsModifiedAfterAddOrRename = [](ezAssetExistanceState::Enum oldState, ezAssetExistanceState::Enum newState) -> bool
  {
    return oldState == ezAssetExistanceState::FileAdded && newState == ezAssetExistanceState::FileModified ||
           oldState == ezAssetExistanceState::FileMoved && newState == ezAssetExistanceState::FileModified;
  };

  if (!IsModifiedAfterAddOrRename(assetInfo.m_ExistanceState, state))
    assetInfo.m_ExistanceState = state;

  for (ezUuid subGuid : assetInfo.m_SubAssets)
  {
    auto& existanceState = GetSubAssetInternal(subGuid)->m_ExistanceState;
    if (!IsModifiedAfterAddOrRename(existanceState, state))
    {
      existanceState = state;
      m_SubAssetChanged.Insert(subGuid);
    }
  }

  auto& existanceState = GetSubAssetInternal(assetInfo.m_Info->m_DocumentID)->m_ExistanceState;
  if (!IsModifiedAfterAddOrRename(existanceState, state))
  {
    existanceState = state;
    m_SubAssetChanged.Insert(assetInfo.m_Info->m_DocumentID);
  }
}


////////////////////////////////////////////////////////////////////////
// ezUpdateTask
////////////////////////////////////////////////////////////////////////

ezUpdateTask::ezUpdateTask(ezOnTaskFinishedCallback onTaskFinished)
{
  ConfigureTask("ezUpdateTask", ezTaskNesting::Maybe, onTaskFinished);
}

ezUpdateTask::~ezUpdateTask() = default;

void ezUpdateTask::Execute()
{
  ezUuid assetGuid;
  {
    EZ_LOCK(ezAssetCurator::GetSingleton()->m_CuratorMutex);
    if (!ezAssetCurator::GetSingleton()->GetNextAssetToUpdate(assetGuid, m_sAssetPath))
      return;
  }

  const ezDocumentTypeDescriptor* pTypeDescriptor = nullptr;
  if (ezDocumentManager::FindDocumentTypeFromPath(m_sAssetPath, false, pTypeDescriptor).Failed())
    return;

  ezUInt64 uiAssetHash = 0;
  ezUInt64 uiThumbHash = 0;
  ezUInt64 uiPackageHash = 0;

  // Do not log update errors done on the background thread. Only if done explicitly on the main thread or the GUI will not be responsive
  // if the user deleted some base asset and everything starts complaining about it.
  ezLogEntryDelegate logger([&](ezLogEntry& ref_entry) -> void {}, ezLogMsgType::All);
  ezLogSystemScope logScope(&logger);

  ezAssetCurator::GetSingleton()->IsAssetUpToDate(assetGuid, ezAssetCurator::GetSingleton()->GetActiveAssetProfile(), static_cast<const ezAssetDocumentTypeDescriptor*>(pTypeDescriptor), uiAssetHash, uiThumbHash, uiPackageHash);
}
