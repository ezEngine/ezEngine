#pragma once

#include <McpPlugin/McpPluginDLL.h>

#include <Core/GameApplication/GameApplicationBase.h>
#include <Core/System/WindowManager.h>
#include <Core/World/Declarations.h>
#include <Foundation/IO/OSFile.h>
#include <Foundation/Threading/TaskSystem.h>
#include <Foundation/Time/Time.h>
#include <Mcp/McpTool.h>

class ezWorld;

/// Records the running game into an image sequence with an exact frame rate, optionally with the sound as a .wav file.
///
/// The game is advanced by a fixed time step for every video frame and held while the frame is captured, so how long a frame
/// takes to render and write doesn't matter.
class ezMcpRecordTool : public ezMcpToolProvider
{
  EZ_ADD_DYNAMIC_REFLECTION(ezMcpRecordTool, ezMcpToolProvider);

public:
  ~ezMcpRecordTool();

  virtual void OnDeactivate() override;

  virtual void GetSupportedTools(ezDynamicArray<ezMcpToolDesc>& out_tools) const override;
  virtual void Execute(ezStringView sToolName, const ezVariantDictionary& arguments, ezMcpToolResult& out_result) override;

private:
  enum class Phase
  {
    Idle,
    Arm,          ///< The clocks are set up, stepping starts after this frame's global clock update.
    Stepping,
    StartCapture, ///< The steps of this video frame are done and the game is held.
    WaitCapture,
    Done,
    Failed,
  };

  struct ClockState
  {
    bool m_bPaused = false;
    double m_fSpeed = 1.0;
    ezTime m_FixedTimeStep;
  };

  struct PendingWrite
  {
    ezSharedPtr<ezTask> m_pTask;
    ezTaskGroupID m_Group;
  };

  void Begin(const ezVariantDictionary& arguments, ezMcpToolResult& out_result);
  void ExecutionEventHandler(const ezGameApplicationExecutionEvent& e);
  void BeforePresent();

  /// The world being recorded, nullptr if it or its game state went away.
  ezWorld* GetRecordedWorld() const;

  void Arm(ezWorld& ref_world);
  void RenderSound();
  void QueueWrite(ezImage&& image);

  /// Waits for the oldest writes until at most uiMaxRemaining are left.
  void WaitForWrites(ezUInt32 uiMaxRemaining);

  void Finish();
  void Abort(ezStringView sReason);

  /// Ends the sound recording, waits for all files and puts clocks and simulation back.
  void Cleanup();

  void WriteWavHeader();
  void WriteResult(ezMcpToolResult& out_result) const;

  Phase m_Phase = Phase::Idle;

  // what to restore
  bool m_bRecording = false;
  ezWorldHandle m_hWorld;
  const void* m_pGameState = nullptr; ///< Only compared, never dereferenced.
  ClockState m_SavedGlobalClock;
  ClockState m_SavedWorldClock;
  bool m_bSavedSimulation = true;

  // the request
  ezString m_sFolder;
  ezString m_sFormat;
  ezRegisteredWndHandle m_hWindow;
  ezUInt32 m_uiFrames = 0;
  ezUInt32 m_uiStepsPerFrame = 1;
  ezUInt32 m_uiMaxWidth = 0;
  double m_fFps = 30;
  ezTime m_Started;
  ezTime m_Timeout;
  ezTime m_LastProgress;

  // progress
  ezUInt32 m_uiFramesCaptured = 0;
  ezUInt32 m_uiStepInFrame = 0;
  ezUInt64 m_uiTotalSteps = 0;
  ezSizeU32 m_CapturedSize;
  ezSizeU32 m_OutputSize;
  ezDeque<PendingWrite> m_PendingWrites;
  ezString m_sWriteError;
  ezString m_sError;

  /// A capture was still in flight when recording was aborted, it has to be fetched so that the window can be captured again.
  bool m_bDrainCapture = false;

  // sound
  bool m_bSound = false;
  bool m_bSoundPending = false;
  ezUInt32 m_uiSampleRate = 0;
  ezUInt8 m_uiNumChannels = 0;
  ezUInt64 m_uiSamplesWritten = 0;
  ezOSFile m_WavFile;
  ezDynamicArray<float> m_Samples;
  ezDynamicArray<ezInt16> m_Samples16;

  ezEventSubscriptionID m_ExecutionSubscription = 0;
};
