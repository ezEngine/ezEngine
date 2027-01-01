#include <RiverPlugin/RiverPluginPCH.h>

#include <Core/ResourceManager/ResourceManager.h>
#include <RiverPlugin/Resources/RiverResource.h>

// clang-format off
EZ_BEGIN_DYNAMIC_REFLECTED_TYPE(ezRiverResource, 1, ezRTTIDefaultAllocator<ezRiverResource>)
EZ_END_DYNAMIC_REFLECTED_TYPE;
EZ_RESOURCE_IMPLEMENT_COMMON_CODE(ezRiverResource);
// clang-format on

ezRiverResource::ezRiverResource()
  : ezResource(DoUpdate::OnAnyThread, 1)
{
}

ezResourceLoadDesc ezRiverResource::UnloadData(Unload WhatToUnload)
{
  m_Data = ezRiverData();

  ezResourceLoadDesc res;
  res.m_uiQualityLevelsDiscardable = 0;
  res.m_uiQualityLevelsLoadable = 0;
  res.m_State = ezResourceState::Unloaded;
  return res;
}

ezResourceLoadDesc ezRiverResource::UpdateContent(ezStreamReader* pStream)
{
  ezResourceLoadDesc res;
  res.m_uiQualityLevelsDiscardable = 0;
  res.m_uiQualityLevelsLoadable = 0;
  res.m_State = ezResourceState::LoadedResourceMissing;

  if (pStream == nullptr)
    return res;

  // the file loader puts the absolute path first
  ezStringBuilder sAbsFilePath;
  (*pStream) >> sAbsFilePath;

  m_Data = ezRiverData();
  if (m_Data.Read(*pStream).Failed())
  {
    ezLog::Error("'{0}' is not a river file of this version, bake the river again.", sAbsFilePath);
    m_Data = ezRiverData();
    return res;
  }
  res.m_State = ezResourceState::Loaded;
  return res;
}

void ezRiverResource::UpdateMemoryUsage(MemoryUsage& out_newMemoryUsage)
{
  out_newMemoryUsage.m_uiMemoryCPU = sizeof(ezRiverResource) + m_Data.m_Vertices.GetHeapMemoryUsage() + m_Data.m_Indices.GetHeapMemoryUsage();
  out_newMemoryUsage.m_uiMemoryGPU = 0;
}
