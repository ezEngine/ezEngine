#pragma once

#include <Core/ResourceManager/Resource.h>
#include <RiverPlugin/Resources/RiverData.h>

using ezRiverResourceHandle = ezTypedResourceHandle<class ezRiverResource>;

/// A .ezRiver file, see ezRiverData. Reloads when the file is written again.
class EZ_RIVERPLUGIN_DLL ezRiverResource : public ezResource
{
  EZ_ADD_DYNAMIC_REFLECTION(ezRiverResource, ezResource);
  EZ_RESOURCE_DECLARE_COMMON_CODE(ezRiverResource);

public:
  ezRiverResource();

  const ezRiverData& GetData() const { return m_Data; }

private:
  virtual ezResourceLoadDesc UnloadData(Unload WhatToUnload) override;
  virtual ezResourceLoadDesc UpdateContent(ezStreamReader* pStream) override;
  virtual void UpdateMemoryUsage(MemoryUsage& out_newMemoryUsage) override;

  ezRiverData m_Data;
};
