#pragma once

#include "../TestClass/TestClass.h"
#include <Texture/Image/Image.h>

/// Tests the compression of images to the BC1 to BC7 formats on the GPU.
///
/// Compresses a generated image, decompresses it on the CPU and checks the mean square error.
/// On platforms with CPU implementations it also must not be larger than the error of those.
class ezRendererTestBlockCompression : public ezGraphicsTest
{
public:
  virtual const char* GetTestName() const override { return "Block Compression"; }

private:
  virtual void SetupSubTests() override;

  virtual ezResult InitializeTest() override;
  virtual ezResult DeInitializeTest() override;
  virtual ezResult InitializeSubTest(ezInt32 iIdentifier) override { return EZ_SUCCESS; }
  virtual ezResult DeInitializeSubTest(ezInt32 iIdentifier) override { return EZ_SUCCESS; }
  virtual ezTestAppRun RunSubTest(ezInt32 iIdentifier, ezUInt32 uiInvocationCount) override;

  /// Compresses images with multiple array slices and mipmaps. The slices have the same content, so the results have to be the same as well.
  void TestTextureArrays();

  void CreateSourceImage(ezImageFormat::Enum format, bool bOpaque, ezImage& out_image) const;
};
