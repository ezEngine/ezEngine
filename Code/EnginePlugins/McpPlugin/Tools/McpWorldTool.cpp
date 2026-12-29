#include <McpPlugin/McpPluginPCH.h>

#include <McpPlugin/Tools/McpWorldTool.h>

#include <Core/GameState/GameStateBase.h>
#include <Core/World/World.h>
#include <GameEngine/GameState/GameState.h>
#include <Mcp/McpJson.h>
#include <Mcp/McpJsonWriter.h>

#include <Foundation/IO/OSFile.h>
#include <Foundation/Reflection/ReflectionUtils.h>
#include <Foundation/Utilities/ConversionUtils.h>

// clang-format off
EZ_BEGIN_DYNAMIC_REFLECTED_TYPE(ezMcpWorldTool, 1, ezRTTIDefaultAllocator<ezMcpWorldTool>)
EZ_END_DYNAMIC_REFLECTED_TYPE;
// clang-format on

namespace
{
  constexpr ezUInt32 c_uiWorldToolMaxElements = 64;
  constexpr ezUInt32 c_uiWorldToolMaxChildren = 100;
  constexpr ezUInt32 c_uiWorldToolMaxStringLength = 1000;
  constexpr ezUInt32 c_uiWorldToolMaxChannels = 32;
  constexpr ezUInt32 c_uiWorldToolMaxSamples = 20000;

  ezWorld* WorldToolGetWorld(ezStringBuilder& out_sError)
  {
    ezGameApplicationBase* pApp = ezGameApplicationBase::GetGameApplicationBaseInstance();
    ezGameState* pGameState = pApp != nullptr ? ezDynamicCast<ezGameState*>(pApp->GetActiveGameState()) : nullptr;
    ezWorld* pWorld = pGameState != nullptr ? pGameState->GetMainWorld() : nullptr;

    if (pWorld == nullptr)
    {
      out_sError = "There is no running world: no game state is active (see game_info). In the editor, start play-the-game first.";
    }

    return pWorld;
  }

  void WorldToolHandleToString(const ezWorld& world, ezGameObjectHandle hObject, ezStringBuilder& out_sHandle)
  {
    out_sHandle.SetFormat("go:{}:{}", ezArgU(world.GetHandle().GetInternalID().m_Data, 1, false, 16),
      ezArgU(hObject.GetInternalID().m_Data, 1, false, 16));
  }

  ezVec3 WorldToolGetVelocity(const ezGameObject& object)
  {
    // the previous transform of static objects is never updated, so their velocity would be garbage
    return object.IsDynamic() ? object.GetLinearVelocity() : ezVec3::MakeZero();
  }

  void WorldToolWriteNumber(ezMcpJsonWriter& ref_writer, double fValue)
  {
    if (!ezMath::IsFinite(fValue))
    {
      ref_writer.WriteString("NaN");
      return;
    }

    // every digit costs the caller, and nothing here is more precise than this anyway
    if (ezMath::Abs(fValue) < 1e12)
    {
      fValue = ezMath::Round(fValue * 100000.0) / 100000.0;
    }

    ref_writer.WriteDouble(fValue);
  }

  void WorldToolAddNumber(ezMcpJsonWriter& ref_writer, ezStringView sName, double fValue)
  {
    ref_writer.BeginVariable(sName);
    WorldToolWriteNumber(ref_writer, fValue);
    ref_writer.EndVariable();
  }

  void WorldToolAddNumbers(ezMcpJsonWriter& ref_writer, ezStringView sName, const float* pValues, ezUInt32 uiCount)
  {
    ref_writer.BeginArray(sName);
    for (ezUInt32 i = 0; i < uiCount; ++i)
    {
      WorldToolWriteNumber(ref_writer, pValues[i]);
    }
    ref_writer.EndArray();
  }

  void WorldToolAddVec3(ezMcpJsonWriter& ref_writer, ezStringView sName, const ezVec3& v)
  {
    WorldToolAddNumbers(ref_writer, sName, &v.x, 3);
  }

  /// yaw, pitch, roll in degrees
  ezVec3 WorldToolYawPitchRoll(const ezQuat& q)
  {
    ezAngle roll, pitch, yaw;
    q.GetAsEulerAngles(roll, pitch, yaw);
    return ezVec3(yaw.GetDegree(), pitch.GetDegree(), roll.GetDegree());
  }

  ezResult WorldToolReadVec3(const ezVariant& value, ezVec3& out_vResult)
  {
    if (!value.IsA<ezVariantArray>() || value.Get<ezVariantArray>().GetCount() != 3)
      return EZ_FAILURE;

    float v[3];
    for (ezUInt32 i = 0; i < 3; ++i)
    {
      const ezVariant& element = value.Get<ezVariantArray>()[i];
      if (!element.IsNumber())
        return EZ_FAILURE;

      const double f = element.ConvertTo<double>();
      if (!ezMath::IsFinite(f) || ezMath::Abs(f) > 1e9)
        return EZ_FAILURE;

      v[i] = static_cast<float>(f);
    }

    out_vResult.Set(v[0], v[1], v[2]);
    return EZ_SUCCESS;
  }

  /// Accepts a handle string, a global key or a unique object name.
  ezGameObject* WorldToolResolveObject(ezWorld& ref_world, ezStringView sRef, ezStringBuilder& out_sError)
  {
    if (sRef.IsEmpty())
    {
      out_sError = "An object reference must be a non-empty string: a handle 'go:...', a global key or a unique object name.";
      return nullptr;
    }

    if (sRef.StartsWith("go:"))
    {
      ezStringBuilder sCopy = sRef;
      ezTempHybridArray<ezStringView, 4> parts;
      sCopy.Split(true, parts, ":");

      ezUInt64 uiWorld = 0;
      ezUInt64 uiObject = 0;
      if (parts.GetCount() != 3 || ezConversionUtils::ConvertHexStringToUInt64(parts[1], uiWorld).Failed() ||
          ezConversionUtils::ConvertHexStringToUInt64(parts[2], uiObject).Failed())
      {
        out_sError.SetFormat("'{}' is not a valid object handle. Handles come from world_objects and look like 'go:1:100000005'.", sRef);
        return nullptr;
      }

      // ezWorld asserts on a handle of a different world index, so both are checked before asking
      const ezGameObjectId id(static_cast<ezGameObjectId::StorageType>(uiObject));
      ezGameObject* pObject = nullptr;
      if (uiWorld != ref_world.GetHandle().GetInternalID().m_Data || id.m_WorldIndex != ref_world.GetIndex())
      {
        out_sError.SetFormat("'{}' is a handle of a different or destroyed world. Get new handles with world_objects.", sRef);
        return nullptr;
      }

      if (!ref_world.TryGetObject(ezGameObjectHandle(id), pObject) || pObject == nullptr)
      {
        out_sError.SetFormat("The object '{}' does not exist (anymore).", sRef);
        return nullptr;
      }

      return pObject;
    }

    ezGameObject* pByKey = nullptr;
    if (ref_world.TryGetObjectWithGlobalKey(ezTempHashedString(sRef), pByKey))
      return pByKey;

    ezHybridArray<ezGameObject*, 16> matches;
    ezUInt32 uiMatches = 0;
    for (auto it = ref_world.GetObjects(); it.IsValid(); ++it)
    {
      if (it->GetName() == sRef)
      {
        ++uiMatches;
        if (matches.GetCount() < 10)
          matches.PushBack(&(*it));
      }
    }

    if (uiMatches == 1)
      return matches[0];

    if (uiMatches == 0)
    {
      out_sError.SetFormat("No object has the global key or the name '{}' (case sensitive). Search with world_objects 'nameContains'.", sRef);
      return nullptr;
    }

    out_sError.SetFormat("{} objects are named '{}', pass one of their handles instead:", uiMatches, sRef);
    for (const ezGameObject* pObject : matches)
    {
      ezStringBuilder sHandle;
      WorldToolHandleToString(ref_world, pObject->GetHandle(), sHandle);
      const ezVec3 p = pObject->GetGlobalPosition();
      out_sError.AppendFormat(" {} at [{}, {}, {}];", sHandle, p.x, p.y, p.z);
    }

    return nullptr;
  }

  /// Finds a component type by name, with or without the 'ez' prefix.
  const ezRTTI* WorldToolFindComponentType(ezStringView sName, ezStringBuilder& out_sError)
  {
    const ezRTTI* pType = ezRTTI::FindTypeByName(sName);

    if (pType == nullptr)
    {
      ezStringBuilder sPrefixed("ez", sName);
      pType = ezRTTI::FindTypeByName(sPrefixed);
    }

    if (pType == nullptr || !pType->IsDerivedFrom<ezComponent>())
    {
      out_sError.SetFormat("'{}' is not a component type. rtti_type_search lists the types.", sName);
      return nullptr;
    }

    return pType;
  }

  /// Whether ezReflectionUtils can turn a value of this property into a variant. It asserts for everything else.
  bool WorldToolCanRead(const ezAbstractProperty* pProp)
  {
    const ezRTTI* pType = pProp->GetSpecificType();
    if (pType == nullptr || pProp->GetFlags().IsSet(ezPropertyFlags::Pointer))
      return false;

    if (pType == ezGetStaticRTTI<const char*>() || pType == ezGetStaticRTTI<ezUntrackedString>() || pType == ezGetStaticRTTI<ezVariant>())
      return true;

    if (pProp->GetFlags().IsSet(ezPropertyFlags::StandardType))
    {
      const ezVariant::Type::Enum type = pType->GetVariantType();
      return type > ezVariant::Type::Invalid && type < ezVariant::Type::LastExtendedType;
    }

    if (pProp->GetFlags().IsAnySet(ezPropertyFlags::IsEnum | ezPropertyFlags::Bitflags))
      return true;

    return pType->GetVariantType() == ezVariant::Type::TypedObject && pType->GetAllocator() != nullptr && pType->GetAllocator()->CanAllocate();
  }

  /// Like ezReflectionUtils::GetComponentCount(), which asserts instead of returning 0 for other types.
  ezUInt32 WorldToolVectorSize(const ezVariant& value)
  {
    if (value.IsA<ezVec2>() || value.IsA<ezVec2I32>() || value.IsA<ezVec2U32>())
      return 2;
    if (value.IsA<ezVec3>() || value.IsA<ezVec3I32>() || value.IsA<ezVec3U32>())
      return 3;
    if (value.IsA<ezVec4>() || value.IsA<ezVec4I32>() || value.IsA<ezVec4U32>())
      return 4;
    return 0;
  }

  bool WorldToolIsFinite(const ezVariant& value)
  {
    if (value.IsFloatingPoint())
      return ezMath::IsFinite(value.ConvertTo<double>());

    const ezUInt32 uiComponents = WorldToolVectorSize(value);
    for (ezUInt32 i = 0; i < uiComponents; ++i)
    {
      if (!ezMath::IsFinite(ezReflectionUtils::GetComponent(value, i)))
        return false;
    }

    return true;
  }

  void WorldToolWriteValue(ezMcpJsonWriter& ref_writer, const ezWorld& world, const ezAbstractProperty* pProp, const ezVariant& value)
  {
    if (!value.IsValid())
    {
      ref_writer.WriteNULL();
      return;
    }

    if (pProp->GetFlags().IsAnySet(ezPropertyFlags::IsEnum | ezPropertyFlags::Bitflags) && value.CanConvertTo<ezInt64>())
    {
      ezStringBuilder sName;
      if (ezReflectionUtils::EnumerationToString(pProp->GetSpecificType(), value.ConvertTo<ezInt64>(), sName, ezReflectionUtils::EnumConversionMode::ValueNameOnly))
      {
        ref_writer.WriteString(sName);
        return;
      }
    }

    if (value.IsA<ezGameObjectHandle>())
    {
      const ezGameObjectHandle hObject = value.Get<ezGameObjectHandle>();
      if (hObject.IsInvalidated())
      {
        ref_writer.WriteNULL();
        return;
      }

      ezStringBuilder sHandle;
      WorldToolHandleToString(world, hObject, sHandle);
      ref_writer.WriteString(sHandle);
      return;
    }

    if (value.IsA<ezAngle>())
    {
      WorldToolWriteNumber(ref_writer, value.Get<ezAngle>().GetDegree());
      return;
    }

    if (value.IsA<ezTime>())
    {
      WorldToolWriteNumber(ref_writer, value.Get<ezTime>().GetSeconds());
      return;
    }

    if (value.IsString())
    {
      const ezString sValue = value.ConvertTo<ezString>();
      if (sValue.GetElementCount() > c_uiWorldToolMaxStringLength)
      {
        ezStringBuilder sShort;
        sShort.SetSubString_ElementCount(sValue.GetData(), c_uiWorldToolMaxStringLength);
        sShort.Append("... (truncated)");
        ref_writer.WriteString(sShort);
        return;
      }
    }

    if (value.IsA<ezDataBuffer>() || (value.IsA<ezVariantArray>() && value.Get<ezVariantArray>().GetCount() > c_uiWorldToolMaxElements))
    {
      ezStringBuilder sNote;
      sNote.SetFormat("({} elements, not shown)", value.IsA<ezDataBuffer>() ? value.Get<ezDataBuffer>().GetCount() : value.Get<ezVariantArray>().GetCount());
      ref_writer.WriteString(sNote);
      return;
    }

    if (!WorldToolIsFinite(value))
    {
      ref_writer.WriteString("NaN");
      return;
    }

    ref_writer.WriteVariant(value);
  }

  /// Writes one "name": value entry for a member, array, set or map property.
  void WorldToolWriteProperty(ezMcpJsonWriter& ref_writer, const ezWorld& world, const ezAbstractProperty* pProp, const void* pInstance)
  {
    const ezRTTI* pType = pProp->GetSpecificType();
    const ezStringView sTypeName = pType != nullptr ? pType->GetTypeName() : ezStringView("?");

    ref_writer.BeginVariable(pProp->GetPropertyName());
    EZ_SCOPE_EXIT(ref_writer.EndVariable());

    const ezPropertyCategory::Enum category = pProp->GetCategory();
    ezStringBuilder sNote;

    if (!WorldToolCanRead(pProp))
    {
      sNote.SetFormat("(unsupported type {})", sTypeName);
      if (category == ezPropertyCategory::Array)
      {
        sNote.SetFormat("({} elements of unsupported type {})", static_cast<const ezAbstractArrayProperty*>(pProp)->GetCount(pInstance), sTypeName);
      }
      ref_writer.WriteString(sNote);
      return;
    }

    switch (category)
    {
      case ezPropertyCategory::Member:
        WorldToolWriteValue(ref_writer, world, pProp,
          ezReflectionUtils::GetMemberPropertyValue(static_cast<const ezAbstractMemberProperty*>(pProp), pInstance));
        break;

      case ezPropertyCategory::Array:
      {
        auto pArray = static_cast<const ezAbstractArrayProperty*>(pProp);
        const ezUInt32 uiCount = pArray->GetCount(pInstance);

        ref_writer.BeginArray();
        for (ezUInt32 i = 0; i < ezMath::Min(uiCount, c_uiWorldToolMaxElements); ++i)
        {
          WorldToolWriteValue(ref_writer, world, pProp, ezReflectionUtils::GetArrayPropertyValue(pArray, pInstance, i));
        }
        if (uiCount > c_uiWorldToolMaxElements)
        {
          sNote.SetFormat("({} more)", uiCount - c_uiWorldToolMaxElements);
          ref_writer.WriteString(sNote);
        }
        ref_writer.EndArray();
        break;
      }

      case ezPropertyCategory::Set:
      {
        ezDynamicArray<ezVariant> values;
        static_cast<const ezAbstractSetProperty*>(pProp)->GetValues(pInstance, values);

        ref_writer.BeginArray();
        for (ezUInt32 i = 0; i < ezMath::Min(values.GetCount(), c_uiWorldToolMaxElements); ++i)
        {
          WorldToolWriteValue(ref_writer, world, pProp, values[i]);
        }
        if (values.GetCount() > c_uiWorldToolMaxElements)
        {
          sNote.SetFormat("({} more)", values.GetCount() - c_uiWorldToolMaxElements);
          ref_writer.WriteString(sNote);
        }
        ref_writer.EndArray();
        break;
      }

      case ezPropertyCategory::Map:
      {
        auto pMap = static_cast<const ezAbstractMapProperty*>(pProp);
        ezHybridArray<ezString, 16> keys;
        pMap->GetKeys(pInstance, keys);

        ref_writer.BeginObject();
        for (ezUInt32 i = 0; i < ezMath::Min(keys.GetCount(), c_uiWorldToolMaxElements); ++i)
        {
          ref_writer.BeginVariable(keys[i]);
          WorldToolWriteValue(ref_writer, world, pProp, ezReflectionUtils::GetMapPropertyValue(pMap, pInstance, keys[i]));
          ref_writer.EndVariable();
        }
        if (keys.GetCount() > c_uiWorldToolMaxElements)
        {
          ref_writer.AddVariableUInt32("(more)", keys.GetCount() - c_uiWorldToolMaxElements);
        }
        ref_writer.EndObject();
        break;
      }

      default:
        ref_writer.WriteNULL();
        break;
    }
  }

  bool WorldToolIsDataProperty(const ezAbstractProperty* pProp)
  {
    const ezPropertyCategory::Enum category = pProp->GetCategory();
    return category == ezPropertyCategory::Member || category == ezPropertyCategory::Array || category == ezPropertyCategory::Set ||
           category == ezPropertyCategory::Map;
  }

  void WorldToolWriteObjectHead(ezMcpJsonWriter& ref_writer, const ezWorld& world, const ezGameObject& object)
  {
    ezStringBuilder sHandle;
    WorldToolHandleToString(world, object.GetHandle(), sHandle);
    ref_writer.AddVariableString("handle", sHandle);
    ref_writer.AddVariableString("name", object.GetName());
    if (!object.GetGlobalKey().IsEmpty())
      ref_writer.AddVariableString("globalKey", object.GetGlobalKey());
  }

  ezStringView WorldToolStateName(ezUInt32 uiState)
  {
    const char* szNames[] = {"idle", "recording", "full", "worldDestroyed"};
    return szNames[uiState];
  }

  const char* const c_szWorldToolAxes[] = {"x", "y", "z", "w"};
  const char* const c_szWorldToolAngles[] = {"yaw", "pitch", "roll", ""};
  const char* const c_szWorldToolColors[] = {"r", "g", "b", "a"};
} // namespace

ezMcpWorldTool::~ezMcpWorldTool()
{
  OnDeactivate();
}

void ezMcpWorldTool::OnDeactivate()
{
  ResetRecording();
}

void ezMcpWorldTool::GetSupportedTools(ezDynamicArray<ezMcpToolDesc>& out_tools) const
{
  {
    ezMcpToolDesc& desc = out_tools.ExpandAndGetRef();
    desc.m_sName = "world_objects";
    desc.m_sDescription =
      "Finds game objects in the running world. Returns per object: handle, name, global key, global position (Z is up), component "
      "type names, active, dynamic, child count, plus the total number of matches. All filters are optional and combine (AND). "
      "With 'center' the results are sorted by distance to it, which is also reported. Read-only. Handles stay valid as long as "
      "the object exists; world_object_get, world_record and camera tools take them.";
    desc.m_sInputSchema = R"({"type":"object","properties":{)"
                          R"("nameContains":{"type":"string","description":"Substring of the name, case insensitive."},)"
                          R"("componentType":{"type":"string","description":"Only objects with a component of this type or a derived one, e.g. 'ezCameraComponent'."},)"
                          R"("tag":{"type":"string","description":"Only objects that have this tag."},)"
                          R"("center":{"type":"array","items":{"type":"number"},"description":"[x,y,z] to measure distance from."},)"
                          R"("radius":{"type":"number","description":"Only objects whose position is within this distance of 'center'."},)"
                          R"("parent":{"type":"string","description":"Only direct children of this object (handle, global key or unique name)."},)"
                          R"("activeOnly":{"type":"boolean","description":"Skip inactive objects."},)"
                          R"("limit":{"type":"number","description":"Default 50, at most 500."},)"
                          R"("offset":{"type":"number","description":"Skip this many matches, for paging."})"
                          R"(}})";
  }

  {
    ezMcpToolDesc& desc = out_tools.ExpandAndGetRef();
    desc.m_sName = "world_object_get";
    desc.m_sDescription =
      "Everything about one game object of the running world: local and global transform (rotation as quaternion [x,y,z,w] and as "
      "yaw/pitch/roll degrees, engine convention: positive pitch tilts the nose down), linear velocity (derived from the last "
      "transform change), bounds, tags, parent, children, and its components with all reflected property values (enums by name, "
      "angles in degrees, times in seconds, containers cut off after 64 elements). Only reflected properties are visible, not "
      "arbitrary C++ members. Read-only. Output can be large: narrow it with 'components' and 'properties'.";
    desc.m_sInputSchema = R"({"type":"object","properties":{)"
                          R"("object":{"type":"string","description":"Handle from world_objects, global key, or unique name."},)"
                          R"("components":{"type":"array","items":{"type":"string"},"description":"Only report components of these types (or derived)."},)"
                          R"("properties":{"type":"array","items":{"type":"string"},"description":"Only report component properties with these names."})"
                          R"(},"required":["object"]})";
  }

  {
    ezMcpToolDesc& desc = out_tools.ExpandAndGetRef();
    desc.m_sName = "world_record";
    desc.m_sDescription =
      "Records values of game objects once per frame after the world update, to see how they change over time. 'start' returns "
      "immediately and recording goes on while you use other tools (input_set, input_sequence, game_wait, ...). 'status' says how "
      "far it is. 'stop' returns per channel min/max/mean/first/last and all samples (t = seconds of world time since start), then "
      "discards the recording; starting a new one also discards a full one that was never stopped. Frames in which the world time "
      "did not advance are skipped. A destroyed object or component ends its channel (values are null from then on). Angles wrap "
      "at +-180, which distorts min/max/mean of yaw around the wrap. Does not modify the game.";
    desc.m_sInputSchema = R"({"type":"object","properties":{)"
                          R"("action":{"type":"string","enum":["start","stop","status"]},)"
                          R"("channels":{"type":"array","description":"For 'start', at most 32. Without 'component', 'property' is one of position, rotation (yaw,pitch,roll degrees), scale, velocity. With 'component' it is a reflected property of the first component of that type on the object.","items":{"type":"object","properties":{"object":{"type":"string","description":"Handle, global key or unique name."},"component":{"type":"string"},"property":{"type":"string","description":"Default 'position'."}},"required":["object"]}},)"
                          R"("interval":{"type":"number","description":"For 'start': seconds of game time between samples. Default 0 = every frame."},)"
                          R"("maxSamples":{"type":"number","description":"For 'start': recording stops by itself after this many. Default 2000, at most 20000."},)"
                          R"("samples":{"type":"boolean","description":"For 'stop': false returns only the statistics. Default true."},)"
                          R"("path":{"type":"string","description":"For 'stop': absolute path of a CSV file to write all samples to, instead of returning them."})"
                          R"(},"required":["action"]})";
  }
}

void ezMcpWorldTool::Execute(ezStringView sToolName, const ezVariantDictionary& arguments, ezMcpToolResult& out_result)
{
  if (sToolName == "world_objects")
  {
    ExecuteObjects(arguments, out_result);
  }
  else if (sToolName == "world_object_get")
  {
    ExecuteObjectGet(arguments, out_result);
  }
  else if (sToolName == "world_record")
  {
    ExecuteRecord(arguments, out_result);
  }
}

void ezMcpWorldTool::ExecuteObjects(const ezVariantDictionary& arguments, ezMcpToolResult& out_result)
{
  ezStringBuilder sError;
  ezWorld* pWorld = WorldToolGetWorld(sError);
  if (pWorld == nullptr)
  {
    out_result.SetError(sError);
    return;
  }

  for (const char* szString : {"nameContains", "componentType", "tag", "parent"})
  {
    const ezVariant* pValue = nullptr;
    if (arguments.TryGetValue(szString, pValue) && !pValue->IsA<ezString>())
    {
      sError.SetFormat("'{}' must be a string.", szString);
      out_result.SetError(sError);
      return;
    }
  }

  const ezString sNameContains = ezMcpJson::GetString(arguments, "nameContains");
  const ezString sTag = ezMcpJson::GetString(arguments, "tag");
  const bool bActiveOnly = ezMcpJson::GetBool(arguments, "activeOnly", false);
  const ezInt64 iLimit = ezMcpJson::GetInt(arguments, "limit", 50);
  const ezInt64 iOffset = ezMcpJson::GetInt(arguments, "offset", 0);

  if (iLimit < 1 || iLimit > 500 || iOffset < 0)
  {
    out_result.SetError("'limit' must be between 1 and 500 and 'offset' must not be negative.");
    return;
  }

  const ezRTTI* pComponentType = nullptr;
  if (arguments.Contains("componentType"))
  {
    pComponentType = WorldToolFindComponentType(ezMcpJson::GetString(arguments, "componentType"), sError);
    if (pComponentType == nullptr)
    {
      out_result.SetError(sError);
      return;
    }
  }

  ezVec3 vCenter = ezVec3::MakeZero();
  const bool bHasCenter = arguments.Contains("center");
  if (bHasCenter && WorldToolReadVec3(*arguments.GetValue("center"), vCenter).Failed())
  {
    out_result.SetError("'center' must be an array of three numbers [x,y,z].");
    return;
  }

  double fRadius = -1.0;
  if (arguments.Contains("radius"))
  {
    fRadius = ezMcpJson::GetDouble(arguments, "radius", -1.0);
    if (!bHasCenter || !(fRadius >= 0.0))
    {
      out_result.SetError("'radius' must be a non-negative number and requires 'center'.");
      return;
    }
  }

  EZ_LOCK(pWorld->GetWriteMarker());

  ezGameObject* pParent = nullptr;
  if (arguments.Contains("parent"))
  {
    pParent = WorldToolResolveObject(*pWorld, ezMcpJson::GetString(arguments, "parent"), sError);
    if (pParent == nullptr)
    {
      out_result.SetError(sError);
      return;
    }
  }

  struct Match
  {
    EZ_DECLARE_POD_TYPE();

    const ezGameObject* m_pObject;
    float m_fDistance;
  };

  ezDynamicArray<Match> matches;

  for (auto it = pWorld->GetObjects(); it.IsValid(); ++it)
  {
    ezGameObject& object = *it;

    if (bActiveOnly && !object.IsActive())
      continue;
    if (pParent != nullptr && object.GetParent() != pParent)
      continue;
    if (!sNameContains.IsEmpty() && object.GetName().FindSubString_NoCase(sNameContains) == nullptr)
      continue;
    if (!sTag.IsEmpty() && !object.GetTags().IsSetByName(sTag.GetView()))
      continue;

    if (pComponentType != nullptr)
    {
      bool bFound = false;
      for (const ezComponent* pComponent : object.GetComponents())
      {
        bFound = bFound || pComponent->GetDynamicRTTI()->IsDerivedFrom(pComponentType);
      }
      if (!bFound)
        continue;
    }

    float fDistance = 0.0f;
    if (bHasCenter)
    {
      fDistance = (object.GetGlobalPosition() - vCenter).GetLength();
      if (fRadius >= 0.0 && !(fDistance <= fRadius))
        continue;
    }

    matches.PushBack({&object, fDistance});
  }

  if (bHasCenter)
  {
    matches.Sort([](const Match& a, const Match& b)
      { return a.m_fDistance < b.m_fDistance; });
  }

  ezMcpJsonWriter writer;
  writer.BeginObject();
  writer.AddVariableUInt32("total", matches.GetCount());
  writer.AddVariableString("world", pWorld->GetName());
  writer.BeginArray("objects");

  const ezUInt64 uiEnd = ezMath::Min<ezUInt64>(matches.GetCount(), static_cast<ezUInt64>(iOffset) + static_cast<ezUInt64>(iLimit));
  for (ezUInt64 i = iOffset; i < uiEnd; ++i)
  {
    const ezGameObject& object = *matches[static_cast<ezUInt32>(i)].m_pObject;

    writer.BeginObject();
    WorldToolWriteObjectHead(writer, *pWorld, object);
    WorldToolAddVec3(writer, "position", object.GetGlobalPosition());
    if (bHasCenter)
      WorldToolAddNumber(writer, "distance", matches[static_cast<ezUInt32>(i)].m_fDistance);

    writer.BeginArray("components");
    for (const ezComponent* pComponent : object.GetComponents())
    {
      writer.WriteString(pComponent->GetDynamicRTTI()->GetTypeName());
    }
    writer.EndArray();

    writer.AddVariableBool("active", object.IsActive());
    writer.AddVariableBool("dynamic", object.IsDynamic());
    writer.AddVariableUInt32("children", object.GetChildCount());
    writer.EndObject();
  }

  writer.EndArray();
  writer.EndObject();
  out_result.m_sText = writer.GetResult();
}

void ezMcpWorldTool::ExecuteObjectGet(const ezVariantDictionary& arguments, ezMcpToolResult& out_result)
{
  ezStringBuilder sError;
  ezWorld* pWorld = WorldToolGetWorld(sError);
  if (pWorld == nullptr)
  {
    out_result.SetError(sError);
    return;
  }

  ezDynamicArray<ezString> componentNames;
  if (!ezMcpJson::GetStringArray(arguments, "components", componentNames) && arguments.Contains("components"))
  {
    out_result.SetError("'components' must be an array of component type names.");
    return;
  }

  ezDynamicArray<ezString> propertyNames;
  if (!ezMcpJson::GetStringArray(arguments, "properties", propertyNames) && arguments.Contains("properties"))
  {
    out_result.SetError("'properties' must be an array of property names.");
    return;
  }

  ezHybridArray<const ezRTTI*, 4> componentTypes;
  for (const ezString& sName : componentNames)
  {
    const ezRTTI* pType = WorldToolFindComponentType(sName, sError);
    if (pType == nullptr)
    {
      out_result.SetError(sError);
      return;
    }
    componentTypes.PushBack(pType);
  }

  // property getters are arbitrary code, some of which wants write access
  EZ_LOCK(pWorld->GetWriteMarker());

  ezGameObject* pObject = WorldToolResolveObject(*pWorld, ezMcpJson::GetString(arguments, "object"), sError);
  if (pObject == nullptr)
  {
    out_result.SetError(sError);
    return;
  }

  ezMcpJsonWriter writer;
  writer.BeginObject();
  WorldToolWriteObjectHead(writer, *pWorld, *pObject);
  writer.AddVariableBool("active", pObject->IsActive());
  writer.AddVariableBool("activeFlag", pObject->GetActiveFlag());
  writer.AddVariableBool("dynamic", pObject->IsDynamic());

  auto WriteTransform = [&writer](ezStringView sName, const ezVec3& vPosition, const ezQuat& qRotation, const ezVec3& vScale)
  {
    writer.BeginObject(sName);
    WorldToolAddVec3(writer, "position", vPosition);
    WorldToolAddNumbers(writer, "rotation", &qRotation.x, 4);
    const ezVec3 vAngles = WorldToolYawPitchRoll(qRotation);
    WorldToolAddVec3(writer, "yawPitchRoll", vAngles);
    WorldToolAddVec3(writer, "scale", vScale);
    writer.EndObject();
  };

  WriteTransform("global", pObject->GetGlobalPosition(), pObject->GetGlobalRotation(), pObject->GetGlobalScaling());
  WriteTransform("local", pObject->GetLocalPosition(), pObject->GetLocalRotation(), pObject->GetLocalScaling() * pObject->GetLocalUniformScaling());

  WorldToolAddVec3(writer, "linearVelocity", WorldToolGetVelocity(*pObject));

  const ezBoundingBoxSphere bounds = pObject->GetGlobalBounds();
  if (bounds.IsValid())
  {
    writer.BeginObject("bounds");
    WorldToolAddVec3(writer, "center", bounds.m_vCenter);
    WorldToolAddVec3(writer, "halfExtents", bounds.m_vBoxHalfExtents);
    WorldToolAddNumber(writer, "sphereRadius", bounds.m_fSphereRadius);
    writer.EndObject();
  }

  writer.BeginArray("tags");
  for (auto it = pObject->GetTags().GetIterator(); it.IsValid(); ++it)
  {
    writer.WriteString(it->GetTagString());
  }
  writer.EndArray();

  if (const ezGameObject* pParent = pObject->GetParent())
  {
    writer.BeginObject("parent");
    WorldToolWriteObjectHead(writer, *pWorld, *pParent);
    writer.EndObject();
  }

  writer.AddVariableUInt32("childCount", pObject->GetChildCount());
  writer.BeginArray("children");
  ezUInt32 uiChildren = 0;
  for (auto it = pObject->GetChildren(); it.IsValid() && uiChildren < c_uiWorldToolMaxChildren; ++it, ++uiChildren)
  {
    writer.BeginObject();
    WorldToolWriteObjectHead(writer, *pWorld, *it);
    writer.EndObject();
  }
  writer.EndArray();

  writer.BeginArray("components");
  for (const ezComponent* pComponent : pObject->GetComponents())
  {
    const ezRTTI* pType = pComponent->GetDynamicRTTI();

    bool bWanted = componentTypes.IsEmpty();
    for (const ezRTTI* pWanted : componentTypes)
    {
      bWanted = bWanted || pType->IsDerivedFrom(pWanted);
    }
    if (!bWanted)
      continue;

    writer.BeginObject();
    writer.AddVariableString("type", pType->GetTypeName());

    ezStringBuilder sHandle;
    sHandle.SetFormat("co:{}", ezArgU(pComponent->GetHandle().GetInternalID().m_Data, 1, false, 16));
    writer.AddVariableString("handle", sHandle);
    writer.AddVariableBool("active", pComponent->IsActive());

    writer.BeginObject("properties");
    ezHybridArray<const ezAbstractProperty*, 32> properties;
    pType->GetAllProperties(properties);
    for (const ezAbstractProperty* pProp : properties)
    {
      if (!WorldToolIsDataProperty(pProp) || (!propertyNames.IsEmpty() && !propertyNames.Contains(pProp->GetPropertyName())))
        continue;

      WorldToolWriteProperty(writer, *pWorld, pProp, pComponent);
    }
    writer.EndObject();
    writer.EndObject();
  }
  writer.EndArray();

  writer.EndObject();
  out_result.m_sText = writer.GetResult();
}

void ezMcpWorldTool::ExecuteRecord(const ezVariantDictionary& arguments, ezMcpToolResult& out_result)
{
  const ezStringView sAction = ezMcpJson::GetString(arguments, "action");

  // the world can disappear while no frames are sampled
  if (m_State == RecordState::Recording && ezWorld::GetWorld(m_hWorld) == nullptr)
  {
    m_State = RecordState::WorldGone;
    Unsubscribe();
  }

  if (sAction == "start")
  {
    RecordStart(arguments, out_result);
  }
  else if (sAction == "stop")
  {
    RecordStop(arguments, out_result);
  }
  else if (sAction == "status")
  {
    RecordStatus(out_result);
  }
  else
  {
    out_result.SetError("'action' must be 'start', 'stop' or 'status'.");
  }
}

ezResult ezMcpWorldTool::ReadChannel(ezWorld& ref_world, const Channel& channel, Value& out_value, ezUInt32& out_uiNumComponents, ezStringBuilder& out_sError)
{
  ezGameObject* pObject = nullptr;
  if (!ref_world.TryGetObject(channel.m_hObject, pObject))
  {
    out_sError = "the object was destroyed";
    return EZ_FAILURE;
  }

  if (channel.m_Kind != ChannelKind::ComponentProperty)
  {
    ezVec3 v;
    switch (channel.m_Kind)
    {
      case ChannelKind::Position:
        v = pObject->GetGlobalPosition();
        break;
      case ChannelKind::Rotation:
        v = WorldToolYawPitchRoll(pObject->GetGlobalRotation());
        break;
      case ChannelKind::Scale:
        v = pObject->GetGlobalScaling();
        break;
      default:
        v = WorldToolGetVelocity(*pObject);
        break;
    }

    out_value.m_Numbers[0] = v.x;
    out_value.m_Numbers[1] = v.y;
    out_value.m_Numbers[2] = v.z;
    out_uiNumComponents = 3;
    return EZ_SUCCESS;
  }

  ezComponent* pComponent = nullptr;
  if (!ref_world.TryGetComponent(channel.m_hComponent, pComponent))
  {
    out_sError = "the component was destroyed";
    return EZ_FAILURE;
  }

  // looked up every time, because holding on to RTTI pointers would not survive a plugin reload
  const ezAbstractProperty* pProp = pComponent->GetDynamicRTTI()->FindPropertyByName(channel.m_sProperty);
  if (pProp == nullptr || pProp->GetCategory() != ezPropertyCategory::Member || !WorldToolCanRead(pProp))
  {
    out_sError.SetFormat("'{}' has no readable single-value property '{}'", pComponent->GetDynamicRTTI()->GetTypeName(), channel.m_sProperty);
    return EZ_FAILURE;
  }

  ezVariant value = ezReflectionUtils::GetMemberPropertyValue(static_cast<const ezAbstractMemberProperty*>(pProp), pComponent);
  out_uiNumComponents = 0;
  out_value.m_sText.Clear();

  if (pProp->GetFlags().IsAnySet(ezPropertyFlags::IsEnum | ezPropertyFlags::Bitflags))
  {
    ezStringBuilder sName;
    ezReflectionUtils::EnumerationToString(pProp->GetSpecificType(), value.ConvertTo<ezInt64>(), sName, ezReflectionUtils::EnumConversionMode::ValueNameOnly);
    out_value.m_sText = sName;
  }
  else if (value.IsNumber() || value.IsA<bool>())
  {
    out_value.m_Numbers[0] = value.ConvertTo<double>();
    out_uiNumComponents = 1;
  }
  else if (value.IsA<ezAngle>())
  {
    out_value.m_Numbers[0] = value.Get<ezAngle>().GetDegree();
    out_uiNumComponents = 1;
  }
  else if (value.IsA<ezTime>())
  {
    out_value.m_Numbers[0] = value.Get<ezTime>().GetSeconds();
    out_uiNumComponents = 1;
  }
  else if (value.IsA<ezQuat>())
  {
    const ezVec3 v = WorldToolYawPitchRoll(value.Get<ezQuat>());
    out_value.m_Numbers[0] = v.x;
    out_value.m_Numbers[1] = v.y;
    out_value.m_Numbers[2] = v.z;
    out_uiNumComponents = 3;
  }
  else if (const ezUInt32 uiComponents = WorldToolVectorSize(value); uiComponents > 0)
  {
    for (ezUInt32 i = 0; i < uiComponents; ++i)
    {
      out_value.m_Numbers[i] = ezReflectionUtils::GetComponent(value, i);
    }
    out_uiNumComponents = uiComponents;
  }
  else if (value.IsA<ezColor>())
  {
    const ezColor c = value.Get<ezColor>();
    out_value.m_Numbers[0] = c.r;
    out_value.m_Numbers[1] = c.g;
    out_value.m_Numbers[2] = c.b;
    out_value.m_Numbers[3] = c.a;
    out_uiNumComponents = 4;
  }
  else if (value.IsA<ezGameObjectHandle>())
  {
    ezStringBuilder sHandle;
    if (!value.Get<ezGameObjectHandle>().IsInvalidated())
      WorldToolHandleToString(ref_world, value.Get<ezGameObjectHandle>(), sHandle);
    out_value.m_sText = sHandle;
  }
  else if (value.CanConvertTo<ezString>())
  {
    out_value.m_sText = value.ConvertTo<ezString>();
  }
  else
  {
    out_sError.SetFormat("values of type '{}' cannot be recorded", pProp->GetSpecificType()->GetTypeName());
    return EZ_FAILURE;
  }

  return EZ_SUCCESS;
}

void ezMcpWorldTool::RecordStart(const ezVariantDictionary& arguments, ezMcpToolResult& out_result)
{
  if (m_State == RecordState::Recording)
  {
    out_result.SetError("A recording is already running. End it with action 'stop' first.");
    return;
  }

  ezStringBuilder sError;
  ezWorld* pWorld = WorldToolGetWorld(sError);
  ezGameApplicationBase* pApp = ezGameApplicationBase::GetGameApplicationBaseInstance();
  if (pWorld == nullptr || pApp == nullptr)
  {
    out_result.SetError(sError);
    return;
  }

  const ezVariantArray* pChannels = ezMcpJson::GetArray(arguments, "channels");
  if (pChannels == nullptr || pChannels->IsEmpty() || pChannels->GetCount() > c_uiWorldToolMaxChannels)
  {
    out_result.SetError("'start' needs 'channels': an array of 1 to 32 objects like {\"object\":\"Player\",\"property\":\"position\"}.");
    return;
  }

  const double fInterval = ezMcpJson::GetDouble(arguments, "interval", 0.0);
  const ezInt64 iMaxSamples = ezMcpJson::GetInt(arguments, "maxSamples", 2000);
  if (!(fInterval >= 0.0 && fInterval <= 3600.0))
  {
    out_result.SetError("'interval' must be between 0 and 3600 seconds.");
    return;
  }
  if (iMaxSamples < 1 || iMaxSamples > c_uiWorldToolMaxSamples)
  {
    out_result.SetError("'maxSamples' must be between 1 and 20000.");
    return;
  }

  ezDynamicArray<Channel> channels;

  EZ_LOCK(pWorld->GetWriteMarker());

  for (ezUInt32 i = 0; i < pChannels->GetCount(); ++i)
  {
    const ezVariant& entry = (*pChannels)[i];
    if (!entry.IsA<ezVariantDictionary>())
    {
      sError.SetFormat("channels[{}] is not an object.", i);
      out_result.SetError(sError);
      return;
    }

    const ezVariantDictionary& dict = entry.Get<ezVariantDictionary>();
    for (auto it : dict)
    {
      if (it.Key() != "object" && it.Key() != "component" && it.Key() != "property")
      {
        sError.SetFormat("channels[{}] has an unknown member '{}'. It takes 'object', 'component', 'property'.", i, it.Key());
        out_result.SetError(sError);
        return;
      }
      if (!it.Value().IsA<ezString>())
      {
        sError.SetFormat("channels[{}].{} must be a string.", i, it.Key());
        out_result.SetError(sError);
        return;
      }
    }

    ezGameObject* pObject = WorldToolResolveObject(*pWorld, ezMcpJson::GetString(dict, "object"), sError);
    if (pObject == nullptr)
    {
      ezStringBuilder sFull;
      sFull.SetFormat("channels[{}]: {}", i, sError);
      out_result.SetError(sFull);
      return;
    }

    Channel& channel = channels.ExpandAndGetRef();
    channel.m_hObject = pObject->GetHandle();

    ezStringBuilder sHandle;
    WorldToolHandleToString(*pWorld, channel.m_hObject, sHandle);
    channel.m_sObject = sHandle;

    const ezString sComponent = ezMcpJson::GetString(dict, "component");
    const ezString sProperty = ezMcpJson::GetString(dict, "property", sComponent.IsEmpty() ? "position" : "");
    channel.m_sProperty = sProperty;

    ezStringBuilder sLabel(pObject->GetName().IsEmpty() ? sHandle.GetView() : pObject->GetName());

    if (sComponent.IsEmpty())
    {
      if (sProperty == "position")
        channel.m_Kind = ChannelKind::Position;
      else if (sProperty == "rotation")
        channel.m_Kind = ChannelKind::Rotation;
      else if (sProperty == "scale")
        channel.m_Kind = ChannelKind::Scale;
      else if (sProperty == "velocity")
        channel.m_Kind = ChannelKind::Velocity;
      else
      {
        sError.SetFormat("channels[{}]: without 'component', 'property' must be position, rotation, scale or velocity, not '{}'.", i, sProperty);
        out_result.SetError(sError);
        return;
      }

      sLabel.Append(".", sProperty);
    }
    else
    {
      channel.m_Kind = ChannelKind::ComponentProperty;

      const ezRTTI* pType = WorldToolFindComponentType(sComponent, sError);
      if (pType == nullptr)
      {
        out_result.SetError(sError);
        return;
      }

      const ezComponent* pFound = nullptr;
      for (const ezComponent* pComponent : pObject->GetComponents())
      {
        if (pComponent->GetDynamicRTTI()->IsDerivedFrom(pType))
        {
          pFound = pComponent;
          break;
        }
      }

      if (pFound == nullptr || sProperty.IsEmpty())
      {
        sError.SetFormat("channels[{}]: {}", i, pFound == nullptr ? "the object has no component of that type." : "'property' is required with 'component'.");
        out_result.SetError(sError);
        return;
      }

      channel.m_hComponent = pFound->GetHandle();
      channel.m_sComponentType = pFound->GetDynamicRTTI()->GetTypeName();
      sLabel.Append(".", channel.m_sComponentType, ".", sProperty);
    }

    channel.m_sLabel = sLabel;

    Value value;
    if (ReadChannel(*pWorld, channel, value, channel.m_uiNumComponents, sError).Failed())
    {
      ezStringBuilder sFull;
      sFull.SetFormat("channels[{}]: {}.", i, sError);
      out_result.SetError(sFull);
      return;
    }
  }

  ResetRecording();

  m_Channels = std::move(channels);
  m_hWorld = pWorld->GetHandle();
  m_uiMaxSamples = static_cast<ezUInt32>(iMaxSamples);
  m_Interval = ezTime::MakeFromSeconds(fInterval);
  m_StartTime = pWorld->GetClock().GetAccumulatedTime();
  m_LastWorldTime = m_StartTime;
  m_NextSampleTime = m_StartTime;
  m_State = RecordState::Recording;
  m_Subscription = pApp->m_ExecutionEvents.AddEventHandler(ezMakeDelegate(&ezMcpWorldTool::ExecutionEventHandler, this));

  ezMcpJsonWriter writer;
  writer.BeginObject();
  writer.AddVariableString("state", "recording");
  writer.BeginArray("channels");
  for (const Channel& channel : m_Channels)
  {
    writer.BeginObject();
    writer.AddVariableString("label", channel.m_sLabel);
    writer.AddVariableString("object", channel.m_sObject);
    writer.EndObject();
  }
  writer.EndArray();
  writer.AddVariableUInt32("maxSamples", m_uiMaxSamples);
  writer.EndObject();
  out_result.m_sText = writer.GetResult();
}

void ezMcpWorldTool::ExecutionEventHandler(const ezGameApplicationExecutionEvent& e)
{
  if (e.m_Type == ezGameApplicationExecutionEvent::Type::AfterWorldUpdates && m_State == RecordState::Recording)
  {
    Sample();
  }
}

void ezMcpWorldTool::Sample()
{
  ezWorld* pWorld = ezWorld::GetWorld(m_hWorld);
  if (pWorld == nullptr)
  {
    // the subscription is dropped by the next tool call, not from inside the broadcast
    m_State = RecordState::WorldGone;
    return;
  }

  EZ_LOCK(pWorld->GetWriteMarker());

  const ezTime now = pWorld->GetClock().GetAccumulatedTime();
  if (now == m_LastWorldTime)
    return;

  m_LastWorldTime = now;

  // a little slack, so that an interval of a few frame times doesn't slip by one frame due to rounding
  if (m_Interval.IsPositive())
  {
    if (now < m_NextSampleTime - ezTime::MakeFromMicroseconds(10))
      return;

    m_NextSampleTime += m_Interval;
    if (m_NextSampleTime <= now)
      m_NextSampleTime = now + m_Interval;
  }

  m_Times.PushBack((now - m_StartTime).GetSeconds());

  for (Channel& channel : m_Channels)
  {
    if (channel.m_bEnded)
      continue;

    Value value;
    ezUInt32 uiNumComponents = 0;
    ezStringBuilder sError;
    if (ReadChannel(*pWorld, channel, value, uiNumComponents, sError).Failed() || uiNumComponents != channel.m_uiNumComponents)
    {
      channel.m_bEnded = true;
      channel.m_sEndReason = sError.IsEmpty() ? ezStringView("the type of the value changed") : sError.GetView();
      continue;
    }

    channel.m_Values.PushBack(value);
  }

  if (m_Times.GetCount() >= m_uiMaxSamples)
  {
    m_State = RecordState::Full;
  }
}

void ezMcpWorldTool::RecordStatus(ezMcpToolResult& out_result)
{
  ezMcpJsonWriter writer;
  writer.BeginObject();
  writer.AddVariableString("state", WorldToolStateName(static_cast<ezUInt32>(m_State)));

  if (m_State != RecordState::Idle)
  {
    writer.AddVariableUInt32("samples", m_Times.GetCount());
    writer.AddVariableUInt32("maxSamples", m_uiMaxSamples);
    WorldToolAddNumber(writer, "lastSampleTime", m_Times.IsEmpty() ? 0.0 : m_Times.PeekBack());

    writer.BeginArray("channels");
    for (const Channel& channel : m_Channels)
    {
      writer.BeginObject();
      writer.AddVariableString("label", channel.m_sLabel);
      writer.AddVariableUInt32("samples", channel.m_Values.GetCount());
      if (channel.m_bEnded)
        writer.AddVariableString("ended", channel.m_sEndReason);
      writer.EndObject();
    }
    writer.EndArray();
  }

  writer.EndObject();
  out_result.m_sText = writer.GetResult();
}

void ezMcpWorldTool::RecordStop(const ezVariantDictionary& arguments, ezMcpToolResult& out_result)
{
  if (m_State == RecordState::Idle)
  {
    out_result.SetError("Nothing is being recorded. Begin with action 'start'.");
    return;
  }

  const bool bSamples = ezMcpJson::GetBool(arguments, "samples", true);
  ezStringBuilder sPath = ezMcpJson::GetString(arguments, "path");
  if (arguments.Contains("path"))
  {
    sPath.MakeCleanPath();
    if (sPath.IsEmpty() || !ezPathUtils::IsAbsolutePath(sPath))
    {
      out_result.SetError("'path' must be an absolute file path. The recording was kept.");
      return;
    }

    if (WriteCsv(sPath).Failed())
    {
      ezStringBuilder sError;
      sError.SetFormat("Could not write '{}'. The recording was kept, call 'stop' again.", sPath);
      out_result.SetError(sError);
      return;
    }
  }

  ezMcpJsonWriter writer;
  writer.BeginObject();
  writer.AddVariableString("endedAs", WorldToolStateName(static_cast<ezUInt32>(m_State)));
  writer.AddVariableUInt32("sampleCount", m_Times.GetCount());
  WorldToolAddNumber(writer, "durationSeconds", m_Times.IsEmpty() ? 0.0 : m_Times.PeekBack());

  writer.BeginArray("channels");
  for (const Channel& channel : m_Channels)
  {
    writer.BeginObject();
    writer.AddVariableString("label", channel.m_sLabel);
    writer.AddVariableString("object", channel.m_sObject);
    writer.AddVariableUInt32("samples", channel.m_Values.GetCount());
    if (channel.m_bEnded)
      writer.AddVariableString("ended", channel.m_sEndReason);

    if (!channel.m_Values.IsEmpty())
    {
      if (channel.m_uiNumComponents == 0)
      {
        writer.AddVariableString("first", channel.m_Values[0].m_sText);
        writer.AddVariableString("last", channel.m_Values.PeekBack().m_sText);
      }
      else
      {
        const char* const* szNames = channel.m_Kind == ChannelKind::Rotation ? c_szWorldToolAngles : c_szWorldToolAxes;
        const char* szSingle[] = {"value"};

        for (ezUInt32 c = 0; c < channel.m_uiNumComponents; ++c)
        {
          double fMin = channel.m_Values[0].m_Numbers[c];
          double fMax = fMin;
          double fSum = 0.0;
          for (const Value& value : channel.m_Values)
          {
            fMin = ezMath::Min(fMin, value.m_Numbers[c]);
            fMax = ezMath::Max(fMax, value.m_Numbers[c]);
            fSum += value.m_Numbers[c];
          }

          writer.BeginObject(channel.m_uiNumComponents == 1 ? szSingle[0] : szNames[c]);
          WorldToolAddNumber(writer, "min", fMin);
          WorldToolAddNumber(writer, "max", fMax);
          WorldToolAddNumber(writer, "mean", fSum / channel.m_Values.GetCount());
          WorldToolAddNumber(writer, "first", channel.m_Values[0].m_Numbers[c]);
          WorldToolAddNumber(writer, "last", channel.m_Values.PeekBack().m_Numbers[c]);
          writer.EndObject();
        }
      }
    }

    writer.EndObject();
  }
  writer.EndArray();

  if (!sPath.IsEmpty())
  {
    writer.AddVariableString("csv", sPath);
  }
  else if (bSamples)
  {
    // one row per sample: time, then one entry per channel in the order of 'channels'
    writer.BeginArray("samples");
    for (ezUInt32 i = 0; i < m_Times.GetCount(); ++i)
    {
      writer.BeginArray();
      WorldToolWriteNumber(writer, m_Times[i]);

      for (const Channel& channel : m_Channels)
      {
        if (i >= channel.m_Values.GetCount())
        {
          writer.WriteNULL();
          continue;
        }

        const Value& value = channel.m_Values[i];
        if (channel.m_uiNumComponents == 0)
        {
          writer.WriteString(value.m_sText);
        }
        else if (channel.m_uiNumComponents == 1)
        {
          WorldToolWriteNumber(writer, value.m_Numbers[0]);
        }
        else
        {
          writer.BeginArray();
          for (ezUInt32 c = 0; c < channel.m_uiNumComponents; ++c)
          {
            WorldToolWriteNumber(writer, value.m_Numbers[c]);
          }
          writer.EndArray();
        }
      }

      writer.EndArray();
    }
    writer.EndArray();
  }

  writer.EndObject();
  out_result.m_sText = writer.GetResult();

  ResetRecording();
}

ezResult ezMcpWorldTool::WriteCsv(ezStringView sPath) const
{
  ezStringBuilder sCsv = "t";

  for (const Channel& channel : m_Channels)
  {
    const char* const* szNames = c_szWorldToolAxes;
    if (channel.m_Kind == ChannelKind::Rotation)
      szNames = c_szWorldToolAngles;
    else if (channel.m_Kind == ChannelKind::ComponentProperty && channel.m_uiNumComponents == 4)
      szNames = c_szWorldToolColors;

    for (ezUInt32 c = 0; c < ezMath::Max(1u, channel.m_uiNumComponents); ++c)
    {
      ezStringBuilder sName = channel.m_sLabel;
      if (channel.m_uiNumComponents > 1)
        sName.Append(".", szNames[c]);
      sName.ReplaceAll("\"", "\"\"");
      sCsv.Append(",\"", sName, "\"");
    }
  }
  sCsv.Append("\n");

  for (ezUInt32 i = 0; i < m_Times.GetCount(); ++i)
  {
    sCsv.AppendFormat("{}", m_Times[i]);

    for (const Channel& channel : m_Channels)
    {
      const bool bEnded = i >= channel.m_Values.GetCount();

      if (channel.m_uiNumComponents == 0)
      {
        ezStringBuilder sText;
        if (!bEnded)
          sText = channel.m_Values[i].m_sText;
        sText.ReplaceAll("\"", "\"\"");
        sCsv.Append(",\"", sText, "\"");
        continue;
      }

      for (ezUInt32 c = 0; c < channel.m_uiNumComponents; ++c)
      {
        sCsv.Append(",");
        if (!bEnded)
          sCsv.AppendFormat("{}", channel.m_Values[i].m_Numbers[c]);
      }
    }
    sCsv.Append("\n");
  }

  ezStringBuilder sFolder = sPath;
  sFolder.PathParentDirectory();
  EZ_SUCCEED_OR_RETURN(ezOSFile::CreateDirectoryStructure(sFolder));

  ezOSFile file;
  EZ_SUCCEED_OR_RETURN(file.Open(sPath, ezFileOpenMode::Write));
  return file.Write(sCsv.GetData(), sCsv.GetElementCount());
}

void ezMcpWorldTool::Unsubscribe()
{
  if (m_Subscription != 0)
  {
    if (ezGameApplicationBase* pApp = ezGameApplicationBase::GetGameApplicationBaseInstance())
    {
      pApp->m_ExecutionEvents.RemoveEventHandler(m_Subscription);
    }

    m_Subscription = 0;
  }
}

void ezMcpWorldTool::ResetRecording()
{
  Unsubscribe();

  m_State = RecordState::Idle;
  m_Channels.Clear();
  m_Times.Clear();
}
