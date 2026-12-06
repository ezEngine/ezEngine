#include <InspectorPlugin/InspectorPluginPCH.h>

#include <Foundation/Communication/Telemetry.h>
#include <Foundation/Time/Clock.h>
#include <Foundation/Utilities/Stats.h>

static void TimeEventHandler(const ezClock::EventData& e)
{
  if (!ezTelemetry::IsConnectedToClient())
    return;

  ezStringBuilder sStatName;

  sStatName.SetFormat("Time/{0}/Raw[ms]", e.m_sClockName);
  ezStats::SetStat(sStatName, e.m_RawTimeStep.GetMilliseconds());

  sStatName.SetFormat("Time/{0}/Smoothed[ms]", e.m_sClockName);
  ezStats::SetStat(sStatName, e.m_SmoothedTimeStep.GetMilliseconds());
}

void AddTimeEventHandler()
{
  ezClock::AddEventHandler(TimeEventHandler);
}

void RemoveTimeEventHandler()
{
  ezClock::RemoveEventHandler(TimeEventHandler);
}
