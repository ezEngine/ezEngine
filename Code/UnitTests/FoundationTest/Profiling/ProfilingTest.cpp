#include <FoundationTest/FoundationTestPCH.h>

#include <Foundation/IO/FileSystem/FileSystem.h>
#include <Foundation/IO/FileSystem/FileWriter.h>
#include <Foundation/Profiling/Profiling.h>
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

  void AddNumberedScopes(ezUInt32 uiFirst, ezUInt32 uiCount)
  {
    for (ezUInt32 i = uiFirst; i < uiFirst + uiCount; ++i)
    {
      ezProfilingSystem::AddCPUScope("Scope", nullptr, ezTime::MakeFromMicroseconds(i), ezTime::MakeFromMicroseconds(i + 1), ezTime::MakeZero());
      ezProfilingSystem::AddGPUScope("GPUScope", ezTime::MakeFromMicroseconds(i), ezTime::MakeFromMicroseconds(i + 1));
    }
  }

  void CheckScopes(ezUInt32 uiExpectedFirst, ezUInt32 uiExpectedCount, ezUInt32 uiExpectedGpuCount)
  {
    ezProfilingSystem::ProfilingData data;
    ezProfilingSystem::Capture(data);

    const ezProfilingSystem::CPUScopesBufferFlat* pScopes = FindCurrentThreadScopes(data);
    if (!EZ_TEST_BOOL(pScopes != nullptr))
      return;

    if (EZ_TEST_INT(pScopes->m_Data.GetCount(), uiExpectedCount) && uiExpectedCount > 0)
    {
      EZ_TEST_INT((ezInt64)pScopes->m_Data[0].m_BeginTime.GetMicroseconds(), uiExpectedFirst);
      EZ_TEST_INT((ezInt64)pScopes->m_Data.PeekBack().m_BeginTime.GetMicroseconds(), uiExpectedFirst + uiExpectedCount - 1);
    }

    if (EZ_TEST_BOOL(!data.m_GPUScopes.IsEmpty()))
    {
      if (EZ_TEST_INT(data.m_GPUScopes[0].GetCount(), uiExpectedGpuCount) && uiExpectedGpuCount > 0)
      {
        EZ_TEST_INT((ezInt64)data.m_GPUScopes[0].PeekBack().m_BeginTime.GetMicroseconds(), uiExpectedFirst + uiExpectedCount - 1);
      }
    }
  }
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
    AddNumberedScopes(0, uiMainThreadRingCapacity + 1000);
    CheckScopes(1000, uiMainThreadRingCapacity, uiGpuRingCapacity);
  }

  EZ_TEST_BLOCK(ezTestBlock::Enabled, "Unbounded keeps everything")
  {
    // start with wrapped ring data, so the buffer has to be linearized when it grows
    ezProfilingSystem::SetUnboundedRecording(true);
    AddNumberedScopes(uiMainThreadRingCapacity + 1000, 2 * uiMainThreadRingCapacity);
    CheckScopes(1000, 3 * uiMainThreadRingCapacity, uiGpuRingCapacity + 2 * uiMainThreadRingCapacity);
  }

  EZ_TEST_BLOCK(ezTestBlock::Enabled, "Disable keeps newest")
  {
    ezProfilingSystem::SetUnboundedRecording(false);
    CheckScopes(1000 + 2 * uiMainThreadRingCapacity, uiMainThreadRingCapacity, uiGpuRingCapacity);

    AddNumberedScopes(1000 + 3 * uiMainThreadRingCapacity, 10);
    CheckScopes(1010 + 2 * uiMainThreadRingCapacity, uiMainThreadRingCapacity, uiGpuRingCapacity);
  }

  EZ_TEST_BLOCK(ezTestBlock::Enabled, "Clear")
  {
    ezProfilingSystem::SetUnboundedRecording(true);
    ezProfilingSystem::Clear();
    CheckScopes(0, 0, 0);
    AddNumberedScopes(5, 3);
    CheckScopes(5, 3, 3);
    ezProfilingSystem::SetUnboundedRecording(false);
  }

  ezProfilingSystem::Clear();
  ezProfilingSystem::SetDiscardThreshold(ezTime::MakeFromMilliseconds(0.1));
}
