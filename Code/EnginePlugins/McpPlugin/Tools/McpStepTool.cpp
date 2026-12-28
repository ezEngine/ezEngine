#include <McpPlugin/McpPluginPCH.h>

#include <McpPlugin/Tools/McpStepTool.h>

#include <Core/World/World.h>
#include <Foundation/Time/Clock.h>
#include <GameEngine/GameState/GameState.h>

// clang-format off
EZ_BEGIN_DYNAMIC_REFLECTED_TYPE(ezMcpStepTool, 1, ezRTTIDefaultAllocator<ezMcpStepTool>)
EZ_END_DYNAMIC_REFLECTED_TYPE;
// clang-format on

namespace
{
  constexpr ezUInt32 s_uiStepToolMaxFrames = 10000;

  /// Returns false if the argument is given, but isn't a number. out_fValue is left alone if it isn't given.
  bool StepToolGetNumber(const ezVariantDictionary& arguments, const char* szName, double& out_fValue)
  {
    const ezVariant* pValue = nullptr;
    if (!arguments.TryGetValue(szName, pValue) || !pValue->IsValid())
      return true;

    if (!pValue->IsNumber())
      return false;

    out_fValue = pValue->ConvertTo<double>();
    return true;
  }
} // namespace

ezMcpStepTool::~ezMcpStepTool()
{
  OnDeactivate();
}

void ezMcpStepTool::OnDeactivate()
{
  if (m_bHolding)
  {
    Release();
  }

  m_State = State::Idle;

  if (m_ExecutionSubscription != 0)
  {
    if (ezGameApplicationBase* pApp = ezGameApplicationBase::GetGameApplicationBaseInstance())
    {
      pApp->m_ExecutionEvents.RemoveEventHandler(m_ExecutionSubscription);
    }

    m_ExecutionSubscription = 0;
  }
}

void ezMcpStepTool::GetSupportedTools(ezDynamicArray<ezMcpToolDesc>& out_tools) const
{
  ezMcpToolDesc& desc = out_tools.ExpandAndGetRef();
  desc.m_sName = "game_step";
  desc.m_sDescription =
    "Advances the running game by exactly 'frames' world updates with a fixed time step, then holds it completely still, so that "
    "two builds or two settings can be compared frame by frame. 'Held' means the world doesn't simulate and the global clock is "
    "paused; rendering, screenshots and the other tools keep working. The game stays held until 'release':true, which restores "
    "the clock and simulation settings from before the first hold. The call returns once the steps are done.\n"
    "For a comparable run: hold first (frames 0), bring the game into the start state, then step with a 'seed'. The seed "
    "re-initializes the world's random number generator before the first step, particle effects without a fixed seed derive theirs "
    "from it (only effects created after that).\n"
    "Input: input_set values written before the call are in effect in the first step. But a key being 'newly pressed' is only seen "
    "by the first frame rendered after input_set, which while held happens before the step; a held key stays down during the steps. "
    "input_set's 'frames' counts rendered frames, including held ones, so omit it and release the key with another input_set.\n"
    "Not covered, so results need not be bit identical: order dependent work of multithreaded systems (physics, particle effects "
    "that spawn effects), code that uses real time or random number generators of its own, resource streaming, temporal rendering "
    "effects, and worlds other than the game's main world.\n"
    "Frames only happen while the game is running; in the editor's engine process that requires play-the-game.";

  desc.m_sInputSchema = R"({"type":"object","properties":{"frames":{"type":"number","description":"How many world updates to run. Default 1. 0 only holds the game where it is. At most 10000."},"timeStep":{"type":"number","description":"Simulated seconds per step, 0.0001 to 0.1. Default 1/60."},"seed":{"type":"number","description":"Greater than 0: re-initialize the world's random number generator with this before the first step."},"release":{"type":"boolean","description":"Stop holding, the game runs on as before. Can't be combined with 'frames', 'timeStep' or 'seed'."},"timeout":{"type":"number","description":"Give up after this many real seconds and hold where the game got to. Default 60."}}})";
}

void ezMcpStepTool::Execute(ezStringView sToolName, const ezVariantDictionary& arguments, ezMcpToolResult& out_result)
{
  EZ_IGNORE_UNUSED(sToolName);

  if (m_State == State::Idle)
  {
    Begin(arguments, out_result);
    return;
  }

  // re-entered once per frame, see ezMcpToolResult::m_bNotFinished
  if (!m_sError.IsEmpty())
  {
    out_result.SetError(m_sError);
    m_sError.Clear();
    m_State = State::Idle;
    return;
  }

  ezWorld* pWorld = GetHeldWorld();

  if (pWorld == nullptr)
  {
    Drop();
    m_State = State::Idle;
    out_result.SetError("The game state or its world went away while stepping.");
    return;
  }

  if (m_State == State::Finished)
  {
    m_State = State::Idle;
    WriteResult(*pWorld, out_result);
    return;
  }

  if (ezTime::Now() - m_Started < m_Timeout)
  {
    out_result.m_bNotFinished = true;
    return;
  }

  Hold(*pWorld);
  m_State = State::Idle;

  ezStringBuilder sError;
  sError.SetFormat("Timed out after {} seconds with {} of {} frames stepped; the game is held there. Frames are not produced fast "
                   "enough, or not at all: in the editor's engine process play-the-game has to be running, and a minimized window "
                   "doesn't render either.",
    (ezTime::Now() - m_Started).GetSeconds(), m_uiFramesStepped, m_uiFrames);
  out_result.SetError(sError);
}

void ezMcpStepTool::Begin(const ezVariantDictionary& arguments, ezMcpToolResult& out_result)
{
  double fFrames = 1;
  double fTimeStep = 1.0 / 60.0;
  double fSeed = 0;
  double fTimeout = 60;

  if (!StepToolGetNumber(arguments, "frames", fFrames) || !StepToolGetNumber(arguments, "timeStep", fTimeStep) || !StepToolGetNumber(arguments, "seed", fSeed) || !StepToolGetNumber(arguments, "timeout", fTimeout))
  {
    out_result.SetError("'frames', 'timeStep', 'seed' and 'timeout' must be numbers.");
    return;
  }

  if (ezMcpJson::GetBool(arguments, "release", false))
  {
    if (arguments.Contains("frames") || arguments.Contains("timeStep") || arguments.Contains("seed"))
    {
      out_result.SetError("'release' can't be combined with 'frames', 'timeStep' or 'seed'.");
      return;
    }

    if (m_bHolding)
    {
      Release();
    }

    ezMcpJsonWriter writer;
    writer.BeginObject();
    writer.AddVariableBool("held", false);
    writer.EndObject();
    out_result.m_sText = writer.GetResult();
    return;
  }

  if (!(fFrames >= 0 && fFrames <= s_uiStepToolMaxFrames) || fFrames != ezMath::Floor(fFrames))
  {
    ezStringBuilder sError;
    sError.SetFormat("'frames' must be a whole number between 0 and {}, not {}.", s_uiStepToolMaxFrames, fFrames);
    out_result.SetError(sError);
    return;
  }

  if (!(fTimeStep >= 0.0001 && fTimeStep <= 0.1))
  {
    ezStringBuilder sError;
    sError.SetFormat("'timeStep' must be between 0.0001 and 0.1 seconds, not {}.", fTimeStep);
    out_result.SetError(sError);
    return;
  }

  if (arguments.Contains("seed") && !(fSeed >= 1 && fSeed <= 9007199254740992.0))
  {
    out_result.SetError("'seed' must be a whole number greater than 0.");
    return;
  }

  if (!(fTimeout > 0))
  {
    out_result.SetError("'timeout' must be greater than 0.");
    return;
  }

  ezGameApplicationBase* pApp = ezGameApplicationBase::GetGameApplicationBaseInstance();

  // a different game state or world than the one that was held
  if (m_bHolding && GetHeldWorld() == nullptr)
  {
    Drop();
  }

  ezWorld* pWorld = GetGameWorld();

  if (pApp == nullptr || pWorld == nullptr)
  {
    out_result.SetError("No game state with a world is active, so there is nothing to step. In the editor's engine process start "
                        "play-the-game first; see game_info.");
    return;
  }

  if (m_ExecutionSubscription == 0)
  {
    m_ExecutionSubscription = pApp->m_ExecutionEvents.AddEventHandler(ezMakeDelegate(&ezMcpStepTool::ExecutionEventHandler, this));
  }

  if (!m_bHolding)
  {
    const ezClock* pGlobal = ezClock::GetGlobalClock();
    const ezClock& worldClock = pWorld->GetClock();

    m_hWorld = pWorld->GetHandle();
    m_pGameState = pApp->GetActiveGameState();
    m_SavedGlobalClock = {pGlobal->GetPaused(), pGlobal->GetSpeed(), pGlobal->GetFixedTimeStep()};
    m_SavedWorldClock = {worldClock.GetPaused(), worldClock.GetSpeed(), worldClock.GetFixedTimeStep()};
    m_bSavedSimulation = pWorld->GetWorldSimulationEnabled();
    m_uiTotalSteps = 0;
    m_bHolding = true;
  }

  Hold(*pWorld);

  m_uiFrames = static_cast<ezUInt32>(fFrames);
  m_uiFramesStepped = 0;
  m_uiSeed = static_cast<ezUInt64>(fSeed);
  m_TimeStep = ezTime::MakeFromSeconds(fTimeStep);
  m_Started = ezTime::Now();
  m_Timeout = ezTime::MakeFromSeconds(fTimeout);
  m_sError.Clear();

  if (m_uiFrames == 0)
  {
    if (m_uiSeed != 0)
    {
      pWorld->GetRandomNumberGenerator().Initialize(m_uiSeed);
    }

    WriteResult(*pWorld, out_result);
    return;
  }

  // The world stays still for this frame. The global clock is updated after present and input is read before the world update,
  // so from the next frame on both see the fixed step.
  ezClock* pGlobal = ezClock::GetGlobalClock();
  pGlobal->SetFixedTimeStep(m_TimeStep);
  pGlobal->SetSpeed(1.0);
  pGlobal->SetPaused(false);

  ezClock& worldClock = pWorld->GetClock();
  worldClock.SetFixedTimeStep(m_TimeStep);
  worldClock.SetSpeed(1.0);
  worldClock.SetPaused(false);

  m_State = State::Arm;
  out_result.m_bNotFinished = true;
}

ezWorld* ezMcpStepTool::GetGameWorld() const
{
  ezGameApplicationBase* pApp = ezGameApplicationBase::GetGameApplicationBaseInstance();
  ezGameState* pGameState = pApp != nullptr ? ezDynamicCast<ezGameState*>(pApp->GetActiveGameState()) : nullptr;

  return pGameState != nullptr ? pGameState->GetMainWorld() : nullptr;
}

ezWorld* ezMcpStepTool::GetHeldWorld() const
{
  ezWorld* pWorld = GetGameWorld();

  if (pWorld == nullptr || pWorld->GetHandle() != m_hWorld || ezGameApplicationBase::GetGameApplicationBaseInstance()->GetActiveGameState() != m_pGameState)
    return nullptr;

  return pWorld;
}

void ezMcpStepTool::Hold(ezWorld& ref_world)
{
  // the clocks get their own settings back right away, so that nothing but 'held' differs from before
  ezClock* pGlobal = ezClock::GetGlobalClock();
  pGlobal->SetPaused(true);
  pGlobal->SetSpeed(m_SavedGlobalClock.m_fSpeed);
  pGlobal->SetFixedTimeStep(m_SavedGlobalClock.m_FixedTimeStep);

  ezClock& worldClock = ref_world.GetClock();
  worldClock.SetPaused(m_SavedWorldClock.m_bPaused);
  worldClock.SetSpeed(m_SavedWorldClock.m_fSpeed);
  worldClock.SetFixedTimeStep(m_SavedWorldClock.m_FixedTimeStep);

  ref_world.SetWorldSimulationEnabled(false);
}

void ezMcpStepTool::Release()
{
  if (ezWorld* pWorld = GetHeldWorld())
  {
    Hold(*pWorld);
    pWorld->SetWorldSimulationEnabled(m_bSavedSimulation);
  }

  Drop();
}

void ezMcpStepTool::Drop()
{
  ezClock* pGlobal = ezClock::GetGlobalClock();
  pGlobal->SetPaused(m_SavedGlobalClock.m_bPaused);
  pGlobal->SetSpeed(m_SavedGlobalClock.m_fSpeed);
  pGlobal->SetFixedTimeStep(m_SavedGlobalClock.m_FixedTimeStep);

  m_bHolding = false;
  m_pGameState = nullptr;
}

void ezMcpStepTool::WriteResult(ezWorld& ref_world, ezMcpToolResult& out_result) const
{
  ezMcpJsonWriter writer;
  writer.BeginObject();
  writer.AddVariableUInt32("framesStepped", m_uiFramesStepped);
  writer.AddVariableBool("held", true);
  writer.AddVariableDouble("timeStep", m_TimeStep.GetSeconds());
  writer.AddVariableDouble("worldTimeSeconds", ref_world.GetClock().GetAccumulatedTime().GetSeconds());
  writer.AddVariableDouble("globalTimeSeconds", ezClock::GetGlobalClock()->GetAccumulatedTime().GetSeconds());
  writer.AddVariableUInt64("totalSteps", m_uiTotalSteps);
  writer.EndObject();

  out_result.m_sText = writer.GetResult();
}

void ezMcpStepTool::ExecutionEventHandler(const ezGameApplicationExecutionEvent& e)
{
  if (!m_bHolding || (e.m_Type != ezGameApplicationExecutionEvent::Type::AfterPresent && e.m_Type != ezGameApplicationExecutionEvent::Type::AfterWorldUpdates))
    return;

  ezWorld* pWorld = GetHeldWorld();

  if (pWorld == nullptr)
  {
    Drop();

    if (m_State != State::Idle)
    {
      m_sError = "The game state or its world went away while stepping.";
    }

    return;
  }

  if (e.m_Type == ezGameApplicationExecutionEvent::Type::AfterPresent)
  {
    if (m_State == State::Arm)
    {
      if (m_uiSeed != 0)
      {
        pWorld->GetRandomNumberGenerator().Initialize(m_uiSeed);
      }

      pWorld->SetWorldSimulationEnabled(true);
      m_State = State::Stepping;
    }
  }
  else if (m_State == State::Stepping)
  {
    ++m_uiFramesStepped;
    ++m_uiTotalSteps;

    if (m_uiFramesStepped >= m_uiFrames)
    {
      Hold(*pWorld);
      m_State = State::Finished;
    }
  }
}
