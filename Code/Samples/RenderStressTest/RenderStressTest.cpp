// RenderStressTest: a worst-case renderer benchmark, the same scene as AssiduousEngine's sample of
// that name, so the two engines (and others) can be measured on one scene.
//
// A flat square of spheres, every one a game object with an ezMeshComponent, framed so the camera
// sees all of them at once (frustum culling cannot help), grown 8000 at a time. It stresses:
//
//   * Batching: every sphere shares one mesh and one material by default, so the renderer can draw
//     them instanced. U gives each sphere its own material (a hue each), which defeats batching.
//   * Static data: B starts a sine-wave bob that moves every sphere each frame.
//
// The scene: spheres of radius 0.5 (16 segments, 8 stacks) 1.5 apart and 2.5 above a grey ground,
// placed on a square spiral of rings around the centre (any count fills a centred square, and a
// sphere keeps its spot as batches come and go); one grey PBR material (0.7, metallic 0.1,
// roughness 0.4); a sun with 4 shadow cascades to 300 m; a dim ambient light; the camera pulled
// back and up so the whole square fits a 60 degree field of view. 1280x720 (RuntimeConfigs/
// Window.ddl), 4x MSAA, no SSAO, V-Sync off.
//
// Keys: Space adds a batch, Backspace removes one, U unique materials, B bob, K the sun's shadows,
// H the HUD. Escape quits.
//
// Measuring: `-spheres N` starts with N spheres (one batch of 8000 otherwise), `-bob` starts them
// moving (`-bob-count N` moves only the first N), `-unique` gives each its own material, and
// `-measure N` averages N frames after 120 of warm-up, prints the frame time and every CPU and GPU
// profiling scope, writes them to `-measure-out <file>` if given, and quits; `-all-scopes` lists
// every scope rather than the top 40. `-shot` saves a screenshot after the warm-up, into the app's
// screenshot folder. Measure in the Dev or Shipping configuration, with the GPU picked by
// `-gpu <name>` on a machine that has two.
//
// `-warmup N` changes the warm-up from 120 frames. `-noshadows` turns off the sun's shadows, so only the main
// view extracts. In Dev builds, `-xstat` adds the timings of the extraction and render steps to the report
// (RendererCore/Pipeline/ExtractStats.h); the timers themselves cost time, so measure gains without it.
// `-microbench` times single extraction steps in isolation and quits.
//
// The project is Data/Samples/RenderStressTest (-project <folder> for another copy). Before the
// first run, transform its assets once (the base data's render pipelines and materials), e.g.:
//   ezEditorProcessor -project <sdk>/Data/Samples/RenderStressTest -transform Default

#include <Core/Graphics/Geometry.h>
#include <Core/Input/InputManager.h>
#include <Core/World/World.h>
#include <Foundation/Configuration/CVar.h>
#include <Foundation/Configuration/Startup.h>
#include <Foundation/IO/FileSystem/FileSystem.h>
#include <Foundation/Profiling/Profiling.h>
#include <Foundation/Utilities/CommandLineUtils.h>
#include <GameEngine/GameApplication/GameApplication.h>
#include <GameEngine/GameState/GameState.h>
#include <RendererCore/Components/CameraComponent.h>
#include <RendererCore/Lights/AmbientLightComponent.h>
#include <RendererCore/Lights/DirectionalLightComponent.h>
#include <RendererCore/Material/MaterialResource.h>
#include <RendererCore/Meshes/MeshComponent.h>
#include <RendererCore/Meshes/MeshResource.h>
#include <RendererCore/Pipeline/Extractor.h> // EXPERIMENT instrumentation
#include <RendererCore/RenderWorld/RenderWorld.h>

#ifdef BUILDSYSTEM_ENABLE_IMGUI_SUPPORT
#  include <GameEngine/DearImgui/DearImgui.h>
#endif

#include <algorithm>
#include <atomic>
#include <cstdarg>
#include <cstdio>
#include <string>
#include <thread>
#include <vector>

namespace
{
  constexpr ezUInt32 kSpheresPerBatch = 8000;
  constexpr float kSpacing = 1.5f;
  constexpr float kHeight = 2.5f;      // above the ground (radius 0.5)
  constexpr float kFloorBase = 500.0f; // the ground's size before it is scaled to the square
  constexpr float kShadowRange = 300.0f;
  constexpr float kShadowFade = 40.0f; // the last metres of the range fade out
  const char* kInputSet = "RenderStressTest";

  // The ring of the square spiral that sphere `uiIndex` sits on: ring 0 is the centre, and ring k
  // holds the 8k indices from (2k-1)^2 to (2k+1)^2 - 1.
  ezUInt32 SpiralRing(ezUInt32 uiIndex)
  {
    ezInt64 k = (ezInt64)ezMath::Ceil((ezMath::Sqrt((float)(uiIndex + 1)) - 1.0f) * 0.5f);
    const ezInt64 i = uiIndex;
    while (k > 0 && (2 * k - 1) * (2 * k - 1) > i)
      --k;
    while ((2 * k + 1) * (2 * k + 1) <= i)
      ++k;
    return (ezUInt32)k;
  }

  // Where sphere `uiIndex` sits on the spiral (Z is up): ring k is walked as four sides of 2k spots.
  ezVec3 SpherePosition(ezUInt32 uiIndex)
  {
    ezInt32 gx = 0, gy = 0;
    if (uiIndex > 0)
    {
      const ezInt32 k = (ezInt32)SpiralRing(uiIndex);
      const ezInt32 t = (ezInt32)uiIndex - (2 * k - 1) * (2 * k - 1);
      const ezInt32 along = t % (2 * k);
      switch (t / (2 * k))
      {
        case 0:
          gx = k;
          gy = -k + 1 + along;
          break;
        case 1:
          gx = k - 1 - along;
          gy = k;
          break;
        case 2:
          gx = -k;
          gy = k - 1 - along;
          break;
        default:
          gx = -k + 1 + along;
          gy = -k;
          break;
      }
    }
    // AssiduousEngine's spot (gx, gz) with Y up and right-handed is (-gx, -gz) here, so the square
    // fills the same way on screen.
    return ezVec3((float)-gx * kSpacing, (float)-gy * kSpacing, kHeight);
  }

  ezMaterialResourceHandle CreatePbrMaterial(ezStringView sId, const ezColor& color, float fMetallic, float fRoughness)
  {
    if (ezMaterialResourceHandle hExisting = ezResourceManager::GetExistingResource<ezMaterialResource>(sId); hExisting.IsValid())
      return hExisting;

    ezMaterialResourceDescriptor desc;
    desc.m_hBaseMaterial = ezResourceManager::LoadResource<ezMaterialResource>("{ 7c71fc2d-2a1a-4938-9305-f3a0f26d73cc }"); // Materials/BaseMaterials/Lit
    // Lit samples a placeholder base texture (a purple colour) unless told not to.
    auto& useBaseTexture = desc.m_Parameters.ExpandAndGetRef();
    useBaseTexture.m_Name.Assign("UseBaseTexture");
    useBaseTexture.m_Value = false;
    auto& baseColor = desc.m_Parameters.ExpandAndGetRef();
    baseColor.m_Name.Assign("BaseColor");
    baseColor.m_Value = color;
    auto& metallic = desc.m_Parameters.ExpandAndGetRef();
    metallic.m_Name.Assign("MetallicValue");
    metallic.m_Value = fMetallic;
    auto& roughness = desc.m_Parameters.ExpandAndGetRef();
    roughness.m_Name.Assign("RoughnessValue");
    roughness.m_Value = fRoughness;
    return ezResourceManager::CreateResource<ezMaterialResource>(sId, std::move(desc), sId);
  }

  void SetCVarInt(ezStringView sName, int iValue)
  {
    if (auto* pCVar = static_cast<ezCVarInt*>(ezCVar::FindCVarByName(sName)))
      *pCVar = iValue;
  }

  void SetCVarBool(ezStringView sName, bool bValue)
  {
    if (auto* pCVar = static_cast<ezCVarBool*>(ezCVar::FindCVarByName(sName)))
      *pCVar = bValue;
  }
} // namespace

class RenderStressTestGameState : public ezGameState
{
  EZ_ADD_DYNAMIC_REFLECTION(RenderStressTestGameState, ezGameState);

public:
  ezUInt32 GetSphereCount() const { return m_Spheres.GetCount(); }
  bool GetBob() const { return m_bBob; }
  ezUInt32 GetBobCount() const { return m_uiBobCount; }
  bool GetUnique() const { return m_bUnique; }

  void OnActivation(ezWorld* pWorld, ezStringView sStartPosition, const ezTransform& startPositionOffset) override
  {
    SUPER::OnActivation(pWorld, sStartPosition, startPositionOffset);

#ifdef BUILDSYSTEM_ENABLE_IMGUI_SUPPORT
    if (ezImgui::GetSingleton() == nullptr)
      EZ_DEFAULT_NEW(ezImgui);
#endif

    const ezCommandLineUtils* pCmd = ezCommandLineUtils::GetGlobalInstance();
    const ezUInt32 uiStart = (ezUInt32)ezMath::Max(0, pCmd->GetIntOption("-spheres", (int)kSpheresPerBatch));
    m_bBob = pCmd->GetBoolOption("-bob");
    m_uiBobCount = (ezUInt32)ezMath::Max(0, pCmd->GetIntOption("-bob-count", 0));
    m_bUnique = pCmd->GetBoolOption("-unique");
    m_bHud = !pCmd->GetBoolOption("-nohud");

    EZ_LOCK(m_pMainWorld->GetWriteMarker());
    BuildScene();
    for (ezUInt32 uiLeft = uiStart; uiLeft > 0;)
    {
      const ezUInt32 uiCount = ezMath::Min(uiLeft, kSpheresPerBatch);
      AddBatch(uiCount);
      uiLeft -= uiCount;
    }
    if (m_bBob)
      MakeMovingDynamic();
    if (pCmd->GetBoolOption("-noshadows"))
      SetShadows(false);
  }

  void ConfigureInputActions() override
  {
    SUPER::ConfigureInputActions();
    auto action = [](const char* szName, const char* szKey)
    {
      ezInputActionConfig cfg;
      cfg.m_bApplyTimeScaling = false;
      cfg.m_sInputSlotTrigger[0] = szKey;
      ezInputManager::SetInputActionConfig(kInputSet, szName, cfg, true);
    };
    action("AddBatch", ezInputSlot_KeySpace);
    action("RemoveBatch", ezInputSlot_KeyBackspace);
    action("Unique", ezInputSlot_KeyU);
    action("Bob", ezInputSlot_KeyB);
    action("Shadows", ezInputSlot_KeyK);
    action("Hud", ezInputSlot_KeyH);
  }

  void ProcessInput() override
  {
#ifdef BUILDSYSTEM_ENABLE_IMGUI_SUPPORT
    if (ezImgui::GetSingleton() != nullptr)
    {
      ezImgui::GetSingleton()->SetPassInputToImgui(true);
      if (ezImgui::GetSingleton()->WantsInput())
        return;
    }
#endif
    SUPER::ProcessInput();

    auto pressed = [](const char* szName)
    { return ezInputManager::GetInputActionState(kInputSet, szName) == ezKeyState::Pressed; };

    EZ_LOCK(m_pMainWorld->GetWriteMarker());
    if (pressed("AddBatch"))
      AddBatch(kSpheresPerBatch);
    if (pressed("RemoveBatch"))
      RemoveBatch();
    if (pressed("Unique"))
      SetUnique(!m_bUnique);
    if (pressed("Bob"))
      SetBob(!m_bBob);
    if (pressed("Shadows"))
      SetShadows(!m_bShadows);
    if (pressed("Hud"))
      m_bHud = !m_bHud;
  }

  void BeforeWorldUpdate() override
  {
    EZ_LOCK(m_pMainWorld->GetWriteMarker());

    const ezTime now = ezTime::Now();
    if (m_LastFrame.IsPositive())
    {
      const float fMs = (float)(now - m_LastFrame).GetMilliseconds();
      m_fFrameMs = m_fFrameMs <= 0.0f ? fMs : ezMath::Lerp(m_fFrameMs, fMs, 0.05f);
    }
    m_LastFrame = now;
    m_fTime += (float)ezClock::GetGlobalClock()->GetTimeDiff().GetSeconds();

    if (m_bBob)
      Bob();

#ifdef BUILDSYSTEM_ENABLE_IMGUI_SUPPORT
    if (ezImgui::GetSingleton() != nullptr)
    {
      ezImgui::GetSingleton()->SetCurrentContextForView(m_hMainView);
      ezImgui::GetSingleton()->SetPassInputToImgui(false); // ProcessInput turns it back on
      if (m_bHud)
        Hud();
    }
#endif
  }

private:
  void BuildScene()
  {
    // 4x MSAA and no SSAO, as the other engines' versions of this scene; no screen space shadows.
    SetCVarInt("Rendering.Pipeline.MSAA", 2);
    SetCVarInt("Rendering.Pipeline.SSAO", 0);
    SetCVarBool("Rendering.Pipeline.SSS", false);

    m_hSharedMaterial = CreatePbrMaterial("RenderStressTest.Shared", ezColor(0.7f, 0.7f, 0.7f), 0.1f, 0.4f);

    {
      ezGeometry geom;
      geom.AddStackedSphere(0.5f, 16, 8);
      geom.TriangulatePolygons();
      geom.ComputeTangents();
      ezMeshResourceDescriptor md;
      md.MeshBufferDesc().AddCommonStreams();
      md.MeshBufferDesc().AllocateStreamsFromGeometry(geom);
      md.AddSubMesh(md.MeshBufferDesc().GetPrimitiveCount(), 0, 0);
      md.SetMaterial(0, "RenderStressTest.Shared");
      md.ComputeBounds();
      m_hSphere = ezResourceManager::GetOrCreateResource<ezMeshResource>("RenderStressTest.Sphere", std::move(md), "RenderStressTest.Sphere");
    }

    // The ground, scaled to cover the square as it grows.
    {
      CreatePbrMaterial("RenderStressTest.Ground", ezColor(0.3f, 0.3f, 0.3f), 0.0f, 0.8f);
      ezGeometry geom;
      geom.AddRect(ezVec2(kFloorBase, kFloorBase));
      geom.TriangulatePolygons();
      geom.ComputeTangents();
      ezMeshResourceDescriptor md;
      md.MeshBufferDesc().AddCommonStreams();
      md.MeshBufferDesc().AllocateStreamsFromGeometry(geom);
      md.AddSubMesh(md.MeshBufferDesc().GetPrimitiveCount(), 0, 0);
      md.SetMaterial(0, "RenderStressTest.Ground");
      md.ComputeBounds();
      ezMeshResourceHandle hGround = ezResourceManager::GetOrCreateResource<ezMeshResource>("RenderStressTest.GroundMesh", std::move(md), "RenderStressTest.GroundMesh");

      ezGameObjectDesc go;
      go.m_sName.Assign("Ground");
      go.m_bDynamic = true; // rescaled as batches come and go
      ezGameObject* pObject = nullptr;
      m_hGround = m_pMainWorld->CreateObject(go, pObject);
      ezMeshComponent* pMesh = nullptr;
      m_pMainWorld->GetOrCreateComponentManager<ezMeshComponentManager>()->CreateComponent(pObject, pMesh);
      pMesh->SetMesh(hGround);
    }

    // The sun: AssiduousEngine's sample turns it -0.9 rad about X, then 0.5 rad about Y, and shines
    // along its forward (-Z, Y up, right-handed). ezEngine is left-handed with Z up, so a direction
    // (x, y, z) there is (-x, -z, y) here, and a directional light shines along its +X axis.
    {
      const ezQuat rotation = ezQuat::MakeFromAxisAndAngle(ezVec3(1, 0, 0), ezAngle::MakeFromRadian(-0.9f)) *
                              ezQuat::MakeFromAxisAndAngle(ezVec3(0, 1, 0), ezAngle::MakeFromRadian(0.5f));
      const ezVec3 vYUp = rotation * ezVec3(0, 0, -1);
      const ezVec3 vDirection(-vYUp.x, -vYUp.z, vYUp.y);

      ezGameObjectDesc go;
      go.m_sName.Assign("Sun");
      go.m_LocalRotation = ezQuat::MakeShortestRotation(ezVec3(1, 0, 0), vDirection.GetNormalized());
      ezGameObject* pObject = nullptr;
      m_pMainWorld->CreateObject(go, pObject);
      m_pMainWorld->GetOrCreateComponentManager<ezDirectionalLightComponentManager>()->CreateComponent(pObject, m_pSun);
      m_pSun->SetLightColor(ezColor(1.0f, 0.95f, 0.9f));
      m_pSun->SetCastShadows(true);
      m_pSun->SetNumCascades(4);
      m_pSun->SetMinShadowRange(kShadowRange);
      m_pSun->SetFadeOutStart(1.0f - kShadowFade / kShadowRange);

      ezAmbientLightComponent* pAmbient = nullptr;
      m_pMainWorld->GetOrCreateComponentManager<ezAmbientLightComponentManager>()->CreateComponent(pObject, pAmbient);
      pAmbient->SetTopColor(ezColor(0.349f, 0.381f, 0.437f));
      pAmbient->SetBottomColor(ezColor(0.349f, 0.381f, 0.437f));
    }

    {
      ezGameObjectDesc go;
      go.m_sName.Assign("Camera");
      go.m_bDynamic = true; // reframed as batches come and go
      ezGameObject* pObject = nullptr;
      m_hCamera = m_pMainWorld->CreateObject(go, pObject);
      ezCameraComponent* pCamera = nullptr;
      m_pMainWorld->GetOrCreateComponentManager<ezCameraComponentManager>()->CreateComponent(pObject, pCamera);
      pCamera->SetUsageHint(ezCameraUsageHint::MainView);
      pCamera->SetCameraMode(ezCameraMode::PerspectiveFixedFovY);
      pCamera->SetFieldOfView(60.0f);
      pCamera->SetNearPlane(0.1f);
    }
  }

  // The ground covers the square with a margin, and the camera is pulled back and up so the whole
  // square fits the 60 degree field of view, looking down at its centre (along +Y).
  void FitFloorAndCamera()
  {
    const ezUInt32 uiCount = m_Spheres.GetCount();
    const float fWidth = uiCount > 0 ? (float)(2 * SpiralRing(uiCount - 1) + 1) * kSpacing : kSpacing;

    ezGameObject* pGround = nullptr;
    if (m_pMainWorld->TryGetObject(m_hGround, pGround))
    {
      const float fScale = ezMath::Max(0.1f, (fWidth + 40.0f) / kFloorBase);
      pGround->SetLocalScaling(ezVec3(fScale, fScale, 1.0f));
    }

    const float fExtent = fWidth * 0.5f + 6.0f;
    const float fDistance = fExtent / ezMath::Tan(ezAngle::MakeFromDegree(30.0f)) + 10.0f;
    const float fUp = fExtent * 0.55f + kHeight;
    ezGameObject* pCameraObject = nullptr;
    if (m_pMainWorld->TryGetObject(m_hCamera, pCameraObject))
    {
      pCameraObject->SetLocalPosition(ezVec3(0.0f, -fDistance, kHeight + fUp));
      pCameraObject->SetLocalRotation(ezQuat::MakeFromAxisAndAngle(ezVec3(0, 0, 1), ezAngle::MakeFromDegree(90.0f)) *
                                      ezQuat::MakeFromAxisAndAngle(ezVec3(0, 1, 0), ezMath::ATan2(fUp, fDistance)));
      ezCameraComponent* pCamera = nullptr;
      if (pCameraObject->TryGetComponentOfBaseType(pCamera))
        pCamera->SetFarPlane(fDistance + fExtent * 2.0f + 200.0f);
    }
  }

  ezMaterialResourceHandle SphereMaterial(ezUInt32 uiIndex) const
  {
    if (!m_bUnique)
      return m_hSharedMaterial;
    ezStringBuilder sId;
    sId.SetFormat("RenderStressTest.Unique.{}", uiIndex);
    return CreatePbrMaterial(sId, ezColor::MakeHSV((float)(uiIndex % 360), 0.8f, 0.9f), 0.1f, 0.4f);
  }

  void AddBatch(ezUInt32 uiCount)
  {
    ezMeshComponentManager* pMeshes = m_pMainWorld->GetOrCreateComponentManager<ezMeshComponentManager>();
    const ezUInt32 uiStart = m_Spheres.GetCount();
    for (ezUInt32 i = uiStart; i < uiStart + uiCount; ++i)
    {
      ezGameObjectDesc go;
      go.m_LocalPosition = SpherePosition(i);
      go.m_bDynamic = m_bBob && (m_uiBobCount == 0 || i < m_uiBobCount);
      go.m_Tags.SetByName("CastShadow"); // shadow views draw only objects with this tag (the editor sets it by default)
      ezGameObject* pObject = nullptr;
      m_Spheres.PushBack(m_pMainWorld->CreateObject(go, pObject));
      ezMeshComponent* pMesh = nullptr;
      pMeshes->CreateComponent(pObject, pMesh);
      pMesh->SetMesh(m_hSphere);
      if (m_bUnique)
        pMesh->SetMaterial(0, SphereMaterial(i));
    }
    m_Batches.PushBack(uiCount);
    FitFloorAndCamera();
  }

  void RemoveBatch()
  {
    if (m_Batches.IsEmpty())
      return;
    const ezUInt32 uiCount = m_Batches.PeekBack();
    m_Batches.PopBack();
    for (ezUInt32 i = 0; i < uiCount; ++i)
    {
      m_pMainWorld->DeleteObjectNow(m_Spheres.PeekBack());
      m_Spheres.PopBack();
    }
    FitFloorAndCamera();
  }

  void SetUnique(bool bUnique)
  {
    m_bUnique = bUnique;
    for (ezUInt32 i = 0; i < m_Spheres.GetCount(); ++i)
    {
      ezGameObject* pObject = nullptr;
      ezMeshComponent* pMesh = nullptr;
      if (m_pMainWorld->TryGetObject(m_Spheres[i], pObject) && pObject->TryGetComponentOfBaseType(pMesh))
        pMesh->SetMaterial(0, bUnique ? SphereMaterial(i) : ezMaterialResourceHandle());
    }
  }

  void SetBob(bool bBob)
  {
    m_bBob = bBob;
    if (m_bBob)
      MakeMovingDynamic();
  }

  void SetShadows(bool bShadows)
  {
    m_bShadows = bShadows;
    if (m_pSun != nullptr)
      m_pSun->SetCastShadows(bShadows);
  }

  ezUInt32 MovingCount() const { return m_uiBobCount > 0 ? ezMath::Min(m_uiBobCount, m_Spheres.GetCount()) : m_Spheres.GetCount(); }

  void MakeMovingDynamic()
  {
    for (ezUInt32 i = 0; i < MovingCount(); ++i)
    {
      ezGameObject* pObject = nullptr;
      if (m_pMainWorld->TryGetObject(m_Spheres[i], pObject))
        pObject->MakeDynamic();
    }
  }

  // Every moving sphere's height each frame, around its base height so it stays above the ground.
  // The phase comes from its place, (x + z) with Y up, which is -(x + y) here.
  void Bob()
  {
    constexpr float fAmplitude = 1.0f, fSpeed = 2.0f;
    for (ezUInt32 i = 0; i < MovingCount(); ++i)
    {
      ezGameObject* pObject = nullptr;
      if (!m_pMainWorld->TryGetObject(m_Spheres[i], pObject))
        continue;
      ezVec3 p = pObject->GetLocalPosition();
      p.z = kHeight + ezMath::Sin(ezAngle::MakeFromRadian(m_fTime * fSpeed - (p.x + p.y) * 0.2f)) * fAmplitude;
      pObject->SetLocalPosition(p);
    }
  }

#ifdef BUILDSYSTEM_ENABLE_IMGUI_SUPPORT
  void Hud()
  {
    ImGui::SetNextWindowPos(ImVec2(60, 60), ImGuiCond_FirstUseEver);
    ImGui::Begin("Render Stress Test", nullptr, ImGuiWindowFlags_AlwaysAutoResize);
    ImGui::Text("%.0f fps   %.2f ms", m_fFrameMs > 0.001f ? 1000.0f / m_fFrameMs : 0.0f, m_fFrameMs);
    const ezUInt32 uiCount = m_Spheres.GetCount();
    const ezUInt32 uiSide = uiCount > 0 ? 2 * SpiralRing(uiCount - 1) + 1 : 0;
    ImGui::Text("spheres %u   batches %u   grid %ux%u", uiCount, m_Batches.GetCount(), uiSide, uiSide);
    ImGui::Separator();
    if (ImGui::Button("+ batch (Space)"))
      AddBatch(kSpheresPerBatch);
    ImGui::SameLine();
    if (ImGui::Button("- batch (Backspace)"))
      RemoveBatch();
    bool bUnique = m_bUnique;
    if (ImGui::Checkbox("Unique materials (U)", &bUnique))
      SetUnique(bUnique);
    bool bBob = m_bBob;
    if (ImGui::Checkbox("Sine-wave bob (B)", &bBob))
      SetBob(bBob);
    bool bShadows = m_bShadows;
    if (ImGui::Checkbox("Directional shadows (K)", &bShadows))
      SetShadows(bShadows);
    ImGui::Separator();
    ImGui::Text("H hide HUD   Esc exit");
    ImGui::End();
  }
#endif

  ezMeshResourceHandle m_hSphere;
  ezMaterialResourceHandle m_hSharedMaterial;
  ezGameObjectHandle m_hGround;
  ezGameObjectHandle m_hCamera;
  ezDirectionalLightComponent* m_pSun = nullptr;
  ezDynamicArray<ezGameObjectHandle> m_Spheres;
  ezDynamicArray<ezUInt32> m_Batches;
  bool m_bBob = false;
  ezUInt32 m_uiBobCount = 0;
  bool m_bUnique = false;
  bool m_bShadows = true;
  bool m_bHud = true;
  float m_fTime = 0.0f;
  float m_fFrameMs = 0.0f;
  ezTime m_LastFrame;
};

// clang-format off
EZ_BEGIN_DYNAMIC_REFLECTED_TYPE(RenderStressTestGameState, 1, ezRTTIDefaultAllocator<RenderStressTestGameState>)
EZ_END_DYNAMIC_REFLECTED_TYPE;
// clang-format on

class RenderStressTest : public ezGameApplication
{
public:
  using SUPER = ezGameApplication;

  RenderStressTest()
    : ezGameApplication("RenderStressTest", "Data/Samples/RenderStressTest")
  {
  }

protected:
  ezResult BeforeCoreSystemsStartup() override
  {
    EZ_SUCCEED_OR_RETURN(SUPER::BeforeCoreSystemsStartup());
    // -project <folder> runs another copy of the project (an absolute path, or one relative to the SDK).
    const ezStringView sProject = ezCommandLineUtils::GetGlobalInstance()->GetStringOption("-project");
    if (!sProject.IsEmpty())
      m_sAppProjectPath = sProject;
    return EZ_SUCCESS;
  }

  void AfterCoreSystemsStartup() override
  {
    const ezCommandLineUtils* pCmd = ezCommandLineUtils::GetGlobalInstance();
    m_uiMeasureFrames = (ezUInt32)ezMath::Max(0, pCmd->GetIntOption("-measure", 0));
    m_sMeasureOut = pCmd->GetStringOption("-measure-out");
    m_bShot = pCmd->GetBoolOption("-shot");
    m_uiWarmupFrames = (ezUInt32)ezMath::Max(1, pCmd->GetIntOption("-warmup", 120));
    ezExtractStats::g_bEnabled = pCmd->GetBoolOption("-xstat"); // EXPERIMENT: extraction and render timers (Dev builds only)

    ExecuteInitFunctions();
    ezStartup::StartupHighLevelSystems();

    ezWorldDesc desc("RenderStressTest");
    m_pWorld = EZ_DEFAULT_NEW(ezWorld, desc);
    ezGameApplication::cvar_AppVSync = false;
    ActivateGameState(m_pWorld.Borrow(), {}, ezTransform::MakeIdentity());
    ezRenderWorld::SetDisplayScale(1.0f);
  }

  void BeforeHighLevelSystemsShutdown() override
  {
    m_pWorld = nullptr;
    SUPER::BeforeHighLevelSystemsShutdown();
  }

  ezUniquePtr<ezGameStateBase> CreateGameState() override { return EZ_DEFAULT_NEW(RenderStressTestGameState); }

  void Run() override
  {
    const ezTime now = ezTime::Now();
    if (m_uiMeasureFrames > 0 && m_uiFrame > m_uiWarmupFrames && m_uiFrame <= m_uiWarmupFrames + m_uiMeasureFrames)
    {
      m_CpuFrameSum += now - m_LastFrameStart;
      ++m_uiCpuFrames;
    }
    m_LastFrameStart = now;

    SUPER::Run();
    ++m_uiFrame;

    if (m_bShot && m_uiFrame == m_uiWarmupFrames)
      TakeScreenshot(); // into the app's screenshot folder (:appdata/Screenshots)

    if (m_uiFrame == 10 && ezCommandLineUtils::GetGlobalInstance()->GetBoolOption("-microbench"))
    {
      MicroBench();
      QuitApplication();
      return;
    }

    if (m_uiMeasureFrames == 0)
      return;
    if (m_uiFrame == m_uiWarmupFrames)
    {
      ezProfilingSystem::ProfilingData discard;
      ezProfilingSystem::Capture(discard, true); // the measured window starts empty
      ezExtractStats::Reset();
      m_uiTscStart = ezExtractStats::ReadTicks();
      m_TscStartTime = ezTime::Now();
    }
    else if (m_uiFrame == m_uiWarmupFrames + m_uiMeasureFrames)
    {
      Report();
      QuitApplication();
    }
  }

private:
  // EXPERIMENT: times single steps of render data extraction in isolation, on one thread and on two threads at once.
  // Each line is the time per call in nanoseconds. Run with -microbench, writes to -measure-out if given.
  void MicroBench()
  {
    constexpr ezUInt32 N = 100000;
    std::string out;
    Appendf(out, "=== microbench, %u iterations, ns per call (1 thread / each of 2 threads at once) ===\n", N);

    ezMeshResourceHandle hMesh = ezResourceManager::LoadResource<ezMeshResource>("RenderStressTest.Sphere");
    ezMaterialResourceHandle hMaterial = ezResourceManager::LoadResource<ezMaterialResource>("RenderStressTest.Shared");

    struct PodRenderData
    {
      EZ_DECLARE_POD_TYPE();
      ezUInt8 m_Data[sizeof(ezMeshRenderData)];
    };

    auto Time = [&](const char* szName, auto func)
    {
      // one thread
      ezTime t0 = ezTime::Now();
      func();
      const double f1 = (ezTime::Now() - t0).GetNanoseconds() / N;

      // two threads doing the same at the same time
      double f2[2] = {};
      std::thread threads[2];
      std::atomic<int> iReady = 0;
      for (int t = 0; t < 2; ++t)
      {
        threads[t] = std::thread([&, t]()
          {
          ++iReady;
          while (iReady < 2) {}
          ezTime s = ezTime::Now();
          func();
          f2[t] = (ezTime::Now() - s).GetNanoseconds() / N; });
      }
      threads[0].join();
      threads[1].join();

      Appendf(out, "  %7.1f / %7.1f  %s\n", f1, (f2[0] + f2[1]) * 0.5, szName);
    };

    Time("CONTROL: local arithmetic only, no shared memory", [&]()
      {
      ezUInt64 x = 1;
      for (ezUInt32 i = 0; i < N * 10; ++i)
        x = x * 6364136223846793005ull + i;
      volatile ezUInt64 uiSink = x;
      EZ_IGNORE_UNUSED(uiSink); });

    Time("frame alloc ezMeshRenderData (has destructor), thread allocator", [&]()
      {
      for (ezUInt32 i = 0; i < N; ++i)
        EZ_NEW(ezFrameAllocator::GetCurrentThreadAllocator(), ezMeshRenderData); });

    Time("frame alloc POD of the same size, thread allocator", [&]()
      {
      for (ezUInt32 i = 0; i < N; ++i)
        EZ_NEW(ezFrameAllocator::GetCurrentThreadAllocator(), PodRenderData); });

    Time("frame alloc ezMeshRenderData, shared allocator", [&]()
      {
      for (ezUInt32 i = 0; i < N; ++i)
        EZ_NEW(ezFrameAllocator::GetCurrentAllocator(), ezMeshRenderData); });

    Time("copy + destroy mesh handle (refcount inc/dec)", [&]()
      {
      for (ezUInt32 i = 0; i < N; ++i)
      {
        ezMeshResourceHandle hCopy = hMesh;
        EZ_IGNORE_UNUSED(hCopy);
      } });

    Time("ezResourceLock<ezMeshResource> AllowLoadingFallback", [&]()
      {
      for (ezUInt32 i = 0; i < N; ++i)
      {
        ezResourceLock<ezMeshResource> p(hMesh, ezResourceAcquireMode::AllowLoadingFallback);
        EZ_IGNORE_UNUSED(p);
      } });

    Time("ezResourceLock<ezMeshResource> PointerOnly", [&]()
      {
      for (ezUInt32 i = 0; i < N; ++i)
      {
        ezResourceLock<ezMeshResource> p(hMesh, ezResourceAcquireMode::PointerOnly);
        EZ_IGNORE_UNUSED(p);
      } });

    Time("read mesh loading state + quality levels (plain reads)", [&]()
      {
      ezResourceLock<ezMeshResource> p(hMesh, ezResourceAcquireMode::PointerOnly);
      volatile ezUInt32 uiSum = 0;
      for (ezUInt32 i = 0; i < N; ++i)
      {
        uiSum = uiSum + (ezUInt32)p->GetLoadingState() + p->GetNumQualityLevelsLoadable();
      } });

    Time("ezResourceManager::GetForceNoFallbackAcquisition", [&]()
      {
      volatile ezUInt32 uiSum = 0;
      for (ezUInt32 i = 0; i < N; ++i)
      {
        uiSum = uiSum + ezResourceManager::GetForceNoFallbackAcquisition();
      } });

    Time("CONTROL: volatile local only", [&]()
      {
      volatile ezUInt32 uiSum = 0;
      for (ezUInt32 i = 0; i < N; ++i)
      {
        uiSum = uiSum + i;
      } });

    Time("ezMaterialResource::GetRenderDataCategory", [&]()
      {
      for (ezUInt32 i = 0; i < N; ++i)
      {
        bool b = false;
        ezRenderData::Category c = ezMaterialResource::GetRenderDataCategory(hMaterial, &b);
        EZ_IGNORE_UNUSED(c);
      } });

    // sorting 100k elements with many equal keys, like the render data sort keys
    {
      struct Item
      {
        EZ_DECLARE_POD_TYPE();
        ezUInt64 m_uiKey;
        ezUInt64 m_uiOwner;
        void* m_pData;
      };
      struct Comparer
      {
        bool Less(const Item& a, const Item& b) const { return a.m_uiKey != b.m_uiKey ? a.m_uiKey < b.m_uiKey : a.m_uiOwner < b.m_uiOwner; }
      };

      ezDynamicArray<Item> source;
      source.SetCount(N);
      ezUInt64 uiRandom = 12345;
      for (ezUInt32 i = 0; i < N; ++i)
      {
        uiRandom = uiRandom * 6364136223846793005ull + 1442695040888963407ull;
        source[i].m_uiKey = (uiRandom >> 33) & 0x3FF; // only 1024 different keys, many ties
        source[i].m_uiOwner = i * 2654435761ull % N;
        source[i].m_pData = nullptr;
      }

      ezDynamicArray<Item> data;
      data = source;
      ezTime t0 = ezTime::Now();
      data.Sort(Comparer());
      const double fEz = (ezTime::Now() - t0).GetMilliseconds();

      data = source;
      t0 = ezTime::Now();
      std::sort(data.GetData(), data.GetData() + data.GetCount(), [](const Item& a, const Item& b)
        { return Comparer().Less(a, b); });
      const double fStd = (ezTime::Now() - t0).GetMilliseconds();

      Appendf(out, "  sort 100k items, 1024 distinct keys: ezDynamicArray::Sort %.2f ms, std::sort %.2f ms\n", fEz, fStd);
    }

    std::fwrite(out.data(), 1, out.size(), stdout);
    if (!m_sMeasureOut.IsEmpty())
    {
      if (FILE* pFile = std::fopen(m_sMeasureOut.GetData(), "wb"))
      {
        std::fwrite(out.data(), 1, out.size(), pFile);
        std::fclose(pFile);
      }
    }
  }

  struct Total
  {
    ezString m_sName;
    double m_fMs = 0.0;
    ezUInt32 m_uiCount = 0;
  };

  static void Add(std::vector<Total>& totals, ezStringView sName, ezTime duration)
  {
    if (sName.StartsWith("RENDER FRAME") || sName.StartsWith("UPDATE FRAME"))
      sName = sName.StartsWith("RENDER") ? "RENDER FRAME" : "UPDATE FRAME"; // one scope a frame, numbered
    for (Total& t : totals)
    {
      if (t.m_sName == sName)
      {
        t.m_fMs += duration.GetMilliseconds();
        ++t.m_uiCount;
        return;
      }
    }
    totals.push_back({sName, duration.GetMilliseconds(), 1});
  }

  static void Appendf(std::string& out, const char* szFormat, ...)
  {
    char buffer[512];
    va_list args;
    va_start(args, szFormat);
    std::vsnprintf(buffer, sizeof(buffer), szFormat, args);
    va_end(args);
    out += buffer;
  }

  static void Print(std::string& out, const char* szTitle, std::vector<Total>& totals, ezUInt32 uiFrames, ezUInt32 uiMax)
  {
    std::sort(totals.begin(), totals.end(), [](const Total& a, const Total& b)
      { return a.m_fMs > b.m_fMs; });
    Appendf(out, "%s, per frame (summed over threads and calls):\n", szTitle);
    for (ezUInt32 i = 0; i < totals.size() && i < uiMax; ++i)
      Appendf(out, "  %8.3f ms  %s (%u calls)\n", totals[i].m_fMs / uiFrames, totals[i].m_sName.GetData(), totals[i].m_uiCount);
  }

  void Report()
  {
    ezProfilingSystem::ProfilingData data;
    ezProfilingSystem::Capture(data, false);

    std::vector<Total> gpu;
    for (const auto& scopes : data.m_GPUScopes)
      for (const ezProfilingSystem::GPUScope& s : scopes)
        Add(gpu, s.m_szName, s.m_EndTime - s.m_BeginTime);
    std::vector<Total> cpu;
    for (const ezProfilingSystem::CPUScopesBufferFlat& buffer : data.m_AllEventBuffers)
      for (const ezProfilingSystem::CPUScope& s : buffer.m_Data)
        Add(cpu, s.m_szName, s.m_EndTime - s.m_BeginTime);

    const auto* pState = static_cast<const RenderStressTestGameState*>(GetActiveGameState());
    std::string out;
    Appendf(out, "=== measure: %u spheres, bob %s (%u), unique materials %s, %u frames after %u warm-up ===\n",
      pState->GetSphereCount(), pState->GetBob() ? "on" : "off", pState->GetBobCount(), pState->GetUnique() ? "on" : "off", m_uiCpuFrames, m_uiWarmupFrames);
    Appendf(out, "frame %.3f ms\n", m_uiCpuFrames > 0 ? m_CpuFrameSum.GetMilliseconds() / m_uiCpuFrames : 0.0);
    const ezUInt32 uiMax = ezCommandLineUtils::GetGlobalInstance()->GetBoolOption("-all-scopes") ? 100000 : 40;
    if (ezExtractStats::g_bEnabled)
    {
      // EXPERIMENT: extraction timing, summed over threads, per frame
      const double fTicksPerMs = (double)(ezExtractStats::ReadTicks() - m_uiTscStart) / (ezTime::Now() - m_TscStartTime).GetMilliseconds();
      Appendf(out, "extract stats, per frame (summed over threads):\n");
      for (ezUInt32 i = 0; i < ezExtractStats::Objects; ++i)
        Appendf(out, "  %8.3f ms  %s\n", (double)ezExtractStats::g_Totals[i] / fTicksPerMs / m_uiMeasureFrames, ezExtractStats::g_szSlotNames[i]);
      Appendf(out, "  %8.0f     objects extracted\n", (double)ezExtractStats::g_Totals[ezExtractStats::Objects] / m_uiMeasureFrames);
      Appendf(out, "  %8.0f     mesh batches rendered\n", (double)ezExtractStats::g_Totals[ezExtractStats::Batches] / m_uiMeasureFrames);
    }
    Print(out, "gpu scopes", gpu, m_uiMeasureFrames, uiMax);
    Print(out, "cpu scopes", cpu, m_uiMeasureFrames, uiMax);

    std::fwrite(out.data(), 1, out.size(), stdout);
    std::fflush(stdout);
    if (!m_sMeasureOut.IsEmpty())
    {
      if (FILE* pFile = std::fopen(m_sMeasureOut.GetData(), "wb"))
      {
        std::fwrite(out.data(), 1, out.size(), pFile);
        std::fclose(pFile);
      }
    }
  }

  ezUInt32 m_uiWarmupFrames = 120;

  ezUniquePtr<ezWorld> m_pWorld;
  ezUInt32 m_uiMeasureFrames = 0;
  ezString m_sMeasureOut;
  bool m_bShot = false;
  ezUInt32 m_uiFrame = 0;
  ezTime m_LastFrameStart;
  ezTime m_CpuFrameSum;
  ezUInt32 m_uiCpuFrames = 0;
  ezUInt64 m_uiTscStart = 0;
  ezTime m_TscStartTime;
};

EZ_APPLICATION_ENTRY_POINT(RenderStressTest);
