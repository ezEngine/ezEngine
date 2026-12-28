#pragma once

#include <GameEngineTest/GameEngineTestPCH.h>

#include "../TestClass/TestClass.h"

/// Tests for the light components (ezPointLightComponent, ezSpotLightComponent, ezFillLightComponent).
///
/// The worlds are set up in code, only assets from the Base data directory are used.
class ezGameEngineTestLighting : public ezGameEngineTest
{
  using SUPER = ezGameEngineTest;

public:
  virtual const char* GetTestName() const override;
  virtual ezGameEngineTestApplication* CreateApplication() override;

private:
  enum SubTests
  {
    LightScale,
    LightScaleCulling,
  };

  virtual void SetupSubTests() override;
  virtual ezResult InitializeSubTest(ezInt32 iIdentifier) override;
  virtual ezTestAppRun RunSubTest(ezInt32 iIdentifier, ezUInt32 uiInvocationCount) override;

  void SetupLightScale();
  ezTestAppRun RunLightScale(bool bLookAwayFromLights);

  ezInt32 m_iFrame = 0;
  ezGameEngineTestApplication* m_pOwnApplication = nullptr;
  ezGameObjectHandle m_hRoot;
  ezGameObjectHandle m_hPointLight;
  ezGameObjectHandle m_hTubeLight;
  ezGameObjectHandle m_hSpotLight;
  ezGameObjectHandle m_hFillLight;
};
