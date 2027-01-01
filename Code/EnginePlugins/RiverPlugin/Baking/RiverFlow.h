#pragma once

#include <Foundation/Containers/DynamicArray.h>
#include <Foundation/Math/Vec2.h>
#include <Foundation/Types/Delegate.h>
#include <RiverPlugin/RiverPluginDLL.h>

class ezProgress;

// All grids are stored row by row, row 0 = lowest y. Positions are in meters, relative to the lower left corner of the grid.

/// Height of the ground per cell.
struct EZ_RIVERPLUGIN_DLL ezRiverBed
{
  /// Cells with a bed this high are walls.
  static constexpr float WallHeight = 10000.0f;

  ezUInt32 m_uiWidth = 0;
  ezUInt32 m_uiHeight = 0;
  float m_fCellSize = 0.25f;
  ezDynamicArray<float> m_Height; ///< bed height per cell, WallHeight for walls

  void Init(ezUInt32 uiWidth, ezUInt32 uiHeight, float fCellSize, float fHeight);
  float& At(ezUInt32 x, ezUInt32 y) { return m_Height[y * m_uiWidth + x]; }
  float At(ezUInt32 x, ezUInt32 y) const { return m_Height[y * m_uiWidth + x]; }

  /// Averaged to cells of uiFactor x uiFactor cells.
  void Downsample(ezUInt32 uiFactor, ezRiverBed& out_coarse) const;
};

/// A rectangle in the grid plane, rotated: m_vAxis is its local x axis (the flow direction of inflows and outflows).
struct EZ_RIVERPLUGIN_DLL ezRiverRect
{
  ezVec2 m_vCenter = ezVec2::MakeZero();
  ezVec2 m_vAxis = ezVec2(1, 0);
  ezVec2 m_vHalfSize = ezVec2(1, 1);

  bool Contains(const ezVec2& vPos) const;
};

struct ezRiverInflow
{
  ezRiverRect m_Rect;
  float m_fDischarge = 0.0f; ///< m^3/s
  float m_fSpeed = 1.0f;     ///< speed of the added water along the axis of the rectangle
};

struct ezRiverOutflow
{
  ezRiverRect m_Rect;
  bool m_bFree = true; ///< water leaves as over a weir, otherwise the level below is held
  float m_fLevel = 0.0f;
};

struct ezRiverFlowSettings
{
  float m_fManning = 0.035f;
  float m_fSmagorinsky = 0.18f;
  float m_fViscosity = 0.0005f; ///< constant part of the eddy viscosity, m^2/s
  float m_fCfl = 0.4f;
  ezDynamicArray<ezRiverInflow> m_Inflows;
  ezDynamicArray<ezRiverOutflow> m_Outflows;
  ezDynamicArray<ezRiverRect> m_Waterfalls; ///< where falls come down, only for the surface: the shader moves it there

  /// The graphics device may only be used on the main thread, outside of a frame. To solve the flow on another thread, set
  /// this to something that runs the given function there and returns when it is done, or fails if it could not be run.
  ezDelegate<ezResult(const ezDelegate<void()>&)> m_RunOnMainThread;
};

/// Time limits and resolution of a bake.
struct ezRiverBakeSettings
{
  ezRiverFlowSettings m_Flow;
  float m_fSettleTime = 1800.0f; ///< most simulated seconds until the flow has to be steady (on the coarsest grid)
  float m_fAverageTime = 60.0f;  ///< simulated seconds over which the result is averaged
  ezUInt32 m_uiLevels = 3;       ///< resolutions, each twice as fine as the previous one
};

/// Time averaged flow on the grid of the bed.
struct ezRiverFlow
{
  ezUInt32 m_uiWidth = 0;
  ezUInt32 m_uiHeight = 0;
  float m_fCellSize = 0.25f;
  ezDynamicArray<ezVec2> m_Velocity;  ///< m/s, 0 on land
  ezDynamicArray<float> m_Depth;      ///< 0 on land
  ezDynamicArray<float> m_Turbulence; ///< 0..1
  ezDynamicArray<float> m_Level;      ///< height of the water surface, continued from the water under the land

  // statistics, not saved
  float m_fSimulatedTime = 0;
  float m_fInflow = 0, m_fOutflow = 0; ///< m^3/s while averaging
  float m_fMaxSpeed = 0;
  ezUInt32 m_uiWetCells = 0;
  ezUInt64 m_uiCellUpdates = 0;
};

namespace ezRiverBaking
{
  constexpr float Gravity = 9.81f; ///< m/s^2

  /// Computes the flow: coarse to fine until quasi steady, then averaged. Fails if progress was canceled, without water or
  /// without a graphics device that can run the solver.
  EZ_RIVERPLUGIN_DLL ezResult ComputeFlow(const ezRiverBed& bed, const ezRiverBakeSettings& settings, ezRiverFlow& out_flow, ezProgress* pProgress);
} // namespace ezRiverBaking
