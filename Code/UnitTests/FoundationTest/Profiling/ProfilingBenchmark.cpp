#include <FoundationTest/FoundationTestPCH.h>

#include <Foundation/Profiling/Profiling.h>
#include <Foundation/Threading/Thread.h>
#include <Foundation/Threading/ThreadUtils.h>
#include <cstdio>

namespace
{
  class ScopeWriteBenchmarkThread : public ezThread
  {
  public:
    ScopeWriteBenchmarkThread(ezAtomicBool& ref_bStart, ezAtomicInteger32& ref_iReady, ezUInt32 uiScopeCount)
      : ezThread("Scope Write Benchmark")
      , m_bStart(ref_bStart)
      , m_iReady(ref_iReady)
      , m_uiScopeCount(uiScopeCount)
    {
    }

    virtual ezUInt32 Run() override
    {
      m_iReady.Increment();
      while (!m_bStart)
      {
        ezThreadUtils::YieldTimeSlice();
      }

      const ezTime beginTime = ezTime::Now();
      const ezTime scopeBegin = ezTime::MakeFromSeconds(1.0);
      const ezTime scopeEnd = ezTime::MakeFromSeconds(1.001);
      for (ezUInt32 i = 0; i < m_uiScopeCount; ++i)
      {
        ezProfilingSystem::AddCPUScope("Benchmark Scope", nullptr, scopeBegin, scopeEnd, ezTime::MakeZero());
      }

      m_Duration = ezTime::Now() - beginTime;
      return 0;
    }

    ezTime m_Duration;

  private:
    ezAtomicBool& m_bStart;
    ezAtomicInteger32& m_iReady;
    ezUInt32 m_uiScopeCount = 0;
  };

  void RunScopeWriteBenchmark(ezUInt32 uiThreadCount, ezUInt32 uiScopeCount, const char* szMode)
  {
    ezAtomicBool bStart = false;
    ezAtomicInteger32 iReady = 0;
    ezHybridArray<ezUniquePtr<ScopeWriteBenchmarkThread>, 16> threads;
    threads.Reserve(uiThreadCount);

    for (ezUInt32 i = 0; i < uiThreadCount; ++i)
    {
      threads.PushBack(EZ_DEFAULT_NEW(ScopeWriteBenchmarkThread, bStart, iReady, uiScopeCount));
      threads.PeekBack()->Start();
    }

    while (iReady != static_cast<ezInt32>(uiThreadCount))
    {
      ezThreadUtils::YieldTimeSlice();
    }

    const ezTime wallBegin = ezTime::Now();
    bStart = true;
    for (auto& thread : threads)
    {
      thread->Join();
    }
    const ezTime wallDuration = ezTime::Now() - wallBegin;

    for (ezUInt32 i = 0; i < threads.GetCount(); ++i)
    {
      std::printf("PROFILING_BENCHMARK mode=%s thread=%u scopes=%u duration_ms=%.6f\n",
        szMode, i, uiScopeCount, threads[i]->m_Duration.GetMilliseconds());
    }

    const double fTotalScopes = static_cast<double>(uiThreadCount) * uiScopeCount;
    std::printf("PROFILING_BENCHMARK_RESULT mode=%s threads=%u scopes_per_thread=%u wall_ms=%.6f scopes_per_second=%.3f\n",
      szMode, uiThreadCount, uiScopeCount, wallDuration.GetMilliseconds(), fTotalScopes / wallDuration.GetSeconds());
    std::fflush(stdout);
  }
} // namespace

EZ_CREATE_SIMPLE_TEST(Profiling, ScopeWriteBenchmark)
{
  constexpr ezUInt32 uiThreadCount = 8;
  constexpr ezUInt32 uiScopeCount = 250000;

  ezProfilingSystem::SetDiscardThreshold(ezTime::MakeZero());

  ezProfilingSystem::Clear();
  ezProfilingSystem::SetUnboundedRecording(false);
  RunScopeWriteBenchmark(uiThreadCount, uiScopeCount, "bounded");

  ezProfilingSystem::Clear();
  ezProfilingSystem::SetUnboundedRecording(true);
  RunScopeWriteBenchmark(uiThreadCount, uiScopeCount, "unbounded");
  ezProfilingSystem::SetUnboundedRecording(false);

  ezProfilingSystem::Clear();
  ezProfilingSystem::SetDiscardThreshold(ezTime::MakeFromMilliseconds(0.1));
}
