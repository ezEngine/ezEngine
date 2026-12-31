// Common to the shaders of the river solver. A cell is (depth, discharge per width x, y, height of the bed).

#pragma once

#include "RiverBakeConstants.h"

static const float Gravity = 9.81;
static const float DryDepth = 0.001; // shallower cells do not move
static const float MaxVelocity = 15.0;

uint CellIndex(uint uiTile, uint2 vCellInTile)
{
  const uint2 vCell = uint2(uiTile % TileGrid.x, uiTile / TileGrid.x) * RIVER_TILE_SIZE + vCellInTile + RIVER_BORDER;
  return vCell.y * Stride + vCell.x;
}
