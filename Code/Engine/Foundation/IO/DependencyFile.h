#pragma once

#include <Foundation/Basics.h>
#include <Foundation/Containers/HybridArray.h>
#include <Foundation/Containers/Map.h>
#include <Foundation/IO/Stream.h>
#include <Foundation/Time/Timestamp.h>

/// This class represents a set of files of which one wants to know when any one of them changes.
///
/// ezDependencyFile stores a list of files that are the 'dependency set'. It can be serialized.
/// Through HasAnyFileChanged() one can detect whether any of the files has changed, since the last call to StoreCurrentTimeStamp().
/// The time stamp that is retrieved through StoreCurrentTimeStamp() will also be serialized.
class EZ_FOUNDATION_DLL ezDependencyFile
{
public:
  ezDependencyFile();

  /// Clears all files that were added with AddFileDependency()
  void Clear();

  /// Adds one file as a dependency to the list
  void AddFileDependency(ezStringView sFile);

  /// Allows read access to all currently stored file dependencies
  const ezHybridArray<ezString, 16>& GetFileDependencies() const { return m_AssetTransformDependencies; }

  /// Writes the current state to a stream. Note that you probably should call StoreCurrentTimeStamp() before this, to serialize the latest
  /// file stamp
  ezResult WriteDependencyFile(ezStreamWriter& inout_stream) const;

  /// Reads the state from a stream. Call HasAnyFileChanged() afterwards to determine whether anything has changed since when the data was
  /// serialized.
  ezResult ReadDependencyFile(ezStreamReader& inout_stream);

  /// Writes the current state to a file. Note that you probably should call StoreCurrentTimeStamp() before this, to serialize the latest file
  /// stamp
  ezResult WriteDependencyFile(ezStringView sFile) const;

  /// Reads the state from a file. Call HasAnyFileChanged() afterwards to determine whether anything has changed since when the data was
  /// serialized.
  ezResult ReadDependencyFile(ezStringView sFile);

  /// Retrieves the current file time stamps from the filesystem and determines whether any file has changed since the last call to
  /// StoreCurrentTimeStamp() (or ReadDependencyFile())
  bool HasAnyFileChanged() const;

  /// Retrieves the current file time stamps from the filesystem and stores it for later comparison. This value is also serialized through
  /// WriteDependencyFile(), so it should be called before that, to store the latest state.
  void StoreCurrentTimeStamp();

  /// Makes sure that the next check retrieves all time stamps from the filesystem.
  ///
  /// Time stamps are cached for a short duration. Call this when it is known that a file was just modified and the change must not be missed.
  static void ClearTimeStampCache();

private:
  static ezResult RetrieveFileTimeStamp(ezStringView sFile, ezTimestamp& out_Result);

  ezHybridArray<ezString, 16> m_AssetTransformDependencies;
  ezSIUnitOfTime::Enum m_TimeStampUnit = ezSIUnitOfTime::Microsecond; ///< Older files only store seconds.
  ezInt64 m_iMaxTimeStampStored = 0;
  ezUInt64 m_uiSumTimeStampStored = 0;

  struct FileCheckCache
  {
    ezTimestamp m_FileTimestamp;
    ezTime m_LastCheck;
  };

  static ezMutex s_FileTimestampsLock;
  static ezMap<ezString, FileCheckCache> s_FileTimestamps;
};
