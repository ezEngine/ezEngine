#include <EnginePluginRiver/EnginePluginRiverPCH.h>

EZ_STATICLINK_LIBRARY(EnginePluginRiver)
{
  if (bReturn)
    return;

  EZ_STATICLINK_REFERENCE(EnginePluginRiver_LongOps_BakeRiverWorker);
}
