#include <FoundationTest/FoundationTestPCH.h>

#include <Foundation/IO/FileSystem/FileSystem.h>
#include <Foundation/IO/FileSystem/FileWriter.h>
#include <Foundation/Profiling/Profiling.h>
#include <Foundation/Threading/Thread.h>
#include <Foundation/Threading/ThreadUtils.h>

namespace
{
  void WriteOutProfilingCapture(const char* szFilePath)
  {
    ezStringBuilder outputPath = ezTestFramework::GetInstance()->GetAbsOutputPath();
    EZ_TEST_BOOL(ezFileSystem::AddDataDirectory(outputPath.GetData(), "test", "output", ezDataDirUsage::AllowWrites) == EZ_SUCCESS);

    ezFileWriter fileWriter;
    if (fileWriter.Open(szFilePath) == EZ_SUCCESS)
    {
      ezProfilingSystem::ProfilingData profilingData;
      ezProfilingSystem::Capture(profilingData);
      profilingData.Write(fileWriter).IgnoreResult();
      ezLog::Info("Profiling capture saved to '{0}'.", fileWriter.GetFilePathAbsolute().GetData());
    }
  }
} // namespace

EZ_CREATE_SIMPLE_TEST_GROUP(Profiling);

EZ_CREATE_SIMPLE_TEST(Profiling, Profiling)
{
  EZ_TEST_BLOCK(ezTestBlock::Enabled, "Nested scopes")
  {
    ezProfilingSystem::Clear();

    {
      EZ_PROFILE_SCOPE("Prewarm scope");
      ezThreadUtils::Sleep(ezTime::MakeFromMilliseconds(1));
    }

    ezTime endTime = ezTime::Now() + ezTime::MakeFromMilliseconds(1);

    {
      EZ_PROFILE_SCOPE("Outer scope");

      {
        EZ_PROFILE_SCOPE("Inner scope");

        while (ezTime::Now() < endTime)
        {
        }
      }
    }

    WriteOutProfilingCapture(":output/profilingScopes.json");
  }
}

namespace
{
  const ezProfilingSystem::CPUScopesBufferFlat* FindCurrentThreadScopes(const ezProfilingSystem::ProfilingData& data)
  {
    for (const auto& buffer : data.m_AllEventBuffers)
    {
      if (buffer.m_uiThreadId == (ezUInt64)ezThreadUtils::GetCurrentThreadID())
        return &buffer;
    }
    return nullptr;
  }

  void AddNumberedCpuScopes(ezUInt32 uiFirst, ezUInt32 uiCount)
  {
    for (ezUInt32 i = uiFirst; i < uiFirst + uiCount; ++i)
    {
      ezProfilingSystem::AddCPUScope("Scope", nullptr, ezTime::MakeFromMicroseconds(i), ezTime::MakeFromMicroseconds(i + 1), ezTime::MakeZero());
    }
  }

  void AddNumberedGpuScopes(ezUInt32 uiFirst, ezUInt32 uiCount)
  {
    for (ezUInt32 i = uiFirst; i < uiFirst + uiCount; ++i)
    {
      ezProfilingSystem::AddGPUScope("GPUScope", ezTime::MakeFromMicroseconds(i), ezTime::MakeFromMicroseconds(i + 1));
    }
  }

  void CheckCpuScopes(ezUInt32 uiExpectedFirst, ezUInt32 uiExpectedCount)
  {
    ezProfilingSystem::ProfilingData data;
    ezProfilingSystem::Capture(data);

    const ezProfilingSystem::CPUScopesBufferFlat* pScopes = FindCurrentThreadScopes(data);
    if (!EZ_TEST_BOOL(pScopes != nullptr))
      return;

    if (EZ_TEST_INT(pScopes->m_Data.GetCount(), uiExpectedCount) && uiExpectedCount > 0)
    {
      EZ_TEST_INT((ezInt64)ezMath::Round(pScopes->m_Data[0].m_BeginTime.GetMicroseconds()), uiExpectedFirst);
      EZ_TEST_INT((ezInt64)ezMath::Round(pScopes->m_Data.PeekBack().m_BeginTime.GetMicroseconds()), uiExpectedFirst + uiExpectedCount - 1);
    }
  }

  void CheckGpuScopes(ezUInt32 uiExpectedFirst, ezUInt32 uiExpectedCount)
  {
    ezProfilingSystem::ProfilingData data;
    ezProfilingSystem::Capture(data);

    if (EZ_TEST_BOOL(!data.m_GPUScopes.IsEmpty()))
    {
      if (EZ_TEST_INT(data.m_GPUScopes[0].GetCount(), uiExpectedCount) && uiExpectedCount > 0)
      {
        EZ_TEST_INT((ezInt64)ezMath::Round(data.m_GPUScopes[0][0].m_BeginTime.GetMicroseconds()), uiExpectedFirst);
        EZ_TEST_INT((ezInt64)ezMath::Round(data.m_GPUScopes[0].PeekBack().m_BeginTime.GetMicroseconds()), uiExpectedFirst + uiExpectedCount - 1);
      }
    }
  }

  class ConcurrentProfilingThread : public ezThread
  {
  public:
    ConcurrentProfilingThread()
      : ezThread("Concurrent Profiling")
    {
    }

    virtual ezUInt32 Run() override
    {
      m_uiThreadId = static_cast<ezUInt64>(ezThreadUtils::GetCurrentThreadID());

      while (!m_bStart)
      {
        ezThreadUtils::YieldTimeSlice();
      }

      for (ezUInt32 i = 0; i < 200 * 1024; ++i)
      {
        ezProfilingSystem::AddCPUScope("Concurrent", nullptr, ezTime::MakeFromMicroseconds(i), ezTime::MakeFromMicroseconds(i + 1), ezTime::MakeZero());

        if (i % 4096 == 0)
        {
          ezThreadUtils::YieldTimeSlice();
        }
      }

      return 0;
    }

    ezAtomicBool m_bStart = false;
    ezAtomicInteger64 m_uiThreadId = 0;
  };

} // namespace

EZ_CREATE_SIMPLE_TEST(Profiling, UnboundedRecording)
{
  constexpr ezUInt32 uiMainThreadRingCapacity = 64 * 1024;
  constexpr ezUInt32 uiGpuRingCapacity = 16 * 1024;

  ezProfilingSystem::InitializeGPUData();
  ezProfilingSystem::SetDiscardThreshold(ezTime::MakeZero());

  EZ_TEST_BLOCK(ezTestBlock::Enabled, "Ring keeps newest")
  {
    ezProfilingSystem::Clear();
    AddNumberedCpuScopes(0, uiMainThreadRingCapacity + 1000);
    CheckCpuScopes(1000, uiMainThreadRingCapacity);
  }

  EZ_TEST_BLOCK(ezTestBlock::Enabled, "Unbounded keeps everything")
  {
    ezProfilingSystem::SetUnboundedRecording(true);
    AddNumberedCpuScopes(uiMainThreadRingCapacity + 1000, 2 * uiMainThreadRingCapacity);
    CheckCpuScopes(uiMainThreadRingCapacity + 1000, 2 * uiMainThreadRingCapacity);
  }

  EZ_TEST_BLOCK(ezTestBlock::Enabled, "Disable clears unbounded data")
  {
    ezProfilingSystem::SetUnboundedRecording(false);
    CheckCpuScopes(0, 0);

    AddNumberedCpuScopes(1000 + 3 * uiMainThreadRingCapacity, 10);
    CheckCpuScopes(1000 + 3 * uiMainThreadRingCapacity, 10);
  }

  EZ_TEST_BLOCK(ezTestBlock::Enabled, "Clear")
  {
    ezProfilingSystem::SetUnboundedRecording(true);
    ezProfilingSystem::Clear();
    CheckCpuScopes(0, 0);
    AddNumberedCpuScopes(5, 3);
    CheckCpuScopes(5, 3);
    ezProfilingSystem::SetUnboundedRecording(false);
  }

  EZ_TEST_BLOCK(ezTestBlock::Enabled, "GPU ring keeps newest")
  {
    ezProfilingSystem::Clear();
    AddNumberedGpuScopes(0, uiGpuRingCapacity + 1000);
    CheckGpuScopes(1000, uiGpuRingCapacity);
  }

  EZ_TEST_BLOCK(ezTestBlock::Enabled, "Capture while recording")
  {
    ezProfilingSystem::Clear();
    ezProfilingSystem::SetUnboundedRecording(true);

    ConcurrentProfilingThread thread;
    thread.Start();
    while (thread.m_uiThreadId == 0)
    {
      ezThreadUtils::YieldTimeSlice();
    }

    thread.m_bStart = true;

    bool bCapturedWhileRunning = false;
    bool bConcurrentEventsAreContiguous = true;
    while (thread.IsRunning())
    {
      ezProfilingSystem::ProfilingData data;
      ezProfilingSystem::Capture(data);

      const ezUInt64 uiThreadId = thread.m_uiThreadId;
      for (const auto& buffer : data.m_AllEventBuffers)
      {
        if (buffer.m_uiThreadId != uiThreadId)
          continue;

        bCapturedWhileRunning = true;
        ezUInt32 uiExpectedIndex = 0;
        for (ezUInt32 i = 0; i < buffer.m_Data.GetCount(); ++i)
        {
          const auto& scope = buffer.m_Data[i];
          if (!ezStringView(scope.m_szName).IsEqual("Concurrent"))
            continue;

          if (static_cast<ezInt64>(ezMath::Round(scope.m_BeginTime.GetMicroseconds())) != static_cast<ezInt64>(uiExpectedIndex))
          {
            bConcurrentEventsAreContiguous = false;
          }
          ++uiExpectedIndex;
        }
        break;
      }
    }

    thread.Join();
    EZ_TEST_BOOL(bCapturedWhileRunning);
    EZ_TEST_BOOL(bConcurrentEventsAreContiguous);
    ezProfilingSystem::SetUnboundedRecording(false);
  }

  ezProfilingSystem::Clear();
  ezProfilingSystem::SetDiscardThreshold(ezTime::MakeFromMilliseconds(0.1));
}
