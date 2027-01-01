#pragma once

#include <Foundation/Math/Vec3.h>
#include <RiverPlugin/Baking/RiverFlow.h>

/// Height of the ground below a point, collected from triangles seen from above with several samples per cell.
class EZ_RIVERPLUGIN_DLL ezRiverBedBuilder
{
public:
  /// fBoxTop: what lies completely above is ignored. fGap: solids reaching down to less than this above the ground below
  /// them stand on it, others are bridges, roofs or tree crowns and do not count.
  void Init(ezUInt32 uiWidth, ezUInt32 uiHeight, float fCellSize, float fBoxTop, float fGap = 0.5f, ezUInt32 uiSamples = 2);

  /// Terrain: the highest surface is the ground. Positions relative to the grid corner, z = world height.
  void AddGround(ezArrayPtr<const ezVec3> positions, ezArrayPtr<const ezUInt32> indices);

  /// One closed (or open at the bottom) object. Call after all ground, the order of the solids does not matter.
  void AddSolid(ezArrayPtr<const ezVec3> positions, ezArrayPtr<const ezUInt32> indices);

  /// Cells without any geometry below are walls.
  void Finalize(ezRiverBed& out_bed);

private:
  template <typename Func>
  void Rasterize(ezArrayPtr<const ezVec3> positions, ezArrayPtr<const ezUInt32> indices, Func&& func) const;

  struct Span
  {
    EZ_DECLARE_POD_TYPE();
    float m_fBottom;
    float m_fTop;
    ezUInt32 m_uiSample;
  };

  ezUInt32 m_uiWidth = 0, m_uiHeight = 0, m_uiSamples = 2;
  float m_fCellSize = 0.25f, m_fBoxTop = 0, m_fGap = 0.5f;
  ezDynamicArray<float> m_Sample; ///< ground per sample, -max without ground
  ezDynamicArray<Span> m_Spans;
};
