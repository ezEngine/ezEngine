#include <Texture/TexturePCH.h>

#include <Foundation/Profiling/Profiling.h>
#include <Texture/Image/ImageUtils.h>
#include <Texture/TexConv/TexConvProcessor.h>

// clang-format off
EZ_BEGIN_STATIC_REFLECTED_ENUM(ezTexConvCompressionMode, 1)
  EZ_ENUM_CONSTANTS(ezTexConvCompressionMode::None, ezTexConvCompressionMode::Medium, ezTexConvCompressionMode::High)
EZ_END_STATIC_REFLECTED_ENUM;

EZ_BEGIN_STATIC_REFLECTED_ENUM(ezTexConvMipmapMode, 1)
  EZ_ENUM_CONSTANTS(ezTexConvMipmapMode::None, ezTexConvMipmapMode::Linear, ezTexConvMipmapMode::Kaiser)
EZ_END_STATIC_REFLECTED_ENUM;

EZ_BEGIN_STATIC_REFLECTED_ENUM(ezTexConvUsage, 1)
  EZ_ENUM_CONSTANT(ezTexConvUsage::Auto), EZ_ENUM_CONSTANT(ezTexConvUsage::Color), EZ_ENUM_CONSTANT(ezTexConvUsage::Linear),
  EZ_ENUM_CONSTANT(ezTexConvUsage::Hdr), EZ_ENUM_CONSTANT(ezTexConvUsage::NormalMap), EZ_ENUM_CONSTANT(ezTexConvUsage::NormalMap_Inverted),
  EZ_ENUM_CONSTANT(ezTexConvUsage::BumpMap), EZ_ENUM_CONSTANT(ezTexConvUsage::ConeMap), EZ_ENUM_CONSTANT(ezTexConvUsage::ConeMapFast),
EZ_END_STATIC_REFLECTED_ENUM;
// clang-format on

ezTexConvProcessor::ezTexConvProcessor() = default;

ezResult ezTexConvProcessor::Process()
{
  EZ_PROFILE_SCOPE("ezTexConvProcessor::Process");

  if (m_Descriptor.m_OutputType == ezTexConvOutputType::Atlas)
  {
    ezMemoryStreamWriter stream(&m_TextureAtlas);
    EZ_SUCCEED_OR_RETURN(GenerateTextureAtlas(stream));
  }
  else
  {
    EZ_SUCCEED_OR_RETURN(LoadInputImages());

    const ezUInt32 uiRefInput = GetReferenceInputIndex();

    // has to be checked first, the input images are converted below
    const ezImageFormat::Enum refInputFormat = m_Descriptor.m_InputImages[uiRefInput].GetImageFormat();
    const bool bOutputHighPrecision = m_Descriptor.m_bPreserveHighPrecision && ezImageFormat::GetBitsPerChannel(refInputFormat, ezImageFormatChannel::R) > 8;

    EZ_SUCCEED_OR_RETURN(AdjustUsage(m_Descriptor.m_InputFiles[uiRefInput], m_Descriptor.m_InputImages[uiRefInput], m_Descriptor.m_Usage));

    ezLog::Info("-usage is '{}'", ezArgEnum(m_Descriptor.m_Usage));

    EZ_SUCCEED_OR_RETURN(ForceSRGBFormats());

    ezUInt32 uiNumChannelsUsed = 0;
    EZ_SUCCEED_OR_RETURN(DetectNumChannels(m_Descriptor.m_ChannelMappings, uiNumChannelsUsed));

    const bool bConeMap = m_Descriptor.m_Usage == ezTexConvUsage::ConeMap || m_Descriptor.m_Usage == ezTexConvUsage::ConeMapFast;

    if (bConeMap)
    {
      if (m_Descriptor.m_OutputType != ezTexConvOutputType::Texture2D && m_Descriptor.m_OutputType != ezTexConvOutputType::None)
      {
        ezLog::Error("Cone maps are only supported for 2D textures.");
        return EZ_FAILURE;
      }

      // height and cone ratio
      uiNumChannelsUsed = 2;
    }

    ezEnum<ezImageFormat> OutputImageFormat;

    if (bOutputHighPrecision)
    {
      OutputImageFormat = ezImageFormat::GetNumChannels(refInputFormat) == 1 ? ezImageFormat::R32_FLOAT : ezImageFormat::R32G32B32A32_FLOAT;
    }
    else
    {
      EZ_SUCCEED_OR_RETURN(ChooseOutputFormat(OutputImageFormat, m_Descriptor.m_Usage, uiNumChannelsUsed));
    }

    ezLog::Info("Output image format is '{}'", ezImageFormat::GetName(OutputImageFormat));

    ezUInt32 uiTargetResolutionX = 0;
    ezUInt32 uiTargetResolutionY = 0;

    EZ_SUCCEED_OR_RETURN(DetermineTargetResolution(m_Descriptor.m_InputImages[uiRefInput],OutputImageFormat, uiTargetResolutionX, uiTargetResolutionY));

    ezLog::Info("Target resolution is '{} x {}'", uiTargetResolutionX, uiTargetResolutionY);

    EZ_SUCCEED_OR_RETURN(ConvertAndScaleInputImages(uiTargetResolutionX, uiTargetResolutionY, m_Descriptor.m_Usage));

    EZ_SUCCEED_OR_RETURN(ClampInputValues(m_Descriptor.m_InputImages, m_Descriptor.m_fMaxValue));

    if (m_Descriptor.m_Usage == ezTexConvUsage::BumpMap)
    {
      EZ_SUCCEED_OR_RETURN(ConvertToNormalMap(m_Descriptor.m_InputImages));
      m_Descriptor.m_Usage = ezTexConvUsage::NormalMap;
    }

    ezImage assembledImg;
    if (m_Descriptor.m_OutputType == ezTexConvOutputType::Texture2D || m_Descriptor.m_OutputType == ezTexConvOutputType::None)
    {
      EZ_SUCCEED_OR_RETURN(Assemble2DTexture(m_Descriptor.m_InputImages[0].GetHeader(), assembledImg));

      if (bConeMap)
      {
        EZ_SUCCEED_OR_RETURN(GenerateConeMap(assembledImg));
      }

      EZ_SUCCEED_OR_RETURN(InvertNormalMap(assembledImg));

      EZ_SUCCEED_OR_RETURN(DilateColor2D(assembledImg));
    }
    else if (m_Descriptor.m_OutputType == ezTexConvOutputType::Cubemap)
    {
      EZ_SUCCEED_OR_RETURN(AssembleCubemap(assembledImg));
    }
    else if (m_Descriptor.m_OutputType == ezTexConvOutputType::Volume)
    {
      EZ_SUCCEED_OR_RETURN(Assemble3DTexture(assembledImg));
    }
    else if (m_Descriptor.m_OutputType == ezTexConvOutputType::Texture2DArray)
    {
      EZ_SUCCEED_OR_RETURN(Assemble2DArrayTexture(assembledImg));
      EZ_SUCCEED_OR_RETURN(InvertNormalMap(assembledImg));
    }

    EZ_SUCCEED_OR_RETURN(AdjustHdrExposure(assembledImg));

    EZ_SUCCEED_OR_RETURN(GenerateMipmaps(assembledImg, 0, uiNumChannelsUsed == 1 ? MipmapChannelMode::SingleChannel : MipmapChannelMode::AllChannels));

    EZ_SUCCEED_OR_RETURN(PremultiplyAlpha(assembledImg));

    EZ_SUCCEED_OR_RETURN(GenerateOutput(std::move(assembledImg), m_OutputImage, OutputImageFormat));

    EZ_SUCCEED_OR_RETURN(GenerateThumbnailOutput(m_OutputImage, m_ThumbnailOutputImage, m_Descriptor.m_uiThumbnailOutputResolution));

    EZ_SUCCEED_OR_RETURN(GenerateLowResOutput(m_OutputImage, m_LowResOutputImage, m_Descriptor.m_uiLowResMipmaps));
  }

  return EZ_SUCCESS;
}

ezResult ezTexConvProcessor::DetectNumChannels(ezArrayPtr<const ezTexConvSliceChannelMapping> channelMapping, ezUInt32& uiNumChannels)
{
  EZ_PROFILE_SCOPE("DetectNumChannels");

  uiNumChannels = 0;

  for (const auto& mapping : channelMapping)
  {
    for (ezUInt32 i = 0; i < 4; ++i)
    {
      if (mapping.m_Channel[i].m_iInputImageIndex != -1 || mapping.m_Channel[i].m_ChannelValue == ezTexConvChannelValue::Black)
      {
        uiNumChannels = ezMath::Max(uiNumChannels, i + 1);
      }
    }
  }

  if (uiNumChannels == 0)
  {
    ezLog::Error("No proper channel mapping provided.");
    return EZ_FAILURE;
  }

  // special case handling to detect when the alpha channel will end up white anyway and thus uiNumChannels could be 3 instead of 4
  // which enables us to use more optimized output formats
  if (uiNumChannels == 4)
  {
    uiNumChannels = 3;

    for (const auto& mapping : channelMapping)
    {
      if (mapping.m_Channel[3].m_ChannelValue == ezTexConvChannelValue::Black)
      {
        // sampling a texture without an alpha channel always returns 1, so to use all 0, we do need the channel
        uiNumChannels = 4;
        return EZ_SUCCESS;
      }

      if (mapping.m_Channel[3].m_iInputImageIndex == -1)
      {
        // no fourth channel is needed for this
        continue;
      }

      ezImage& img = m_Descriptor.m_InputImages[mapping.m_Channel[3].m_iInputImageIndex];

      const ezUInt32 uiNumRequiredChannels = (ezUInt32)mapping.m_Channel[3].m_ChannelValue + 1;
      const ezUInt32 uiNumActualChannels = ezImageFormat::GetNumChannels(img.GetImageFormat());

      if (uiNumActualChannels < uiNumRequiredChannels)
      {
        // channel not available -> not needed
        continue;
      }

      if (img.Convert(ezImageFormat::R32G32B32A32_FLOAT).Failed())
      {
        // can't convert -> will fail later anyway
        continue;
      }

      const float* pColors = img.GetPixelPointer<float>();
      pColors += (uiNumRequiredChannels - 1); // offset by 0 to 3 to read red, green, blue or alpha

      EZ_ASSERT_DEV(img.GetRowPitch() == img.GetWidth() * sizeof(float) * 4, "Unexpected row pitch");

      for (ezUInt32 i = 0; i < img.GetWidth() * img.GetHeight(); ++i)
      {
        if (!ezMath::IsEqual(*pColors, 1.0f, 1.0f / 255.0f))
        {
          // value is not 1.0f -> the channel is needed
          uiNumChannels = 4;
          return EZ_SUCCESS;
        }

        pColors += 4;
      }
    }
  }

  return EZ_SUCCESS;
}

ezResult ezTexConvProcessor::GenerateOutput(ezImage&& src, ezImage& dst, ezEnum<ezImageFormat> format)
{
  EZ_PROFILE_SCOPE("GenerateOutput");

  dst.ResetAndMove(std::move(src));

  if (dst.Convert(format).Failed())
  {
    ezLog::Error("Failed to convert result image to output format '{}'", ezImageFormat::GetName(format));
    return EZ_FAILURE;
  }

  return EZ_SUCCESS;
}

ezResult ezTexConvProcessor::GenerateThumbnailOutput(const ezImage& srcImg, ezImage& dstImg, ezUInt32 uiTargetRes)
{
  if (uiTargetRes == 0)
    return EZ_SUCCESS;

  EZ_PROFILE_SCOPE("GenerateThumbnailOutput");

  ezUInt32 uiBestMip = 0;

  for (ezUInt32 m = 0; m < srcImg.GetNumMipLevels(); ++m)
  {
    if (srcImg.GetWidth(m) <= uiTargetRes && srcImg.GetHeight(m) <= uiTargetRes)
    {
      uiBestMip = m;
      break;
    }

    uiBestMip = m;
  }

  ezImage scratch1, scratch2;
  ezImage* pCurrentScratch = &scratch1;
  ezImage* pOtherScratch = &scratch2;

  pCurrentScratch->ResetAndCopy(srcImg.GetSubImageView(uiBestMip, 0));

  if (pCurrentScratch->GetWidth() > uiTargetRes || pCurrentScratch->GetHeight() > uiTargetRes)
  {
    if (pCurrentScratch->GetWidth() > pCurrentScratch->GetHeight())
    {
      const float fAspectRatio = (float)pCurrentScratch->GetWidth() / (float)uiTargetRes;
      ezUInt32 uiTargetHeight = (ezUInt32)(pCurrentScratch->GetHeight() / fAspectRatio);

      uiTargetHeight = ezMath::Max(uiTargetHeight, 4U);

      if (ezImageUtils::Scale(*pCurrentScratch, *pOtherScratch, uiTargetRes, uiTargetHeight).Failed())
      {
        ezLog::Error("Failed to resize thumbnail image from {}x{} to {}x{}", pCurrentScratch->GetWidth(), pCurrentScratch->GetHeight(), uiTargetRes,
          uiTargetHeight);
        return EZ_FAILURE;
      }
    }
    else
    {
      const float fAspectRatio = (float)pCurrentScratch->GetHeight() / (float)uiTargetRes;
      ezUInt32 uiTargetWidth = (ezUInt32)(pCurrentScratch->GetWidth() / fAspectRatio);

      uiTargetWidth = ezMath::Max(uiTargetWidth, 4U);

      if (ezImageUtils::Scale(*pCurrentScratch, *pOtherScratch, uiTargetWidth, uiTargetRes).Failed())
      {
        ezLog::Error("Failed to resize thumbnail image from {}x{} to {}x{}", pCurrentScratch->GetWidth(), pCurrentScratch->GetHeight(), uiTargetWidth,
          uiTargetRes);
        return EZ_FAILURE;
      }
    }

    ezMath::Swap(pCurrentScratch, pOtherScratch);
  }

  dstImg.ResetAndMove(std::move(*pCurrentScratch));

  // we want to write out the thumbnail unchanged, so make sure it has a non-sRGB format
  dstImg.ReinterpretAs(ezImageFormat::AsLinear(dstImg.GetImageFormat()));

  if (dstImg.Convert(ezImageFormat::R8G8B8A8_UNORM).Failed())
  {
    ezLog::Error("Failed to convert thumbnail image to RGBA8.");
    return EZ_FAILURE;
  }

  // generate alpha checkerboard pattern
  {
    const float fTileSize = 16.0f;

    ezColorLinearUB* pPixels = dstImg.GetPixelPointer<ezColorLinearUB>();
    const ezUInt64 rowPitch = dstImg.GetRowPitch();

    ezInt32 checkCounter = 0;
    ezColor tiles[2]{ezColor::LightGray, ezColor::DarkGray};


    for (ezUInt32 y = 0; y < dstImg.GetHeight(); ++y)
    {
      checkCounter = (ezInt32)ezMath::Floor(y / fTileSize);

      for (ezUInt32 x = 0; x < dstImg.GetWidth(); ++x)
      {
        ezColorLinearUB& col = pPixels[x];

        if (col.a < 255)
        {
          const ezColor colF = col;
          const ezInt32 tileIdx = (checkCounter + (ezInt32)ezMath::Floor(x / fTileSize)) % 2;

          col = ezMath::Lerp(tiles[tileIdx], colF, ezMath::Sqrt(colF.a)).WithAlpha(colF.a);
        }
      }

      pPixels = ezMemoryUtils::AddByteOffset(pPixels, static_cast<ptrdiff_t>(rowPitch));
    }
  }

  return EZ_SUCCESS;
}

ezResult ezTexConvProcessor::GenerateLowResOutput(const ezImage& srcImg, ezImage& dstImg, ezUInt32 uiLowResMip)
{
  if (uiLowResMip == 0)
    return EZ_SUCCESS;

  EZ_PROFILE_SCOPE("GenerateLowResOutput");

  // don't early out here in this case, otherwise external processes may consider the output to be incomplete
  // if (srcImg.GetNumMipLevels() <= uiLowResMip)
  //{
  //  // probably just a low-resolution input image, do not generate output, but also do not fail
  //  ezLog::Warning("LowRes image not generated, original resolution is already below threshold.");
  //  return EZ_SUCCESS;
  //}

  if (ezImageUtils::ExtractLowerMipChain(srcImg, dstImg, uiLowResMip).Failed())
  {
    ezLog::Error("Failed to extract low-res mipmap chain from output image.");
    return EZ_FAILURE;
  }

  return EZ_SUCCESS;
}



EZ_STATICLINK_FILE(Texture, Texture_TexConv_Implementation_Processor);
