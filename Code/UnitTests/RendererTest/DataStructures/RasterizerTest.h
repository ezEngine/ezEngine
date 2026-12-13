#pragma once

#include "../TestClass/TestClass.h"
#include <Core/Graphics/Camera.h>
#include <RendererCore/Rasterizer/RasterizerObject.h>
#include <RendererCore/Rasterizer/RasterizerView.h>

class ezRasterizerTest : public ezGraphicsTest
{
public:
  virtual const char* GetTestName() const override { return "Rasterizer"; }
  virtual void MapImageNumberToString(const char* szTestName, const ezSubTestEntry& subTest, ezUInt32 uiImageNumber, ezStringBuilder& out_sString) const override;

private:
  // Leave several frames between camera changes and captures for the depth texture update.
  enum ImageCaptureFrames
  {
    AboveCity = 10,
    BehindFacade = 20,
    StreetLevel = 30,
    BuildingTop = 40,
  };

  virtual void SetupSubTests() override;
  virtual ezResult InitializeSubTest(ezInt32 iIdentifier) override;
  virtual ezResult DeInitializeSubTest(ezInt32 iIdentifier) override;
  virtual ezTestAppRun RunSubTest(ezInt32 iIdentifier, ezUInt32 uiInvocationCount) override;

  void CreateCity();
  void UpdateCamera(ezUInt32 uiInvocationCount);
  static const char* GetCaptureSceneName(ezUInt32 uiInvocationCount);
  void RasterizeScene();
  void MeasureRasterization(ezInt32 iIdentifier, const char* szCaptureScene);
  void UpdateDepthTexture();
  void RenderScene(ezUInt32 uiInvocationCount, bool bCaptureImage);

  struct Building
  {
    ezTransform m_Transform;
    ezVec3 m_vExtents;
    ezSharedPtr<const ezRasterizerObject> m_pObject;
  };

  // City
  ezHybridArray<Building, 128> m_Buildings;
  ezSharedPtr<const ezRasterizerObject> m_pGround;
  ezSharedPtr<const ezRasterizerObject> m_pFacade;
  ezUniquePtr<ezRasterizerView> m_pView;

  ezCamera m_Camera;

  // Rendering
  ezMeshBufferResourceHandle m_hLineBox;
  ezShaderResourceHandle m_hLineShader;
  ezGALTextureHandle m_hTexture;
  ezDynamicArray<ezColorLinearUB> m_Pixels;
};
