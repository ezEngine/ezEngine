#pragma once

#include <EditorFramework/Assets/SimpleAssetDocument.h>
#include <EditorPluginAssets/VisualShader/VisualShaderNodeManager.h>

class ezMaterialAssetDocument;
struct ezPropertyMetaStateEvent;
struct ezEditorAppEvent;

struct ezMaterialShaderMode
{
  using StorageType = ezUInt8;

  enum Enum
  {
    BaseMaterial,
    File,
    Custom,

    Default = BaseMaterial
  };
};

struct ezMaterialVisualShaderEvent
{
  enum Type
  {
    TransformFailed,
    TransformSucceeded,
    VisualShaderNotUsed,
    MaterialTransformed, ///< The material asset was written. Sent for all shader modes.
  };

  Type m_Type;
  ezString m_sTransformError;
};

EZ_DECLARE_REFLECTABLE_TYPE(EZ_NO_LINKAGE, ezMaterialShaderMode);

struct ezMaterialAssetPreview
{
  using StorageType = ezUInt8;

  enum Enum
  {
    Ball,
    Sphere,
    Box,
    Plane,

    Default = Ball
  };
};
EZ_DECLARE_REFLECTABLE_TYPE(EZ_NO_LINKAGE, ezMaterialAssetPreview);

class ezMaterialAssetProperties : public ezReflectedClass
{
  EZ_ADD_DYNAMIC_REFLECTION(ezMaterialAssetProperties, ezReflectedClass);

public:
  ezMaterialAssetProperties() = default;

  void SetBaseMaterial(const char* szBaseMaterial);
  const char* GetBaseMaterial() const;

  void SetSurface(const char* szSurface) { m_sSurface = szSurface; }
  const char* GetSurface() const { return m_sSurface; }

  void SetShader(const char* szShader);
  const char* GetShader() const;
  void SetShaderProperties(ezReflectedClass* pProperties);
  ezReflectedClass* GetShaderProperties() const;
  void SetShaderMode(ezEnum<ezMaterialShaderMode> mode);
  ezEnum<ezMaterialShaderMode> GetShaderMode() const { return m_ShaderMode; }

  void SetDocument(ezMaterialAssetDocument* pDocument);
  void UpdateShader(bool bForce = false);

  void DeleteProperties();
  void CreateProperties(const char* szShaderPath);

  void SaveOldValues();
  void LoadOldValues();

  ezString ResolveRelativeShaderPath() const;
  ezString GetAutoGenShaderPathAbs() const;

  static void PropertyMetaStateEventHandler(ezPropertyMetaStateEvent& e);

public:
  ezString m_sBaseMaterial;
  ezString m_sSurface;
  ezString m_sShader;
  ezString m_sAssetFilterTags;

  ezMap<ezString, ezVariant> m_CachedProperties;
  ezMaterialAssetDocument* m_pDocument = nullptr;
  ezEnum<ezMaterialShaderMode> m_ShaderMode;
};

class ezMaterialAssetDocument : public ezSimpleAssetDocument<ezMaterialAssetProperties>
{
  EZ_ADD_DYNAMIC_REFLECTION(ezMaterialAssetDocument, ezSimpleAssetDocument<ezMaterialAssetProperties>);

public:
  ezMaterialAssetDocument(ezStringView sDocumentPath);
  ~ezMaterialAssetDocument();

  ezDocumentObject* GetShaderPropertyObject();
  const ezDocumentObject* GetShaderPropertyObject() const;

  void SetBaseMaterial(const char* szBaseMaterial);

  ezStatus WriteMaterialAsset(ezStreamWriter& inout_stream, const ezPlatformProfile* pAssetProfile, bool bEmbedLowResData) const;

  /// Will make sure that the visual shader is rebuilt.
  /// Typically called during asset transformation, but can be triggered manually to enforce getting visual shader node changes in.
  ezStatus RecreateVisualShaderFile(const ezAssetFileHeader& assetHeader);

  /// If shader compilation failed this will modify the output shader file such that transforming it again, will trigger a full
  /// regeneration Otherwise the AssetCurator would early out
  void TagVisualShaderFileInvalid(const ezPlatformProfile* pAssetProfile, const char* szError);

  /// Deletes all Visual Shader nodes that are not connected to the output
  void RemoveDisconnectedNodes();

  static ezUuid GetLitBaseMaterial();
  static ezUuid GetLitAlphaTestBaseMaterial();
  static ezUuid GetNeutralNormalMap();

  virtual void GetSupportedMimeTypesForPasting(ezDynamicArray<ezString>& out_mimeTypes) const override;
  virtual bool CopySelectedObjects(ezAbstractObjectGraph& out_objectGraph, ezStringBuilder& out_sMimeType) const override;
  virtual bool Paste(const ezArrayPtr<PasteInfo>& info, const ezAbstractObjectGraph& objectGraph, bool bAllowPickedPosition, ezStringView sMimeType) override;

  ezEvent<const ezMaterialVisualShaderEvent&> m_VisualShaderEvents;
  ezEnum<ezMaterialAssetPreview> m_PreviewModel;

protected:
  ezUuid GetSeedFromBaseMaterial(const ezAbstractObjectGraph* pBaseGraph);
  static ezUuid GetMaterialNodeGuid(const ezAbstractObjectGraph& graph);

  /// Adds shader properties, that the instance has but the base graphs don't, with their default value to the base graphs.
  ///
  /// When a parameter is added to the shader of the base material, all materials that use it get that parameter as well, initialized with the default value.
  /// The previous version of the base material doesn't contain the parameter, though. Without adding it there, the default value in this material would
  /// be considered to be an override and the value that is set in the base material would never be inherited.
  void AddMissingShaderProperties(const ezAbstractObjectGraph& instanceGraph, ezArrayPtr<ezAbstractObjectGraph*> baseGraphs) const;
  virtual void UpdatePrefabObject(ezDocumentObject* pObject, const ezUuid& PrefabAsset, const ezUuid& PrefabSeed, ezStringView sBasePrefab) override;
  virtual void InitializeAfterLoading(bool bFirstTimeCreation) override;

  virtual ezTransformStatus InternalTransformAsset(const char* szTargetFile, ezStringView sOutputTag, const ezPlatformProfile* pAssetProfile, const ezAssetFileHeader& AssetHeader, ezBitflags<ezTransformFlags> transformFlags) override;
  virtual ezTransformStatus InternalTransformAsset(ezStreamWriter& stream, ezStringView sOutputTag, const ezPlatformProfile* pAssetProfile, const ezAssetFileHeader& AssetHeader, ezBitflags<ezTransformFlags> transformFlags) override;
  virtual ezTransformStatus InternalCreateThumbnail(const ThumbnailInfo& ThumbnailInfo) override;

  virtual void InternalGetMetaDataHash(const ezDocumentObject* pObject, ezUInt64& inout_uiHash) const override;
  virtual void AttachMetaDataBeforeSaving(ezAbstractObjectGraph& graph) const override;
  virtual void RestoreMetaDataAfterLoading(const ezAbstractObjectGraph& graph, bool bUndoable) override;

  virtual void UpdateAssetDocumentInfo(ezAssetDocumentInfo* pInfo) const override;

  void InvalidateCachedShader();
  void EditorEventHandler(const ezEditorAppEvent& e);

private:
  ezStringBuilder m_sCheckPermutations;
  static ezUuid s_LitBaseMaterial;
  static ezUuid s_LitAlphaTextBaseMaterial;
  static ezUuid s_NeutralNormalMap;
};

class ezMaterialObjectManager : public ezVisualShaderNodeManager
{
public:
  virtual ezStatus IsGraphInUse() const override;
};
