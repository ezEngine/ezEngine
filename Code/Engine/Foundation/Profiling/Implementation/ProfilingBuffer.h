#pragma once

#include <Foundation/Containers/HybridArray.h>
#include <Foundation/Containers/StaticRingBuffer.h>
#include <Foundation/Memory/CommonAllocators.h>
#include <atomic>

/// Append-only single-producer/single-consumer buffer for unbounded profiling captures.
///
/// Entries are published with release/acquire ordering, so a capture can copy a best-effort prefix while the producer continues.
/// Chunks are freed by the thread that enables unbounded recording, before producers are allowed to access the buffer again.
template <typename T>
class AppendOnlyProfilingBuffer
{
  static constexpr ezUInt32 CHUNK_SIZE = 1024 * 1024 / sizeof(T);
  static_assert(CHUNK_SIZE > 0);

  struct Chunk
  {
    T m_Entries[CHUNK_SIZE];
    std::atomic<ezUInt32> m_uiPublishedCount{0};
    Chunk* m_pPrevious = nullptr;
  };

public:
  ~AppendOnlyProfilingBuffer();

  void Clear();
  void PushBack(const T& value);
  void CopyTo(ezDynamicArray<T>& ref_data) const;

private:
  std::atomic<Chunk*> m_pTail{nullptr};
};

/// Wrapper interface around ring buffer and unbounded buffers.
template <typename T, ezUInt32 SizeInBytes>
class ProfilingBuffer
{
public:
  void PushBack(const T& value, bool bUnbounded);
  void CopyTo(ezDynamicArray<T>& ref_data, bool bUnbounded) const;
  void Clear(bool bUnbounded);

private:
  ezStaticRingBuffer<T, SizeInBytes / sizeof(T)> m_RingBuffer;
  AppendOnlyProfilingBuffer<T> m_UnboundedBuffer;
};

#include <Foundation/Profiling/Implementation/ProfilingBuffer.inl.h>
