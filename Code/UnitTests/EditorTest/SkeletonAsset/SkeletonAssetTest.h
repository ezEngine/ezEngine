#pragma once

#include <EditorTest/EditorTestPCH.h>

#include <EditorTest/TestClass/TestClass.h>

class ezDocument;

class ezEditorSkeletonAssetTest : public ezEditorTest
{
public:
  using SUPER = ezEditorTest;

  virtual const char* GetTestName() const override;

private:
  enum SubTests
  {
    ST_GenerateRagdollAl,
    ST_GenerateRagdollPete,
    ST_GenerateRagdollNoMesh,
    ST_GenerateRagdollBonePrefix,
    ST_GenerateRagdollShapeSize,
    ST_QuadCollider,
  };

  virtual void SetupSubTests() override;
  virtual ezResult InitializeTest() override;
  virtual ezResult DeInitializeTest() override;
  virtual ezTestAppRun RunSubTest(ezInt32 iIdentifier, ezUInt32 uiInvocationCount) override;

  /// Copies the file from 'Data/Content' into the test project and creates a skeleton asset for it.
  ///
  /// If szBonePrefix is set, the prefix 'DEF-' of all bones is replaced with it.
  ezDocument* CreateSkeletonAsset(const char* szContentFile, const char* szName, const char* szBonePrefix = nullptr);

  /// Creates a skeleton asset for a mesh file that already exists in the test project.
  ezDocument* CreateSkeletonAssetForMesh(const char* szMeshFile, const char* szName);

  void GenerateRagdoll(const char* szContentFile, const char* szName, ezArrayPtr<const char*> expectedBodies, const char* szBonePrefix = nullptr);
  void GenerateRagdollNoMesh();
  void GenerateRagdollShapeSize();
  void QuadCollider();
};
