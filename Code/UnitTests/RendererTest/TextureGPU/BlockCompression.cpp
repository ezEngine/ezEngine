#include <RendererTest/RendererTestPCH.h>

#ifdef BUILDSYSTEM_HAS_TEXTUREGPU

#  include <Foundation/Configuration/Startup.h>
#  include <Foundation/Math/Random.h>
#  include <RendererTest/TextureGPU/BlockCompression.h>
#  include <Texture/Image/ImageConversion.h>
#  include <TextureGPU/ImageConversionGPU.h>

namespace
{
  struct CompressionTest
  {
    const char* m_szName;
    ezImageFormat::Enum m_SourceFormat;
    ezImageFormat::Enum m_TargetFormat;
    bool m_bOpaque;
    double m_fMaxError; ///< The mean square error, for 8 bit formats relative to a value range of 255.
  };

  // BC1 is only tested without alpha, because the color of transparent pixels gets lost
  const CompressionTest s_Tests[] = {
    {"BC1", ezImageFormat::R8G8B8A8_UNORM, ezImageFormat::BC1_UNORM, true, 510},
    {"BC1 sRGB", ezImageFormat::R8G8B8A8_UNORM_SRGB, ezImageFormat::BC1_UNORM_SRGB, true, 510},
    {"BC2", ezImageFormat::R8G8B8A8_UNORM, ezImageFormat::BC2_UNORM, false, 515},
    {"BC3", ezImageFormat::R8G8B8A8_UNORM, ezImageFormat::BC3_UNORM, false, 510},
    {"BC4 UNORM", ezImageFormat::R8_UNORM, ezImageFormat::BC4_UNORM, false, 7},
    {"BC4 SNORM", ezImageFormat::R8_SNORM, ezImageFormat::BC4_SNORM, false, 7},
    {"BC5 UNORM", ezImageFormat::R8G8_UNORM, ezImageFormat::BC5_UNORM, false, 7},
    {"BC5 SNORM", ezImageFormat::R8G8_SNORM, ezImageFormat::BC5_SNORM, false, 7},
    {"BC6H UF16", ezImageFormat::R32G32B32A32_FLOAT, ezImageFormat::BC6H_UF16, true, 0.65},
    {"BC6H SF16", ezImageFormat::R32G32B32A32_FLOAT, ezImageFormat::BC6H_SF16, true, 1.05},
    {"BC7 Opaque", ezImageFormat::R8G8B8A8_UNORM, ezImageFormat::BC7_UNORM, true, 96},
    {"BC7 Alpha", ezImageFormat::R8G8B8A8_UNORM, ezImageFormat::BC7_UNORM, false, 270},
    {"BC7 sRGB", ezImageFormat::R8G8B8A8_UNORM_SRGB, ezImageFormat::BC7_UNORM_SRGB, false, 270},
  };

  constexpr ezInt32 s_iTextureArraySubTest = EZ_ARRAY_SIZE(s_Tests);

  double ComputeMSE(const ezImageView& a, const ezImageView& b)
  {
    const ezImageFormat::Enum format = a.GetImageFormat();
    const bool bFloat = format == ezImageFormat::R32G32B32A32_FLOAT;
    const bool bSigned = ezImageFormat::GetDataType(format) == ezImageFormatDataType::SNORM;
    const ezUInt32 uiNumChannels = ezImageFormat::GetNumChannels(format);

    double fSum = 0;
    ezUInt64 uiCount = 0;

    for (ezUInt32 y = 0; y < a.GetHeight(); ++y)
    {
      const void* pRowA = a.GetPixelPointer<void>(0, 0, 0, 0, y);
      const void* pRowB = b.GetPixelPointer<void>(0, 0, 0, 0, y);

      for (ezUInt32 i = 0; i < a.GetWidth() * uiNumChannels; ++i)
      {
        double fDiff = 0;
        if (bFloat)
          fDiff = double(static_cast<const float*>(pRowA)[i]) - double(static_cast<const float*>(pRowB)[i]);
        else if (bSigned)
          fDiff = double(static_cast<const ezInt8*>(pRowA)[i]) - double(static_cast<const ezInt8*>(pRowB)[i]);
        else
          fDiff = double(static_cast<const ezUInt8*>(pRowA)[i]) - double(static_cast<const ezUInt8*>(pRowB)[i]);

        fSum += fDiff * fDiff;
        ++uiCount;
      }
    }

    return fSum / double(uiCount);
  }

  ezResult CompressAndComputeMSE(const ezImage& source, ezImageFormat::Enum targetFormat, double& out_fError)
  {
    ezImage compressed;
    EZ_SUCCEED_OR_RETURN(ezImageConversion::Convert(source, compressed, targetFormat));

    ezImage decompressed;
    EZ_SUCCEED_OR_RETURN(ezImageConversion::Convert(compressed, decompressed, source.GetImageFormat()));

    out_fError = ComputeMSE(source, decompressed);
    return EZ_SUCCESS;
  }
} // namespace

void ezRendererTestBlockCompression::SetupSubTests()
{
  for (ezUInt32 i = 0; i < EZ_ARRAY_SIZE(s_Tests); ++i)
  {
    AddSubTest(s_Tests[i].m_szName, i);
  }

  AddSubTest("Texture Arrays", s_iTextureArraySubTest);
}

ezResult ezRendererTestBlockCompression::InitializeTest()
{
  ezStartup::StartupCoreSystems();
  return SetupRenderer();
}

ezResult ezRendererTestBlockCompression::DeInitializeTest()
{
  ezImageConversionGPU::Disable();

  ShutdownRenderer();
  ezStartup::ShutdownCoreSystems();
  ezMemoryTracker::DumpMemoryLeaks();
  return EZ_SUCCESS;
}

void ezRendererTestBlockCompression::CreateSourceImage(ezImageFormat::Enum format, bool bOpaque, ezImage& out_image) const
{
  // The size isn't a multiple of the block size, to test the padding
  ezImageHeader header;
  header.SetWidth(254);
  header.SetHeight(130);
  header.SetImageFormat(format);
  out_image.ResetAndAlloc(header);

  const ezUInt32 uiNumChannels = ezImageFormat::GetNumChannels(format);
  const ezImageFormatDataType::Enum dataType = ezImageFormat::GetDataType(format);

  ezRandom rng;
  rng.Initialize(42);

  for (ezUInt32 y = 0; y < header.GetHeight(); ++y)
  {
    for (ezUInt32 x = 0; x < header.GetWidth(); ++x)
    {
      const float fx = float(x) / header.GetWidth();
      const float fy = float(y) / header.GetHeight();

      ezVec4 value;

      switch ((x / 64) + (y / 65) * 4)
      {
        case 0: // smooth gradient
          value.Set(fx * 3.0f, fy * 1.7f, 1.0f - fx, fy * 2.0f);
          break;

        case 1: // waves with different frequencies
          value.Set(ezMath::Sin(ezAngle::MakeFromRadian(fx * 60.0f)) * 0.5f + 0.5f, ezMath::Cos(ezAngle::MakeFromRadian(fy * 45.0f)) * 0.5f + 0.5f, fx, ezMath::Sin(ezAngle::MakeFromRadian((fx + fy) * 50.0f)) * 0.5f + 0.5f);
          break;

        case 2: // random colors
          value.Set(rng.FloatZeroToOneInclusive(), rng.FloatZeroToOneInclusive(), rng.FloatZeroToOneInclusive(), rng.FloatZeroToOneInclusive());
          break;

        case 3: // edges between different colors
          value = ((x * 3 + y * 5) % 23) < 11 ? ezVec4(0.9f, 0.2f, 0.1f, 1.0f) : ezVec4(0.1f, 0.3f, 0.8f, 0.0f);
          break;

        case 4: // blocks with a single color
          value.Set(float((x / 4) % 16) / 15.0f, float((y / 4) % 16) / 15.0f, float((x / 4 + y / 4) % 16) / 15.0f, float((x / 4) % 5) / 4.0f);
          break;

        case 5: // gradient with a small amount of noise
          value.Set(fy, fy * 0.8f, fy * 0.6f, 1.0f - fy);
          value += ezVec4(static_cast<float>(rng.DoubleMinMax(-0.03, 0.03)));
          break;

        case 6: // edges between three colors
          value.Set((x % 7) < 3 ? 1.0f : 0.0f, (y % 9) < 4 ? 1.0f : 0.0f, 0.5f, (x % 5) < 2 ? 1.0f : 0.5f);
          break;

        default: // black, white and nearly the same color
          value = y < 86 ? ezVec4::MakeZero() : (y < 108 ? ezVec4(1.0f) : ezVec4(0.5f, 0.501f, 0.504f, 0.5f));
          break;
      }

      value = value.CompMax(ezVec4::MakeZero()).CompMin(ezVec4(1.0f));

      if (bOpaque)
        value.w = 1.0f;

      const float* pValue = &value.x;

      for (ezUInt32 c = 0; c < uiNumChannels; ++c)
      {
        if (dataType == ezImageFormatDataType::FLOAT)
        {
          // BC6H doesn't store alpha. The caller adds negative values, if the target format supports them.
          out_image.GetPixelPointer<float>(0, 0, 0, x, y)[c] = c == 3 ? 1.0f : pValue[c] * pValue[c] * 10.0f;
        }
        else if (dataType == ezImageFormatDataType::SNORM)
        {
          out_image.GetPixelPointer<ezInt8>(0, 0, 0, x, y)[c] = static_cast<ezInt8>(ezMath::RoundToInt(pValue[c] * 254.0f) - 127);
        }
        else
        {
          out_image.GetPixelPointer<ezUInt8>(0, 0, 0, x, y)[c] = static_cast<ezUInt8>(ezMath::RoundToInt(pValue[c] * 255.0f));
        }
      }
    }
  }
}

void ezRendererTestBlockCompression::TestTextureArrays()
{
  ezImageConversionGPU::Enable();

  for (const CompressionTest& test : s_Tests)
  {
    // The size isn't a power of two, to test the padding of the mipmaps.
    // The smallest mipmap only has a single pixel, so for most formats the second slice isn't aligned.
    ezImageHeader header;
    header.SetWidth(62);
    header.SetHeight(46);
    header.SetNumMipLevels(6);
    header.SetNumArrayIndices(2);
    header.SetImageFormat(test.m_SourceFormat);

    ezImage source;
    source.ResetAndAlloc(header);

    ezImage content;
    CreateSourceImage(test.m_SourceFormat, test.m_bOpaque, content);

    for (ezUInt32 uiSlice = 0; uiSlice < header.GetNumArrayIndices(); ++uiSlice)
    {
      for (ezUInt32 uiMip = 0; uiMip < header.GetNumMipLevels(); ++uiMip)
      {
        for (ezUInt32 y = 0; y < header.GetHeight(uiMip); ++y)
        {
          // Use the part with the waves
          ezMemoryUtils::RawByteCopy(source.GetPixelPointer<void>(uiMip, 0, uiSlice, 0, y), content.GetPixelPointer<void>(0, 0, 0, 64, y), static_cast<size_t>(source.GetRowPitch(uiMip)));
        }
      }
    }

    ezImage compressed;
    if (!EZ_TEST_RESULT_MSG(ezImageConversion::Convert(source, compressed, test.m_TargetFormat), "%s", test.m_szName))
      continue;

    for (ezUInt32 uiMip = 0; uiMip < header.GetNumMipLevels(); ++uiMip)
    {
      const ezConstByteBlobPtr slice0 = compressed.GetSubImageView(uiMip, 0, 0).GetByteBlobPtr();
      const ezConstByteBlobPtr slice1 = compressed.GetSubImageView(uiMip, 0, 1).GetByteBlobPtr();

      EZ_TEST_BOOL_MSG(slice0.GetCount() == slice1.GetCount() && ezMemoryUtils::RawByteCompare(slice0.GetPtr(), slice1.GetPtr(), static_cast<size_t>(slice0.GetCount())) == 0, "%s: The slices differ in mipmap %u", test.m_szName, uiMip);
    }
  }
}

ezTestAppRun ezRendererTestBlockCompression::RunSubTest(ezInt32 iIdentifier, ezUInt32 uiInvocationCount)
{
  if (iIdentifier == s_iTextureArraySubTest)
  {
    TestTextureArrays();
    return ezTestAppRun::Quit;
  }

  const CompressionTest& test = s_Tests[iIdentifier];

  ezImage source;
  CreateSourceImage(test.m_SourceFormat, test.m_bOpaque, source);

  if (test.m_TargetFormat == ezImageFormat::BC6H_SF16)
  {
    for (float& fValue : source.GetBlobPtr<float>())
    {
      // This keeps the alpha channel
      if (fValue != 1.0f)
        fValue -= 5.0f;
    }
  }

  ezImageConversionGPU::Disable();

  double fErrorCPU = ezMath::Infinity<double>();
  const bool bHasCpuImplementation = ezImageConversion::IsConvertible(test.m_SourceFormat, test.m_TargetFormat);
  if (bHasCpuImplementation)
  {
    EZ_TEST_RESULT(CompressAndComputeMSE(source, test.m_TargetFormat, fErrorCPU));
  }

  ezImageConversionGPU::Enable();

  double fErrorGPU = ezMath::Infinity<double>();
  EZ_TEST_RESULT(CompressAndComputeMSE(source, test.m_TargetFormat, fErrorGPU));

  ezLog::Info("[test]{}: Mean square error with the GPU: {}, without: {}", test.m_szName, ezArgF(fErrorGPU, 4), ezArgF(fErrorCPU, 4));

  EZ_TEST_BOOL_MSG(fErrorGPU <= test.m_fMaxError, "The mean square error is %.4f, but should be at most %.4f", fErrorGPU, test.m_fMaxError);

  // On Windows the other implementations may use the GPU as well
#  if EZ_ENABLED(EZ_PLATFORM_LINUX)
  if (bHasCpuImplementation)
  {
    EZ_TEST_BOOL_MSG(fErrorGPU <= fErrorCPU, "The mean square error is %.4f with the GPU and %.4f with the CPU", fErrorGPU, fErrorCPU);
  }
#  endif

  return ezTestAppRun::Quit;
}

static ezRendererTestBlockCompression g_BlockCompressionTest;

#endif
