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

  EZ_TEST_BLOCK(ezTestBlock::Enabled, "ComputeScopeStatistics")
  {
    const ezStringView sLongName = "This is a very long scope name that exceeds the maximum name length of all scope types";

    ezProfilingSystem::ProfilingData data;
    data.m_AllEventBuffers.SetCount(2);
    data.m_GPUScopes.SetCount(2);

    // durations 1ms .. 10ms, distributed over two threads / GPUs
    for (ezUInt32 i = 1; i <= 10; ++i)
    {
      const ezTime begin = ezTime::MakeFromSeconds(i);
      const ezTime end = begin + ezTime::MakeFromMilliseconds(i);

      ezProfilingSystem::CPUScope& cpuScope = data.m_AllEventBuffers[i % 2].m_Data.ExpandAndGetRef();
      cpuScope.m_szFunctionName = nullptr;
      cpuScope.m_BeginTime = begin;
      cpuScope.m_EndTime = end;
      ezStringUtils::Copy(cpuScope.m_szName, ezProfilingSystem::CPUScope::NAME_SIZE, "Test");

      ezProfilingSystem::CPUScope& otherCpuScope = data.m_AllEventBuffers[i % 2].m_Data.ExpandAndGetRef();
      otherCpuScope = cpuScope;
      otherCpuScope.m_EndTime = begin + ezTime::MakeFromMilliseconds(100);
      ezStringUtils::Copy(otherCpuScope.m_szName, ezProfilingSystem::CPUScope::NAME_SIZE, "Other");

      ezProfilingSystem::GPUScope& gpuScope = data.m_GPUScopes[i % 2].ExpandAndGetRef();
      gpuScope.m_BeginTime = begin;
      gpuScope.m_EndTime = begin + ezTime::MakeFromMilliseconds(i * 2);
      ezStringUtils::Copy(gpuScope.m_szName, ezProfilingSystem::GPUScope::NAME_SIZE, sLongName.GetStartPointer(), sLongName.GetEndPointer());
    }

    const double fEpsilon = 0.0001;

    {
      const auto stats = data.ComputeScopeStatistics("Test", ezProfilingSystem::ScopeType::CPU);
      EZ_TEST_INT(stats.m_uiCount, 10);
      EZ_TEST_DOUBLE(stats.m_Total.GetMilliseconds(), 55.0, fEpsilon);
      EZ_TEST_DOUBLE(stats.m_Min.GetMilliseconds(), 1.0, fEpsilon);
      EZ_TEST_DOUBLE(stats.m_Max.GetMilliseconds(), 10.0, fEpsilon);
      EZ_TEST_DOUBLE(stats.m_Average.GetMilliseconds(), 5.5, fEpsilon);
      EZ_TEST_DOUBLE(stats.m_StdDeviation.GetMilliseconds(), ezMath::Sqrt(8.25), fEpsilon);
      EZ_TEST_DOUBLE(stats.m_P50.GetMilliseconds(), 5.5, fEpsilon);
      EZ_TEST_DOUBLE(stats.m_P90.GetMilliseconds(), 9.1, fEpsilon);
      EZ_TEST_DOUBLE(stats.m_P95.GetMilliseconds(), 9.55, fEpsilon);
      EZ_TEST_DOUBLE(stats.m_P99.GetMilliseconds(), 9.91, fEpsilon);
    }

    {
      const auto stats = data.ComputeScopeStatistics("Other", ezProfilingSystem::ScopeType::CPU);
      EZ_TEST_INT(stats.m_uiCount, 10);
      EZ_TEST_DOUBLE(stats.m_P50.GetMilliseconds(), 100.0, fEpsilon);
      EZ_TEST_DOUBLE(stats.m_StdDeviation.GetMilliseconds(), 0.0, fEpsilon);
    }

    {
      // long name gets truncated the same way as when the scope was recorded
      const auto stats = data.ComputeScopeStatistics(sLongName, ezProfilingSystem::ScopeType::GPU);
      EZ_TEST_INT(stats.m_uiCount, 10);
      EZ_TEST_DOUBLE(stats.m_Min.GetMilliseconds(), 2.0, fEpsilon);
      EZ_TEST_DOUBLE(stats.m_Max.GetMilliseconds(), 20.0, fEpsilon);
      EZ_TEST_DOUBLE(stats.m_Average.GetMilliseconds(), 11.0, fEpsilon);
      EZ_TEST_DOUBLE(stats.m_P50.GetMilliseconds(), 11.0, fEpsilon);
      EZ_TEST_DOUBLE(stats.m_P90.GetMilliseconds(), 18.2, fEpsilon);
    }

    {
      const auto stats = data.ComputeScopeStatistics("Test", ezProfilingSystem::ScopeType::GPU);
      EZ_TEST_INT(stats.m_uiCount, 0);
      EZ_TEST_BOOL(stats.m_Max.IsZero());
    }

    {
      const auto stats = data.ComputeScopeStatistics("Tes", ezProfilingSystem::ScopeType::CPU);
      EZ_TEST_INT(stats.m_uiCount, 0);
    }

    {
      const ezProfilingSystem::ProfilingData emptyData;
      EZ_TEST_INT(emptyData.ComputeScopeStatistics("Test", ezProfilingSystem::ScopeType::CPU).m_uiCount, 0);
    }
  }

#if EZ_ENABLED(EZ_USE_PROFILING)
  EZ_TEST_BLOCK(ezTestBlock::Enabled, "ComputeScopeStatistics from capture")
  {
    ezProfilingSystem::Clear();

    for (ezUInt32 i = 0; i < 5; ++i)
    {
      EZ_PROFILE_SCOPE("Stats scope");
      ezThreadUtils::Sleep(ezTime::MakeFromMilliseconds(2));
    }

    ezProfilingSystem::ProfilingData data;
    ezProfilingSystem::Capture(data);

    const auto stats = data.ComputeScopeStatistics("Stats scope", ezProfilingSystem::ScopeType::CPU);
    EZ_TEST_INT(stats.m_uiCount, 5);
    EZ_TEST_BOOL(stats.m_Min >= ezTime::MakeFromMilliseconds(1));
    EZ_TEST_BOOL(stats.m_Min <= stats.m_P50);
    EZ_TEST_BOOL(stats.m_P50 <= stats.m_P90);
    EZ_TEST_BOOL(stats.m_P90 <= stats.m_Max);
  }
#endif
}
