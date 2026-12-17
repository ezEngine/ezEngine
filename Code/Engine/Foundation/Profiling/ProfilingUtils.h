#pragma once

#include <Foundation/Basics.h>
#include <Foundation/Profiling/Profiling.h>

class EZ_FOUNDATION_DLL ezProfilingUtils
{
public:
  /// Captures profiling data via ezProfilingSystem::Capture and saves it to the giben file location.
  static ezResult SaveProfilingCapture(ezStringView sCapturePath);

  /// Writes already captured profiling data to an absolute path on disk.
  ///
  /// Unlike the overload above this doesn't go through ezFileSystem, so the target folder doesn't need to be inside a data directory.
  /// Missing folders are created.
  static ezResult SaveProfilingCapture(const ezProfilingSystem::ProfilingData& data, ezStringView sAbsolutePath);

  /// Reads two profiling captures and merges them into one.
  static ezResult MergeProfilingCaptures(ezStringView sCapturePath1, ezStringView sCapturePath2, ezStringView sMergedCapturePath);
};
