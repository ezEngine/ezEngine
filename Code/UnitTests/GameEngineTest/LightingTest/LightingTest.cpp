#include <GameEngineTest/GameEngineTestPCH.h>

#include "LightingTest.h"
#include <GameEngine/Gameplay/GreyBoxComponent.h>
#include <RendererCore/Lights/FillLightComponent.h>
#include <RendererCore/Lights/PointLightComponent.h>
#include <RendererCore/Lights/SpotLightComponent.h>

static ezGameEngineTestLighting s_GameEngineTestLighting;

namespace
{
  ezGameObject* CreateChild(ezGameObject* pParent, const ezVec3& vPosition, const ezQuat& qRotation = ezQuat::MakeIdentity())
  {
    ezGameObjectDesc go;
    go.m_hParent = pParent->GetHandle();
    go.m_LocalPosition = vPosition;
    go.m_LocalRotation = qRotation;
    go.m_bDynamic = true;

    ezGameObject* pObject;
    pParent->GetWorld()->CreateObject(go, pObject);
    return pObject;
  }

  /// Creates a box that is centered around vPosition.
  void CreateBox(ezGameObject* pParent, const ezVec3& vPosition, const ezVec3& vSize)
  {
    ezGameObject* pObject = CreateChild(pParent, vPosition);
    pObject->SetTag(ezTagRegistry::GetGlobalRegistry().RegisterTag("CastShadow"));

    ezGreyBoxComponent* pBox;
    pParent->GetWorld()->GetOrCreateComponentManager<ezGreyBoxComponentManager>()->CreateComponent(pObject, pBox);
    pBox->SetSizeNegX(vSize.x * 0.5f);
    pBox->SetSizePosX(vSize.x * 0.5f);
    pBox->SetSizeNegY(vSize.y * 0.5f);
    pBox->SetSizePosY(vSize.y * 0.5f);
    pBox->SetSizeNegZ(vSize.z * 0.5f);
    pBox->SetSizePosZ(vSize.z * 0.5f);
    pBox->SetMaterial(ezResourceManager::LoadResource<ezMaterialResource>("{ 1c47ee4c-0379-4280-85f5-b8cda61941d2 }")); // Data/Base/Materials/Common/Pattern.ezMaterialAsset
  }
} // namespace

const char* ezGameEngineTestLighting::GetTestName() const
{
  return "Lighting Tests";
}

ezGameEngineTestApplication* ezGameEngineTestLighting::CreateApplication()
{
  // only uses assets from the Base data directory, the Basics project is just a place to run from
  m_pOwnApplication = EZ_DEFAULT_NEW(ezGameEngineTestApplication, "Basics");
  return m_pOwnApplication;
}

void ezGameEngineTestLighting::SetupSubTests()
{
  AddSubTest("Light Scale", SubTests::LightScale);
  AddSubTest("Light Scale Culling", SubTests::LightScaleCulling);
}

ezResult ezGameEngineTestLighting::InitializeSubTest(ezInt32 iIdentifier)
{
  EZ_SUCCEED_OR_RETURN(SUPER::InitializeSubTest(iIdentifier));

  m_iFrame = -1;

  SetupLightScale();

  return EZ_SUCCESS;
}

ezTestAppRun ezGameEngineTestLighting::RunSubTest(ezInt32 iIdentifier, ezUInt32 uiInvocationCount)
{
  ++m_iFrame;

  ezResourceManager::ForceNoFallbackAcquisition(3);

  return RunLightScale(iIdentifier == SubTests::LightScaleCulling);
}

void ezGameEngineTestLighting::SetupLightScale()
{
  ezWorld* pWorld = m_pOwnApplication->GetWorld();
  EZ_LOCK(pWorld->GetWriteMarker());
  pWorld->Clear();

  ezGameObjectDesc go;
  go.m_bDynamic = true;

  ezGameObject* pRoot;
  m_hRoot = pWorld->CreateObject(go, pRoot);

  CreateBox(pRoot, ezVec3(0, 0, -0.1f), ezVec3(20.0f, 20.0f, 0.2f));

  // shadow casters
  CreateBox(pRoot, ezVec3(0.0f, 2.2f, 0.5f), ezVec3(0.4f, 0.4f, 1.0f));
  CreateBox(pRoot, ezVec3(0.5f, -2.5f, 0.5f), ezVec3(0.4f, 0.4f, 1.0f));

  {
    ezGameObject* pObject = CreateChild(pRoot, ezVec3(0.0f, 3.5f, 1.5f));
    m_hPointLight = pObject->GetHandle();

    // automatic range
    ezPointLightComponent* pLight;
    pWorld->GetOrCreateComponentManager<ezPointLightComponentManager>()->CreateComponent(pObject, pLight);
    pLight->SetLightColor(ezColor::Red);
    pLight->SetIntensity(20.0f);
    pLight->SetCastShadows(true);
  }

  {
    ezGameObject* pObject = CreateChild(pRoot, ezVec3(-2.0f, 0.0f, 0.5f), ezQuat::MakeFromAxisAndAngle(ezVec3::MakeAxisZ(), ezAngle::MakeFromDegree(90.0f)));
    m_hTubeLight = pObject->GetHandle();

    ezPointLightComponent* pLight;
    pWorld->GetOrCreateComponentManager<ezPointLightComponentManager>()->CreateComponent(pObject, pLight);
    pLight->SetLightColor(ezColor::Lime);
    pLight->SetIntensity(3.0f);
    pLight->SetRange(1.5f);
    pLight->SetLength(1.5f);
    pLight->SetRadius(0.1f);
  }

  {
    ezGameObject* pObject = CreateChild(pRoot, ezVec3(-1.0f, -3.0f, 2.0f), ezQuat::MakeFromAxisAndAngle(ezVec3::MakeAxisY(), ezAngle::MakeFromDegree(50.0f)));
    m_hSpotLight = pObject->GetHandle();

    ezSpotLightComponent* pLight;
    pWorld->GetOrCreateComponentManager<ezSpotLightComponentManager>()->CreateComponent(pObject, pLight);
    pLight->SetLightColor(ezColor::Blue);
    pLight->SetIntensity(60.0f);
    pLight->SetRange(4.0f);
    pLight->SetInnerSpotAngle(ezAngle::MakeFromDegree(40.0f));
    pLight->SetOuterSpotAngle(ezAngle::MakeFromDegree(60.0f));
    pLight->SetCastShadows(true);
    pLight->SetShadowFadeOutRange(10.0f); // with the automatic range, the light is too small on screen to have a shadow
  }

  {
    ezGameObject* pObject = CreateChild(pRoot, ezVec3(2.5f, 0.0f, 0.5f));
    m_hFillLight = pObject->GetHandle();

    ezFillLightComponent* pLight;
    pWorld->GetOrCreateComponentManager<ezFillLightComponentManager>()->CreateComponent(pObject, pLight);
    pLight->SetLightColor(ezColor::White);
    pLight->SetIntensity(1.0f);
    pLight->SetRange(1.5f);
  }
}

ezTestAppRun ezGameEngineTestLighting::RunLightScale(bool bLookAwayFromLights)
{
  // The entire scene and the camera are scaled by the same factor, thus every step has to produce the same image.
  // This is why all steps are compared against the same reference image.
  constexpr ezInt32 iFramesPerStep = 5;
  constexpr float fScales[] = {0.5f, 3.0f, 1.0f};
  constexpr ezInt32 iNumSteps = EZ_ARRAY_SIZE(fScales);

  const ezInt32 iStep = ezMath::Min(m_iFrame / iFramesPerStep, iNumSteps - 1);
  const float fScale = fScales[iStep];

  {
    ezWorld* pWorld = m_pOwnApplication->GetWorld();
    EZ_LOCK(pWorld->GetWriteMarker());

    ezGameObject* pRoot = nullptr;
    if (!EZ_TEST_BOOL(pWorld->TryGetObject(m_hRoot, pRoot)))
      return ezTestAppRun::Quit;

    pRoot->SetLocalUniformScaling(fScale);
  }

  ezCamera* pCamera = ezDynamicCast<ezGameState*>(m_pOwnApplication->GetActiveGameState())->GetMainCamera();
  pCamera->SetCameraMode(ezCameraMode::PerspectiveFixedFovY, 60.0f, 0.1f * fScale, 100.0f * fScale);

  if (bLookAwayFromLights)
  {
    // The point light itself is outside the view, only the outer part of the area that it illuminates is visible.
    const ezVec3 vPos = ezVec3(0.0f, 8.0f, 2.0f) * fScale;
    pCamera->LookAt(vPos, ezVec3(0.0f, 6.5f, 0.0f) * fScale, ezVec3(0, 0, 1));
  }
  else
  {
    pCamera->LookAt(ezVec3(-7.0f, 0.0f, 6.0f) * fScale, ezVec3(0.0f, 0.0f, 0.0f), ezVec3(0, 0, 1));
  }

  m_pOwnApplication->Run();
  if (m_pOwnApplication->ShouldApplicationQuit())
    return ezTestAppRun::Quit;

  if (m_iFrame % iFramesPerStep != iFramesPerStep - 1)
    return ezTestAppRun::Continue;

  // The bounds are used for culling, so they have to enclose the illuminated area.
  {
    ezWorld* pWorld = m_pOwnApplication->GetWorld();
    EZ_LOCK(pWorld->GetReadMarker());

    ezGameObject* pObject = nullptr;
    const ezPointLightComponent* pPointLight = nullptr;
    const ezSpotLightComponent* pSpotLight = nullptr;

    if (EZ_TEST_BOOL(pWorld->TryGetObject(m_hPointLight, pObject) && pObject->TryGetComponentOfBaseType(pPointLight)))
    {
      EZ_TEST_FLOAT(pPointLight->GetEffectiveRange(), ezLightComponent::CalculateEffectiveRange(0.0f, 20.0f) * fScale, 0.001f);
      EZ_TEST_FLOAT(pObject->GetGlobalBounds().m_fSphereRadius, pPointLight->GetEffectiveRange(), 0.001f);
    }

    if (EZ_TEST_BOOL(pWorld->TryGetObject(m_hTubeLight, pObject) && pObject->TryGetComponentOfBaseType(pPointLight)))
    {
      EZ_TEST_FLOAT(pPointLight->GetEffectiveRange(), 1.5f * fScale, 0.001f);
      EZ_TEST_FLOAT(pObject->GetGlobalBounds().m_fSphereRadius, pPointLight->GetEffectiveRange() + 0.75f * fScale, 0.001f);
    }

    if (EZ_TEST_BOOL(pWorld->TryGetObject(m_hSpotLight, pObject) && pObject->TryGetComponentOfBaseType(pSpotLight)))
    {
      EZ_TEST_FLOAT(pSpotLight->GetEffectiveRange(), 4.0f * fScale, 0.001f);
    }

    if (EZ_TEST_BOOL(pWorld->TryGetObject(m_hFillLight, pObject)))
    {
      EZ_TEST_FLOAT(pObject->GetGlobalBounds().m_fSphereRadius, 1.5f * fScale, 0.001f);
    }
  }

  EZ_TEST_IMAGE(0, 150);

  return iStep == iNumSteps - 1 ? ezTestAppRun::Quit : ezTestAppRun::Continue;
}
