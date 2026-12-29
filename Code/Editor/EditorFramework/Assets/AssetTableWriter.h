#pragma once

#include <EditorFramework/EditorFrameworkDLL.h>

#include <EditorFramework/Assets/AssetCurator.h>
#include <Foundation/Application/Config/FileSystemConfig.h>
#include <Foundation/Configuration/Singleton.h>
#include <Foundation/Threading/TaskSystem.h>


struct ezAssetCuratorEvent;
class ezTask;
struct ezAssetInfo;

/// Asset table class. Persistent cache for an asset table.
///
/// The following assumptions need to be true for this cache to work:
/// 1. ezAssetDocumentManager::AddEntriesToAssetTable does never change over time
/// 2. ezAssetDocumentManager::GetAssetTableEntry never changes over the lifetime of an asset.
struct ezAssetTable
{
  struct ManagerResource
  {
    ezString m_sPath;
    ezString m_sType;
  };

  ezString m_sDataDir;
  ezString m_sTargetFile;
  const ezPlatformProfile* m_pProfile = nullptr;
  bool m_bDirty = true;
  bool m_bReset = true;
  ezTimestamp m_LastFileModification; ///< Only used in background processes, see HasFileChanged().
  ezMap<ezString, ManagerResource> m_GuidToManagerResource;
  ezMap<ezString, ezString> m_GuidToPath;

  ezResult WriteAssetTable();

  /// Returns true, if the table file on disk was modified since the last call. The first call returns true, if the file exists.
  ///
  /// Background processes don't write the table files themselves, so this is how they find out that the engine process has to reload them.
  bool HasFileChanged();

  void Remove(const ezSubAsset& subAsset);
  void Update(const ezSubAsset& subAsset);
  void AddManagerResource(ezStringView sGuid, ezStringView sPath, ezStringView sType);
};

/// Keeps track of all asset tables and their state as well as reloading modified resources.
class EZ_EDITORFRAMEWORK_DLL ezAssetTableWriter
{
public:
  ezAssetTableWriter(const ezApplicationFileSystemConfig& fileSystemConfig);
  ~ezAssetTableWriter();

  /// Needs to be called every frame. Handles update delays to allow compacting multiple changes.
  void MainThreadTick();

  /// Marks an asset that needs to be reloaded in the engine process.
  /// The requests are batched and sent out via MainThreadTick.
  void NeedsReloadResource(const ezUuid& assetGuid);

  /// Writes the asset table for each data dir for the given asset profile.
  ezResult WriteAssetTables(const ezPlatformProfile* pAssetProfile, bool bForce);

private:
  void AssetCuratorEvents(const ezAssetCuratorEvent& e);
  ezAssetTable* GetAssetTable(ezUInt32 uiDataDirIndex, const ezPlatformProfile* pAssetProfile);
  ezUInt32 FindDataDir(const ezSubAsset& asset);

private:
  struct ReloadResource
  {
    ezUInt32 m_uiDataDirIndex;
    ezString m_sResource;
    ezString m_sType;
  };

private:
  ezApplicationFileSystemConfig m_FileSystemConfig;
  ezDynamicArray<ezString> m_DataDirRoots;

  mutable ezCuratorMutex m_AssetTableMutex;
  bool m_bTablesDirty = true;
  bool m_bNeedToReloadResources = false;
  ezTime m_NextTableFlush;
  ezDynamicArray<ReloadResource> m_ReloadResources;
  ezDeque<ezMap<const ezPlatformProfile*, ezUniquePtr<ezAssetTable>>> m_DataDirToAssetTables;
};
