#include <EditorPluginMcp/EditorPluginMcpPCH.h>

#include <EditorPluginMcp/McpDocument.h>
#include <EditorPluginMcp/McpTools/ObjectFindTool.h>
#include <Mcp/McpJson.h>
#include <Mcp/McpJsonWriter.h>

#include <Core/World/GameObject.h>
#include <EditorFramework/Assets/AssetCurator.h>
#include <EditorFramework/Document/GameObjectDocument.h>
#include <Foundation/Reflection/ReflectionUtils.h>
#include <Foundation/Utilities/ConversionUtils.h>
#include <ToolsFoundation/Object/DocumentObjectManager.h>

// clang-format off
EZ_BEGIN_DYNAMIC_REFLECTED_TYPE(ezMcpObjectFindTool, 1, ezRTTIDefaultAllocator<ezMcpObjectFindTool>)
EZ_END_DYNAMIC_REFLECTED_TYPE;
// clang-format on

namespace
{
  constexpr ezInt64 c_iObjectFindDefaultLimit = 50;
  constexpr ezInt64 c_iObjectFindMaxLimit = 500;
  constexpr ezUInt32 c_uiObjectFindMaxElements = 64;

  struct ObjectFindQuery
  {
    ezString m_sName;
    const ezRTTI* m_pType = nullptr;
    const ezRTTI* m_pComponent = nullptr;
    ezString m_sProperty;
    const ezVariant* m_pValue = nullptr;

    bool m_bNear = false;
    ezVec3 m_vCenter = ezVec3::MakeZero();
    float m_fRadius = 0.0f;

    bool m_bBox = false;
    ezVec3 m_vMin = ezVec3::MakeZero();
    ezVec3 m_vMax = ezVec3::MakeZero();

    // set while searching, to tell a misspelled property from a value that nothing has
    bool m_bPropertySeen = false;
  };

  struct ObjectFindMatch
  {
    const ezDocumentObject* m_pObject = nullptr;
    ezVec3 m_vPosition = ezVec3::MakeZero();
    bool m_bIsGameObject = false;
    float m_fDistance = 0.0f;
    ezUInt32 m_uiOrder = 0;

    bool operator<(const ObjectFindMatch& rhs) const
    {
      if (m_fDistance != rhs.m_fDistance)
        return m_fDistance < rhs.m_fDistance;

      return m_uiOrder < rhs.m_uiOrder;
    }
  };

  bool ObjectFindIsGameObject(const ezDocumentObject* pObject)
  {
    return pObject->GetType() != nullptr && pObject->GetType()->IsDerivedFrom(ezGetStaticRTTI<ezGameObject>());
  }

  ezTransform ObjectFindGlobalTransform(const ezDocumentObject* pObject)
  {
    if (pObject == nullptr)
      return ezTransform::MakeIdentity();

    const ezTransform parent = ObjectFindGlobalTransform(pObject->GetParent());

    if (!ObjectFindIsGameObject(pObject))
      return parent;

    return ezTransform::MakeGlobalTransform(parent, ezGameObjectDocument::QueryLocalTransform(pObject));
  }

  /// Reads a vector, quaternion or color, either from a variant or from the array / object form of the tool arguments.
  bool ObjectFindComponents(const ezVariant& value, ezVec4d& out_vComponents, ezUInt32& out_uiCount)
  {
    auto Set = [&](ezUInt32 uiCount, double x, double y, double z, double w)
    {
      out_uiCount = uiCount;
      out_vComponents.Set(x, y, z, w);
      return true;
    };

    switch (value.GetType())
    {
      case ezVariant::Type::Vector2:
      {
        const ezVec2 v = value.Get<ezVec2>();
        return Set(2, v.x, v.y, 0, 0);
      }
      case ezVariant::Type::Vector3:
      {
        const ezVec3 v = value.Get<ezVec3>();
        return Set(3, v.x, v.y, v.z, 0);
      }
      case ezVariant::Type::Vector4:
      {
        const ezVec4 v = value.Get<ezVec4>();
        return Set(4, v.x, v.y, v.z, v.w);
      }
      case ezVariant::Type::Vector2I:
      {
        const ezVec2I32 v = value.Get<ezVec2I32>();
        return Set(2, v.x, v.y, 0, 0);
      }
      case ezVariant::Type::Vector3I:
      {
        const ezVec3I32 v = value.Get<ezVec3I32>();
        return Set(3, v.x, v.y, v.z, 0);
      }
      case ezVariant::Type::Vector4I:
      {
        const ezVec4I32 v = value.Get<ezVec4I32>();
        return Set(4, v.x, v.y, v.z, v.w);
      }
      case ezVariant::Type::Vector2U:
      {
        const ezVec2U32 v = value.Get<ezVec2U32>();
        return Set(2, v.x, v.y, 0, 0);
      }
      case ezVariant::Type::Vector3U:
      {
        const ezVec3U32 v = value.Get<ezVec3U32>();
        return Set(3, v.x, v.y, v.z, 0);
      }
      case ezVariant::Type::Vector4U:
      {
        const ezVec4U32 v = value.Get<ezVec4U32>();
        return Set(4, v.x, v.y, v.z, v.w);
      }
      case ezVariant::Type::Quaternion:
      {
        const ezQuat q = value.Get<ezQuat>();
        return Set(4, q.x, q.y, q.z, q.w);
      }
      case ezVariant::Type::Color:
      {
        const ezColor c = value.Get<ezColor>();
        return Set(4, c.r, c.g, c.b, c.a);
      }
      case ezVariant::Type::ColorGamma:
      {
        const ezColorGammaUB c = value.Get<ezColorGammaUB>();
        return Set(4, c.r, c.g, c.b, c.a);
      }
      default:
        break;
    }

    if (value.IsA<ezVariantArray>())
    {
      const ezVariantArray& a = value.Get<ezVariantArray>();

      if (a.GetCount() < 2 || a.GetCount() > 4)
        return false;

      for (ezUInt32 i = 0; i < a.GetCount(); ++i)
      {
        if (!a[i].IsNumber())
          return false;

        out_vComponents.GetData()[i] = a[i].ConvertTo<double>();
      }

      out_uiCount = a.GetCount();
      return true;
    }

    if (value.IsA<ezVariantDictionary>())
    {
      const ezVariantDictionary& d = value.Get<ezVariantDictionary>();
      const bool bColor = d.Contains("r");
      const char* szNames[4] = {bColor ? "r" : "x", bColor ? "g" : "y", bColor ? "b" : "z", bColor ? "a" : "w"};

      out_uiCount = 0;
      for (ezUInt32 i = 0; i < 4; ++i)
      {
        const ezVariant* pComponent = nullptr;
        if (!d.TryGetValue(szNames[i], pComponent) || !pComponent->IsNumber())
          break;

        out_vComponents.GetData()[i] = pComponent->ConvertTo<double>();
        ++out_uiCount;
      }

      return out_uiCount >= 2 && out_uiCount == d.GetCount();
    }

    return false;
  }

  bool ObjectFindNumbersEqual(double a, double b)
  {
    return ezMath::Abs(a - b) <= 1e-5 * ezMath::Max(1.0, ezMath::Abs(a));
  }

  bool ObjectFindValueMatches(const ezVariant& actual, const ezAbstractProperty* pProp, const ezVariant& wanted)
  {
    if (!actual.IsValid())
      return false;

    const ezRTTI* pPropType = pProp->GetSpecificType();

    if (pProp->GetFlags().IsAnySet(ezPropertyFlags::IsEnum | ezPropertyFlags::Bitflags) && pPropType != nullptr && actual.CanConvertTo<ezInt64>())
    {
      ezInt64 iWanted = 0;

      if (wanted.IsA<ezString>())
      {
        if (!ezReflectionUtils::StringToEnumeration(pPropType, wanted.Get<ezString>(), iWanted))
          return false;
      }
      else if (wanted.IsNumber())
        iWanted = wanted.ConvertTo<ezInt64>();
      else
        return false;

      return actual.ConvertTo<ezInt64>() == iWanted;
    }

    if (actual.IsA<bool>())
    {
      if (wanted.IsA<ezString>())
        return wanted.Get<ezString>().IsEqual_NoCase(actual.Get<bool>() ? "true" : "false");

      return (wanted.IsA<bool>() || wanted.IsNumber()) && wanted.ConvertTo<bool>() == actual.Get<bool>();
    }

    if (actual.IsNumber() || actual.IsA<ezAngle>() || actual.IsA<ezTime>())
    {
      // angles in degrees and times in seconds, as the other object tools take them
      const double fActual = actual.IsA<ezAngle>() ? actual.Get<ezAngle>().GetDegree() : (actual.IsA<ezTime>() ? actual.Get<ezTime>().GetSeconds() : actual.ConvertTo<double>());

      if (!wanted.IsNumber() && !wanted.IsA<ezString>())
        return false;

      ezResult conversion = EZ_FAILURE;
      const ezVariant number = wanted.ConvertTo(ezVariant::Type::Double, &conversion);

      return conversion.Succeeded() && ObjectFindNumbersEqual(fActual, number.Get<double>());
    }

    ezVec4d vActual = ezVec4d::MakeZero();
    ezUInt32 uiActualCount = 0;
    if (ObjectFindComponents(actual, vActual, uiActualCount))
    {
      ezVec4d vWanted = ezVec4d::MakeZero();
      ezUInt32 uiWantedCount = 0;
      if (!ObjectFindComponents(wanted, vWanted, uiWantedCount))
        return false;

      const bool bColor = actual.IsA<ezColor>() || actual.IsA<ezColorGammaUB>();
      if (uiWantedCount != uiActualCount && !(bColor && uiWantedCount == 3))
        return false;

      for (ezUInt32 i = 0; i < uiWantedCount; ++i)
      {
        if (!ObjectFindNumbersEqual(vActual.GetData()[i], vWanted.GetData()[i]))
          return false;
      }

      return true;
    }

    if (!actual.CanConvertTo<ezString>() || !wanted.CanConvertTo<ezString>())
      return false;

    const ezString sActual = actual.ConvertTo<ezString>();
    const ezString sWanted = wanted.ConvertTo<ezString>();

    if (sWanted.IsEmpty())
      return sActual.IsEmpty();

    if (sActual.FindSubString_NoCase(sWanted) != nullptr)
      return true;

    // asset references are stored as guids, which nobody searches by, so the path of the asset counts as well
    if (ezConversionUtils::IsStringUuid(sActual) && ezAssetCurator::GetSingleton() != nullptr)
    {
      const auto subAsset = ezAssetCurator::GetSingleton()->GetSubAsset(ezConversionUtils::ConvertStringToUuid(sActual));

      if (subAsset.isValid() && subAsset->m_pAssetInfo != nullptr)
      {
        const ezString sPath = subAsset->m_pAssetInfo->m_Path.GetDataDirParentRelativePath();
        return sPath.FindSubString_NoCase(sWanted) != nullptr;
      }
    }

    return false;
  }

  bool ObjectFindPropertyMatches(const ezDocumentObject* pObject, ObjectFindQuery& ref_query)
  {
    const ezRTTI* pType = pObject->GetType();
    const ezAbstractProperty* pProp = pType != nullptr ? pType->FindPropertyByName(ref_query.m_sProperty) : nullptr;

    if (pProp == nullptr)
      return false;

    const ezPropertyCategory::Enum category = pProp->GetCategory();

    if (category != ezPropertyCategory::Member && category != ezPropertyCategory::Array && category != ezPropertyCategory::Set &&
        category != ezPropertyCategory::Map)
      return false;

    ref_query.m_bPropertySeen = true;

    if (ref_query.m_pValue == nullptr)
      return true;

    const ezIReflectedTypeAccessor& accessor = pObject->GetTypeAccessor();

    if (category == ezPropertyCategory::Member)
      return ObjectFindValueMatches(accessor.GetValue(ref_query.m_sProperty), pProp, *ref_query.m_pValue);

    // containers match when any element does
    ezDynamicArray<ezVariant> keys;
    if (!accessor.GetKeys(ref_query.m_sProperty, keys))
      return false;

    for (const ezVariant& key : keys)
    {
      if (ObjectFindValueMatches(accessor.GetValue(ref_query.m_sProperty, key), pProp, *ref_query.m_pValue))
        return true;
    }

    return false;
  }

  /// \param transform Global transform of the closest game object, which is the object itself if it is one.
  bool ObjectFindMatches(const ezDocumentObject* pObject, const ezTransform& transform, ObjectFindQuery& ref_query, float& out_fDistance)
  {
    out_fDistance = 0.0f;

    if (ref_query.m_pType != nullptr && (pObject->GetType() == nullptr || !pObject->GetType()->IsDerivedFrom(ref_query.m_pType)))
      return false;

    if (!ref_query.m_sName.IsEmpty())
    {
      const ezString sName = ezMcpDocument::GetObjectName(pObject);
      if (sName.FindSubString_NoCase(ref_query.m_sName) == nullptr)
        return false;
    }

    if (ref_query.m_pComponent != nullptr)
    {
      if (!ObjectFindIsGameObject(pObject))
        return false;

      bool bFound = false;
      for (const ezDocumentObject* pChild : pObject->GetChildren())
      {
        if (pChild->GetParentProperty() == "Components"_ezsv && pChild->GetType() != nullptr && pChild->GetType()->IsDerivedFrom(ref_query.m_pComponent))
        {
          bFound = true;
          break;
        }
      }

      if (!bFound)
        return false;
    }

    if (ref_query.m_bNear || ref_query.m_bBox)
    {
      if (!ObjectFindIsGameObject(pObject) && pObject->GetParentProperty() != "Components"_ezsv)
        return false;

      const ezVec3 p = transform.m_vPosition;

      if (ref_query.m_bNear)
      {
        out_fDistance = (p - ref_query.m_vCenter).GetLength();
        if (out_fDistance > ref_query.m_fRadius)
          return false;
      }

      if (ref_query.m_bBox && (p.x < ref_query.m_vMin.x || p.y < ref_query.m_vMin.y || p.z < ref_query.m_vMin.z || p.x > ref_query.m_vMax.x ||
                                p.y > ref_query.m_vMax.y || p.z > ref_query.m_vMax.z))
        return false;
    }

    if (!ref_query.m_sProperty.IsEmpty() && !ObjectFindPropertyMatches(pObject, ref_query))
      return false;

    return true;
  }

  void ObjectFindSearch(const ezDocumentObject* pParent, const ezTransform& parentTransform, ObjectFindQuery& ref_query,
    ezDynamicArray<ObjectFindMatch>& ref_matches)
  {
    for (const ezDocumentObject* pObject : pParent->GetChildren())
    {
      const bool bIsGameObject = ObjectFindIsGameObject(pObject);

      // composed on the way down, computing it upwards per object would be too slow for large scenes
      const ezTransform transform =
        bIsGameObject ? ezTransform::MakeGlobalTransform(parentTransform, ezGameObjectDocument::QueryLocalTransform(pObject)) : parentTransform;

      float fDistance = 0.0f;
      if (ObjectFindMatches(pObject, transform, ref_query, fDistance))
      {
        ObjectFindMatch& match = ref_matches.ExpandAndGetRef();
        match.m_pObject = pObject;
        match.m_vPosition = transform.m_vPosition;
        match.m_bIsGameObject = bIsGameObject;
        match.m_fDistance = fDistance;
        match.m_uiOrder = ref_matches.GetCount();
      }

      ObjectFindSearch(pObject, transform, ref_query, ref_matches);
    }
  }

  void ObjectFindWriteValue(ezMcpJsonWriter& ref_writer, const ezVariant& value, const ezAbstractProperty* pProp)
  {
    const ezRTTI* pPropType = pProp->GetSpecificType();

    if (pProp->GetFlags().IsAnySet(ezPropertyFlags::IsEnum | ezPropertyFlags::Bitflags) && pPropType != nullptr && value.CanConvertTo<ezInt64>())
    {
      ezStringBuilder sName;
      if (ezReflectionUtils::EnumerationToString(pPropType, value.ConvertTo<ezInt64>(), sName, ezReflectionUtils::EnumConversionMode::ValueNameOnly))
      {
        ref_writer.WriteString(sName);
        return;
      }
    }

    // sub objects are reported by their guid
    if (value.IsA<ezUuid>())
    {
      ezStringBuilder sGuid;
      ezConversionUtils::ToString(value.Get<ezUuid>(), sGuid);
      ref_writer.WriteString(sGuid);
      return;
    }

    if (!value.IsValid())
    {
      ref_writer.WriteNULL();
      return;
    }

    ref_writer.WriteVariant(value);
  }

  void ObjectFindWriteProperty(ezMcpJsonWriter& ref_writer, const ezDocumentObject* pObject, ezStringView sProperty)
  {
    const ezRTTI* pType = pObject->GetType();
    const ezAbstractProperty* pProp = pType != nullptr ? pType->FindPropertyByName(sProperty) : nullptr;

    if (pProp == nullptr)
      return;

    const ezIReflectedTypeAccessor& accessor = pObject->GetTypeAccessor();

    switch (pProp->GetCategory())
    {
      case ezPropertyCategory::Member:
        ref_writer.BeginVariable(sProperty);
        ObjectFindWriteValue(ref_writer, accessor.GetValue(sProperty), pProp);
        ref_writer.EndVariable();
        break;

      case ezPropertyCategory::Array:
      case ezPropertyCategory::Set:
      {
        ezDynamicArray<ezVariant> keys;
        accessor.GetKeys(sProperty, keys);

        ref_writer.BeginArray(sProperty);
        for (ezUInt32 i = 0; i < ezMath::Min(keys.GetCount(), c_uiObjectFindMaxElements); ++i)
        {
          ObjectFindWriteValue(ref_writer, accessor.GetValue(sProperty, keys[i]), pProp);
        }
        ref_writer.EndArray();
        break;
      }

      case ezPropertyCategory::Map:
      {
        ezDynamicArray<ezVariant> keys;
        accessor.GetKeys(sProperty, keys);

        ref_writer.BeginObject(sProperty);
        for (ezUInt32 i = 0; i < ezMath::Min(keys.GetCount(), c_uiObjectFindMaxElements); ++i)
        {
          const ezString sKey = keys[i].ConvertTo<ezString>();
          ref_writer.BeginVariable(sKey);
          ObjectFindWriteValue(ref_writer, accessor.GetValue(sProperty, keys[i]), pProp);
          ref_writer.EndVariable();
        }
        ref_writer.EndObject();
        break;
      }

      default:
        break;
    }
  }

  bool ObjectFindReadVec3(const ezVariantDictionary& dict, ezStringView sKey, ezVec3& out_vResult)
  {
    const ezVariant* pValue = nullptr;
    ezVec4d vComponents = ezVec4d::MakeZero();
    ezUInt32 uiCount = 0;

    if (!dict.TryGetValue(sKey, pValue) || !ObjectFindComponents(*pValue, vComponents, uiCount) || uiCount != 3)
      return false;

    out_vResult.Set(static_cast<float>(vComponents.x), static_cast<float>(vComponents.y), static_cast<float>(vComponents.z));
    return true;
  }

  ezResult ObjectFindReadType(const ezVariantDictionary& arguments, ezStringView sKey, const ezRTTI*& out_pType, ezMcpToolResult& out_result)
  {
    if (!arguments.Contains(sKey))
      return EZ_SUCCESS;

    const ezStringView sType = ezMcpJson::GetString(arguments, sKey);
    out_pType = sType.IsEmpty() ? nullptr : ezRTTI::FindTypeByName(sType);

    if (out_pType == nullptr)
    {
      ezStringBuilder s;
      s.SetFormat("'{}': '{}' is not a known type. Pass the exact type name, e.g. 'ezGameObject' or 'ezPointLightComponent' - "
                  "'rtti_derived_types' of 'ezComponent' lists the component types.",
        sKey, sType);
      out_result.SetError(s);
      return EZ_FAILURE;
    }

    return EZ_SUCCESS;
  }
} // namespace

void ezMcpObjectFindTool::GetSupportedTools(ezDynamicArray<ezMcpToolDesc>& out_tools) const
{
  ezMcpToolDesc& desc = out_tools.ExpandAndGetRef();
  desc.m_sName = "object_find";
  desc.m_sDescription =
    "Searches all objects of an open document, at any depth, and returns those that match every given filter. Use it instead of "
    "walking 'object_tree' to find objects by name, type, component, property value or position in a scene. Read only. "
    "Each result has guid, name, type, parent guid, 'parentProperty' if it is not 'Children' (components have 'Components'), for "
    "game objects the global 'position', with 'near' the 'distance', and under 'properties' the values of the requested "
    "properties, so no follow up call per object is needed. Results are in hierarchy order, or nearest first with 'near'. "
    "'totalMatches' counts all matches; if not all were returned, 'nextOffset' is the 'offset' for the next call. "
    "The area filters 'near' and 'box' test the global position of game objects; a component is at the position of its game "
    "object, other objects never match them. "
    "Without any filter all objects are listed.";
  desc.m_sInputSchema = R"({"type":"object","properties":{)"
                        R"("document":{"type":"string","description":"Guid or path of an open document."},)"
                        R"("below":{"type":"string","description":"Guid of an object. Only search below it in the tree (the object itself is not included)."},)"
                        R"("name":{"type":"string","description":"Case insensitive substring of the object's name."},)"
                        R"("type":{"type":"string","description":"Type of the object, derived types match as well. E.g. 'ezGameObject'."},)"
                        R"("component":{"type":"string","description":"Only game objects that have a component of this type or a derived one."},)"
                        R"("property":{"type":"string","description":"Only objects that have this property (a direct property, no dotted paths)."},)"
                        R"("value":{"description":"Together with 'property': the value it must have. Numbers and vectors ([x,y,z]) are compared numerically (angles in degrees), enums by value name, strings and asset references by case insensitive substring (of the guid or the asset path). For arrays, sets and maps any element may match."},)"
                        R"("near":{"type":"object","properties":{"position":{"type":"array","items":{"type":"number"}},"radius":{"type":"number"}},"description":"Only within 'radius' of the global 'position' [x,y,z]."},)"
                        R"("box":{"type":"object","properties":{"min":{"type":"array","items":{"type":"number"}},"max":{"type":"array","items":{"type":"number"}}},"description":"Only inside this axis aligned box in global space."},)"
                        R"("properties":{"type":"array","items":{"type":"string"},"description":"Names of properties whose values to include for every result. Objects without such a property omit it."},)"
                        R"("offset":{"type":"number","description":"Number of matches to skip. Defaults to 0."},)"
                        R"("limit":{"type":"number","description":"Maximum number of results. Defaults to 50, at most 500."})"
                        R"(},"required":["document"]})";
}

void ezMcpObjectFindTool::Execute(ezStringView sToolName, const ezVariantDictionary& arguments, ezMcpToolResult& out_result)
{
  ezDocument* pDocument = ezMcpDocument::FindForObjects(ezMcpJson::GetString(arguments, "document"), out_result);

  if (pDocument == nullptr)
    return;

  ObjectFindQuery query;

  for (const char* szKey : {"below", "name", "property"})
  {
    if (arguments.Contains(szKey) && ezMcpJson::GetString(arguments, szKey).IsEmpty())
    {
      ezStringBuilder s;
      s.SetFormat("'{}' has to be a non-empty string. Omit it to not filter by it.", szKey);
      out_result.SetError(s);
      return;
    }
  }

  query.m_sName = ezMcpJson::GetString(arguments, "name");
  query.m_sProperty = ezMcpJson::GetString(arguments, "property");

  if (ObjectFindReadType(arguments, "type", query.m_pType, out_result).Failed() ||
      ObjectFindReadType(arguments, "component", query.m_pComponent, out_result).Failed())
    return;

  if (arguments.TryGetValue("value", query.m_pValue))
  {
    if (query.m_sProperty.IsEmpty() || !query.m_pValue->IsValid())
    {
      out_result.SetError("'value' needs 'property' and must not be null.");
      return;
    }
  }

  if (arguments.Contains("near"))
  {
    const ezVariantDictionary* pNear = ezMcpJson::GetDict(arguments, "near");

    if (pNear == nullptr || !ObjectFindReadVec3(*pNear, "position", query.m_vCenter) || ezMcpJson::GetDouble(*pNear, "radius", -1.0) < 0.0)
    {
      out_result.SetError("'near' has to be an object like {\"position\":[x,y,z],\"radius\":r} with a radius of at least 0.");
      return;
    }

    query.m_bNear = true;
    query.m_fRadius = static_cast<float>(ezMcpJson::GetDouble(*pNear, "radius", 0.0));
  }

  if (arguments.Contains("box"))
  {
    const ezVariantDictionary* pBox = ezMcpJson::GetDict(arguments, "box");

    if (pBox == nullptr || !ObjectFindReadVec3(*pBox, "min", query.m_vMin) || !ObjectFindReadVec3(*pBox, "max", query.m_vMax) ||
        query.m_vMin.x > query.m_vMax.x || query.m_vMin.y > query.m_vMax.y || query.m_vMin.z > query.m_vMax.z)
    {
      out_result.SetError("'box' has to be an object like {\"min\":[x,y,z],\"max\":[x,y,z]} with min not larger than max.");
      return;
    }

    query.m_bBox = true;
  }

  ezDynamicArray<ezString> properties;
  if (!ezMcpJson::GetStringArray(arguments, "properties", properties) && arguments.Contains("properties"))
  {
    out_result.SetError("'properties' has to be an array of property names.");
    return;
  }

  const ezInt64 iOffset = ezMcpJson::GetInt(arguments, "offset", 0);
  const ezInt64 iLimit = ezMcpJson::GetInt(arguments, "limit", c_iObjectFindDefaultLimit);

  if (iOffset < 0 || iLimit < 1)
  {
    out_result.SetError("'offset' has to be at least 0 and 'limit' at least 1.");
    return;
  }

  const ezDocumentObject* pStart = pDocument->GetObjectManager()->GetRootObject();

  if (arguments.Contains("below"))
  {
    ezStringBuilder sError;
    pStart = ezMcpDocument::ResolveObject(pDocument, ezMcpJson::GetString(arguments, "below"), sError);

    if (pStart == nullptr)
    {
      out_result.SetError(sError);
      return;
    }
  }

  ezDynamicArray<ObjectFindMatch> matches;
  ObjectFindSearch(pStart, ObjectFindGlobalTransform(pStart), query, matches);

  if (query.m_bNear)
    matches.Sort();

  const ezUInt32 uiTotal = matches.GetCount();
  const ezUInt32 uiFirst = static_cast<ezUInt32>(ezMath::Min<ezInt64>(iOffset, uiTotal));
  const ezUInt32 uiEnd = uiFirst + static_cast<ezUInt32>(ezMath::Min<ezInt64>(ezMath::Min(iLimit, c_iObjectFindMaxLimit), uiTotal - uiFirst));

  ezMcpJsonWriter writer;
  writer.BeginObject();
  writer.AddVariableString("document", pDocument->GetDocumentPath());
  writer.AddVariableUInt32("totalMatches", uiTotal);
  writer.AddVariableUInt32("returned", uiEnd - uiFirst);
  writer.AddVariableUInt32("offset", static_cast<ezUInt32>(ezMath::Min<ezInt64>(iOffset, ezMath::MaxValue<ezUInt32>())));

  if (uiEnd < uiTotal)
    writer.AddVariableUInt32("nextOffset", uiEnd);

  if (!query.m_sProperty.IsEmpty() && !query.m_bPropertySeen && uiTotal == 0)
    writer.AddVariableString("note", "No object that passed the other filters has a property of this name. Property names are case sensitive, "
                                     "'object_properties' lists them.");

  writer.BeginArray("objects");
  for (ezUInt32 i = uiFirst; i < uiEnd; ++i)
  {
    const ObjectFindMatch& match = matches[i];
    const ezDocumentObject* pObject = match.m_pObject;

    writer.BeginObject();

    ezStringBuilder sGuid;
    ezConversionUtils::ToString(pObject->GetGuid(), sGuid);
    writer.AddVariableString("guid", sGuid);

    const ezString sName = ezMcpDocument::GetObjectName(pObject);
    if (!sName.IsEmpty())
      writer.AddVariableString("name", sName);

    writer.AddVariableString("type", pObject->GetType() != nullptr ? pObject->GetType()->GetTypeName() : ezStringView());

    // top level objects have the document's internal root as parent, which no tool hands out
    if (pObject->GetParent() != nullptr && pObject->GetParent() != pDocument->GetObjectManager()->GetRootObject())
    {
      ezConversionUtils::ToString(pObject->GetParent()->GetGuid(), sGuid);
      writer.AddVariableString("parent", sGuid);
    }

    const ezStringView sParentProperty = pObject->GetParentProperty();
    if (!sParentProperty.IsEmpty() && sParentProperty != "Children"_ezsv)
      writer.AddVariableString("parentProperty", sParentProperty);

    if (match.m_bIsGameObject)
    {
      writer.BeginVariable("position");
      writer.WriteVariant(ezVariant(match.m_vPosition));
      writer.EndVariable();
    }

    if (query.m_bNear)
      writer.AddVariableFloat("distance", match.m_fDistance);

    if (!properties.IsEmpty())
    {
      writer.BeginObject("properties");
      for (const ezString& sProperty : properties)
      {
        ObjectFindWriteProperty(writer, pObject, sProperty);
      }
      writer.EndObject();
    }

    writer.EndObject();
  }
  writer.EndArray();
  writer.EndObject();

  out_result.m_sText = writer.GetResult();
}
