#pragma once

#include <TextureGPU/TextureGPUDLL.h>

/// Makes ezImageConversion use the GPU for the compression to the BC1 to BC7 formats.
///
/// This isn't done automatically for every application that links this library, because it has to be shut down at the right time and may
/// create a graphics device.
///
/// If the application already has a default ezGALDevice, that one is used. In this case images must not be converted while the device is
/// inside of a frame, see ezBlockCompressorGPU::CompressBlocks(). Otherwise a device without a window is created when the first image is
/// compressed, which also starts the high level systems (see ezStartup).
///
/// The CPU implementations are still used:
///  * if there is no GPU, or only a software implementation of one,
///  * for conversions that aren't executed on the main thread,
///  * for images that are so small that creating a device would take longer, if there is none yet,
///  * if anything fails.
/// BC2, BC3 and BC6H_SF16 don't have a CPU implementation on all platforms, so their conversion can fail in these cases.
class EZ_TEXTUREGPU_DLL ezImageConversionGPU
{
public:
  /// Registers the conversions. Does nothing if this was already done.
  static void Enable();

  /// Removes the conversions and destroys everything that was created for them, including the device.
  ///
  /// Has to be called before the high level systems or the core systems are shut down, and before an existing device is destroyed.
  ///
  /// If this destroys a device, the high level systems are shut down as well. Afterwards no resources can be loaded until the core systems
  /// are restarted, so if the conversions are enabled again before that, they only use the CPU.
  static void Disable();

  static bool IsEnabled();
};
