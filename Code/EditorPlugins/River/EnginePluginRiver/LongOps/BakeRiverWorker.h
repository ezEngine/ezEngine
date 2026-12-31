#pragma once

#include <EditorEngineProcessFramework/LongOps/LongOps.h>
#include <RiverPlugin/Baking/RiverBedBuilder.h>

class ezRiverComponent;

/// Engine process side of "Bake River": takes what is solid within the river's box from the open scene on the main thread,
/// then solves the flow and writes the .ezRiver file. The solver works on the graphics card in short batches, which the main
/// thread submits between its frames; everything else happens on a worker thread.
class ezLongOpWorker_BakeRiver : public ezLongOpWorker
{
  EZ_ADD_DYNAMIC_REFLECTION(ezLongOpWorker_BakeRiver, ezLongOpWorker);

public:
  ~ezLongOpWorker_BakeRiver();

  virtual ezResult InitializeExecution(ezStreamReader& ref_config, const ezUuid& documentGuid) override;
  virtual ezResult Execute(ezProgress& ref_progress, ezStreamWriter& ref_proxydata) override;

private:
  ezResult CollectBed(const ezWorld& world, const ezRiverComponent& river, ezRiverBedBuilder& ref_builder) const;

  ezRiverBed m_Bed;
  ezRiverBakeSettings m_Settings;
  float m_fMeshError = 0.03f;
  ezVec2 m_vOrigin = ezVec2::MakeZero();
  ezString m_sOutputFile;
  bool m_bServed = false; ///< the main thread waits for work of this bake
};
