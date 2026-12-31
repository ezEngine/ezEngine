// The river solver on the graphics card (RiverPlugin/Baking/ShallowWaterSolver.cpp), shared by its shaders and C++.
// The grid is stored row by row with a border of walls, a tile is what one thread group of RiverBakeStep.ezShader updates.

#pragma once

#include <Shaders/Common/ConstantBufferMacros.h>
#include <Shaders/Common/Platforms.h>

#define RIVER_TILE_SIZE 16
#define RIVER_BORDER 2

/// The same for all passes of one grid.
CONSTANT_BUFFER(ezRiverBakeConstants, 1)
{
  UINT2(TileGrid);        ///< tiles in x and y
  UINT1(Stride);          ///< cells from one row to the next
  FLOAT1(CellSize);       ///< metres
  FLOAT1(Cfl);
  FLOAT1(SlowestWave);    ///< the time step never assumes waves slower than this, m/s
  FLOAT1(Friction);       ///< gravity * Manning^2
  FLOAT1(Viscosity);      ///< constant part of the eddy viscosity, m^2/s
  FLOAT1(MixingLengthSq); ///< (Smagorinsky * cell size)^2
};

/// Changes from pass to pass.
BEGIN_PUSH_CONSTANTS(ezRiverBakePass)
{
  FLOAT1(RunTime);   ///< Control: the simulated time until everything stops, 0 = continue with what is left
  UINT1(FirstStep);  ///< Control: start counting for a new batch
  UINT1(FirstInput); ///< Volume: the buffer the batch started with
  FLOAT1(Factor);    ///< Scale
  FLOAT1(KeepBelow); ///< Scale: water with its surface below stays as it is
}
END_PUSH_CONSTANTS(ezRiverBakePass)

/// What the steps tell each other and, after a batch, the CPU.
struct ezRiverBakeControl
{
  FLOAT1(TimeLeft);
  FLOAT1(TimeStep);   ///< 0 = nothing left to do, all further steps of the batch do nothing
  UINT1(FastestWave); ///< of the last step, bits of a float (positive floats sort like their bits)
  FLOAT1(Elapsed);    ///< simulated by this batch
  UINT1(Steps);       ///< done by this batch
  UINT1(TileUpdates);
  UINT1(Samples);     ///< of the average
  UINT1(Unused);
};

#define RIVER_OUTFLOW_NONE 0
#define RIVER_OUTFLOW_FREE 1
#define RIVER_OUTFLOW_LEVEL 2

/// A cell in an inflow, an outflow or both.
struct ezRiverBakeBoundary
{
  UINT1(Cell);
  UINT1(Tile);
  UINT1(Outflow);       ///< RIVER_OUTFLOW_*
  FLOAT1(OutflowValue); ///< free: 1 / length of the outflow, level: depth to hold
  FLOAT3(Inflow);       ///< added per second: depth and the two discharges per width
  FLOAT1(Unused);
};

/// Sums over the samples in which the cell was wet.
struct ezRiverBakeSum
{
  FLOAT2(Discharge);
  FLOAT2(Velocity);
  FLOAT1(VelocitySq);
  FLOAT1(Depth);
  FLOAT1(Level);
  FLOAT1(Wet);
};
