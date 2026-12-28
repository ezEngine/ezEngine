#pragma once

#include <EditorTest/EditorTestPCH.h>

#include <EditorTest/TestClass/TestClass.h>

// class ezMaterialAssetDocument;

class ezMaterialDocumentTest : public ezEditorTest
{
public:
  using SUPER = ezEditorTest;

  virtual const char* GetTestName() const override;

private:
  enum SubTests
  {
    ST_CreateNewMaterialFromShader,
    ST_CreateNewMaterialFromBase,
    ST_CreateNewMaterialFromVSE,
    ST_PreviewUpdates,
  };

  virtual void SetupSubTests() override;
  virtual ezResult InitializeTest() override;
  virtual ezResult DeInitializeTest() override;
  virtual ezTestAppRun RunSubTest(ezInt32 iIdentifier, ezUInt32 uiInvocationCount) override;

  ezResult CreateMaterial(const char* szSceneName);
  void CloseMaterial();

  /// Saves the document and waits until it was transformed.
  void SaveMaterial();
  const ezDocumentObject* GetShaderProperties(const ezDocumentObject* pMaterialProperties);
  void CaptureMaterialImage();

  void CreateMaterialFromShader();
  void CreateMaterialFromBase();
  void CreateMaterialFromVSE();

  /// Checks that the preview keeps showing the current state of a material, without having to reopen the document.
  void TestPreviewUpdates();

  /// Waits until the center of the preview has the expected color. Fails, if that doesn't happen within some time.
  void TestPreviewColor(ezAssetDocument* pDoc, const char* szStep, const ezColorGammaUB& expected);
  void WritePreviewShader(const char* szBaseColorCode, const char* szParameter, const char* szConstant);

  const ezDocumentObject* GetMaterialProperties() const;
  void AddNode(const char* szName, const char* szType);
  void SetNodeProperty(const char* szName, const char* szProperty, const ezVariant& value);
  void ConnectNodes(const char* szSource, const char* szSourcePin, const char* szTarget, const char* szTargetPin);
  void SetMaterialProperty(const char* szProperty, const ezVariant& value);
  void SetShaderProperty(const char* szProperty, const ezVariant& value);

private:
  ezAssetDocument* m_pDoc = nullptr;
  ezUuid m_MaterialGuid;
};
