#pragma once

#include <McpPlugin/McpPluginDLL.h>

#include <Core/GameApplication/GameApplicationBase.h>
#include <Core/World/Declarations.h>
#include <Foundation/Time/Time.h>
#include <Mcp/McpTool.h>

class ezWorld;

/// Advancing the game by an exact number of frames with a fixed time step, and holding it still in between.
///
/// 'Held' means the world doesn't simulate and the global clock is paused. Stepping uses a fixed time step on the
/// global clock and the world's own clock, so the same number of steps covers the same simulated time on every run.
class ezMcpStepTool : public ezMcpToolProvider
{
  EZ_ADD_DYNAMIC_REFLECTION(ezMcpStepTool, ezMcpToolProvider);

public:
  ~ezMcpStepTool();

  virtual void OnDeactivate() override;

  virtual void GetSupportedTools(ezDynamicArray<ezMcpToolDesc>& out_tools) const override;
  virtual void Execute(ezStringView sToolName, const ezVariantDictionary& arguments, ezMcpToolResult& out_result) override;

private:
  enum class State
  {
    Idle,
    Arm,      ///< The clocks are set up, stepping starts after this frame's global clock update.
    Stepping,
    Finished, ///< All steps done and held again, the result has not been returned yet.
  };

  struct ClockState
  {
    bool m_bPaused = false;
    double m_fSpeed = 1.0;
    ezTime m_FixedTimeStep;
  };

  void Begin(const ezVariantDictionary& arguments, ezMcpToolResult& out_result);

  /// The main world of the active game state, nullptr if there is none.
  ezWorld* GetGameWorld() const;

  /// The world the saved state belongs to, nullptr if it or its game state went away.
  ezWorld* GetHeldWorld() const;

  void Hold(ezWorld& ref_world);
  void Release();

  /// Forgets the saved world state. The global clock outlives the world, so it is restored anyway.
  void Drop();

  void WriteResult(ezWorld& ref_world, ezMcpToolResult& out_result) const;
  void ExecutionEventHandler(const ezGameApplicationExecutionEvent& e);

  State m_State = State::Idle;

  bool m_bHolding = false;
  ezWorldHandle m_hWorld;

  /// Only compared, never dereferenced.
  const void* m_pGameState = nullptr;

  ClockState m_SavedGlobalClock;
  ClockState m_SavedWorldClock;
  bool m_bSavedSimulation = true;

  ezUInt64 m_uiTotalSteps = 0;

  // the running request
  ezUInt32 m_uiFrames = 0;
  ezUInt32 m_uiFramesStepped = 0;
  ezUInt64 m_uiSeed = 0;
  ezTime m_TimeStep;
  ezTime m_Started;
  ezTime m_Timeout;
  ezString m_sError;

  ezEventSubscriptionID m_ExecutionSubscription = 0;
};
