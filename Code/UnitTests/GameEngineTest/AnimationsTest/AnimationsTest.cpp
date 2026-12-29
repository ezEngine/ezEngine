#include <GameEngineTest/GameEngineTestPCH.h>

#include "AnimationsTest.h"
#include <Core/WorldSerializer/WorldReader.h>
#include <Foundation/IO/FileSystem/FileReader.h>

static ezGameEngineTestAnimations s_GameEngineTestAnimations;

const char* ezGameEngineTestAnimations::GetTestName() const
{
  return "Animations Tests";
}

ezGameEngineTestApplication* ezGameEngineTestAnimations::CreateApplication()
{
  m_pOwnApplication = EZ_DEFAULT_NEW(ezGameEngineTestApplication, "Animations");
  return m_pOwnApplication;
}

void ezGameEngineTestAnimations::SetupSubTests()
{
  AddSubTest("Skeletal", SubTests::Skeletal);
  AddSubTest("CurveData", SubTests::CurveData);
  AddSubTest("ScaledBones", SubTests::ScaledBones);
}

ezResult ezGameEngineTestAnimations::InitializeSubTest(ezInt32 iIdentifier)
{
  EZ_SUCCEED_OR_RETURN(SUPER::InitializeSubTest(iIdentifier));

  m_iFrame = -1;
  m_uiImgCompIdx = 0;
  m_ImgCompFrames.Clear();

  if (iIdentifier == SubTests::Skeletal)
  {
    m_ImgCompFrames.PushBack(10);
    m_ImgCompFrames.PushBack(30);
    m_ImgCompFrames.PushBack(60);

    EZ_SUCCEED_OR_RETURN(m_pOwnApplication->LoadScene("Animations/AssetCache/Common/Scenes/AnimController.ezBinScene"));
    return EZ_SUCCESS;
  }

  if (iIdentifier == SubTests::CurveData)
  {
    m_ImgCompFrames.PushBack(15);
    m_ImgCompFrames.PushBack(75);
    m_ImgCompFrames.PushBack(100);

    EZ_SUCCEED_OR_RETURN(m_pOwnApplication->LoadScene("Animations/AssetCache/Common/Scenes/AnimCurves.ezBinScene"));
    return EZ_SUCCESS;
  }

  if (iIdentifier == SubTests::ScaledBones)
  {
    // Objects from left to right: skeleton in its rest pose (same as pose A), animated mesh, static meshes with poses A, B and C baked in.
    // The animation holds pose A (uniform scale), B (non-uniform scale) and C (non-uniform scale with a rotated child bone) for a while.
    // In each image the animated mesh has to look like the respective baked mesh.
    m_ImgCompFrames.PushBack(10);
    m_ImgCompFrames.PushBack(40);
    m_ImgCompFrames.PushBack(75);

    EZ_SUCCEED_OR_RETURN(m_pOwnApplication->LoadScene("Animations/AssetCache/Common/Scenes/ScaledBones.ezBinScene"));
    return EZ_SUCCESS;
  }

  return EZ_FAILURE;
}

ezTestAppRun ezGameEngineTestAnimations::RunSubTest(ezInt32 iIdentifier, ezUInt32 uiInvocationCount)
{
  ++m_iFrame;

  m_pOwnApplication->Run();

  if (m_pOwnApplication->ShouldApplicationQuit())
    return ezTestAppRun::Quit;

  if (m_ImgCompFrames[m_uiImgCompIdx] == m_iFrame)
  {
    // wrong normals on the scaled bones only result in a small error, so this needs a lower threshold
    const ezUInt32 uiMaxError = (iIdentifier == SubTests::ScaledBones) ? 100 : 300;

    EZ_TEST_IMAGE(m_uiImgCompIdx, uiMaxError);

    if (iIdentifier == SubTests::ScaledBones)
    {
      const char* szBakedMeshes[] = {"BakedPoseA", "BakedPoseB", "BakedPoseC"};
      TestBoundsContainBakedMesh(szBakedMeshes[m_uiImgCompIdx]);
    }

    ++m_uiImgCompIdx;

    if (m_uiImgCompIdx >= m_ImgCompFrames.GetCount())
    {
      return ezTestAppRun::Quit;
    }
  }

  return ezTestAppRun::Continue;
}

void ezGameEngineTestAnimations::TestBoundsContainBakedMesh(const char* szBakedMesh)
{
  ezWorld* pWorld = m_pOwnApplication->GetWorld();
  EZ_LOCK(pWorld->GetReadMarker());

  const ezGameObject* pAnimated = nullptr;
  const ezGameObject* pBaked = nullptr;
  if (!EZ_TEST_BOOL(pWorld->TryGetObjectWithGlobalKey("Animated", pAnimated)) || !EZ_TEST_BOOL(pWorld->TryGetObjectWithGlobalKey(ezTempHashedString(szBakedMesh), pBaked)))
    return;

  ezBoundingBox animatedBounds = pAnimated->GetGlobalBounds().GetBox();
  animatedBounds.Translate(-pAnimated->GetGlobalPosition());
  animatedBounds.Grow(ezVec3(0.01f));

  ezBoundingBox bakedBounds = pBaked->GetGlobalBounds().GetBox();
  bakedBounds.Translate(-pBaked->GetGlobalPosition());

  // otherwise the animated mesh would be culled while it is still visible
  EZ_TEST_BOOL_MSG(animatedBounds.Contains(bakedBounds), "Bounds of the animated mesh don't enclose the geometry of '%s'", szBakedMesh);
}
