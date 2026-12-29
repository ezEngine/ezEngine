#include <McpPlugin/McpPluginPCH.h>

#include <McpPlugin/Tools/McpPerfTool.h>

#include <Mcp/McpJson.h>
#include <Mcp/McpJsonWriter.h>

#include <Foundation/Configuration/CVar.h>
#include <Foundation/IO/MemoryStream.h>
#include <Foundation/IO/OSFile.h>

// clang-format off
EZ_BEGIN_DYNAMIC_REFLECTED_TYPE(ezMcpPerfTool, 1, ezRTTIDefaultAllocator<ezMcpPerfTool>)
EZ_END_DYNAMIC_REFLECTED_TYPE;
// clang-format on

namespace
{
  /// The profiling system remembers 120 * 60 frame start times, and a few are needed beyond the measured span.
  constexpr ezUInt32 c_uiPerfToolMaxFrames = 7190;

  /// How many frames to let pass after the measured span, because GPU timestamps are read back late.
  constexpr ezUInt32 c_uiPerfToolGpuLag = 8;

  // the sizes of the ring buffers in ezProfilingSystem, which it doesn't expose
  constexpr ezUInt32 c_uiPerfToolMainThreadCapacity = 4 * 1024 * 1024 / sizeof(ezProfilingSystem::CPUScope);
  constexpr ezUInt32 c_uiPerfToolThreadCapacity = 1024 * 1024 / sizeof(ezProfilingSystem::CPUScope);
  constexpr ezUInt32 c_uiPerfToolGpuCapacity = 1024 * 1024 / sizeof(ezProfilingSystem::GPUScope);

  struct PerfToolScope
  {
    ezTime m_Begin;
    ezTime m_End;
    ezStringView m_sName;
    double m_fSelfMs = 0;
    ezUInt32 m_uiIndex = 0;
    bool m_bTopLevel = false;
    bool m_bRecursion = false; ///< a scope of the same name surrounds this one
  };

  struct PerfToolStat
  {
    ezString m_sName;
    double m_fMs = 0;
    double m_fSelfMs = 0;
    double m_fMaxMs = 0;
    ezUInt32 m_uiCalls = 0;
    double m_fCurrentFrameMs = 0;
    ezUInt32 m_uiCurrentFrame = ezInvalidIndex;
  };

  struct PerfToolGroup
  {
    ezString m_sName;
    ezUInt32 m_uiThreads = 0;
    ezUInt32 m_uiFirstCoveredFrame = 0;
    double m_fBusyMs = 0;
    ezHashTable<ezString, ezUInt32> m_Lookup;
    ezDynamicArray<PerfToolStat> m_Stats;
    ezDynamicArray<ezUInt32> m_Buffers;
  };

  PerfToolStat& PerfToolGetStat(ezHashTable<ezString, ezUInt32>& ref_lookup, ezDynamicArray<PerfToolStat>& ref_stats, ezStringView sName)
  {
    ezUInt32 uiIndex = 0;
    if (!ref_lookup.TryGetValue(sName, uiIndex))
    {
      uiIndex = ref_stats.GetCount();
      ref_stats.ExpandAndGetRef().m_sName = sName;
      ref_lookup.Insert(sName, uiIndex);
    }

    return ref_stats[uiIndex];
  }

  /// Some scopes carry a running number, which would make every frame a scope of its own.
  ezStringView PerfToolScopeName(const char* szName)
  {
    ezStringView sName(szName);
    for (const char* szPrefix : {"UPDATE FRAME", "RENDER FRAME"})
    {
      if (sName.StartsWith(szPrefix))
        return szPrefix;
    }

    return sName;
  }

  /// Sorts the scopes of one thread by start time and derives the nesting: self time, top level and recursion.
  void PerfToolResolveNesting(ezDynamicArray<PerfToolScope>& ref_scopes)
  {
    // scopes are recorded when they end, so of two identical spans the later one is the outer one
    ref_scopes.Sort([](const PerfToolScope& a, const PerfToolScope& b)
      {
        if (a.m_Begin != b.m_Begin)
          return a.m_Begin < b.m_Begin;
        if (a.m_End != b.m_End)
          return a.m_End > b.m_End;
        return a.m_uiIndex > b.m_uiIndex; });

    ezHybridArray<ezUInt32, 64> stack;
    for (ezUInt32 i = 0; i < ref_scopes.GetCount(); ++i)
    {
      PerfToolScope& scope = ref_scopes[i];
      while (!stack.IsEmpty() && (ref_scopes[stack.PeekBack()].m_End < scope.m_End || ref_scopes[stack.PeekBack()].m_End <= scope.m_Begin))
      {
        stack.PopBack();
      }

      const double fMs = (scope.m_End - scope.m_Begin).GetMilliseconds();
      scope.m_fSelfMs += fMs;
      scope.m_bTopLevel = stack.IsEmpty();

      if (!stack.IsEmpty())
      {
        ref_scopes[stack.PeekBack()].m_fSelfMs -= fMs;

        for (ezUInt32 uiOuter : stack)
        {
          scope.m_bRecursion = scope.m_bRecursion || ref_scopes[uiOuter].m_sName == scope.m_sName;
        }
      }

      stack.PushBack(i);
    }
  }

  /// The index of the frame that contains the given time. frameStarts has one entry more than there are frames.
  ezUInt32 PerfToolFindFrame(ezArrayPtr<const ezTime> frameStarts, ezTime time)
  {
    ezUInt32 uiLow = 0;
    ezUInt32 uiHigh = frameStarts.GetCount() - 1;
    while (uiLow + 1 < uiHigh)
    {
      const ezUInt32 uiMid = (uiLow + uiHigh) / 2;
      if (frameStarts[uiMid] <= time)
        uiLow = uiMid;
      else
        uiHigh = uiMid;
    }

    return uiLow;
  }

  void PerfToolAddMs(ezMcpJsonWriter& ref_writer, ezStringView sName, double fMs)
  {
    ref_writer.AddVariableDouble(sName, ezMath::Round(fMs * 1000.0) / 1000.0);
  }
} // namespace

ezMcpPerfTool::~ezMcpPerfTool()
{
  OnDeactivate();
}

void ezMcpPerfTool::OnDeactivate()
{
  Reset();
}

void ezMcpPerfTool::Reset()
{
  if (m_Subscription != 0)
  {
    if (ezGameApplicationBase* pApp = ezGameApplicationBase::GetGameApplicationBaseInstance())
    {
      pApp->m_ExecutionEvents.RemoveEventHandler(m_Subscription);
    }

    m_Subscription = 0;
  }

  m_bWaiting = false;
  m_pCapture.Clear();
}

void ezMcpPerfTool::GetSupportedTools(ezDynamicArray<ezMcpToolDesc>& out_tools) const
{
  ezMcpToolDesc& desc = out_tools.ExpandAndGetRef();
  desc.m_sName = "perf_capture";
  desc.m_sDescription =
    "Lets the game run for some frames and reports where the time went: frame time avg/median/p95/max and fps (real frame times), "
    "CPU scopes per thread (ms = inclusive, selfMs = exclusive, both averaged per frame; worker threads of one kind are merged, so "
    "their ms can exceed the frame time), GPU scopes (avg and max ms per frame) and the slowest frame. Blocks until done.\n"
    "Pitfalls: with 'vsync' true the frame times are capped by the display, turn App.VSync off (cvar_set) to measure. Scopes "
    "shorter than the discard threshold (CVar Profiling.DiscardThresholdMS, default 0.1 ms) are not recorded at all: their time "
    "shows up as selfMs of the parent and many small calls are invisible. Scopes include waiting (e.g. the GPU scope "
    "'RENDER FRAME' covers the frame including idle time), so look at the leaf passes and waits for the real cost. A busy thread's history can be shorter than the span, "
    "then 'coveredFrames' says how many of the last frames its averages are over. Does not modify the game.";
  desc.m_sInputSchema = R"({"type":"object","properties":{)"
                        R"("frames":{"type":"number","description":"How many frames to measure. Default 60, at most 7190."},)"
                        R"("top":{"type":"number","description":"Scopes per thread (and for GPU and slowest frame), by inclusive time. Default 15, at most 200."},)"
                        R"("contains":{"type":"string","description":"Only scopes whose name contains this, case insensitive."},)"
                        R"("minMs":{"type":"number","description":"Only scopes with at least this many ms per frame."},)"
                        R"("thread":{"type":"string","description":"Only threads whose name contains this, e.g. 'Main', 'Short Task'. 'GPU' selects only the GPU."},)"
                        R"("path":{"type":"string","description":"Also write everything the profiling system holds (not only the measured span) to this absolute path as Chrome tracing JSON."},)"
                        R"("timeout":{"type":"number","description":"Give up after this many real seconds. Default 30 plus 0.1 per frame."})"
                        R"(}})";
}

void ezMcpPerfTool::Execute(ezStringView sToolName, const ezVariantDictionary& arguments, ezMcpToolResult& out_result)
{
  EZ_IGNORE_UNUSED(sToolName);

  if (!m_bWaiting)
  {
#if EZ_DISABLED(EZ_USE_PROFILING)
    out_result.SetError("This build has profiling disabled.");
    return;
#else
    const ezInt64 iFrames = ezMcpJson::GetInt(arguments, "frames", 60);
    const ezInt64 iTop = ezMcpJson::GetInt(arguments, "top", 15);
    if (iFrames < 1 || iFrames > c_uiPerfToolMaxFrames)
    {
      out_result.SetError("'frames' must be between 1 and 7190.");
      return;
    }
    if (iTop < 1 || iTop > 200)
    {
      out_result.SetError("'top' must be between 1 and 200.");
      return;
    }

    const double fMinMs = ezMcpJson::GetDouble(arguments, "minMs", 0.0);
    if (!(fMinMs >= 0.0))
    {
      out_result.SetError("'minMs' must be a non-negative number.");
      return;
    }

    if (arguments.Contains("path"))
    {
      ezStringBuilder sPath = ezMcpJson::GetString(arguments, "path");
      sPath.MakeCleanPath();
      if (sPath.IsEmpty() || !ezPathUtils::IsAbsolutePath(sPath))
      {
        out_result.SetError("'path' must be an absolute file path.");
        return;
      }
    }

    const double fDefaultTimeout = 30.0 + iFrames * 0.1;
    const double fTimeout = ezMcpJson::GetDouble(arguments, "timeout", fDefaultTimeout);
    if (!(fTimeout > 0.0 && fTimeout <= 3600.0))
    {
      out_result.SetError("'timeout' must be greater than 0 and at most 3600 seconds.");
      return;
    }

    ezGameApplicationBase* pApp = ezGameApplicationBase::GetGameApplicationBaseInstance();
    if (pApp == nullptr)
    {
      out_result.SetError("There is no game application, so there are no frames to measure.");
      return;
    }

    // the current frame has partly passed, so measuring starts with the next one
    m_uiFrames = static_cast<ezUInt32>(iFrames);
    m_uiFirstFrame = ezProfilingSystem::GetFrameCount() + 1;
    m_uiCaptureFrame = m_uiFirstFrame + m_uiFrames + c_uiPerfToolGpuLag;
    m_WaitStarted = ezTime::Now();
    m_WaitTimeout = ezTime::MakeFromSeconds(fTimeout);
    m_bWaiting = true;
    m_Subscription = pApp->m_ExecutionEvents.AddEventHandler(ezMakeDelegate(&ezMcpPerfTool::ExecutionEventHandler, this));

    out_result.m_bNotFinished = true;
    return;
#endif
  }

  if (m_pCapture != nullptr)
  {
    Evaluate(arguments, out_result);
    Reset();
    return;
  }

  if (ezTime::Now() - m_WaitStarted < m_WaitTimeout)
  {
    out_result.m_bNotFinished = true;
    return;
  }

  ezStringBuilder sError;
  sError.SetFormat("Timed out: only {} of {} frames passed. The game is not producing frames fast enough, or not at all (see game_wait).",
    ezProfilingSystem::GetFrameCount() - ezMath::Min(ezProfilingSystem::GetFrameCount(), m_uiFirstFrame), m_uiFrames);
  out_result.SetError(sError);
  Reset();
}

void ezMcpPerfTool::ExecutionEventHandler(const ezGameApplicationExecutionEvent& e)
{
  // Captured here because at this point the frame's update and rendering are done, so the buffers of the
  // main thread and the GPU are not being written while they are copied.
  if (e.m_Type != ezGameApplicationExecutionEvent::Type::BeforePresent || !m_bWaiting || m_pCapture != nullptr)
    return;

  if (ezProfilingSystem::GetFrameCount() >= m_uiCaptureFrame)
  {
    m_pCapture = EZ_DEFAULT_NEW(ezProfilingSystem::ProfilingData);
    ezProfilingSystem::Capture(*m_pCapture);
  }
}

void ezMcpPerfTool::Evaluate(const ezVariantDictionary& arguments, ezMcpToolResult& out_result) const
{
  const ezProfilingSystem::ProfilingData& data = *m_pCapture;

  const ezUInt32 uiTop = static_cast<ezUInt32>(ezMcpJson::GetInt(arguments, "top", 15));
  const double fMinMs = ezMcpJson::GetDouble(arguments, "minMs", 0.0);
  const ezString sContains = ezMcpJson::GetString(arguments, "contains");
  const ezString sThread = ezMcpJson::GetString(arguments, "thread");

  // frame start times: the last one belongs to the current frame
  const ezInt64 iFirst = static_cast<ezInt64>(data.m_FrameStartTimes.GetCount()) - 1 - static_cast<ezInt64>(data.m_uiFrameCount - m_uiFirstFrame);
  if (iFirst < 0 || iFirst + m_uiFrames >= data.m_FrameStartTimes.GetCount())
  {
    out_result.SetError("The profiling system no longer has the frame times of the measured span (its data was cleared, e.g. by a plugin reload). Try again.");
    return;
  }

  const ezArrayPtr<const ezTime> frameStarts = data.m_FrameStartTimes.GetArrayPtr().GetSubArray(static_cast<ezUInt32>(iFirst), m_uiFrames + 1);
  const ezTime tStart = frameStarts[0];
  const ezTime tEnd = frameStarts[m_uiFrames];

  ezDynamicArray<double> frameMs;
  ezUInt32 uiSlowest = 0;
  double fTotalMs = 0;
  for (ezUInt32 i = 0; i < m_uiFrames; ++i)
  {
    const double fMs = (frameStarts[i + 1] - frameStarts[i]).GetMilliseconds();
    frameMs.PushBack(fMs);
    fTotalMs += fMs;
    if (fMs > frameMs[uiSlowest])
      uiSlowest = i;
  }

  const double fSlowestMs = frameMs[uiSlowest];
  frameMs.Sort();

  ezMcpJsonWriter writer;
  writer.BeginObject();
  writer.AddVariableUInt32("frames", m_uiFrames);

  writer.BeginObject("frameTimeMs");
  PerfToolAddMs(writer, "avg", fTotalMs / m_uiFrames);
  PerfToolAddMs(writer, "median", (frameMs[(m_uiFrames - 1) / 2] + frameMs[m_uiFrames / 2]) * 0.5);
  PerfToolAddMs(writer, "p95", frameMs[(m_uiFrames * 95 + 99) / 100 - 1]);
  PerfToolAddMs(writer, "max", fSlowestMs);
  writer.EndObject();
  PerfToolAddMs(writer, "fps", fTotalMs > 0 ? 1000.0 * m_uiFrames / fTotalMs : 0.0);
  PerfToolAddMs(writer, "spanSeconds", fTotalMs / 1000.0);

  ezCVar* pVSync = ezCVar::FindCVarByName("App.VSync");
  if (pVSync != nullptr && pVSync->GetType() == ezCVarType::Bool)
  {
    writer.AddVariableBool("vsync", static_cast<ezCVarBool*>(pVSync)->GetValue());
  }

  ezCVar* pThreshold = ezCVar::FindCVarByName("Profiling.DiscardThresholdMS");
  if (pThreshold != nullptr && pThreshold->GetType() == ezCVarType::Float)
  {
    PerfToolAddMs(writer, "discardThresholdMs", static_cast<ezCVarFloat*>(pThreshold)->GetValue());
  }

  // group the threads
  ezDynamicArray<PerfToolGroup> groups;
  {
    ezHashTable<ezUInt64, ezString> threadNames;
    for (const auto& info : data.m_ThreadInfos)
    {
      threadNames[info.m_uiThreadId] = info.m_sName;
    }

    for (ezUInt32 b = 0; b < data.m_AllEventBuffers.GetCount(); ++b)
    {
      const ezUInt64 uiThreadId = data.m_AllEventBuffers[b].m_uiThreadId;

      ezStringBuilder sName;
      ezString sFullName;
      if (threadNames.TryGetValue(uiThreadId, sFullName))
        sName = sFullName;
      else
        sName.SetFormat("Thread {}", uiThreadId);

      // 'Short Task 3' -> 'Short Task'
      while (!sName.IsEmpty() && (sName.GetView().EndsWith(" ") || ezStringUtils::IsDecimalDigit(sName.GetData()[sName.GetElementCount() - 1])))
      {
        sName.Shrink(0, 1);
      }

      PerfToolGroup* pGroup = nullptr;
      for (PerfToolGroup& group : groups)
      {
        if (group.m_sName == sName)
          pGroup = &group;
      }
      if (pGroup == nullptr)
      {
        pGroup = &groups.ExpandAndGetRef();
        pGroup->m_sName = sName;
      }

      pGroup->m_Buffers.PushBack(b);
      ++pGroup->m_uiThreads;
    }
  }

  struct SlowScope
  {
    ezString m_sThread;
    ezString m_sName;
    double m_fMs;
    double m_fSelfMs;
  };
  ezDynamicArray<SlowScope> slowScopes;

  auto PassesNameFilter = [&sContains](ezStringView sName)
  { return sContains.IsEmpty() || sName.FindSubString_NoCase(sContains) != nullptr; };

  writer.BeginArray("threads");
  for (PerfToolGroup& group : groups)
  {
    if (!sThread.IsEmpty() && group.m_sName.FindSubString_NoCase(sThread) == nullptr)
      continue;

    // a full ring buffer has dropped old scopes, so only frames after its oldest entry are complete
    for (ezUInt32 b : group.m_Buffers)
    {
      const auto& events = data.m_AllEventBuffers[b].m_Data;
      const ezUInt32 uiCapacity = group.m_sName == "Main Thread" ? c_uiPerfToolMainThreadCapacity : c_uiPerfToolThreadCapacity;
      if (events.GetCount() < uiCapacity)
        continue;

      ezUInt32 uiFirstCovered = 0;
      while (uiFirstCovered < m_uiFrames && frameStarts[uiFirstCovered] < events[0].m_EndTime)
      {
        ++uiFirstCovered;
      }
      group.m_uiFirstCoveredFrame = ezMath::Max(group.m_uiFirstCoveredFrame, uiFirstCovered);
    }

    const ezUInt32 uiCovered = m_uiFrames - group.m_uiFirstCoveredFrame;

    ezHashTable<ezString, ezUInt32> slowLookup;
    ezDynamicArray<PerfToolStat> slowStats;

    for (ezUInt32 b : group.m_Buffers)
    {
      const auto& events = data.m_AllEventBuffers[b].m_Data;

      ezDynamicArray<PerfToolScope> scopes;
      for (ezUInt32 i = 0; i < events.GetCount(); ++i)
      {
        const auto& e = events[i];
        if (e.m_BeginTime < frameStarts[group.m_uiFirstCoveredFrame] || e.m_BeginTime >= tEnd || e.m_EndTime < e.m_BeginTime)
          continue;

        PerfToolScope& scope = scopes.ExpandAndGetRef();
        scope.m_Begin = e.m_BeginTime;
        scope.m_End = e.m_EndTime;
        scope.m_sName = PerfToolScopeName(e.m_szName);
        scope.m_uiIndex = i;
      }

      PerfToolResolveNesting(scopes);

      for (const PerfToolScope& scope : scopes)
      {
        const double fMs = (scope.m_End - scope.m_Begin).GetMilliseconds();
        if (scope.m_bTopLevel)
          group.m_fBusyMs += fMs;

        if (!PassesNameFilter(scope.m_sName))
          continue;

        PerfToolStat& stat = PerfToolGetStat(group.m_Lookup, group.m_Stats, scope.m_sName);
        stat.m_fMs += scope.m_bRecursion ? 0.0 : fMs;
        stat.m_fSelfMs += scope.m_fSelfMs;
        stat.m_fMaxMs = ezMath::Max(stat.m_fMaxMs, fMs);
        ++stat.m_uiCalls;

        if (PerfToolFindFrame(frameStarts, scope.m_Begin) == uiSlowest)
        {
          PerfToolStat& slow = PerfToolGetStat(slowLookup, slowStats, scope.m_sName);
          slow.m_fMs += scope.m_bRecursion ? 0.0 : fMs;
          slow.m_fSelfMs += scope.m_fSelfMs;
        }
      }
    }

    for (const PerfToolStat& slow : slowStats)
    {
      slowScopes.PushBack({group.m_sName, slow.m_sName, slow.m_fMs, slow.m_fSelfMs});
    }

    const double fPerFrame = uiCovered > 0 ? 1.0 / uiCovered : 0.0;

    group.m_Stats.Sort([](const PerfToolStat& a, const PerfToolStat& b)
      { return a.m_fMs > b.m_fMs; });

    writer.BeginObject();
    writer.AddVariableString("thread", group.m_sName);
    writer.AddVariableUInt32("threads", group.m_uiThreads);
    writer.AddVariableUInt32("coveredFrames", uiCovered);
    PerfToolAddMs(writer, "busyMs", group.m_fBusyMs * fPerFrame);
    writer.BeginArray("scopes");
    ezUInt32 uiWritten = 0;
    for (const PerfToolStat& stat : group.m_Stats)
    {
      if (uiWritten >= uiTop || stat.m_fMs * fPerFrame < fMinMs)
        break;

      ++uiWritten;
      writer.BeginObject();
      writer.AddVariableString("name", stat.m_sName);
      PerfToolAddMs(writer, "ms", stat.m_fMs * fPerFrame);
      PerfToolAddMs(writer, "selfMs", stat.m_fSelfMs * fPerFrame);
      PerfToolAddMs(writer, "callsPerFrame", stat.m_uiCalls * fPerFrame);
      PerfToolAddMs(writer, "maxCallMs", stat.m_fMaxMs);
      writer.EndObject();
    }
    writer.EndArray();
    writer.EndObject();
  }
  writer.EndArray();

  // GPU: the frames are the GPU's own, delimited by the outermost scope that occurs once per frame
  writer.BeginArray("gpu");
  for (ezUInt32 uiGpu = 0; uiGpu < data.m_GPUScopes.GetCount(); ++uiGpu)
  {
    if (!sThread.IsEmpty() && ezStringView("GPU").FindSubString_NoCase(sThread) == nullptr)
      break;

    const auto& events = data.m_GPUScopes[uiGpu];

    // a full ring buffer has lost the start of the span
    ezTime tFrom = tStart;
    if (events.GetCount() >= c_uiPerfToolGpuCapacity)
      tFrom = ezMath::Max(tFrom, events[0].m_BeginTime);

    ezDynamicArray<PerfToolScope> scopes;
    for (ezUInt32 i = 0; i < events.GetCount(); ++i)
    {
      const auto& e = events[i];
      if (e.m_BeginTime < tFrom || e.m_BeginTime >= tEnd || e.m_EndTime < e.m_BeginTime)
        continue;

      PerfToolScope& scope = scopes.ExpandAndGetRef();
      scope.m_Begin = e.m_BeginTime;
      scope.m_End = e.m_EndTime;
      scope.m_sName = PerfToolScopeName(e.m_szName);
      scope.m_uiIndex = i;
    }

    if (scopes.IsEmpty())
      continue;

    PerfToolResolveNesting(scopes);

    ezHashTable<ezString, ezUInt32> rootLookup;
    ezDynamicArray<PerfToolStat> roots;
    for (const PerfToolScope& scope : scopes)
    {
      if (scope.m_bTopLevel)
        ++PerfToolGetStat(rootLookup, roots, scope.m_sName).m_uiCalls;
    }

    // roots are in order of first occurrence, so of equally good ones the earliest wins
    const PerfToolStat* pAnchor = &roots[0];
    for (const PerfToolStat& root : roots)
    {
      if (ezMath::Abs(static_cast<ezInt64>(root.m_uiCalls) - m_uiFrames) < ezMath::Abs(static_cast<ezInt64>(pAnchor->m_uiCalls) - m_uiFrames))
        pAnchor = &root;
    }

    ezDynamicArray<ezTime> gpuFrameStarts;
    for (const PerfToolScope& scope : scopes)
    {
      if (scope.m_bTopLevel && pAnchor->m_sName == scope.m_sName)
        gpuFrameStarts.PushBack(scope.m_Begin);
    }
    const ezUInt32 uiGpuFrames = gpuFrameStarts.GetCount();
    gpuFrameStarts.PushBack(ezTime::MakeFromHours(1000000));

    ezHashTable<ezString, ezUInt32> lookup;
    ezDynamicArray<PerfToolStat> stats;
    ezDynamicArray<double> busyPerFrame;
    busyPerFrame.SetCount(uiGpuFrames);

    for (const PerfToolScope& scope : scopes)
    {
      if (scope.m_Begin < gpuFrameStarts[0])
        continue;

      const ezUInt32 uiFrame = PerfToolFindFrame(gpuFrameStarts, scope.m_Begin);
      const double fMs = (scope.m_End - scope.m_Begin).GetMilliseconds();

      if (scope.m_bTopLevel)
        busyPerFrame[uiFrame] += fMs;

      if (!PassesNameFilter(scope.m_sName))
        continue;

      PerfToolStat& stat = PerfToolGetStat(lookup, stats, scope.m_sName);
      if (stat.m_uiCurrentFrame != uiFrame)
      {
        stat.m_uiCurrentFrame = uiFrame;
        stat.m_fCurrentFrameMs = 0;
      }

      if (!scope.m_bRecursion)
      {
        stat.m_fMs += fMs;
        stat.m_fCurrentFrameMs += fMs;
        stat.m_fMaxMs = ezMath::Max(stat.m_fMaxMs, stat.m_fCurrentFrameMs);
      }
      stat.m_fSelfMs += scope.m_fSelfMs;
      ++stat.m_uiCalls;
    }

    double fBusy = 0;
    double fBusyMax = 0;
    for (double fMs : busyPerFrame)
    {
      fBusy += fMs;
      fBusyMax = ezMath::Max(fBusyMax, fMs);
    }

    stats.Sort([](const PerfToolStat& a, const PerfToolStat& b)
      { return a.m_fMs > b.m_fMs; });

    writer.BeginObject();
    writer.AddVariableUInt32("index", uiGpu);
    writer.AddVariableUInt32("gpuFrames", uiGpuFrames);
    PerfToolAddMs(writer, "busyMs", fBusy / uiGpuFrames);
    PerfToolAddMs(writer, "maxBusyMs", fBusyMax);
    writer.BeginArray("scopes");
    ezUInt32 uiWritten = 0;
    for (const PerfToolStat& stat : stats)
    {
      if (uiWritten >= uiTop || stat.m_fMs / uiGpuFrames < fMinMs)
        break;

      ++uiWritten;
      writer.BeginObject();
      writer.AddVariableString("name", stat.m_sName);
      PerfToolAddMs(writer, "ms", stat.m_fMs / uiGpuFrames);
      PerfToolAddMs(writer, "selfMs", stat.m_fSelfMs / uiGpuFrames);
      PerfToolAddMs(writer, "maxMs", stat.m_fMaxMs);
      PerfToolAddMs(writer, "callsPerFrame", static_cast<double>(stat.m_uiCalls) / uiGpuFrames);
      writer.EndObject();
    }
    writer.EndArray();
    writer.EndObject();
  }
  writer.EndArray();

  slowScopes.Sort([](const SlowScope& a, const SlowScope& b)
    { return a.m_fMs > b.m_fMs; });

  writer.BeginObject("slowestFrame");
  writer.AddVariableUInt32("index", uiSlowest);
  PerfToolAddMs(writer, "ms", fSlowestMs);
  writer.BeginArray("scopes");
  ezUInt32 uiWritten = 0;
  for (const SlowScope& scope : slowScopes)
  {
    if (uiWritten >= uiTop || scope.m_fMs < fMinMs)
      break;

    ++uiWritten;
    writer.BeginObject();
    writer.AddVariableString("thread", scope.m_sThread);
    writer.AddVariableString("name", scope.m_sName);
    PerfToolAddMs(writer, "ms", scope.m_fMs);
    PerfToolAddMs(writer, "selfMs", scope.m_fSelfMs);
    writer.EndObject();
  }
  writer.EndArray();
  writer.EndObject();

  if (arguments.Contains("path"))
  {
    ezStringBuilder sPath = ezMcpJson::GetString(arguments, "path");
    sPath.MakeCleanPath();

    ezContiguousMemoryStreamStorage storage;
    ezMemoryStreamWriter stream(&storage);

    ezStringBuilder sFolder = sPath;
    sFolder.PathParentDirectory();

    ezOSFile file;
    bool bWritten = data.Write(stream).Succeeded() && ezOSFile::CreateDirectoryStructure(sFolder).Succeeded() &&
                    file.Open(sPath, ezFileOpenMode::Write).Succeeded();
    if (bWritten)
    {
      const ezArrayPtr<const ezUInt8> bytes = storage.GetContiguousMemoryRange(0);
      bWritten = file.Write(bytes.GetPtr(), bytes.GetCount()).Succeeded();
    }

    writer.AddVariableString(bWritten ? "traceFile" : "traceFileError", bWritten ? sPath.GetView() : ezStringView("could not write the file"));
  }

  writer.EndObject();
  out_result.m_sText = writer.GetResult();
}
