#include <Core/CorePCH.h>

#include <Core/Scripting/ScriptAttributes.h>
#include <Core/Utils/Benchmark.h>
#include <Foundation/Threading/AtomicInteger.h>

// clang-format off
EZ_BEGIN_STATIC_REFLECTED_TYPE(ezBenchmark, ezNoBase, 1, ezRTTINoAllocator)
{
  EZ_BEGIN_FUNCTIONS
  {
    EZ_SCRIPT_FUNCTION_PROPERTY(IsActive)->AddFlags(ezPropertyFlags::PureFunction),
    EZ_SCRIPT_FUNCTION_PROPERTY(IsDryRun)->AddFlags(ezPropertyFlags::PureFunction),
    EZ_SCRIPT_FUNCTION_PROPERTY(RegisterSequence),
    EZ_SCRIPT_FUNCTION_PROPERTY(FinishSequence),
  }
  EZ_END_FUNCTIONS;
  EZ_BEGIN_ATTRIBUTES
  {
    new ezScriptExtensionAttribute("Benchmark"),
  }
  EZ_END_ATTRIBUTES;
}
EZ_END_STATIC_REFLECTED_TYPE;
// clang-format on

namespace
{
  ezAtomicBool s_bActive;
  ezAtomicBool s_bDryRun;
  ezAtomicInteger32 s_iRegistered;
  ezAtomicInteger32 s_iFinished;
} // namespace

bool ezBenchmark::IsActive()
{
  return s_bActive;
}

bool ezBenchmark::IsDryRun()
{
  return s_bActive && s_bDryRun;
}

void ezBenchmark::RegisterSequence()
{
  if (s_bActive)
  {
    s_iRegistered.Increment();
  }
}

void ezBenchmark::FinishSequence()
{
  if (s_bActive)
  {
    s_iFinished.Increment();
  }
}

void ezBenchmark::StartRun(bool bDryRun)
{
  s_iRegistered = 0;
  s_iFinished = 0;
  s_bDryRun = bDryRun;
  s_bActive = true;
}

void ezBenchmark::EndRun()
{
  s_bActive = false;
}

ezUInt32 ezBenchmark::GetNumRegisteredSequences()
{
  return static_cast<ezUInt32>(static_cast<ezInt32>(s_iRegistered));
}

ezUInt32 ezBenchmark::GetNumFinishedSequences()
{
  return static_cast<ezUInt32>(static_cast<ezInt32>(s_iFinished));
}
