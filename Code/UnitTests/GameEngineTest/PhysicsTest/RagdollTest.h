#pragma once

#include <GameEngineTest/GameEngineTestPCH.h>

#ifdef BUILDSYSTEM_ENABLE_JOLT_SUPPORT

#  include "../TestClass/TestClass.h"

/// Tests that the physics shapes of ragdolls and hitboxes are placed correctly relative to the bones they belong to.
///
/// The shapes are checked through physics queries, so nothing is rendered.
/// Most skeletons are created in code, only the test for imported colliders uses assets.
class ezGameEngineTestRagdoll : public ezGameEngineTest
{
  using SUPER = ezGameEngineTest;

public:
  virtual const char* GetTestName() const override;
  virtual ezGameEngineTestApplication* CreateApplication() override;

private:
  enum SubTests
  {
    ConvexBindPose,
    ConvexAnimatedPose,
    BoxAnimatedPose,
    ImportedColliders,
    HitboxConvex,
    GeneratedRagdoll,
  };

  virtual void SetupSubTests() override;
  virtual ezTestAppRun RunSubTest(ezInt32 iIdentifier, ezUInt32 uiInvocationCount) override;

  ezGameEngineTestApplication* m_pOwnApplication = nullptr;
};

#endif
