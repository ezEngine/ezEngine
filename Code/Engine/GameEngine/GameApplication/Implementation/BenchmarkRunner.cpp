#include <GameEngine/GameEnginePCH.h>

#if EZ_ENABLED(EZ_COMPILE_FOR_DEVELOPMENT)

#  include <Core/Messages/CommonMessages.h>
#  include <Core/Utils/Benchmark.h>
#  include <Core/World/World.h>
#  include <Foundation/IO/JSONWriter.h>
#  include <Foundation/IO/MemoryStream.h>
#  include <Foundation/IO/OSFile.h>
#  include <Foundation/Profiling/Profiling.h>
#  include <Foundation/Profiling/ProfilingUtils.h>
#  include <Foundation/System/SystemInformation.h>
#  include <Foundation/Time/Timestamp.h>
#  include <Foundation/Utilities/CommandLineUtils.h>
#  include <GameEngine/GameApplication/GameApplication.h>
#  include <GameEngine/GameApplication/Implementation/BenchmarkRunner.h>
#  include <GameEngine/GameState/GameState.h>
#  include <RendererCore/Pipeline/View.h>
#  include <RendererFoundation/Device/Device.h>

namespace
{
  /// Frames to wait after the scene became the main world, so that components and scripts are initialized before the start message.
  constexpr ezUInt32 WARMUP_FRAMES = 2;

  /// Frames to keep recording after the measured run, because GPU timings are only available a few frames later.
  constexpr ezUInt32 FLUSH_FRAMES = 4;

  /// Return code when the benchmark couldn't be run. 1 and 2 are used by '-failonerror' and '-timeout'.
  constexpr ezInt32 BENCHMARK_FAILED_RETURN_CODE = 3;

  constexpr ezUInt32 BENCHMARK_FORMAT_VERSION = 1;

  ezResult WriteToFile(ezStringView sPath, ezArrayPtr<const ezUInt8> data)
  {
    ezOSFile file;
    EZ_SUCCEED_OR_RETURN(file.Open(sPath, ezFileOpenMode::Write));
    return file.Write(data.GetPtr(), data.GetCount());
  }

  void AppendCsvNumber(ezStringBuilder& ref_sLine, double fValue)
  {
    if (ezMath::IsNaN(fValue))
      return;

    char szBuffer[64];
    ezStringUtils::snprintf(szBuffer, EZ_ARRAY_SIZE(szBuffer), "%.9g", fValue);
    ref_sLine.Append(szBuffer);
  }

  void AppendCsvString(ezStringBuilder& ref_sLine, ezStringView sValue)
  {
    ezStringBuilder sEscaped = sValue;
    sEscaped.ReplaceAll("\"", "\"\"");
    ref_sLine.Append("\"", sEscaped, "\"");
  }
} // namespace

ezBenchmarkRunner::ezBenchmarkRunner(ezGameApplication* pApp, const Settings& settings)
  : m_pApp(pApp)
  , m_Settings(settings)
{
  ezLog::Info("Benchmark: results will be written to '{}'.", m_Settings.m_sOutputFolder);

  // VSync would limit the measured frame times; the CVar is restored, so that the user's saved value isn't changed
  m_bVSyncBefore = ezGameApplication::cvar_AppVSync;
  ezGameApplication::cvar_AppVSync = false;

  // subscribed right away, so that the latest value of stats that rarely change is known when the measured run starts
  ezStats::AddEventHandler(ezMakeDelegate(&ezBenchmarkRunner::OnStatsEvent, this));
  m_ExecutionEventsID = m_pApp->m_ExecutionEvents.AddEventHandler(ezMakeDelegate(&ezBenchmarkRunner::OnExecutionEvent, this));
}

ezBenchmarkRunner::~ezBenchmarkRunner()
{
  m_pApp->m_ExecutionEvents.RemoveEventHandler(m_ExecutionEventsID);
  ezStats::RemoveEventHandler(ezMakeDelegate(&ezBenchmarkRunner::OnStatsEvent, this));

  ezBenchmark::EndRun();
  ezProfilingSystem::SetUnboundedRecording(false);
  ezGameApplication::cvar_AppVSync = m_bVSyncBefore;
}

void ezBenchmarkRunner::OnExecutionEvent(const ezGameApplicationExecutionEvent& e)
{
  if (e.m_Type == ezGameApplicationExecutionEvent::Type::BeforeWorldUpdates)
  {
    BeforeWorldUpdates();
  }
  else if (e.m_Type == ezGameApplicationExecutionEvent::Type::AfterPresent)
  {
    AfterPresent();
  }
}

void ezBenchmarkRunner::OnStatsEvent(const ezStats::StatsEventData& e)
{
  EZ_LOCK(m_StatsMutex);

  StatValue& value = m_StatValues[e.m_sStatName];

  if (e.m_EventType == ezStats::StatsEventData::Remove || !e.m_NewStatValue.IsNumber())
  {
    value.m_bValid = false;
    value.m_bNonNumeric = e.m_EventType != ezStats::StatsEventData::Remove;
    return;
  }

  value.m_bNonNumeric = false;

  value.m_fValue = e.m_NewStatValue.ConvertTo<double>();
  value.m_bValid = true;
}

ezWorld* ezBenchmarkRunner::GetMainWorld() const
{
  ezGameState* pGameState = ezGameState::GetActiveGameState();
  return pGameState != nullptr ? pGameState->GetMainWorld() : nullptr;
}

ezTime ezBenchmarkRunner::GetSimTime() const
{
  ezWorld* pWorld = GetMainWorld();
  if (pWorld == nullptr || pWorld != m_pWorld)
    return m_SimStartTime;

  EZ_LOCK(pWorld->GetReadMarker());
  return pWorld->GetClock().GetAccumulatedTime();
}

void ezBenchmarkRunner::BeforeWorldUpdates()
{
  // this may run on a worker thread, but never at the same time as AfterPresent()

  if (m_State == State::WaitForScene)
  {
    ezGameState* pGameState = ezGameState::GetActiveGameState();
    if (pGameState == nullptr || pGameState->IsInLoadingScreen() || pGameState->IsLoadingSceneInBackground())
      return;

    ezWorld* pWorld = pGameState->GetMainWorld();
    if (pWorld == nullptr || pWorld == m_pPreviousRunWorld)
      return;

    // before the first update of the world, so that its time and random numbers are the same in every run
    ezGameApplication::Unattended_MakeWorldDeterministic(*pWorld, m_Settings.m_FixedTimeStep, static_cast<ezInt64>(m_Settings.m_uiSeed));

    m_pWorld = pWorld;
    m_State = State::Warmup;
    m_uiStateFrames = 0;
    return;
  }

  if (m_State == State::Starting)
  {
    if (GetMainWorld() != m_pWorld)
    {
      Fail("The main world changed before the benchmark run started.");
      return;
    }

    ezLog::Info("Benchmark: starting the {} run.", m_bMeasuredRun ? "measured" : "dry");

    ezBenchmark::StartRun(!m_bMeasuredRun);

    EZ_LOCK(m_pWorld->GetWriteMarker());

    m_SimStartTime = m_pWorld->GetClock().GetAccumulatedTime();

    // collect the handles first, message handlers may create or delete objects
    ezDynamicArray<ezGameObjectHandle> rootObjects;
    for (auto it = m_pWorld->GetObjects(); it.IsValid(); ++it)
    {
      if (it->GetParent() == nullptr)
      {
        rootObjects.PushBack(it->GetHandle());
      }
    }

    ezMsgBenchmarkStart msg;
    msg.m_bDryRun = !m_bMeasuredRun;

    for (const ezGameObjectHandle& hObject : rootObjects)
    {
      ezGameObject* pObject = nullptr;
      if (m_pWorld->TryGetObject(hObject, pObject))
      {
        pObject->SendMessageRecursive(msg);
      }
    }

    m_State = State::Running;
    m_uiStateFrames = 0;
  }
}

void ezBenchmarkRunner::AfterPresent()
{
  const ezTime now = ezTime::Now();

  switch (m_State)
  {
    case State::WaitForScene:
    case State::Starting:
    case State::Done:
      break;

    case State::Warmup:
    {
      if (++m_uiStateFrames < WARMUP_FRAMES)
        break;

      if (m_bMeasuredRun)
      {
        // at the end of a frame, so that the trace contains the start time of the next frame
        BeginMeasurement();
        m_LastFrameEnd = now;
      }

      m_State = State::Starting;
      break;
    }

    case State::Running:
    {
      ++m_uiStateFrames;

      if (m_bMeasuredRun)
      {
        RecordStatsRow(now);
      }

      const ezUInt32 uiRegistered = ezBenchmark::GetNumRegisteredSequences();
      const ezUInt32 uiFinished = ezBenchmark::GetNumFinishedSequences();

      if (uiRegistered > 0 && uiFinished >= uiRegistered)
      {
        EndRun("SequencesFinished");
      }
      else if (m_Settings.m_uiMaxFrames > 0 && m_uiStateFrames >= m_Settings.m_uiMaxFrames)
      {
        if (uiRegistered > 0)
        {
          ezLog::Warning("Benchmark: only {} of {} sequences finished within the limit of {} frames.", uiFinished, uiRegistered, m_Settings.m_uiMaxFrames);
        }

        EndRun("FrameLimit");
      }
      else if (uiRegistered == 0 && m_Settings.m_uiMaxFrames == 0)
      {
        Fail("Nothing in the scene registered a benchmark sequence when ezMsgBenchmarkStart was received, and no '-benchmarkframes' limit was given.");
      }
      break;
    }

    case State::Flushing:
    {
      if (++m_uiStateFrames >= FLUSH_FRAMES)
      {
        Finish();
      }
      break;
    }
  }
}

void ezBenchmarkRunner::BeginMeasurement()
{
  ezProfilingSystem::Clear();
  ezProfilingSystem::SetUnboundedRecording(true);

  EZ_LOCK(m_StatsMutex);
  m_StatsRows.Clear();
  m_StatColumns.Clear();
  m_SkippedStats.Clear();
  for (auto it : m_StatValues)
  {
    it.Value().m_uiColumn = ezInvalidIndex;
  }

  m_uiStartFrame = ezProfilingSystem::GetFrameCount() + 1;
  m_StartTime = ezTime::Now();
}

void ezBenchmarkRunner::RecordStatsRow(ezTime now)
{
  const ezTime simTime = GetSimTime();

  EZ_LOCK(m_StatsMutex);

  StatsRow& row = m_StatsRows.ExpandAndGetRef();
  row.m_uiFrame = m_uiStateFrames - 1;
  row.m_fTime = (now - m_StartTime).GetSeconds();
  row.m_fFrameTimeMs = (now - m_LastFrameEnd).GetMilliseconds();
  row.m_fSimTime = (simTime - m_SimStartTime).GetSeconds();
  m_LastFrameEnd = now;

  for (auto it : m_StatValues)
  {
    StatValue& value = it.Value();
    if (value.m_bNonNumeric)
    {
      m_SkippedStats.Insert(it.Key());
    }

    if (value.m_bValid && value.m_uiColumn == ezInvalidIndex)
    {
      value.m_uiColumn = m_StatColumns.GetCount();
      m_StatColumns.PushBack(it.Key());
    }
  }

  row.m_Values.SetCount(m_StatColumns.GetCount(), ezMath::NaN<double>());

  for (auto it : m_StatValues)
  {
    const StatValue& value = it.Value();
    if (value.m_bValid)
    {
      row.m_Values[value.m_uiColumn] = value.m_fValue;
    }
  }
}

void ezBenchmarkRunner::EndRun(ezStringView sReason)
{
  m_uiNumSequences = ezBenchmark::GetNumRegisteredSequences();
  ezBenchmark::EndRun();

  if (!m_bMeasuredRun)
  {
    m_uiDryRunFrames = m_uiStateFrames;
    ezLog::Info("Benchmark: dry run finished after {} frames ({}), reloading the scene.", m_uiStateFrames, sReason);

    ezGameState* pGameState = ezGameState::GetActiveGameState();
    if (pGameState == nullptr || pGameState->ReloadScene().Failed())
    {
      Fail("The scene can't be reloaded for the measured run. The game state has to load its scene with ezGameState::LoadScene().");
      return;
    }

    m_pPreviousRunWorld = m_pWorld;
    m_pWorld = nullptr;
    m_bMeasuredRun = true;
    m_State = State::WaitForScene;
    return;
  }

  m_uiMeasuredFrames = m_uiStateFrames;
  m_uiEndFrame = ezProfilingSystem::GetFrameCount();
  m_EndTime = ezTime::Now();
  m_SimDuration = GetSimTime() - m_SimStartTime;
  m_sEndReason = sReason;

  ezLog::Info("Benchmark: measured run finished after {} frames ({}).", m_uiMeasuredFrames, sReason);

  m_State = State::Flushing;
  m_uiStateFrames = 0;
}

void ezBenchmarkRunner::Finish()
{
  m_State = State::Done;

  ezProfilingSystem::ProfilingData profilingData;
  ezProfilingSystem::Capture(profilingData);
  ezProfilingSystem::SetUnboundedRecording(false);

  ezStringBuilder sPath;
  bool bSuccess = true;

  sPath.SetPath(m_Settings.m_sOutputFolder, "Profiling.json");
  bSuccess &= ezProfilingUtils::SaveProfilingCapture(profilingData, sPath).Succeeded();
  profilingData.Clear();

  sPath.SetPath(m_Settings.m_sOutputFolder, "Stats.csv");
  if (WriteStatsCsv(sPath).Failed())
  {
    ezLog::Error("Benchmark: could not write '{}'.", sPath);
    bSuccess = false;
  }

  sPath.SetPath(m_Settings.m_sOutputFolder, "Benchmark.json");
  if (WriteBenchmarkJson(sPath).Failed())
  {
    ezLog::Error("Benchmark: could not write '{}'.", sPath);
    bSuccess = false;
  }

  if (bSuccess)
  {
    ezLog::Success("Benchmark: results written to '{}'.", m_Settings.m_sOutputFolder);
  }
  else if (m_pApp->GetReturnCode() == 0)
  {
    m_pApp->SetReturnCode(BENCHMARK_FAILED_RETURN_CODE);
  }

  m_pApp->QuitApplication();
}

void ezBenchmarkRunner::Fail(ezStringView sReason)
{
  ezLog::Error("Benchmark failed: {}", sReason);

  m_bFailed = true;
  m_sEndReason = sReason;
  m_State = State::Done;
  ezBenchmark::EndRun();
  ezProfilingSystem::SetUnboundedRecording(false);

  ezStringBuilder sPath;
  sPath.SetPath(m_Settings.m_sOutputFolder, "Benchmark.json");
  WriteBenchmarkJson(sPath).IgnoreResult();

  m_pApp->SetReturnCode(BENCHMARK_FAILED_RETURN_CODE);
  m_pApp->QuitApplication();
}

ezResult ezBenchmarkRunner::WriteStatsCsv(ezStringView sPath) const
{
  EZ_LOCK(m_StatsMutex);

  ezStringBuilder sCsv;
  sCsv.Append("Frame,Time,FrameTimeMs,SimTime");
  for (const ezString& sColumn : m_StatColumns)
  {
    sCsv.Append(",");
    AppendCsvString(sCsv, sColumn);
  }
  sCsv.Append("\n");

  for (const StatsRow& row : m_StatsRows)
  {
    sCsv.AppendFormat("{}", row.m_uiFrame);
    sCsv.Append(",");
    AppendCsvNumber(sCsv, row.m_fTime);
    sCsv.Append(",");
    AppendCsvNumber(sCsv, row.m_fFrameTimeMs);
    sCsv.Append(",");
    AppendCsvNumber(sCsv, row.m_fSimTime);

    for (ezUInt32 i = 0; i < m_StatColumns.GetCount(); ++i)
    {
      sCsv.Append(",");
      if (i < row.m_Values.GetCount())
      {
        AppendCsvNumber(sCsv, row.m_Values[i]);
      }
    }

    sCsv.Append("\n");
  }

  return WriteToFile(sPath, ezArrayPtr<const ezUInt8>(reinterpret_cast<const ezUInt8*>(sCsv.GetData()), sCsv.GetElementCount()));
}

ezResult ezBenchmarkRunner::WriteBenchmarkJson(ezStringView sPath) const
{
  ezContiguousMemoryStreamStorage storage;
  ezMemoryStreamWriter memoryWriter(&storage);

  ezStandardJSONWriter json;
  json.SetOutputStream(&memoryWriter);

  json.BeginObject();
  json.AddVariableUInt32("FormatVersion", BENCHMARK_FORMAT_VERSION);

  {
    const ezDateTime dt = ezDateTime::MakeFromTimestamp(ezTimestamp::CurrentTimestamp());
    ezStringBuilder sDate;
    sDate.SetFormat("{}-{}-{}T{}:{}:{}Z", dt.GetYear(), ezArgU(dt.GetMonth(), 2, true), ezArgU(dt.GetDay(), 2, true), ezArgU(dt.GetHour(), 2, true), ezArgU(dt.GetMinute(), 2, true), ezArgU(dt.GetSecond(), 2, true));
    json.AddVariableString("Date", sDate);
  }

  {
    json.BeginArray("CommandLine");
    const ezCommandLineUtils* pCmd = ezCommandLineUtils::GetGlobalInstance();
    for (ezUInt32 i = 0; i < pCmd->GetParameterCount(); ++i)
    {
      json.WriteString(pCmd->GetParameter(i));
    }
    json.EndArray();
  }

  json.AddVariableString("Application", m_pApp->GetApplicationName());
  json.AddVariableString("Project", m_pApp->m_sAppProjectPath);

  {
    const ezSystemInformation& sysInfo = ezSystemInformation::Get();
    json.BeginObject("System");
    json.AddVariableString("Platform", sysInfo.GetPlatformName());
    json.AddVariableString("BuildConfiguration", sysInfo.GetBuildConfiguration());
    json.AddVariableString("HostName", sysInfo.GetHostName());
    json.AddVariableUInt32("CPUCores", sysInfo.GetCPUCoreCount());
    json.AddVariableUInt64("MainMemory", sysInfo.GetInstalledMainMemory());
    json.EndObject();
  }

  {
    json.BeginObject("Renderer");
    json.AddVariableString("API", ezGameApplication::GetActiveRenderer());
    if (ezGALDevice* pDevice = ezGALDevice::GetDefaultDevice())
    {
      json.AddVariableString("Adapter", pDevice->GetCapabilities().m_sAdapterName);
    }

    if (ezGameState* pGameState = ezGameState::GetActiveGameState())
    {
      if (ezView* pView = pGameState->GetMainView())
      {
        const ezRectFloat& viewport = pView->GetViewport();
        json.AddVariableUInt32("Width", static_cast<ezUInt32>(viewport.width));
        json.AddVariableUInt32("Height", static_cast<ezUInt32>(viewport.height));
      }
    }

    json.AddVariableFloat("RenderScale", ezGameApplication::cvar_AppRenderScale);
    json.AddVariableBool("VSync", ezGameApplication::cvar_AppVSync);
    json.EndObject();
  }

  {
    json.BeginObject("Settings");
    json.AddVariableDouble("FixedTimeStep", m_Settings.m_FixedTimeStep.GetSeconds());
    json.AddVariableUInt64("Seed", m_Settings.m_uiSeed);
    json.AddVariableUInt32("MaxFrames", m_Settings.m_uiMaxFrames);

    ezCVar* pDiscardThreshold = ezCVar::FindCVarByName("Profiling.DiscardThresholdMS");
    if (pDiscardThreshold != nullptr && pDiscardThreshold->GetType() == ezCVarType::Float)
    {
      json.AddVariableFloat("ProfilingDiscardThresholdMS", static_cast<ezCVarFloat*>(pDiscardThreshold)->GetValue());
    }
    json.EndObject();
  }

  {
    json.BeginObject("Result");
    json.AddVariableString("Status", m_bFailed ? "Failed" : "Success");
    json.AddVariableString("EndReason", m_sEndReason);
    json.AddVariableUInt32("DryRunFrames", m_uiDryRunFrames);
    json.AddVariableUInt32("MeasuredFrames", m_uiMeasuredFrames);
    json.AddVariableUInt64("StartFrame", m_uiStartFrame);
    json.AddVariableUInt64("EndFrame", m_uiEndFrame);
    json.AddVariableUInt32("Sequences", m_uiNumSequences);
    json.AddVariableDouble("RealDuration", (m_EndTime - m_StartTime).GetSeconds());
    json.AddVariableDouble("SimDuration", m_SimDuration.GetSeconds());
    json.EndObject();
  }

  {
    EZ_LOCK(m_StatsMutex);

    json.BeginArray("StatsColumns");
    for (const ezString& sColumn : m_StatColumns)
    {
      json.WriteString(sColumn);
    }
    json.EndArray();

    json.BeginArray("SkippedStats");
    for (const ezString& sStat : m_SkippedStats)
    {
      json.WriteString(sStat);
    }
    json.EndArray();
  }

  json.EndObject();

  if (json.HadWriteError())
    return EZ_FAILURE;

  return WriteToFile(sPath, ezArrayPtr<const ezUInt8>(storage.GetData(), storage.GetStorageSize32()));
}

#endif
