#pragma once

#include <Foundation/Math/Vec4.h>
#include <Foundation/Types/UniquePtr.h>
#include <RiverPlugin/Baking/RiverFlow.h>

struct ezRiverBakeSum;

/// One grid of the solver. Finite volumes with HLL fluxes and hydrostatic reconstruction (well balanced, keeps the depth
/// positive), second order in space and time (MUSCL-Hancock with minmod), Manning friction, Smagorinsky eddy viscosity.
/// The steps run in batches on the graphics card, which also chooses their length. The same input gives the same bits.
class EZ_RIVERPLUGIN_DLL ezShallowWaterSolver
{
  EZ_DISALLOW_COPY_AND_ASSIGN(ezShallowWaterSolver);

public:
  ezShallowWaterSolver();
  ~ezShallowWaterSolver();

  /// Starts dry. A bed of ezRiverBed::WallHeight or more is a wall, as is everything outside the grid.
  void Init(const ezRiverBed& bed, const ezRiverFlowSettings& settings);

  /// Water surface at the given height over the whole cell, at rest. For tests and initial states.
  void SetCell(ezUInt32 x, ezUInt32 y, float fDepth, const ezVec2& vVelocity = ezVec2::MakeZero());

  /// Initial state from a coarser solution of the same area: level and velocity of the coarse cells (which need a Fetch()).
  void InitFromCoarse(const ezShallowWaterSolver& coarse);

  /// Simulates exactly this many seconds. After each batch of steps (some hundredths of a second) onBatch gets the time done
  /// so far, the simulation stops when it returns false. Fails when stopped or if the graphics card cannot do it.
  ezResult Run(double fSeconds, ezDelegate<bool(double)> onBatch = {});

  /// Multiplies the depth wherever the surface is above fKeepBelow, velocities stay. Not mass conserving, to reach the
  /// steady state sooner.
  ezResult ScaleDepth(float fFactor, float fKeepBelow);

  /// From now on Run() adds every 8th step to an average.
  void StartAverage();
  /// Sums over all samples, one per cell of the grid.
  ezResult GetAverage(ezDynamicArray<ezRiverBakeSum>& out_sums, ezUInt32& out_uiSamples);

  /// Copies the cells from the graphics card. Needed after Run() and ScaleDepth() before cells are read or set.
  ezResult Fetch();

  ezUInt32 GetWidth() const { return m_uiWidth; }
  ezUInt32 GetHeight() const { return m_uiHeight; }
  float GetCellSize() const { return m_fDx; }
  float GetDepth(ezUInt32 x, ezUInt32 y) const { return Cell(x, y).x; }
  ezVec2 GetDischargePerWidth(ezUInt32 x, ezUInt32 y) const { return ezVec2(Cell(x, y).y, Cell(x, y).z); }
  ezVec2 GetVelocity(ezUInt32 x, ezUInt32 y) const;
  float GetBed(ezUInt32 x, ezUInt32 y) const { return m_Cells[Index(x, y)].w + m_fZOffset; }
  bool IsWall(ezUInt32 x, ezUInt32 y) const { return m_Cells[Index(x, y)].w >= ezRiverBed::WallHeight * 0.5f; }

  double GetTime() const { return m_fTime; }
  double GetVolume() const;                                      ///< does not need a Fetch()
  double GetInflowVolume() const { return m_fInflow * m_fTime; } ///< everything added so far
  double GetOutflowVolume() const { return m_fOutflowVolume; }   ///< everything removed so far
  ezUInt64 GetCellUpdates() const { return m_uiCellUpdates; }

private:
  struct Gpu;

  ezUInt32 Index(ezUInt32 x, ezUInt32 y) const;
  const ezVec4& Cell(ezUInt32 x, ezUInt32 y) const
  {
    EZ_ASSERT_DEBUG(!m_bCellsOutdated, "Call Fetch() first");
    return m_Cells[Index(x, y)];
  }
  ezResult RunOnMainThread(ezDelegate<ezResult()> func) const;
  ezResult Upload();

  ezUInt32 m_uiWidth = 0, m_uiHeight = 0, m_uiStride = 0;
  ezUInt32 m_uiTilesX = 0, m_uiTilesY = 0;
  float m_fDx = 1.0f;
  float m_fZOffset = 0.0f;
  float m_fMaxSpeed = 1.0f; ///< fastest wave of the initial state
  double m_fTime = 0, m_fOutflowVolume = 0, m_fVolume = 0;
  double m_fInflow = 0;     ///< m^3/s
  ezUInt64 m_uiCellUpdates = 0;
  ezUInt32 m_uiBatchSteps = 16;
  ezUInt32 m_uiSamples = 0;
  bool m_bAverage = false;

  ezRiverFlowSettings m_Settings;
  ezDynamicArray<ezVec4> m_Cells; ///< depth, discharge per width x, y, bed; with a border of walls
  bool m_bCellsOutdated = false;  ///< the graphics card has newer ones
  bool m_bCellsChanged = true;    ///< the graphics card does not have them yet
  ezUniquePtr<Gpu> m_pGpu;
};
