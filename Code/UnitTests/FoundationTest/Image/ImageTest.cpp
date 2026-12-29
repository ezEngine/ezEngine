#include <FoundationTest/FoundationTestPCH.h>


#include <Foundation/IO/FileSystem/DataDirTypeFolder.h>
#include <Foundation/IO/FileSystem/FileReader.h>
#include <Foundation/IO/FileSystem/FileSystem.h>
#include <Foundation/IO/MemoryStream.h>
#include <Texture/Image/Formats/BmpFileFormat.h>
#include <Texture/Image/Formats/DdsFileFormat.h>
#include <Texture/Image/Formats/ImageFileFormat.h>
#include <Texture/Image/Formats/StbImageFileFormats.h>
#include <Texture/Image/Formats/SvgFileFormat.h>
#include <Texture/Image/Image.h>
#include <Texture/Image/ImageConversion.h>
#include <Texture/Image/ImageUtils.h>

EZ_CREATE_SIMPLE_TEST_GROUP(Image);

EZ_CREATE_SIMPLE_TEST(Image, Image)
{
  const ezStringBuilder sReadDir(">sdk/", ezTestFramework::GetInstance()->GetRelTestDataPath());
  const ezStringBuilder sWriteDir = ezTestFramework::GetInstance()->GetAbsOutputPath();

  EZ_TEST_BOOL(ezOSFile::CreateDirectoryStructure(sWriteDir) == EZ_SUCCESS);

  EZ_TEST_BOOL(ezFileSystem::AddDataDirectory(sReadDir, "ImageTest") == EZ_SUCCESS);
  EZ_TEST_BOOL(ezFileSystem::AddDataDirectory(sWriteDir, "ImageTest", "output", ezDataDirUsage::AllowWrites) == EZ_SUCCESS);

  EZ_TEST_BLOCK(ezTestBlock::Enabled, "BMP - Good")
  {
    const char* testImagesGood[] = {
      "BMPTestImages/good/pal1",
      "BMPTestImages/good/pal1bg",
      "BMPTestImages/good/pal1wb",
      "BMPTestImages/good/pal4",
      "BMPTestImages/good/pal4rle",
      "BMPTestImages/good/pal8",
      "BMPTestImages/good/pal8-0",
      "BMPTestImages/good/pal8nonsquare",
      /*"BMPTestImages/good/pal8os2",*/ "BMPTestImages/good/pal8rle",
      /*"BMPTestImages/good/pal8topdown",*/ "BMPTestImages/good/pal8v4",
      "BMPTestImages/good/pal8v5",
      "BMPTestImages/good/pal8w124",
      "BMPTestImages/good/pal8w125",
      "BMPTestImages/good/pal8w126",
      "BMPTestImages/good/rgb16",
      "BMPTestImages/good/rgb16-565pal",
      "BMPTestImages/good/rgb24",
      "BMPTestImages/good/rgb24pal",
      "BMPTestImages/good/rgb32", /*"BMPTestImages/good/rgb32bf"*/
    };

    for (int i = 0; i < EZ_ARRAY_SIZE(testImagesGood); i++)
    {
      ezImage image;
      {
        ezStringBuilder fileName;
        fileName.SetFormat("{0}.bmp", testImagesGood[i]);

        EZ_TEST_BOOL_MSG(ezFileSystem::ExistsFile(fileName), "Image file does not exist: '%s'", fileName.GetData());
        EZ_TEST_BOOL_MSG(image.LoadFrom(fileName) == EZ_SUCCESS, "Reading image failed: '%s'", fileName.GetData());
      }

      {
        ezStringBuilder fileName;
        fileName.SetFormat(":output/{0}_out.bmp", testImagesGood[i]);

        EZ_TEST_BOOL_MSG(image.SaveTo(fileName) == EZ_SUCCESS, "Writing image failed: '%s'", fileName.GetData());
        EZ_TEST_BOOL_MSG(ezFileSystem::ExistsFile(fileName), "Output image file is missing: '%s'", fileName.GetData());
      }
    }
  }

  EZ_TEST_BLOCK(ezTestBlock::Enabled, "BMP - Bad")
  {
    const char* testImagesBad[] = {"BMPTestImages/bad/badbitcount", "BMPTestImages/bad/badbitssize",
      /*"BMPTestImages/bad/baddens1", "BMPTestImages/bad/baddens2", "BMPTestImages/bad/badfilesize", "BMPTestImages/bad/badheadersize",*/
      "BMPTestImages/bad/badpalettesize",
      /*"BMPTestImages/bad/badplanes",*/ "BMPTestImages/bad/badrle", "BMPTestImages/bad/badwidth",
      /*"BMPTestImages/bad/pal2",*/ "BMPTestImages/bad/pal8badindex", "BMPTestImages/bad/reallybig", "BMPTestImages/bad/rletopdown",
      "BMPTestImages/bad/shortfile"};


    for (int i = 0; i < EZ_ARRAY_SIZE(testImagesBad); i++)
    {
      ezImage image;
      {
        ezStringBuilder fileName;
        fileName.SetFormat("{0}.bmp", testImagesBad[i]);

        EZ_TEST_BOOL_MSG(ezFileSystem::ExistsFile(fileName), "File does not exist: '%s'", fileName.GetData());

        EZ_LOG_BLOCK_MUTE();
        EZ_TEST_BOOL_MSG(image.LoadFrom(fileName) == EZ_FAILURE, "Reading image should have failed: '%s'", fileName.GetData());
      }
    }
  }

  EZ_TEST_BLOCK(ezTestBlock::Enabled, "TGA")
  {
    const char* testImagesGood[] = {"TGATestImages/good/RGB", "TGATestImages/good/RGBA", "TGATestImages/good/RGB_RLE", "TGATestImages/good/RGBA_RLE"};

    for (int i = 0; i < EZ_ARRAY_SIZE(testImagesGood); i++)
    {
      ezImage image;
      {
        ezStringBuilder fileName;
        fileName.SetFormat("{0}.tga", testImagesGood[i]);

        EZ_TEST_BOOL_MSG(ezFileSystem::ExistsFile(fileName), "Image file does not exist: '%s'", fileName.GetData());
        EZ_TEST_BOOL_MSG(image.LoadFrom(fileName) == EZ_SUCCESS, "Reading image failed: '%s'", fileName.GetData());
      }

      {
        ezStringBuilder fileName;
        fileName.SetFormat(":output/{0}_out.bmp", testImagesGood[i]);

        ezStringBuilder fileNameExpected;
        fileNameExpected.SetFormat("{0}_expected.bmp", testImagesGood[i]);

        EZ_TEST_BOOL_MSG(image.SaveTo(fileName) == EZ_SUCCESS, "Writing image failed: '%s'", fileName.GetData());
        EZ_TEST_BOOL_MSG(ezFileSystem::ExistsFile(fileName), "Output image file is missing: '%s'", fileName.GetData());

        EZ_TEST_FILES(fileName, fileNameExpected, "");
      }

      {
        ezStringBuilder fileName;
        fileName.SetFormat(":output/{0}_out.tga", testImagesGood[i]);

        ezStringBuilder fileNameExpected;
        fileNameExpected.SetFormat("{0}_expected.tga", testImagesGood[i]);

        EZ_TEST_BOOL_MSG(image.SaveTo(fileName) == EZ_SUCCESS, "Writing image failed: '%s'", fileName.GetData());
        EZ_TEST_BOOL_MSG(ezFileSystem::ExistsFile(fileName), "Output image file is missing: '%s'", fileName.GetData());

        EZ_TEST_FILES(fileName, fileNameExpected, "");
      }
    }
  }

#ifdef BUILDSYSTEM_ENABLE_LUNASVG_SUPPORT
  EZ_TEST_BLOCK(ezTestBlock::Enabled, "SVG")
  {
    ezSvgFileFormat svgFormat;
    svgFormat.m_uiResolutionX = 256;
    svgFormat.m_uiResolutionY = 256;

    ezImage image;

    ezFileReader fileReader;
    EZ_TEST_BOOL(fileReader.Open("SVGTestImages/ez.svg") == EZ_SUCCESS);
    EZ_TEST_BOOL(svgFormat.ReadImage(fileReader, image, "svg") == EZ_SUCCESS);

    EZ_TEST_INT(image.GetWidth(), 256);
    EZ_TEST_INT(image.GetHeight(), 256);
    EZ_TEST_BOOL(image.GetImageFormat() == ezImageFormat::R8G8B8A8_UNORM);

    EZ_TEST_BOOL(image.SaveTo(":output/SVGTestImages/ez_out.tga") == EZ_SUCCESS);

    EZ_TEST_FILES(":output/SVGTestImages/ez_out.tga", "SVGTestImages/ez_expected.tga", "");
  }
#endif

  EZ_TEST_BLOCK(ezTestBlock::Enabled, "PNG - 16 Bit")
  {
    // 2x1 pixel images with 16 bits per channel
    // clang-format off
    const ezUInt8 pngGray[] = {
      0x89, 0x50, 0x4E, 0x47, 0x0D, 0x0A, 0x1A, 0x0A, 0x00, 0x00, 0x00, 0x0D, 0x49, 0x48, 0x44, 0x52,
      0x00, 0x00, 0x00, 0x02, 0x00, 0x00, 0x00, 0x01, 0x10, 0x00, 0x00, 0x00, 0x00, 0x81, 0xD9, 0xFC,
      0x15, 0x00, 0x00, 0x00, 0x0D, 0x49, 0x44, 0x41, 0x54, 0x78, 0xDA, 0x63, 0x10, 0x32, 0x59, 0x7D,
      0x16, 0x00, 0x03, 0x0C, 0x01, 0xBF, 0xB1, 0xE7, 0xD4, 0x4D, 0x00, 0x00, 0x00, 0x00, 0x49, 0x45,
      0x4E, 0x44, 0xAE, 0x42, 0x60, 0x82};
    // the color 0x1234 is marked as transparent through a tRNS chunk
    const ezUInt8 pngGrayTransparent[] = {
      0x89, 0x50, 0x4E, 0x47, 0x0D, 0x0A, 0x1A, 0x0A, 0x00, 0x00, 0x00, 0x0D, 0x49, 0x48, 0x44, 0x52,
      0x00, 0x00, 0x00, 0x02, 0x00, 0x00, 0x00, 0x01, 0x10, 0x00, 0x00, 0x00, 0x00, 0x81, 0xD9, 0xFC,
      0x15, 0x00, 0x00, 0x00, 0x02, 0x74, 0x52, 0x4E, 0x53, 0x12, 0x34, 0x2F, 0xD3, 0x49, 0x5E, 0x00,
      0x00, 0x00, 0x0D, 0x49, 0x44, 0x41, 0x54, 0x78, 0x9C, 0x63, 0x10, 0x32, 0x59, 0x7D, 0x16, 0x00,
      0x03, 0x0C, 0x01, 0xBF, 0x6E, 0xB9, 0xC6, 0x5D, 0x00, 0x00, 0x00, 0x00, 0x49, 0x45, 0x4E, 0x44,
      0xAE, 0x42, 0x60, 0x82};
    const ezUInt8 pngGrayAlpha[] = {
      0x89, 0x50, 0x4E, 0x47, 0x0D, 0x0A, 0x1A, 0x0A, 0x00, 0x00, 0x00, 0x0D, 0x49, 0x48, 0x44, 0x52,
      0x00, 0x00, 0x00, 0x02, 0x00, 0x00, 0x00, 0x01, 0x10, 0x04, 0x00, 0x00, 0x00, 0x0E, 0xBB, 0x6B,
      0x42, 0x00, 0x00, 0x00, 0x11, 0x49, 0x44, 0x41, 0x54, 0x78, 0xDA, 0x63, 0x10, 0x32, 0x09, 0xAB,
      0x58, 0x7D, 0xF6, 0x3D, 0x23, 0x00, 0x0D, 0x53, 0x03, 0x7D, 0xCD, 0x88, 0xD6, 0x02, 0x00, 0x00,
      0x00, 0x00, 0x49, 0x45, 0x4E, 0x44, 0xAE, 0x42, 0x60, 0x82};
    const ezUInt8 pngRGB[] = {
      0x89, 0x50, 0x4E, 0x47, 0x0D, 0x0A, 0x1A, 0x0A, 0x00, 0x00, 0x00, 0x0D, 0x49, 0x48, 0x44, 0x52,
      0x00, 0x00, 0x00, 0x02, 0x00, 0x00, 0x00, 0x01, 0x10, 0x02, 0x00, 0x00, 0x00, 0x2B, 0xD0, 0x34,
      0x9E, 0x00, 0x00, 0x00, 0x15, 0x49, 0x44, 0x41, 0x54, 0x78, 0xDA, 0x63, 0x10, 0x32, 0x09, 0xAB,
      0x98, 0xB5, 0x67, 0xF5, 0xD9, 0xF7, 0x8C, 0xCA, 0xAE, 0x00, 0x20, 0xF6, 0x05, 0x3B, 0x14, 0x07,
      0x11, 0x04, 0x00, 0x00, 0x00, 0x00, 0x49, 0x45, 0x4E, 0x44, 0xAE, 0x42, 0x60, 0x82};
    const ezUInt8 pngRGBA[] = {
      0x89, 0x50, 0x4E, 0x47, 0x0D, 0x0A, 0x1A, 0x0A, 0x00, 0x00, 0x00, 0x0D, 0x49, 0x48, 0x44, 0x52,
      0x00, 0x00, 0x00, 0x02, 0x00, 0x00, 0x00, 0x01, 0x10, 0x06, 0x00, 0x00, 0x00, 0xA4, 0xB2, 0xA3,
      0xC9, 0x00, 0x00, 0x00, 0x1A, 0x49, 0x44, 0x41, 0x54, 0x78, 0xDA, 0x63, 0x10, 0x32, 0x09, 0xAB,
      0x98, 0xB5, 0xE7, 0xDE, 0x87, 0xD5, 0x67, 0xDF, 0x33, 0x2A, 0xBB, 0xA6, 0x77, 0x02, 0x00, 0x42,
      0xB5, 0x07, 0xF9, 0xE3, 0xB5, 0x46, 0xD1, 0x00, 0x00, 0x00, 0x00, 0x49, 0x45, 0x4E, 0x44, 0xAE,
      0x42, 0x60, 0x82};
    // clang-format on

    const ezUInt16 expectedGray[] = {0x1234, 0xABCD};
    const ezUInt16 expectedGrayTransparent[] = {0x1234, 0x1234, 0x1234, 0x0000, 0xABCD, 0xABCD, 0xABCD, 0xFFFF};
    const ezUInt16 expectedGrayAlpha[] = {0x1234, 0x1234, 0x1234, 0x5678, 0xABCD, 0xABCD, 0xABCD, 0xEF01};
    const ezUInt16 expectedRGB[] = {0x1234, 0x5678, 0x9ABC, 0xFFFF, 0xABCD, 0xEF01, 0x2345, 0xFFFF};
    const ezUInt16 expectedRGBA[] = {0x1234, 0x5678, 0x9ABC, 0xDEF0, 0xABCD, 0xEF01, 0x2345, 0x6789};

    struct PngTest
    {
      const char* m_szName;
      ezArrayPtr<const ezUInt8> m_File;
      ezImageFormat::Enum m_Format;
      ezArrayPtr<const ezUInt16> m_Expected;
    };

    const PngTest pngTests[] = {
      {"Gray", ezMakeArrayPtr(pngGray), ezImageFormat::R16_UNORM, ezMakeArrayPtr(expectedGray)},
      {"GrayTransparent", ezMakeArrayPtr(pngGrayTransparent), ezImageFormat::R16G16B16A16_UNORM, ezMakeArrayPtr(expectedGrayTransparent)},
      {"GrayAlpha", ezMakeArrayPtr(pngGrayAlpha), ezImageFormat::R16G16B16A16_UNORM, ezMakeArrayPtr(expectedGrayAlpha)},
      {"RGB", ezMakeArrayPtr(pngRGB), ezImageFormat::R16G16B16A16_UNORM, ezMakeArrayPtr(expectedRGB)},
      {"RGBA", ezMakeArrayPtr(pngRGBA), ezImageFormat::R16G16B16A16_UNORM, ezMakeArrayPtr(expectedRGBA)},
    };

    // The default PNG reader depends on the platform. Test the stb reader explicitly, to make sure that both give the same result.
    const ezStbImageFileFormats stbReader;
    const ezImageFileFormat* readers[] = {&stbReader, ezImageFileFormat::GetReaderFormat("png")};

    for (const ezImageFileFormat* pReader : readers)
    {
      for (const PngTest& test : pngTests)
      {
        ezImageHeader header;
        ezRawMemoryStreamReader headerStream(test.m_File.GetPtr(), test.m_File.GetCount());
        EZ_TEST_BOOL_MSG(pReader->ReadImageHeader(headerStream, header, "png").Succeeded(), "Reading header failed: '%s'", test.m_szName);
        EZ_TEST_BOOL_MSG(header.GetImageFormat() == test.m_Format, "Wrong header format: '%s'", test.m_szName);

        ezImage image;
        ezRawMemoryStreamReader imageStream(test.m_File.GetPtr(), test.m_File.GetCount());
        if (!EZ_TEST_BOOL_MSG(pReader->ReadImage(imageStream, image, "png").Succeeded(), "Reading image failed: '%s'", test.m_szName))
          continue;

        EZ_TEST_INT(image.GetWidth(), 2);
        EZ_TEST_INT(image.GetHeight(), 1);

        if (!EZ_TEST_BOOL_MSG(image.GetImageFormat() == test.m_Format, "Wrong image format: '%s'", test.m_szName))
          continue;

        const ezUInt16* pPixels = image.GetPixelPointer<ezUInt16>();
        for (ezUInt32 i = 0; i < test.m_Expected.GetCount(); ++i)
        {
          EZ_TEST_INT_MSG(pPixels[i], test.m_Expected[i], "Wrong value at index %u: '%s'", i, test.m_szName);
        }
      }
    }
  }

  EZ_TEST_BLOCK(ezTestBlock::Enabled, "Write Image Formats")
  {
    struct ImgTest
    {
      const char* szImage;
      const char* szFormat;
      ezUInt32 uiMSE;
    };

    ImgTest imgTests[] = {
      {"RGB", "tga", 0},
      {"RGBA", "tga", 0},
      {"RGB", "png", 0},
      {"RGBA", "png", 0},
      {"RGB", "jpg", 4650},
      {"RGBA", "jpeg", 16670},
#if EZ_ENABLED(EZ_PLATFORM_WINDOWS_DESKTOP)
      {"RGB", "tif", 0},
      {"RGBA", "tif", 0},
#endif
    };

    const char* szTestImagePath = "TGATestImages/good";

    for (int idx = 0; idx < EZ_ARRAY_SIZE(imgTests); ++idx)
    {
      ezImage image;
      {
        ezStringBuilder fileName;
        fileName.SetFormat("{}/{}.tga", szTestImagePath, imgTests[idx].szImage);

        EZ_TEST_BOOL_MSG(ezFileSystem::ExistsFile(fileName), "Image file does not exist: '%s'", fileName.GetData());
        EZ_TEST_BOOL_MSG(image.LoadFrom(fileName) == EZ_SUCCESS, "Reading image failed: '%s'", fileName.GetData());
      }

      {
        ezStringBuilder fileName;
        fileName.SetFormat(":output/WriteImageTest/{}.{}", imgTests[idx].szImage, imgTests[idx].szFormat);

        ezFileSystem::DeleteFile(fileName);

        EZ_TEST_BOOL_MSG(image.SaveTo(fileName) == EZ_SUCCESS, "Writing image failed: '%s'", fileName.GetData());
        EZ_TEST_BOOL_MSG(ezFileSystem::ExistsFile(fileName), "Output image file is missing: '%s'", fileName.GetData());

        ezImage image2;
        EZ_TEST_BOOL_MSG(image2.LoadFrom(fileName).Succeeded(), "Reading written image failed: '%s'", fileName.GetData());

        image.Convert(ezImageFormat::R8G8B8A8_UNORM_SRGB).IgnoreResult();
        image2.Convert(ezImageFormat::R8G8B8A8_UNORM_SRGB).IgnoreResult();

        ezImage diff;
        ezImageUtils::ComputeImageDifferenceABS(image, image2, diff);

        const ezUInt32 uiMSE = ezImageUtils::ComputeMeanSquareError(diff, 32);

        EZ_TEST_BOOL_MSG(uiMSE <= imgTests[idx].uiMSE, "MSE %u is larger than %u for image '%s'", uiMSE, imgTests[idx].uiMSE, fileName.GetData());
      }
    }
  }

  ezFileSystem::RemoveDataDirectoryGroup("ImageTest");
}
