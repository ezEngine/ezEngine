#pragma once

#include <EditorEngineProcessFramework/LongOps/LongOps.h>

/// Editor side of "Bake River" on ezRiverComponent: afterwards reloads the
/// river in the engine process and notes the file and the result on the component.
class ezLongOpProxy_BakeRiver : public ezLongOpProxy
{
  EZ_ADD_DYNAMIC_REFLECTION(ezLongOpProxy_BakeRiver, ezLongOpProxy);

public:
  virtual void InitializeRegistered(const ezUuid& documentGuid, const ezUuid& componentGuid) override;
  virtual const char* GetDisplayName() const override { return "Bake River"; }
  virtual void GetReplicationInfo(ezStringBuilder& out_sReplicationOpType, ezStreamWriter& ref_config) override;
  virtual void Finalize(ezResult result, const ezDataBuffer& resultData) override;

private:
  ezUuid m_DocumentGuid;
  ezUuid m_ComponentGuid;
  ezString m_sRiverFile; ///< the file that the running bake writes, relative to its data directory
};
