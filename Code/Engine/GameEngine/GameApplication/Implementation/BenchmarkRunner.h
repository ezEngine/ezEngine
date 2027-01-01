#pragma once

#include <GameEngine/GameEngineDLL.h>

#if EZ_ENABLED(EZ_COMPILE_FOR_DEVELOPMENT)

#  include <Core/GameApplication/GameApplicationBase.h>
#  include <Foundation/Containers/Map.h>
#  include <Foundation/Containers/Set.h>
#  include <Foundation/Threading/Mutex.h>
#  include <Foundation/Utilities/Stats.h>

class ezGameApplication;
class ezWorld;

/// Drives the '-benchmark' mode of ezGameApplication.
///
/// Waits for the scene to be loaded, does an unmeasured dry run, reloads the scene and then does the measured run.
/// Each run is started by sending ezMsgBenchmarkStart to the main world and ends once all sequences registered through ezBenchmark
/// have finished, or after a maximum number of frames.
/// During the measured run the full profiling trace and the value of every numeric ezStats entry per frame are recorded.
/// Afterwards Profiling.json, Stats.csv and Benchmark.json are written to the output folder and the application quits.
class ezBenchmarkRunner
{
public:
  struct Settings
  {
    ezString m_sOutputFolder;   ///< Absolute path.
    ezUInt32 m_uiMaxFrames = 0; ///< 0 = no limit, only allowed if the scene registers a sequence.
    ezTime m_FixedTimeStep;
    ezUInt64 m_uiSeed = 0;
  };

  ezBenchmarkRunner(ezGameApplication* pApp, const Settings& settings);
  ~ezBenchmarkRunner();

private:
  enum class State
  {
    WaitForScene,
    Warmup,
    Starting,
    Running,
    Flushing,
    Done,
  };

  void OnExecutionEvent(const ezGameApplicationExecutionEvent& e);
  void OnStatsEvent(const ezStats::StatsEventData& e);

  void BeforeWorldUpdates();
  void AfterPresent();

  void BeginMeasurement();
  void RecordStatsRow(ezTime now);
  void EndRun(ezStringView sReason);
  void Finish();
  void Fail(ezStringView sReason);

  ezWorld* GetMainWorld() const;
  ezTime GetSimTime() const;

  ezResult WriteBenchmarkJson(ezStringView sPath) const;
  ezResult WriteStatsCsv(ezStringView sPath) const;

  ezGameApplication* m_pApp = nullptr;
  Settings m_Settings;
  ezEventSubscriptionID m_ExecutionEventsID = 0;
  bool m_bVSyncBefore = false;

  State m_State = State::WaitForScene;
  bool m_bMeasuredRun = false;
  ezWorld* m_pWorld = nullptr;
  ezWorld* m_pPreviousRunWorld = nullptr;
  ezUInt32 m_uiStateFrames = 0;

  // measured run
  ezUInt64 m_uiStartFrame = 0;
  ezUInt64 m_uiEndFrame = 0;
  ezUInt32 m_uiDryRunFrames = 0;
  ezUInt32 m_uiMeasuredFrames = 0;
  ezUInt32 m_uiNumSequences = 0;
  ezTime m_StartTime;
  ezTime m_EndTime;
  ezTime m_LastFrameEnd;
  ezTime m_SimStartTime;
  ezTime m_SimDuration;
  ezString m_sEndReason;
  bool m_bFailed = false;

  struct StatValue
  {
    double m_fValue = 0.0;
    bool m_bValid = false;
    bool m_bNonNumeric = false;
    ezUInt32 m_uiColumn = ezInvalidIndex;
  };

  mutable ezMutex m_StatsMutex;
  ezMap<ezString, StatValue> m_StatValues;
  ezDynamicArray<ezString> m_StatColumns;
  ezSet<ezString> m_SkippedStats;

  struct StatsRow
  {
    ezUInt64 m_uiFrame = 0;
    double m_fTime = 0.0;
    double m_fFrameTimeMs = 0.0;
    double m_fSimTime = 0.0;
    ezDynamicArray<double> m_Values; ///< NaN = no value in this frame
  };

  ezDynamicArray<StatsRow> m_StatsRows;
};

#endif
