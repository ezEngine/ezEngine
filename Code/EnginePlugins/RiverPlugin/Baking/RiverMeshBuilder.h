#pragma once

#include <RiverPlugin/Baking/RiverFlow.h>
#include <RiverPlugin/Resources/RiverData.h>

/// How far the simplified surface is off the flow it was made from, over all wet cells.
struct ezRiverMeshError
{
  ezUInt32 m_uiPoints = 0;
  float m_fLevel = 0, m_fVelocity = 0, m_fDepth = 0, m_fTurbulence = 0; ///< root mean square of the difference
  float m_fLargestLevel = 0;
};

namespace ezRiverBaking
{
  /// Makes the surface from a flow: first with a vertex in every cell, then simplified as far as the flow between the
  /// vertices stays close to the one of the bake. fMeshError says how close: smaller means more triangles. Fails if progress was
  /// canceled.
  EZ_RIVERPLUGIN_DLL ezResult BuildMesh(const ezRiverFlow& flow, const ezRiverBed& bed, const ezRiverFlowSettings& settings, const ezVec2& vOrigin, float fMeshError, ezRiverData& out_data, ezRiverMeshError* out_pError = nullptr, ezProgress* pProgress = nullptr);
} // namespace ezRiverBaking
