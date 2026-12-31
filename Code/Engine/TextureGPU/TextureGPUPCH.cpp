#include <TextureGPU/TextureGPUPCH.h>

EZ_STATICLINK_LIBRARY(TextureGPU)
{
  if (bReturn)
    return;

  EZ_STATICLINK_REFERENCE(TextureGPU_Implementation_ImageConversionGPU);
}
