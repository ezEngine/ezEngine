#include <McpPlugin/McpPluginPCH.h>

#include <McpPlugin/Tools/McpCameraTool.h>

#include <Core/World/World.h>
#include <GameEngine/GameState/GameState.h>
#include <Mcp/McpJson.h>
#include <Mcp/McpJsonWriter.h>

#include <Foundation/Reflection/ReflectionUtils.h>
#include <Foundation/Utilities/ConversionUtils.h>

// clang-format off
EZ_BEGIN_DYNAMIC_REFLECTED_TYPE(ezMcpCameraTool, 1, ezRTTIDefaultAllocator<ezMcpCameraTool>)
EZ_END_DYNAMIC_REFLECTED_TYPE;
// clang-format on

namespace
{
  ezGameState* CameraToolGetGameState()
  {
    ezGameApplicationBase* pApp = ezGameApplicationBase::GetGameApplicationBaseInstance();
    return pApp != nullptr ? ezDynamicCast<ezGameState*>(pApp->GetActiveGameState()) : nullptr;
  }

  void CameraToolHandleToString(const ezWorld& world, ezGameObjectHandle hObject, ezStringBuilder& out_sHandle)
  {
    out_sHandle.SetFormat("go:{}:{}", ezArgU(world.GetHandle().GetInternalID().m_Data, 1, false, 16),
      ezArgU(hObject.GetInternalID().m_Data, 1, false, 16));
  }

  /// Accepts a handle string 'go:<world>:<object>' (hex), a global key or a unique object name.
  ezGameObject* CameraToolResolveObject(ezWorld& ref_world, ezStringView sRef, ezStringBuilder& out_sError)
  {
    if (sRef.IsEmpty())
    {
      out_sError = "'object' must be a non-empty string: a handle 'go:...', a global key or a unique object name.";
      return nullptr;
    }

    ezGameObject* pObject = nullptr;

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
        out_sError.SetFormat("'{}' is not a valid object handle.", sRef);
        return nullptr;
      }

      // ezWorld asserts on a handle of a different world index, so both are checked before asking
      const ezGameObjectId id(static_cast<ezGameObjectId::StorageType>(uiObject));
      if (uiWorld != ref_world.GetHandle().GetInternalID().m_Data || id.m_WorldIndex != ref_world.GetIndex() ||
          !ref_world.TryGetObject(ezGameObjectHandle(id), pObject) || pObject == nullptr)
      {
        out_sError.SetFormat("The object '{}' does not exist (anymore) in the running world.", sRef);
        return nullptr;
      }

      return pObject;
    }

    if (ref_world.TryGetObjectWithGlobalKey(ezTempHashedString(sRef), pObject))
      return pObject;

    ezUInt32 uiMatches = 0;
    ezStringBuilder sCandidates;
    for (auto it = ref_world.GetObjects(); it.IsValid(); ++it)
    {
      if (it->GetName() == sRef)
      {
        pObject = &(*it);
        if (++uiMatches <= 10)
        {
          ezStringBuilder sHandle;
          CameraToolHandleToString(ref_world, it->GetHandle(), sHandle);
          const ezVec3 p = it->GetGlobalPosition();
          sCandidates.AppendFormat(" {} at [{}, {}, {}];", sHandle, p.x, p.y, p.z);
        }
      }
    }

    if (uiMatches == 1)
      return pObject;

    if (uiMatches == 0)
      out_sError.SetFormat("No object has the global key or the name '{}' (case sensitive).", sRef);
    else
      out_sError.SetFormat("{} objects are named '{}', pass one of their handles instead:{}", uiMatches, sRef, sCandidates);

    return nullptr;
  }

  /// Fails if the argument is there but is not an array of three finite numbers.
  ezResult CameraToolReadVec3(const ezVariantDictionary& arguments, ezStringView sKey, ezVec3& inout_vResult)
  {
    const ezVariant* pValue = nullptr;
    if (!arguments.TryGetValue(sKey, pValue))
      return EZ_SUCCESS;

    if (!pValue->IsA<ezVariantArray>() || pValue->Get<ezVariantArray>().GetCount() != 3)
      return EZ_FAILURE;

    float v[3];
    for (ezUInt32 i = 0; i < 3; ++i)
    {
      const ezVariant& element = pValue->Get<ezVariantArray>()[i];
      if (!element.IsNumber())
        return EZ_FAILURE;

      const double f = element.ConvertTo<double>();
      if (!ezMath::IsFinite(f) || ezMath::Abs(f) > 1e7)
        return EZ_FAILURE;

      v[i] = static_cast<float>(f);
    }

    inout_vResult.Set(v[0], v[1], v[2]);
    return EZ_SUCCESS;
  }

  void CameraToolAddVec3(ezMcpJsonWriter& ref_writer, ezStringView sName, const ezVec3& v)
  {
    ref_writer.BeginArray(sName);
    ref_writer.WriteDouble(ezMath::Round(v.x * 10000.0) / 10000.0);
    ref_writer.WriteDouble(ezMath::Round(v.y * 10000.0) / 10000.0);
    ref_writer.WriteDouble(ezMath::Round(v.z * 10000.0) / 10000.0);
    ref_writer.EndArray();
  }

  /// yaw and pitch in degrees, in the engine's convention: positive yaw turns right, positive pitch looks down
  void CameraToolWritePose(ezMcpJsonWriter& ref_writer, const ezVec3& vPosition, const ezVec3& vForward, const ezVec3& vUp)
  {
    CameraToolAddVec3(ref_writer, "position", vPosition);
    CameraToolAddVec3(ref_writer, "forward", vForward);
    CameraToolAddVec3(ref_writer, "up", vUp);

    const float fHorizontal = ezMath::Sqrt(vForward.x * vForward.x + vForward.y * vForward.y);
    // looking straight up or down, the heading is only visible in the up vector
    const ezVec3 vHeading = fHorizontal > 0.001f ? vForward : (vForward.z < 0 ? vUp : -vUp);
    ref_writer.AddVariableDouble("yaw", ezMath::Round(ezMath::ATan2(vHeading.y, vHeading.x).GetDegree() * 100.0) / 100.0);
    ref_writer.AddVariableDouble("pitch", ezMath::Round(ezMath::ATan2(-vForward.z, fHorizontal).GetDegree() * 100.0) / 100.0);
  }

  void CameraToolWriteLens(ezMcpJsonWriter& ref_writer, ezCameraMode::Enum mode, float fFovOrDim, float fNear, float fFar)
  {
    ezStringBuilder sMode;
    ezReflectionUtils::EnumerationToString(ezGetStaticRTTI<ezCameraMode>(), mode, sMode, ezReflectionUtils::EnumConversionMode::ValueNameOnly);
    ref_writer.AddVariableString("mode", sMode);

    if (mode == ezCameraMode::PerspectiveFixedFovX || mode == ezCameraMode::PerspectiveFixedFovY)
    {
      ref_writer.AddVariableFloat("fov", fFovOrDim);
      ref_writer.AddVariableString("fovAxis", mode == ezCameraMode::PerspectiveFixedFovX ? "horizontal" : "vertical");
    }
    else if (mode != ezCameraMode::Stereo)
    {
      ref_writer.AddVariableFloat("orthoSize", fFovOrDim);
    }

    ref_writer.AddVariableFloat("near", fNear);
    ref_writer.AddVariableFloat("far", fFar);
  }
} // namespace

ezMcpCameraTool::~ezMcpCameraTool()
{
  OnDeactivate();
}

void ezMcpCameraTool::OnDeactivate()
{
  Release();
}

void ezMcpCameraTool::GetSupportedTools(ezDynamicArray<ezMcpToolDesc>& out_tools) const
{
  {
    ezMcpToolDesc& desc = out_tools.ExpandAndGetRef();
    desc.m_sName = "camera_get";
    desc.m_sDescription =
      "The game's main camera: position, forward, up, yaw/pitch in degrees (engine convention, Z is up: positive yaw turns right, "
      "positive pitch looks DOWN), projection mode, fov, near and far. While a camera_set override is active these are the "
      "override's values, 'override' says what it does and 'gameCamera' is what the game itself has. Read-only.";
    desc.m_sInputSchema = R"({"type":"object","properties":{}})";
  }

  {
    ezMcpToolDesc& desc = out_tools.ExpandAndGetRef();
    desc.m_sName = "camera_set";
    desc.m_sDescription =
      "Takes over the main camera for rendering until called with 'release'. Either a fixed view ('position' plus 'target' or "
      "'yaw'/'pitch'; with neither, the current direction stays) or following an object ('object' plus 'offset', looking at the "
      "object). Each call replaces the previous override. Wait a frame (game_wait) before app_screenshot.\n"
      "Pitfalls: only rendering is affected. The game still has its own camera, so aiming, audio and the HUD keep behaving as "
      "for that one, and HUD markers projected from world positions will not match the picture. The HUD stays visible. Always "
      "release when done.";
    desc.m_sInputSchema = R"({"type":"object","properties":{)"
                          R"("position":{"type":"array","items":{"type":"number"},"description":"[x,y,z] of the camera."},)"
                          R"("target":{"type":"array","items":{"type":"number"},"description":"[x,y,z] to look at."},)"
                          R"("yaw":{"type":"number","description":"Degrees, positive turns right. 0 looks along +X."},)"
                          R"("pitch":{"type":"number","description":"Degrees, positive looks down, 90 is straight down."},)"
                          R"("object":{"type":"string","description":"Follow this object: handle 'go:...' (from world_objects), global key or unique name."},)"
                          R"("offset":{"type":"array","items":{"type":"number"},"description":"[x,y,z] from the object to the camera. Required with 'object'."},)"
                          R"("offsetSpace":{"type":"string","enum":["world","object"],"description":"'object': offset and lookOffset turn with the object's yaw (x forward, y right), e.g. offset [-10,0,4] is behind and above. Default 'world'."},)"
                          R"("lookOffset":{"type":"array","items":{"type":"number"},"description":"Look at the object's position plus this."},)"
                          R"("fov":{"type":"number","description":"Field of view in degrees (axis as camera_get's fovAxis). Default: the game's."},)"
                          R"("near":{"type":"number","description":"Near plane distance. Default: the game's."},)"
                          R"("far":{"type":"number","description":"Far plane distance. Default: the game's."},)"
                          R"("release":{"type":"boolean","description":"Give the camera back to the game. No other arguments."})"
                          R"(}})";
  }
}

void ezMcpCameraTool::Execute(ezStringView sToolName, const ezVariantDictionary& arguments, ezMcpToolResult& out_result)
{
  // an override of an earlier game state is meaningless now
  if (m_bActive && CameraToolGetGameState() != m_pGameState)
  {
    Release();
  }

  if (sToolName == "camera_get")
  {
    ExecuteGet(out_result);
  }
  else if (sToolName == "camera_set")
  {
    ExecuteSet(arguments, out_result);
  }
}

void ezMcpCameraTool::ExecuteGet(ezMcpToolResult& out_result)
{
  ezGameState* pGameState = CameraToolGetGameState();
  if (pGameState == nullptr)
  {
    out_result.SetError("No game state is active, so there is no main camera (see game_info).");
    return;
  }

  const ezCamera& camera = *pGameState->GetMainCamera();
  const bool bStereo = camera.GetCameraMode() == ezCameraMode::Stereo;

  ezMcpJsonWriter writer;
  writer.BeginObject();
  writer.AddVariableBool("overrideActive", m_bActive);

  if (m_bActive)
  {
    UpdatePose(*pGameState);
    const Lens lens = ComputeLens(camera);
    CameraToolWritePose(writer, m_Pose.m_vPosition, m_Pose.m_vForward, m_Pose.m_vUp);
    CameraToolWriteLens(writer, lens.m_Mode, lens.m_fFovOrDim, lens.m_fNear, lens.m_fFar);

    writer.BeginObject("override");
    writer.AddVariableString("kind", m_Override.m_bFollow ? "follow" : "fixed");
    if (m_Override.m_bFollow)
    {
      writer.AddVariableString("object", m_Override.m_sObject);
      writer.AddVariableString("objectName", m_Override.m_sObjectName);
      CameraToolAddVec3(writer, "offset", m_Override.m_vOffset);
      writer.AddVariableString("offsetSpace", m_Override.m_bObjectSpace ? "object" : "world");
      CameraToolAddVec3(writer, "lookOffset", m_Override.m_vLookOffset);
      writer.AddVariableBool("objectLost", m_bObjectLost);
    }
    else if (m_Override.m_bHasTarget)
    {
      CameraToolAddVec3(writer, "target", m_Override.m_vTarget);
    }
    writer.EndObject();

    writer.BeginObject("gameCamera");
  }

  CameraToolWritePose(writer, camera.GetPosition(), camera.GetDirForwards(), camera.GetDirUp());
  CameraToolWriteLens(writer, camera.GetCameraMode(), bStereo ? 0.0f : camera.GetFovOrDim(), camera.GetNearPlane(), camera.GetFarPlane());

  if (m_bActive)
  {
    writer.EndObject();
  }

  writer.EndObject();
  out_result.m_sText = writer.GetResult();
}

void ezMcpCameraTool::ExecuteSet(const ezVariantDictionary& arguments, ezMcpToolResult& out_result)
{
  if (arguments.Contains("release"))
  {
    if (!ezMcpJson::GetBool(arguments, "release", false) || arguments.GetCount() != 1)
    {
      out_result.SetError("'release' must be true and be the only argument.");
      return;
    }

    const bool bWasActive = m_bActive;
    Release();

    ezMcpJsonWriter writer;
    writer.BeginObject();
    writer.AddVariableBool("released", bWasActive);
    writer.EndObject();
    out_result.m_sText = writer.GetResult();
    return;
  }

  ezGameState* pGameState = CameraToolGetGameState();
  ezGameApplicationBase* pApp = ezGameApplicationBase::GetGameApplicationBaseInstance();
  if (pGameState == nullptr || pApp == nullptr)
  {
    out_result.SetError("No game state is active, so there is no main camera (see game_info).");
    return;
  }

  const ezCamera& camera = *pGameState->GetMainCamera();
  if (camera.GetCameraMode() == ezCameraMode::Stereo)
  {
    out_result.SetError("The camera is in stereo mode (XR), where it is controlled by the headset and cannot be overridden.");
    return;
  }

  Override newOverride;
  newOverride.m_bFollow = arguments.Contains("object");

  Pose pose;
  pose.m_vPosition = camera.GetPosition();
  pose.m_vForward = camera.GetDirForwards();
  pose.m_vUp = camera.GetDirUp();

  ezVec3 vPosition = pose.m_vPosition;
  if (CameraToolReadVec3(arguments, "position", vPosition).Failed() || CameraToolReadVec3(arguments, "target", newOverride.m_vTarget).Failed() ||
      CameraToolReadVec3(arguments, "offset", newOverride.m_vOffset).Failed() ||
      CameraToolReadVec3(arguments, "lookOffset", newOverride.m_vLookOffset).Failed())
  {
    out_result.SetError("'position', 'target', 'offset' and 'lookOffset' must be arrays of three numbers [x,y,z].");
    return;
  }

  for (const char* szNumber : {"yaw", "pitch", "fov", "near", "far"})
  {
    if (arguments.Contains(szNumber))
    {
      const double fValue = ezMcpJson::GetDouble(arguments, szNumber, ezMath::MaxValue<double>());
      if (!ezMath::IsFinite(fValue) || ezMath::Abs(fValue) > 1e7)
      {
        ezStringBuilder sError;
        sError.SetFormat("'{}' must be a number.", szNumber);
        out_result.SetError(sError);
        return;
      }
    }
  }

  const bool bAngles = arguments.Contains("yaw") || arguments.Contains("pitch");

  if (newOverride.m_bFollow)
  {
    if (arguments.Contains("position") || arguments.Contains("target") || bAngles)
    {
      out_result.SetError("With 'object' the camera is placed by 'offset' and looks at the object, so 'position', 'target', 'yaw' and 'pitch' are not allowed.");
      return;
    }

    if (!arguments.Contains("offset"))
    {
      out_result.SetError("'offset' is required with 'object', e.g. [-10,0,4] with offsetSpace 'object'.");
      return;
    }

    const ezStringView sSpace = ezMcpJson::GetString(arguments, "offsetSpace", "world");
    if (sSpace != "world" && sSpace != "object")
    {
      out_result.SetError("'offsetSpace' must be 'world' or 'object'.");
      return;
    }
    newOverride.m_bObjectSpace = sSpace == "object";

    ezWorld* pWorld = pGameState->GetMainWorld();
    if (pWorld == nullptr)
    {
      out_result.SetError("There is no running world.");
      return;
    }

    EZ_LOCK(pWorld->GetWriteMarker());

    ezStringBuilder sError;
    const ezGameObject* pObject = CameraToolResolveObject(*pWorld, ezMcpJson::GetString(arguments, "object"), sError);
    if (pObject == nullptr)
    {
      out_result.SetError(sError);
      return;
    }

    ezStringBuilder sHandle;
    CameraToolHandleToString(*pWorld, pObject->GetHandle(), sHandle);
    newOverride.m_hWorld = pWorld->GetHandle();
    newOverride.m_hObject = pObject->GetHandle();
    newOverride.m_sObject = sHandle;
    newOverride.m_sObjectName = pObject->GetName();
  }
  else
  {
    if (!arguments.Contains("position"))
    {
      out_result.SetError("Pass 'position' (fixed view), 'object' (follow) or 'release'.");
      return;
    }

    if (arguments.Contains("offset") || arguments.Contains("offsetSpace") || arguments.Contains("lookOffset"))
    {
      out_result.SetError("'offset', 'offsetSpace' and 'lookOffset' only apply together with 'object'.");
      return;
    }

    newOverride.m_bHasTarget = arguments.Contains("target");
    pose.m_vPosition = vPosition;

    if (newOverride.m_bHasTarget)
    {
      if (bAngles)
      {
        out_result.SetError("Pass either 'target' or 'yaw'/'pitch'.");
        return;
      }

      if ((newOverride.m_vTarget - vPosition).GetLength() < 0.001f)
      {
        out_result.SetError("'target' must differ from 'position'.");
        return;
      }
    }
    else if (bAngles)
    {
      const float fPitch = static_cast<float>(ezMcpJson::GetDouble(arguments, "pitch", 0.0));
      if (ezMath::Abs(fPitch) > 90.0f)
      {
        out_result.SetError("'pitch' must be between -90 and 90 degrees.");
        return;
      }

      const ezQuat q = ezQuat::MakeFromEulerAngles(ezAngle::MakeZero(), ezAngle::MakeFromDegree(fPitch),
        ezAngle::MakeFromDegree(static_cast<float>(ezMcpJson::GetDouble(arguments, "yaw", 0.0))));
      pose.m_vForward = q * ezVec3(1, 0, 0);
      pose.m_vUp = q * ezVec3(0, 0, 1);
    }
  }

  newOverride.m_fFov = static_cast<float>(ezMcpJson::GetDouble(arguments, "fov", 0.0));
  newOverride.m_fNear = static_cast<float>(ezMcpJson::GetDouble(arguments, "near", 0.0));
  newOverride.m_fFar = static_cast<float>(ezMcpJson::GetDouble(arguments, "far", 0.0));

  if (arguments.Contains("fov") && !(newOverride.m_fFov >= 1.0f && newOverride.m_fFov <= 179.0f))
  {
    out_result.SetError("'fov' must be between 1 and 179 degrees.");
    return;
  }

  const float fNear = arguments.Contains("near") ? newOverride.m_fNear : camera.GetNearPlane();
  const float fFar = arguments.Contains("far") ? newOverride.m_fFar : camera.GetFarPlane();
  if ((arguments.Contains("near") && !(newOverride.m_fNear >= 0.001f)) || (arguments.Contains("far") && !(newOverride.m_fFar >= 0.001f)) || !(fNear < fFar))
  {
    ezStringBuilder sError;
    sError.SetFormat("'near' and 'far' must be at least 0.001 with near < far (would be near {}, far {}).", fNear, fFar);
    out_result.SetError(sError);
    return;
  }

  // everything is valid, replace the override
  Release();

  m_Override = newOverride;
  m_Pose = pose;
  m_bObjectLost = false;
  m_pGameState = pGameState;
  m_bActive = true;
  m_ExecutionSubscription = pApp->m_ExecutionEvents.AddEventHandler(ezMakeDelegate(&ezMcpCameraTool::ExecutionEventHandler, this));

  ExecuteGet(out_result);
}

void ezMcpCameraTool::UpdatePose(ezGameState& ref_gameState)
{
  ezVec3 vTarget = m_Override.m_vTarget;

  // the heading to keep when looking straight up or down
  ezVec3 vHeading(1, 0, 0);

  if (m_Override.m_bFollow)
  {
    ezWorld* pWorld = ref_gameState.GetMainWorld();
    if (m_bObjectLost || pWorld == nullptr || pWorld->GetHandle() != m_Override.m_hWorld)
    {
      m_bObjectLost = true;
      return;
    }

    EZ_LOCK(pWorld->GetWriteMarker());

    ezGameObject* pObject = nullptr;
    if (!pWorld->TryGetObject(m_Override.m_hObject, pObject))
    {
      m_bObjectLost = true;
      return;
    }

    ezQuat qYaw = ezQuat::MakeIdentity();

    const ezVec3 vForward = pObject->GetGlobalDirForwards();
    ezVec3 vFlat(vForward.x, vForward.y, 0);
    if (vFlat.GetLength() < 0.001f)
    {
      const ezVec3 vUp = pObject->GetGlobalDirUp();
      vFlat.Set(vUp.x, vUp.y, 0);
      vFlat *= vForward.z > 0 ? -1.0f : 1.0f;
    }
    if (vFlat.NormalizeIfNotZero(ezVec3(1, 0, 0)).Succeeded() && m_Override.m_bObjectSpace)
    {
      vHeading = vFlat;
      qYaw = ezQuat::MakeFromAxisAndAngle(ezVec3(0, 0, 1), ezMath::ATan2(vFlat.y, vFlat.x));
    }

    const ezVec3 vObject = pObject->GetGlobalPosition();
    m_Pose.m_vPosition = vObject + qYaw * m_Override.m_vOffset;
    vTarget = vObject + qYaw * m_Override.m_vLookOffset;
  }
  else if (!m_Override.m_bHasTarget)
  {
    return; // position and direction are fixed
  }

  const ezVec3 vDir = vTarget - m_Pose.m_vPosition;
  const float fLength = vDir.GetLength();
  if (!(fLength >= 0.001f))
    return; // camera and target coincide, keep the direction

  const float fHorizontal = ezMath::Sqrt(vDir.x * vDir.x + vDir.y * vDir.y);
  const ezAngle yaw = fHorizontal > 0.0001f * fLength ? ezMath::ATan2(vDir.y, vDir.x) : ezMath::ATan2(vHeading.y, vHeading.x);
  const ezQuat q = ezQuat::MakeFromEulerAngles(ezAngle::MakeZero(), ezMath::ATan2(-vDir.z, fHorizontal), yaw);

  m_Pose.m_vForward = q * ezVec3(1, 0, 0);
  m_Pose.m_vUp = q * ezVec3(0, 0, 1);
}

ezMcpCameraTool::Lens ezMcpCameraTool::ComputeLens(const ezCamera& camera) const
{
  Lens lens;
  lens.m_Mode = camera.GetCameraMode();
  lens.m_fFovOrDim = camera.GetFovOrDim();
  lens.m_fNear = camera.GetNearPlane();
  lens.m_fFar = camera.GetFarPlane();

  if (m_Override.m_fFov > 0)
  {
    if (lens.m_Mode != ezCameraMode::PerspectiveFixedFovX)
      lens.m_Mode = ezCameraMode::PerspectiveFixedFovY;
    lens.m_fFovOrDim = m_Override.m_fFov;
  }

  const float fNear = m_Override.m_fNear > 0 ? m_Override.m_fNear : lens.m_fNear;
  const float fFar = m_Override.m_fFar > 0 ? m_Override.m_fFar : lens.m_fFar;

  // the game may have changed its planes since the override was validated, ezCamera asserts on near >= far
  if (fNear < fFar)
  {
    lens.m_fNear = fNear;
    lens.m_fFar = fFar;
  }

  return lens;
}

void ezMcpCameraTool::ExecutionEventHandler(const ezGameApplicationExecutionEvent& e)
{
  if (e.m_Type == ezGameApplicationExecutionEvent::Type::AfterWorldUpdates)
  {
    Apply();
  }
  else if (e.m_Type == ezGameApplicationExecutionEvent::Type::BeforePresent)
  {
    Restore();
  }
}

void ezMcpCameraTool::Apply()
{
  Restore();

  ezGameState* pGameState = CameraToolGetGameState();
  if (m_bActive && pGameState != m_pGameState)
  {
    // the game state ended (e.g. the editor stopped play-the-game), the override ends with it
    m_bActive = false;
  }

  if (!m_bActive || pGameState == nullptr)
    return;

  ezCamera& camera = *pGameState->GetMainCamera();
  if (camera.GetCameraMode() == ezCameraMode::Stereo || camera.GetCameraMode() == ezCameraMode::None)
    return;

  UpdatePose(*pGameState);
  const Lens lens = ComputeLens(camera);

  m_mGameView = camera.GetViewMatrix();
  m_GameLens = {camera.GetCameraMode(), camera.GetFovOrDim(), camera.GetNearPlane(), camera.GetFarPlane()};
  m_bApplied = true;

  camera.SetCameraMode(lens.m_Mode, lens.m_fFovOrDim, lens.m_fNear, lens.m_fFar);
  camera.LookAt(m_Pose.m_vPosition, m_Pose.m_vPosition + m_Pose.m_vForward, m_Pose.m_vUp);
}

void ezMcpCameraTool::Restore()
{
  if (!m_bApplied)
    return;

  m_bApplied = false;

  ezGameState* pGameState = CameraToolGetGameState();
  if (pGameState == nullptr || pGameState != m_pGameState)
    return;

  ezCamera& camera = *pGameState->GetMainCamera();
  camera.SetCameraMode(m_GameLens.m_Mode, m_GameLens.m_fFovOrDim, m_GameLens.m_fNear, m_GameLens.m_fFar);
  camera.SetViewMatrix(m_mGameView);
}

void ezMcpCameraTool::Release()
{
  Restore();

  if (ezGameApplicationBase* pApp = ezGameApplicationBase::GetGameApplicationBaseInstance())
  {
    if (m_ExecutionSubscription != 0)
      pApp->m_ExecutionEvents.RemoveEventHandler(m_ExecutionSubscription);
  }

  m_ExecutionSubscription = 0;
  m_bActive = false;
  m_pGameState = nullptr;
}
