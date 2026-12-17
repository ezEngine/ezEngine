#pragma once

#include <Core/CoreDLL.h>
#include <Foundation/Reflection/Reflection.h>

/// Lets scene logic take part in a benchmark run.
///
/// A benchmark is started with the '-benchmark' command line option of an ezGameApplication (e.g. ezPlayer). Each run starts by sending
/// ezMsgBenchmarkStart to all objects in the main world. A run ends when all registered sequences have finished.
///
/// Typical usage in a component or script that handles ezMsgBenchmarkStart:
///   - call RegisterSequence() right away, e.g. when starting a camera animation
///   - call FinishSequence() once, when the animation is done
///
/// If nothing registers a sequence, the run ends after the number of frames given with '-benchmarkframes'.
/// Sequences must be registered in the same frame in which ezMsgBenchmarkStart is received, otherwise the run may already end
/// before they are registered. The functions can be called from any thread.
///
/// The functions are also available to scripts as the 'Benchmark' script extension.
class EZ_CORE_DLL ezBenchmark
{
public:
  /// Whether a benchmark run is in progress, i.e. ezMsgBenchmarkStart was sent and the run hasn't ended yet.
  static bool IsActive();

  /// Whether the current run is the unmeasured warm-up run.
  static bool IsDryRun();

  /// Announces a sequence that has to finish before the current run ends. Ignored when no run is active.
  static void RegisterSequence();

  /// Marks one registered sequence as finished. Ignored when no run is active.
  static void FinishSequence();

  /// \name Used by the benchmark runner
  ///@{

  static void StartRun(bool bDryRun);
  static void EndRun();
  static ezUInt32 GetNumRegisteredSequences();
  static ezUInt32 GetNumFinishedSequences();

  ///@}
};

EZ_DECLARE_REFLECTABLE_TYPE(EZ_CORE_DLL, ezBenchmark);
