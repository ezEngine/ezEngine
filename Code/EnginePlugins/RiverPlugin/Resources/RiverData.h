#pragma once

#include <Foundation/Containers/DynamicArray.h>
#include <Foundation/IO/Stream.h>
#include <Foundation/Math/Vec3.h>
#include <RiverPlugin/RiverPluginDLL.h>

/// Water at one point.
struct ezRiverSample
{
  float m_fLevel = 0;                      ///< height of the surface, world z
  float m_fDepth = 0;
  ezVec2 m_vVelocity = ezVec2::MakeZero(); ///< m/s
  float m_fTurbulence = 0;                 ///< 0..1
  ezVec3 m_vNormal = ezVec3(0, 0, 1);
};

/// A vertex of the water surface with everything the game and the water shader know about the flow there. What the shader needs
/// from the surroundings of a point is worked out at the full resolution of the bake.
struct ezRiverVertex
{
  EZ_DECLARE_POD_TYPE();

  ezVec3 m_vPosition;    ///< world, z = the surface at rest
  ezVec2 m_vVelocity;    ///< m/s
  float m_fDepth;        ///< m, below 0 on land: how far the ground is above the water, so that the shore line lies at 0
  float m_fTurbulence;   ///< 0..1
  float m_fShear;        ///< 0..1, along the edges of currents and wakes
  float m_fAcceleration; ///< change of the speed over a metre along the current, m/s
  float m_fFoam;         ///< 0..1, turbulence here or drifting in from upstream
  float m_fSwell;        ///< m that the water piles up in front of an obstacle
  ezVec2 m_vDrift;       ///< m/s, the current averaged over 2 m
  float m_fWake;         ///< 0..1, seams of the current along stones, and what of them drifts on downstream

  /// All but the position, in this order.
  static constexpr ezUInt32 ValueCount = 11;
  float* GetValues() { return &m_vVelocity.x; }
  const float* GetValues() const { return &m_vVelocity.x; }
};

static_assert(sizeof(ezRiverVertex) == sizeof(ezVec3) + ezRiverVertex::ValueCount * sizeof(float));

/// The baked flow of one river, the content of a .ezRiver file: the surface of the water as triangles, small where the
/// flow changes and large where it does not.
///
/// File: "EZRV", version, numbers of vertices and indices, cell size, origin, level range, statistics, then compressed with
/// zstd: planes of 16 bit values, one after the other (cell x, cell y, level quantised between the two heights, then as half
/// floats what follows the position in ezRiverVertex), and the indices as 32 bit differences to the previous one.
struct EZ_RIVERPLUGIN_DLL ezRiverData
{
  float m_fCellSize = 0.125f;            ///< of the grid the vertices lie on
  ezVec2 m_vOrigin = ezVec2::MakeZero(); ///< world xy of the corner of cell (0, 0), vertices lie in the centres
  float m_fMinLevel = 0, m_fMaxLevel = 0;
  float m_fDischarge = 0, m_fSimulatedTime = 0, m_fMaxSpeed = 0;
  ezDynamicArray<ezRiverVertex> m_Vertices;
  ezDynamicArray<ezUInt32> m_Indices; ///< triangles, counter clockwise seen from above

  bool IsEmpty() const { return m_Indices.IsEmpty(); }

  ezResult Write(ezStreamWriter& inout_stream) const;
  ezResult Read(ezStreamReader& inout_stream);

  /// Has to be called after the triangles have changed, before Sample(). Read() does it.
  void BuildLookup();

  /// False outside of the water.
  bool Sample(const ezVec2& vWorldPos, ezRiverSample& out_sample) const;

  const ezVec2& GetMin() const { return m_vMin; }
  const ezVec2& GetMax() const { return m_vMax; }

private:
  ezVec2 m_vMin = ezVec2::MakeZero(), m_vMax = ezVec2::MakeZero();
  ezUInt32 m_uiBlocksX = 0, m_uiBlocksY = 0;
  ezDynamicArray<ezUInt32> m_BlockStart;     ///< per block of the lookup the first entry in m_BlockTriangles, and the end
  ezDynamicArray<ezUInt32> m_BlockTriangles; ///< triangles that touch the block
};
