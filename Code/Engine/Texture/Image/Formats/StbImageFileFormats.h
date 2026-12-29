#pragma once

#include <Texture/Image/Formats/ImageFileFormat.h>

/// Png, jpeg and hdr file format support using stb_image. Hdr files can only be read, not written.
///
/// stb_image also supports other formats, but we stick to our own loader code where we can.
/// On Windows desktop, ezWicFileFormat is the registered reader for png and jpeg files.
///
/// PNGs with 16 bits per channel are read with full precision, but images are always written with 8 bits per channel.
/// Reading and re-saving a 16 bit PNG therefore loses precision.
class EZ_TEXTURE_DLL ezStbImageFileFormats : public ezImageFileFormat
{
public:
  virtual ezResult ReadImageHeader(ezStreamReader& inout_stream, ezImageHeader& ref_header, ezStringView sFileExtension) const override;
  virtual ezResult ReadImage(ezStreamReader& inout_stream, ezImage& ref_image, ezStringView sFileExtension) const override;
  virtual ezResult WriteImage(ezStreamWriter& inout_stream, const ezImageView& image, ezStringView sFileExtension) const override;

  virtual bool CanReadFileType(ezStringView sExtension) const override;
  virtual bool CanWriteFileType(ezStringView sExtension) const override;
};
