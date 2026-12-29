#pragma once

#include <EditorTest/EditorTestPCH.h>

#include <EditorFramework/Assets/AssetCurator.h>
#include <EditorTest/TestClass/TestClass.h>

class ezAssetDocument;

/// Tests for the transform state, hashing and dependency handling of the asset curator.
class ezEditorAssetCuratorTest : public ezEditorTest
{
public:
  using SUPER = ezEditorTest;

  virtual const char* GetTestName() const override;

private:
  enum SubTests
  {
    ST_PackageDependencyChange,
    ST_PackageDependencyBroken,
    ST_ErrorClearsWhenFixed,
    ST_RepeatedTransformError,
    ST_DependencyAddedLater,
    ST_CircularPackageDependencies,
    ST_CircularTransformDependencies,
    ST_MixedDependencyCycle,
    ST_CollectionUnknownEntry,
    ST_CollectionSceneCycle,
    ST_BrokenAssetInPackageCycle,
    ST_DuplicateAsset,
    ST_BackgroundTransformOrder,
    ST_BackgroundOpenDocumentsFirst,
  };

  virtual void SetupSubTests() override;
  virtual ezResult InitializeTest() override;
  virtual ezResult DeInitializeTest() override;
  virtual ezTestAppRun RunSubTest(ezInt32 iIdentifier, ezUInt32 uiInvocationCount) override;

  void PackageDependencyChange();
  void PackageDependencyBroken();
  void ErrorClearsWhenFixed();
  void RepeatedTransformError();
  void DependencyAddedLater();
  void CircularPackageDependencies();
  void CircularTransformDependencies();
  void MixedDependencyCycle();
  void CollectionUnknownEntry();
  void CollectionSceneCycle();
  void BrokenAssetInPackageCycle();
  void DuplicateAsset();
  void BackgroundTransformOrder();
  void BackgroundOpenDocumentsFirst();

  /// The cached curator data of an asset, read without triggering a re-computation.
  struct AssetSnapshot
  {
    bool m_bValid = false;
    ezAssetInfo::TransformState m_State = ezAssetInfo::TransformState::Unknown;
    ezUInt64 m_uiAssetHash = 0;
    ezUInt64 m_uiThumbHash = 0;
    ezUInt64 m_uiPackageHash = 0;
    ezUInt8 m_uiLastStateUpdate = 0;
  };

  /// Creates a document in the test project. All documents created this way are closed at the end of the sub-test.
  ezAssetDocument* CreateAsset(ezStringView sFileName, bool bRequestWindow = false);
  void CloseAsset(ezAssetDocument* pDoc);
  void CloseAllAssets();

  void SetProperty(ezAssetDocument* pDoc, ezStringView sProperty, const ezVariant& value);
  void AddCollectionEntry(ezAssetDocument* pDoc, ezStringView sAsset);

  /// Saves the document and runs the transform that saving an asset schedules for the end of the frame.
  void SaveAsset(ezAssetDocument* pDoc);
  void RunFrameTasks();

  ezTransformStatus TransformAsset(const ezUuid& assetGuid);
  /// Returns the state the curator computes, re-computing it if it is stale.
  ezAssetInfo::TransformState UpdateState(const ezUuid& assetGuid, bool bForce = false);
  AssetSnapshot GetSnapshot(const ezUuid& assetGuid);

  /// An asset that the background processing started to work on, and why.
  struct ProcessingStep
  {
    ezUuid m_Guid;
    ezAssetInfo::TransformState m_State;
  };

  /// Creates a texture, a material that uses it and a mesh that uses the material. The results are returned in this order.
  bool CreateTexturedMesh(ezStringView sName, ezStringView sImage, ezArrayPtr<ezUuid> out_guids, ezArrayPtr<ezString> out_outputs);

  /// Deletes all generated files of the project and makes sure that the given assets have to be transformed again.
  void DeleteAssetCache(ezArrayPtr<const ezUuid> guids);

  /// Runs the background processing with a single process until all given assets are in the expected state.
  void RunBackgroundProcessing(ezArrayPtr<const ezUuid> guids, ezArrayPtr<const ezAssetInfo::TransformState> expected, ezDynamicArray<ProcessingStep>& out_steps);

  static ezString ToString(const ezUuid& guid);

  ezHybridArray<ezAssetDocument*, 8> m_Assets;
};
