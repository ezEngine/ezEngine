#pragma once

template <typename T>
AppendOnlyProfilingBuffer<T>::~AppendOnlyProfilingBuffer()
{
  Chunk* pChunk = m_pTail.load(std::memory_order_acquire);
  while (pChunk != nullptr)
  {
    Chunk* pPrevious = pChunk->m_pPrevious;
    EZ_DEFAULT_DELETE(pChunk);
    pChunk = pPrevious;
  }
}

template <typename T>
void AppendOnlyProfilingBuffer<T>::Clear()
{
  Chunk* pTail = m_pTail.load(std::memory_order_acquire);
  if (pTail == nullptr)
    return;

  // If we disable unbounded recording and then call Clear, this is still safe because: We do not delete the tail chunk so any writing happening right now is not ending up in freed memory.
  Chunk* pChunk = pTail->m_pPrevious;
  while (pChunk != nullptr)
  {
    Chunk* pPrevious = pChunk->m_pPrevious;
    EZ_DEFAULT_DELETE(pChunk);
    pChunk = pPrevious;
  }

  pTail->m_pPrevious = nullptr;
  pTail->m_uiPublishedCount.exchange(0, std::memory_order_relaxed);
}

template <typename T>
void AppendOnlyProfilingBuffer<T>::PushBack(const T& value)
{
  Chunk* pTail = m_pTail.load(std::memory_order_relaxed);
  ezUInt32 uiIndex = 0;
  if (pTail != nullptr)
  {
    uiIndex = pTail->m_uiPublishedCount.load(std::memory_order_relaxed);
  }

  if (pTail == nullptr || uiIndex == CHUNK_SIZE)
  {
    Chunk* pNewTail = EZ_DEFAULT_NEW(Chunk);
    pNewTail->m_pPrevious = pTail;
    m_pTail.store(pNewTail, std::memory_order_release);
    pTail = pNewTail;
    uiIndex = 0;
  }

  pTail->m_Entries[uiIndex] = value;
  // This is necessary to make sure the reset in `Clear` is not overwritten again.
  pTail->m_uiPublishedCount.compare_exchange_strong(uiIndex, uiIndex + 1, std::memory_order_release, std::memory_order_relaxed);
}

template <typename T>
void AppendOnlyProfilingBuffer<T>::CopyTo(ezDynamicArray<T>& ref_data) const
{
  const Chunk* pTail = m_pTail.load(std::memory_order_acquire);
  if (pTail == nullptr)
    return;

  ezTempArray<const Chunk*> chunks;
  for (const Chunk* pChunk = pTail; pChunk != nullptr; pChunk = pChunk->m_pPrevious)
  {
    chunks.PushBack(pChunk);
  }
  ref_data.Clear();
  ref_data.Reserve(ref_data.GetCount() + CHUNK_SIZE * chunks.GetCount());

  for (ezUInt32 i = chunks.GetCount(); i > 0; --i)
  {
    const Chunk* pChunk = chunks[i - 1];
    const ezUInt32 uiCount = pChunk->m_uiPublishedCount.load(std::memory_order_acquire);
    for (ezUInt32 j = 0; j < uiCount; ++j)
    {
      ref_data.PushBack(pChunk->m_Entries[j]);
    }
  }
}

template <typename T, ezUInt32 SizeInBytes>
void ProfilingBuffer<T, SizeInBytes>::PushBack(const T& value, bool bUnbounded)
{
  if (bUnbounded)
  {
    m_UnboundedBuffer.PushBack(value);
  }
  else
  {
    if (!m_RingBuffer.CanAppend())
    {
      m_RingBuffer.PopFront();
    }

    m_RingBuffer.PushBack(value);
  }
}

template <typename T, ezUInt32 SizeInBytes>
void ProfilingBuffer<T, SizeInBytes>::CopyTo(ezDynamicArray<T>& ref_data, bool bUnbounded) const
{
  if (!bUnbounded)
  {
    const ezUInt32 uiCount = m_RingBuffer.GetCount();
    ref_data.SetCountUninitialized(uiCount);
    for (ezUInt32 i = 0; i < uiCount; ++i)
    {
      ref_data[i] = m_RingBuffer[i];
    }
  }
  else
  {
    m_UnboundedBuffer.CopyTo(ref_data);
  }
}

template <typename T, ezUInt32 SizeInBytes>
void ProfilingBuffer<T, SizeInBytes>::Clear(bool bUnbounded)
{
  if (bUnbounded)
    m_UnboundedBuffer.Clear();
  else
    m_RingBuffer.Clear();
}
