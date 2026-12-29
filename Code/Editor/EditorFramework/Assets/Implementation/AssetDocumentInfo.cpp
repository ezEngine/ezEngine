#include <EditorFramework/EditorFrameworkPCH.h>

#include <EditorFramework/Assets/AssetDocumentInfo.h>
#include <Foundation/Serialization/BinarySerializer.h>
#include <Foundation/Serialization/ReflectionSerializer.h>

// clang-format off
EZ_BEGIN_DYNAMIC_REFLECTED_TYPE(ezAssetDocumentInfo, 2, ezRTTIDefaultAllocator<ezAssetDocumentInfo>)
{
  EZ_BEGIN_PROPERTIES
  {
    EZ_SET_MEMBER_PROPERTY("Dependencies", m_TransformDependencies),
    EZ_SET_MEMBER_PROPERTY("References", m_ThumbnailDependencies),
    EZ_SET_MEMBER_PROPERTY("PackageDeps", m_PackageDependencies),
    EZ_SET_MEMBER_PROPERTY("Outputs", m_Outputs),
    EZ_MEMBER_PROPERTY("Hash", m_uiSettingsHash),
    EZ_ACCESSOR_PROPERTY("AssetType", GetAssetsDocumentTypeName, SetAssetsDocumentTypeName),
    EZ_ACCESSOR_PROPERTY("Tags", GetAssetsDocumentTags, SetAssetsDocumentTags),
    EZ_ARRAY_MEMBER_PROPERTY("MetaInfo", m_MetaInfo)->AddFlags(ezPropertyFlags::PointerOwner),
  }
  EZ_END_PROPERTIES;
}
EZ_END_DYNAMIC_REFLECTED_TYPE;
// clang-format on

ezAssetDocumentInfo::ezAssetDocumentInfo()
{
  m_uiSettingsHash = 0;
}

ezAssetDocumentInfo::~ezAssetDocumentInfo()
{
  ClearMetaData();
}

ezAssetDocumentInfo::ezAssetDocumentInfo(ezAssetDocumentInfo&& rhs)
{
  (*this) = std::move(rhs);
}

void ezAssetDocumentInfo::operator=(ezAssetDocumentInfo&& rhs)
{
  m_uiSettingsHash = rhs.m_uiSettingsHash;
  m_TransformDependencies = rhs.m_TransformDependencies;
  m_ThumbnailDependencies = rhs.m_ThumbnailDependencies;
  m_PackageDependencies = rhs.m_PackageDependencies;
  m_Outputs = rhs.m_Outputs;
  m_sAssetsDocumentTypeName = rhs.m_sAssetsDocumentTypeName;
  m_sAssetsDocumentTags = rhs.m_sAssetsDocumentTags;
  m_MetaInfo = std::move(rhs.m_MetaInfo);
}

void ezAssetDocumentInfo::CreateShallowClone(ezAssetDocumentInfo& rhs) const
{
  rhs.m_uiSettingsHash = m_uiSettingsHash;
  rhs.m_TransformDependencies = m_TransformDependencies;
  rhs.m_ThumbnailDependencies = m_ThumbnailDependencies;
  rhs.m_PackageDependencies = m_PackageDependencies;
  rhs.m_Outputs = m_Outputs;
  rhs.m_sAssetsDocumentTypeName = m_sAssetsDocumentTypeName;
  rhs.m_sAssetsDocumentTags = m_sAssetsDocumentTags;
  rhs.m_MetaInfo.Clear();
}

void ezAssetDocumentInfo::ClearMetaData()
{
  for (auto* pObj : m_MetaInfo)
  {
    if (pObj)
    {
      pObj->GetDynamicRTTI()->GetAllocator()->Deallocate(pObj);
    }
  }
  m_MetaInfo.Clear();
}

void ezAssetDocumentInfo::WriteToCache(ezStreamWriter& inout_stream) const
{
  inout_stream << m_DocumentID;
  inout_stream << m_uiSettingsHash;
  inout_stream << m_sAssetsDocumentTypeName;
  inout_stream << m_sAssetsDocumentTags;

  inout_stream.WriteSet(m_TransformDependencies).AssertSuccess();
  inout_stream.WriteSet(m_ThumbnailDependencies).AssertSuccess();
  inout_stream.WriteSet(m_PackageDependencies).AssertSuccess();
  inout_stream.WriteSet(m_Outputs).AssertSuccess();

  ezUInt32 uiNumMetaInfos = 0;
  for (const ezReflectedClass* pObj : m_MetaInfo)
  {
    uiNumMetaInfos += (pObj != nullptr) ? 1 : 0;
  }

  inout_stream << uiNumMetaInfos;
  for (const ezReflectedClass* pObj : m_MetaInfo)
  {
    if (pObj != nullptr)
    {
      inout_stream << pObj->GetDynamicRTTI()->GetTypeName();
      ezReflectionSerializer::WriteObjectToBinary(inout_stream, pObj->GetDynamicRTTI(), pObj);
    }
  }
}

ezResult ezAssetDocumentInfo::ReadFromCache(ezStreamReader& inout_stream)
{
  inout_stream >> m_DocumentID;
  inout_stream >> m_uiSettingsHash;
  inout_stream >> m_sAssetsDocumentTypeName;
  inout_stream >> m_sAssetsDocumentTags;

  EZ_SUCCEED_OR_RETURN(inout_stream.ReadSet(m_TransformDependencies));
  EZ_SUCCEED_OR_RETURN(inout_stream.ReadSet(m_ThumbnailDependencies));
  EZ_SUCCEED_OR_RETURN(inout_stream.ReadSet(m_PackageDependencies));
  EZ_SUCCEED_OR_RETURN(inout_stream.ReadSet(m_Outputs));

  ClearMetaData();

  ezUInt32 uiNumMetaInfos = 0;
  inout_stream >> uiNumMetaInfos;
  for (ezUInt32 i = 0; i < uiNumMetaInfos; ++i)
  {
    ezStringBuilder sType;
    inout_stream >> sType;

    const ezRTTI* pType = ezRTTI::FindTypeByName(sType);
    if (pType == nullptr || !pType->IsDerivedFrom<ezReflectedClass>())
    {
      // The type may belong to a plugin that isn't loaded anymore, skip the data.
      ezAbstractObjectGraph graph;
      ezAbstractGraphBinarySerializer::Read(inout_stream, &graph);
      continue;
    }

    m_MetaInfo.PushBack(static_cast<ezReflectedClass*>(ezReflectionSerializer::ReadObjectFromBinary(inout_stream, pType)));
  }

  return EZ_SUCCESS;
}

const char* ezAssetDocumentInfo::GetAssetsDocumentTypeName() const
{
  return m_sAssetsDocumentTypeName.GetData();
}

const ezString& ezAssetDocumentInfo::GetAssetsDocumentTags() const
{
  return m_sAssetsDocumentTags;
}

void ezAssetDocumentInfo::SetAssetsDocumentTypeName(const char* szSz)
{
  m_sAssetsDocumentTypeName.Assign(szSz);
}

void ezAssetDocumentInfo::SetAssetsDocumentTags(const ezString& sTags)
{
  m_sAssetsDocumentTags = sTags;
}

const ezReflectedClass* ezAssetDocumentInfo::GetMetaInfo(const ezRTTI* pType) const
{
  for (auto* pObj : m_MetaInfo)
  {
    if (pObj->GetDynamicRTTI()->IsDerivedFrom(pType))
      return pObj;
  }
  return nullptr;
}
