#include <FoundationTest/FoundationTestPCH.h>

#include <Foundation/IO/DependencyFile.h>
#include <Foundation/IO/FileSystem/DataDirTypeFolder.h>
#include <Foundation/IO/FileSystem/FileSystem.h>
#include <Foundation/IO/FileSystem/FileWriter.h>
#include <Foundation/IO/MemoryStream.h>
#include <Foundation/Threading/ThreadUtils.h>

#if EZ_ENABLED(EZ_SUPPORTS_FILE_STATS)

EZ_CREATE_SIMPLE_TEST(IO, DependencyFile)
{
  ezStringBuilder sOutputFolder = ezTestFramework::GetInstance()->GetAbsOutputPath();
  sOutputFolder.AppendPath("DependencyFileTest");
  EZ_TEST_RESULT(ezFileSystem::CreateDirectoryStructure(sOutputFolder));
  EZ_TEST_RESULT(ezFileSystem::AddDataDirectory(sOutputFolder, "DependencyFileTest", "dependencies", ezDataDirUsage::AllowWrites));

  auto WriteTestFile = [](ezUInt32 uiContent)
  {
    ezFileWriter file;
    if (EZ_TEST_RESULT(file.Open(":dependencies/File.txt")))
    {
      file << uiContent;
    }
  };

  WriteTestFile(1);

  ezDependencyFile dependencies;
  dependencies.AddFileDependency("File.txt");
  dependencies.StoreCurrentTimeStamp();

  EZ_TEST_BLOCK(ezTestBlock::Enabled, "Unchanged")
  {
    ezDependencyFile::ClearTimeStampCache();
    EZ_TEST_BOOL(!dependencies.HasAnyFileChanged());
  }

  EZ_TEST_BLOCK(ezTestBlock::Enabled, "Serialization")
  {
    ezDefaultMemoryStreamStorage storage;
    ezMemoryStreamWriter writer(&storage);
    ezMemoryStreamReader reader(&storage);
    EZ_TEST_RESULT(dependencies.WriteDependencyFile(writer));

    ezDependencyFile copy;
    EZ_TEST_RESULT(copy.ReadDependencyFile(reader));
    EZ_TEST_INT(copy.GetFileDependencies().GetCount(), 1);
    EZ_TEST_BOOL(!copy.HasAnyFileChanged());
  }

  EZ_TEST_BLOCK(ezTestBlock::Enabled, "Read version with time stamps in seconds")
  {
    ezFileStats stats;
    EZ_TEST_RESULT(ezFileSystem::GetFileStats("File.txt", stats));
    const ezInt64 iSeconds = stats.m_LastModificationTime.GetInt64(ezSIUnitOfTime::Second);

    for (ezInt64 iOffset : {0, -1})
    {
      ezDefaultMemoryStreamStorage storage;
      ezMemoryStreamWriter writer(&storage);
      ezMemoryStreamReader reader(&storage);
      writer << (ezUInt8)2;
      writer << (ezInt64)(iSeconds + iOffset);
      writer << (ezUInt64)(iSeconds + iOffset);
      writer << (ezUInt32)1;
      writer << ezString("File.txt");

      ezDependencyFile old;
      EZ_TEST_RESULT(old.ReadDependencyFile(reader));
      EZ_TEST_BOOL(old.HasAnyFileChanged() == (iOffset != 0));
    }
  }

  EZ_TEST_BLOCK(ezTestBlock::Enabled, "Modified within a second")
  {
    ezThreadUtils::Sleep(ezTime::MakeFromMilliseconds(50));
    WriteTestFile(2);

    ezDependencyFile::ClearTimeStampCache();
    EZ_TEST_BOOL(dependencies.HasAnyFileChanged());
  }

  ezFileSystem::RemoveDataDirectoryGroup("DependencyFileTest");
}

#endif
