#include <Texture/TexturePCH.h>

#include <Foundation/IO/MemoryStream.h>
#include <Foundation/IO/StreamUtils.h>
#include <Foundation/Profiling/Profiling.h>
#include <Texture/Image/Formats/StbImageFileFormats.h>
#include <Texture/Image/Image.h>
#include <Texture/Image/ImageConversion.h>
#include <Texture/Image/ImageUtils.h>
#include <stb/stb_image.h>
#include <stb/stb_image_write.h>

EZ_STATICLINK_FORCE static ezImageFileFormatRegistrator<ezStbImageFileFormats> g_StbImageFormats;

// stb_image callbacks would be better than loading the entire file into memory.
// However, it turned out that it does not map well to ezStreamReader

// namespace
//{
//  // fill 'data' with 'size' bytes.  return number of bytes actually read
//  int read(void *user, char *data, int size)
//  {
//    ezStreamReader* pStream = static_cast<ezStreamReader*>(user);
//    return static_cast<int>(pStream->ReadBytes(data, size));
//  }
//  // skip the next 'n' bytes, or 'unget' the last -n bytes if negative
//  void skip(void *user, int n)
//  {
//    ezStreamReader* pStream = static_cast<ezStreamReader*>(user);
//    if(n > 0)
//      pStream->SkipBytes(n);
//    else
//      // ?? We cannot reverse skip.
//
//  }
//  // returns nonzero if we are at end of file/data
//  int eof(void *user)
//  {
//    ezStreamReader* pStream = static_cast<ezStreamReader*>(user);
//    // ?
//  }
//}

namespace
{

  void write_func(void* pContext, void* pData, int iSize)
  {
    ezStreamWriter* writer = static_cast<ezStreamWriter*>(pContext);
    writer->WriteBytes(pData, iSize).IgnoreResult();
  }

  void* ReadImageData(ezStreamReader& inout_stream, ezDynamicArray<ezUInt8>& ref_fileBuffer, ezImageHeader& ref_imageHeader, bool& ref_bIsHDR)
  {
    ezStreamUtils::ReadAllAndAppend(inout_stream, ref_fileBuffer);

    int width, height, numComp;

    const bool bIs16Bit = !!stbi_is_16_bit_from_memory(ref_fileBuffer.GetData(), ref_fileBuffer.GetCount());
    ref_bIsHDR = !!stbi_is_hdr_from_memory(ref_fileBuffer.GetData(), ref_fileBuffer.GetCount());

    void* sourceImageData = nullptr;
    if (ref_bIsHDR)
    {
      sourceImageData = stbi_loadf_from_memory(ref_fileBuffer.GetData(), ref_fileBuffer.GetCount(), &width, &height, &numComp, 0);
    }
    else if (bIs16Bit)
    {
      // Use the same formats as ezWicFileFormat, so that images are processed identically on all platforms:
      // Grayscale stays single channel, everything else is expanded to RGBA.
      //
      // Always request RGBA and reduce grayscale afterwards. The channel count from stbi_info can't be used to decide this up front,
      // because it ignores transparency that is stored in a tRNS chunk. The count returned by the load function includes it.
      stbi_us* pPixels = stbi_load_16_from_memory(ref_fileBuffer.GetData(), ref_fileBuffer.GetCount(), &width, &height, &numComp, 4);
      sourceImageData = pPixels;

      if (pPixels != nullptr)
      {
        if (numComp == 1)
        {
          // compact the red channel in place
          const size_t uiNumPixels = static_cast<size_t>(width) * static_cast<size_t>(height);
          for (size_t i = 1; i < uiNumPixels; ++i)
          {
            pPixels[i] = pPixels[i * 4];
          }
        }
        else
        {
          // stb returns the number of channels in the file, not the number of channels in the returned data
          numComp = 4;
        }
      }
    }
    else
    {
      sourceImageData = stbi_load_from_memory(ref_fileBuffer.GetData(), ref_fileBuffer.GetCount(), &width, &height, &numComp, 0);
    }
    if (!sourceImageData)
    {
      ezLog::Error("stb_image failed to load: {0}", stbi_failure_reason());
      return nullptr;
    }
    ref_fileBuffer.Clear();

    ezImageFormat::Enum format = ezImageFormat::UNKNOWN;
    switch (numComp)
    {
      case 1:
        format = (ref_bIsHDR) ? ezImageFormat::R32_FLOAT : (bIs16Bit ? ezImageFormat::R16_UNORM : ezImageFormat::R8_UNORM);
        break;
      case 2:
        format = (ref_bIsHDR) ? ezImageFormat::R32G32_FLOAT : ezImageFormat::R8G8_UNORM;
        break;
      case 3:
        format = (ref_bIsHDR) ? ezImageFormat::R32G32B32_FLOAT : ezImageFormat::R8G8B8_UNORM;
        break;
      case 4:
        format = (ref_bIsHDR) ? ezImageFormat::R32G32B32A32_FLOAT : (bIs16Bit ? ezImageFormat::R16G16B16A16_UNORM : ezImageFormat::R8G8B8A8_UNORM);
        break;
    }

    // Set properties and allocate.
    ref_imageHeader.SetImageFormat(format);
    ref_imageHeader.SetNumMipLevels(1);
    ref_imageHeader.SetNumArrayIndices(1);
    ref_imageHeader.SetNumFaces(1);

    ref_imageHeader.SetWidth(width);
    ref_imageHeader.SetHeight(height);
    ref_imageHeader.SetDepth(1);

    return sourceImageData;
  }

} // namespace

ezResult ezStbImageFileFormats::ReadImageHeader(ezStreamReader& inout_stream, ezImageHeader& ref_header, ezStringView sFileExtension) const
{
  EZ_IGNORE_UNUSED(sFileExtension);

  EZ_PROFILE_SCOPE("ezStbImageFileFormats::ReadImageHeader");

  bool isHDR = false;
  ezDynamicArray<ezUInt8> fileBuffer;
  void* sourceImageData = ReadImageData(inout_stream, fileBuffer, ref_header, isHDR);

  if (sourceImageData == nullptr)
    return EZ_FAILURE;

  stbi_image_free(sourceImageData);

  // Expand grayscale to RGB so that imported textures don't turn red. See end of ReadImage below.
  if (ref_header.GetImageFormat() == ezImageFormat::R8_UNORM)
    ref_header.SetImageFormat(ezImageFormat::R8G8B8_UNORM);
  // Expand grayscale+alpha to RGBA so that imported textures don't turn yellow. See end of ReadImage below.
  if (ref_header.GetImageFormat() == ezImageFormat::R8G8_UNORM)
    ref_header.SetImageFormat(ezImageFormat::R8G8B8A8_UNORM);

  return EZ_SUCCESS;
}

ezResult ezStbImageFileFormats::ReadImage(ezStreamReader& inout_stream, ezImage& ref_image, ezStringView sFileExtension) const
{
  EZ_IGNORE_UNUSED(sFileExtension);

  EZ_PROFILE_SCOPE("ezStbImageFileFormats::ReadImage");

  bool isHDR = false;
  ezDynamicArray<ezUInt8> fileBuffer;
  ezImageHeader imageHeader;
  void* sourceImageData = ReadImageData(inout_stream, fileBuffer, imageHeader, isHDR);

  if (sourceImageData == nullptr)
    return EZ_FAILURE;

  ref_image.ResetAndAlloc(imageHeader);

  const size_t numComp = ezImageFormat::GetNumChannels(imageHeader.GetImageFormat());

  const size_t elementsToCopy = static_cast<size_t>(imageHeader.GetWidth()) * static_cast<size_t>(imageHeader.GetHeight()) * numComp;

  // Set pixels. Different strategies depending on component count.
  if (isHDR)
  {
    float* targetImageData = ref_image.GetBlobPtr<float>().GetPtr();
    ezMemoryUtils::Copy(targetImageData, (const float*)sourceImageData, elementsToCopy);
  }
  else if (ezImageFormat::GetBitsPerChannel(imageHeader.GetImageFormat(), ezImageFormatChannel::R) == 16)
  {
    ezUInt16* targetImageData = ref_image.GetBlobPtr<ezUInt16>().GetPtr();
    ezMemoryUtils::Copy(targetImageData, (const ezUInt16*)sourceImageData, elementsToCopy);
  }
  else
  {
    ezUInt8* targetImageData = ref_image.GetBlobPtr<ezUInt8>().GetPtr();
    ezMemoryUtils::Copy(targetImageData, (const ezUInt8*)sourceImageData, elementsToCopy);
  }

  stbi_image_free((void*)sourceImageData);

  // Expand grayscale to RGB so that imported textures don't turn red.
  if (ref_image.GetImageFormat() == ezImageFormat::R8_UNORM)
  {
    ref_image.Convert(ezImageFormat::R8G8B8_UNORM).AssertSuccess();
    ezImageUtils::CopyChannel(ref_image, 1, ref_image, 0).AssertSuccess();
    ezImageUtils::CopyChannel(ref_image, 2, ref_image, 0).AssertSuccess();
  }
  // Expand grayscale+alpha to RGBA so that imported textures don't turn yellow.
  if (ref_image.GetImageFormat() == ezImageFormat::R8G8_UNORM)
  {
    ref_image.Convert(ezImageFormat::R8G8B8A8_UNORM).AssertSuccess();
    ezImageUtils::CopyChannel(ref_image, 3, ref_image, 1).AssertSuccess();
    ezImageUtils::CopyChannel(ref_image, 1, ref_image, 0).AssertSuccess();
    ezImageUtils::CopyChannel(ref_image, 2, ref_image, 0).AssertSuccess();
  }

  return EZ_SUCCESS;
}

ezResult ezStbImageFileFormats::WriteImage(ezStreamWriter& inout_stream, const ezImageView& image, ezStringView sFileExtension) const
{
  ezImageFormat::Enum compatibleFormats[] = {ezImageFormat::R8_UNORM, ezImageFormat::R8G8B8_UNORM, ezImageFormat::R8G8B8A8_UNORM};

  // Find a compatible format closest to the one the image currently has
  ezImageFormat::Enum format = ezImageConversion::FindClosestCompatibleFormat(image.GetImageFormat(), compatibleFormats);

  if (format == ezImageFormat::UNKNOWN)
  {
    ezLog::Error("No conversion from format '{0}' to a format suitable for PNG files known.", ezImageFormat::GetName(image.GetImageFormat()));
    return EZ_FAILURE;
  }

  // Convert if not already in a compatible format
  if (format != image.GetImageFormat())
  {
    ezImage convertedImage;
    if (ezImageConversion::Convert(image, convertedImage, format) != EZ_SUCCESS)
    {
      // This should never happen
      EZ_ASSERT_DEV(false, "ezImageConversion::Convert failed even though the conversion was to the format returned by FindClosestCompatibleFormat.");
      return EZ_FAILURE;
    }

    return WriteImage(inout_stream, convertedImage, sFileExtension);
  }

  if (sFileExtension.IsEqual_NoCase("png"))
  {
    if (stbi_write_png_to_func(write_func, &inout_stream, image.GetWidth(), image.GetHeight(), ezImageFormat::GetNumChannels(image.GetImageFormat()), image.GetByteBlobPtr().GetPtr(), 0))
    {
      return EZ_SUCCESS;
    }
  }

  if (sFileExtension.IsEqual_NoCase("jpg") || sFileExtension.IsEqual_NoCase("jpeg"))
  {
    if (stbi_write_jpg_to_func(write_func, &inout_stream, image.GetWidth(), image.GetHeight(), ezImageFormat::GetNumChannels(image.GetImageFormat()), image.GetByteBlobPtr().GetPtr(), 95))
    {
      return EZ_SUCCESS;
    }
  }

  return EZ_FAILURE;
}

bool ezStbImageFileFormats::CanReadFileType(ezStringView sExtension) const
{
  if (sExtension.IsEqual_NoCase("hdr"))
    return true;

#if EZ_DISABLED(EZ_PLATFORM_WINDOWS_DESKTOP)

  // on Windows Desktop, we prefer to use WIC (ezWicFileFormat)
  if (sExtension.IsEqual_NoCase("png") || sExtension.IsEqual_NoCase("jpg") || sExtension.IsEqual_NoCase("jpeg"))
  {
    return true;
  }
#endif

  return false;
}

bool ezStbImageFileFormats::CanWriteFileType(ezStringView sExtension) const
{
  // even when WIC is available, prefer to write these files through STB, to get consistent output
  if (sExtension.IsEqual_NoCase("png") || sExtension.IsEqual_NoCase("jpg") || sExtension.IsEqual_NoCase("jpeg"))
  {
    return true;
  }

  return false;
}



EZ_STATICLINK_FILE(Texture, Texture_Image_Formats_StbImageFileFormats);
