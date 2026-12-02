#include <Foundation/FoundationPCH.h>

#include <Foundation/Configuration/Startup.h>
#include <Foundation/Containers/StaticArray.h>
#include <Foundation/Memory/FrameAllocator.h>
#include <Foundation/Profiling/Profiling.h>
#include <Foundation/Strings/StringBuilder.h>
#include <Foundation/Threading/Mutex.h>

ezDoubleBufferedLinearAllocator::ezDoubleBufferedLinearAllocator(ezStringView sName0, ezAllocator* pParent)
{
  constexpr ezUInt32 uiInitialSize = 1024 * 1024; // 1 MB

  ezStringBuilder sName = sName0;
  sName.Append("0");

  m_pCurrentAllocator = EZ_DEFAULT_NEW(LinearAllocatorType, sName, pParent, uiInitialSize);

  sName = sName0;
  sName.Append("1");

  m_pOtherAllocator = EZ_DEFAULT_NEW(LinearAllocatorType, sName, pParent, uiInitialSize);
}

ezDoubleBufferedLinearAllocator::~ezDoubleBufferedLinearAllocator()
{
  EZ_DEFAULT_DELETE(m_pCurrentAllocator);
  EZ_DEFAULT_DELETE(m_pOtherAllocator);
}

void ezDoubleBufferedLinearAllocator::Swap()
{
  ezMath::Swap(m_pCurrentAllocator, m_pOtherAllocator);

  m_pCurrentAllocator->Reset();
}

void ezDoubleBufferedLinearAllocator::SetThreadSafe(bool bThreadSafe)
{
  m_pCurrentAllocator->SetThreadSafe(bThreadSafe);
  m_pOtherAllocator->SetThreadSafe(bThreadSafe);
}

void ezDoubleBufferedLinearAllocator::Reset()
{
  m_pCurrentAllocator->Reset();
  m_pOtherAllocator->Reset();
}


// clang-format off
EZ_BEGIN_SUBSYSTEM_DECLARATION(Foundation, FrameAllocator)

  ON_CORESYSTEMS_STARTUP
  {
    ezFrameAllocator::Startup();
  }

  ON_CORESYSTEMS_SHUTDOWN
  {
    ezFrameAllocator::Shutdown();
  }

EZ_END_SUBSYSTEM_DECLARATION;
// clang-format on

ezDoubleBufferedLinearAllocator* ezFrameAllocator::s_pAllocator;
ezUInt64 ezFrameAllocator::s_uiSwapCount = 0;

namespace
{
  ezMutex s_ThreadAllocatorsMutex;
  ezStaticArray<ezDoubleBufferedLinearAllocator*, 256> s_ThreadAllocators;
  ezUInt32 s_uiThreadAllocatorsGeneration = 1; // increased on shutdown, so that threads don't use deleted allocators

  thread_local ezDoubleBufferedLinearAllocator* t_pThreadAllocator = nullptr;
  thread_local ezUInt32 t_uiThreadAllocatorGeneration = 0;
} // namespace

// static
ezAllocator* ezFrameAllocator::GetCurrentThreadAllocator()
{
  if (t_uiThreadAllocatorGeneration != s_uiThreadAllocatorsGeneration)
  {
    EZ_LOCK(s_ThreadAllocatorsMutex);
    EZ_ASSERT_DEV(s_pAllocator != nullptr, "The frame allocator is not initialized.");

    if (s_ThreadAllocators.GetCount() == s_ThreadAllocators.GetCapacity())
    {
      // too many threads, fall back to the shared allocator
      return s_pAllocator->GetCurrentAllocator();
    }

    ezStringBuilder sName;
    sName.SetFormat("FrameAllocator.Thread{}", s_ThreadAllocators.GetCount());
    t_pThreadAllocator = EZ_DEFAULT_NEW(ezDoubleBufferedLinearAllocator, sName, ezFoundation::GetAlignedAllocator());
    t_pThreadAllocator->SetThreadSafe(false); // only this thread allocates from it, Swap() and Reset() happen while no thread allocates
    t_uiThreadAllocatorGeneration = s_uiThreadAllocatorsGeneration;
    s_ThreadAllocators.PushBack(t_pThreadAllocator);
  }

  return t_pThreadAllocator->GetCurrentAllocator();
}

// static
void ezFrameAllocator::Swap()
{
  EZ_PROFILE_SCOPE("FrameAllocator.Swap");

  s_pAllocator->Swap();

  {
    EZ_LOCK(s_ThreadAllocatorsMutex);
    for (auto pAllocator : s_ThreadAllocators)
    {
      pAllocator->Swap();
    }
  }

  ++s_uiSwapCount;
}

// static
void ezFrameAllocator::Reset()
{
  if (s_pAllocator)
  {
    s_pAllocator->Reset();
  }

  {
    EZ_LOCK(s_ThreadAllocatorsMutex);
    for (auto pAllocator : s_ThreadAllocators)
    {
      pAllocator->Reset();
    }
  }

  // Both buffers are invalid now, as if two swaps happened
  s_uiSwapCount += 2;
}

// static
void ezFrameAllocator::Startup()
{
  s_pAllocator = EZ_DEFAULT_NEW(ezDoubleBufferedLinearAllocator, "FrameAllocator", ezFoundation::GetAlignedAllocator());
}

// static
void ezFrameAllocator::Shutdown()
{
  {
    EZ_LOCK(s_ThreadAllocatorsMutex);
    for (auto pAllocator : s_ThreadAllocators)
    {
      EZ_DEFAULT_DELETE(pAllocator);
    }
    s_ThreadAllocators.Clear();
    ++s_uiThreadAllocatorsGeneration;
  }

  EZ_DEFAULT_DELETE(s_pAllocator);
}

EZ_STATICLINK_FILE(Foundation, Foundation_Memory_Implementation_FrameAllocator);
