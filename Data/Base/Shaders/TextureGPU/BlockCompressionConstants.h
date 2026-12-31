#pragma once

#include <Shaders/Common/ConstantBufferMacros.h>

// Values of ezBlockCompressionConstants::SourceType
#define BLOCKCOMPRESSION_SOURCE_R8 0
#define BLOCKCOMPRESSION_SOURCE_RG8 1
#define BLOCKCOMPRESSION_SOURCE_RGBA8 2
#define BLOCKCOMPRESSION_SOURCE_RGBA32F 3

BEGIN_PUSH_CONSTANTS(ezBlockCompressionConstants)
{
  UINT1(NumBlocksX);
  UINT1(NumBlocksY);
  UINT1(SourceRowPitch); ///< In bytes, has to be a multiple of 4.
  UINT1(SourceType);     ///< One of the BLOCKCOMPRESSION_SOURCE_X values.
  UINT1(IsSigned);       ///< Whether the data is SNORM or, for BC6H, whether to encode the signed format.
}
END_PUSH_CONSTANTS(ezBlockCompressionConstants)
