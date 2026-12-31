#pragma once

#include <Shaders/TextureGPU/BlockCompressionCommon.h>

// Compression of a single channel with the BC4 layout, also used for BC5 and the alpha channel of BC3.
//
// The endpoints with the least error are close to the minimum and maximum of the block, so all endpoints in a window around those
// are tested. This is done once for each of the two palette types.

groupshared uint g_BC4Values[16];
groupshared uint g_BC4BestKey;
groupshared uint g_BC4BestEndpoints;

uint BC4PaletteEntry(uint a0, uint a1, uint uiIndex)
{
  if (uiIndex == 0)
    return a0;
  if (uiIndex == 1)
    return a1;

  if (a0 > a1)
    return ((8 - uiIndex) * a0 + (uiIndex - 1) * a1 + 3) / 7;

  if (uiIndex == 6)
    return 0;
  if (uiIndex == 7)
    return 255;

  return ((6 - uiIndex) * a0 + (uiIndex - 1) * a1 + 2) / 5;
}

/// Squared error of the block for the given endpoints, using the nearest palette entry for every pixel.
uint BC4Error(uint uiValues[16], uint a0, uint a1)
{
  const float4 vA0 = float4(a0, a0, a0, a0);
  const float4 vA1 = float4(a1, a1, a1, a1);

  float4 vPalette0;
  float4 vPalette1;

  if (a0 > a1)
  {
    vPalette0 = floor((vA0 * float4(7, 6, 5, 4) + vA1 * float4(0, 1, 2, 3) + 3.0f) * (1.0f / 7.0f) + 0.01f);
    vPalette1 = floor((vA0 * float4(3, 2, 1, 0) + vA1 * float4(4, 5, 6, 7) + 3.0f) * (1.0f / 7.0f) + 0.01f);
  }
  else
  {
    vPalette0 = floor((vA0 * float4(5, 4, 3, 2) + vA1 * float4(0, 1, 2, 3) + 2.0f) * (1.0f / 5.0f) + 0.01f);
    vPalette1 = floor((vA0 * float4(1, 0, 0, 0) + vA1 * float4(4, 5, 0, 0) + 2.0f) * (1.0f / 5.0f) + 0.01f);
    vPalette1.zw = float2(0, 255);
  }

  float fError = 0;
  for (uint i = 0; i < 16; ++i)
  {
    const float fValue = uiValues[i];
    const float4 vDiff = min(abs(vPalette0 - fValue), abs(vPalette1 - fValue));
    const float fDiff = min(min(vDiff.x, vDiff.y), min(vDiff.z, vDiff.w));
    fError += fDiff * fDiff;
  }

  return uint(fError);
}

/// Compresses the values in g_BC4Values. Has to be called by all threads of the group.
uint2 CompressBC4(uint uiThread)
{
  if (uiThread == 0)
    g_BC4BestKey = 0xFFFFFFFFu;

  GroupMemoryBarrierWithGroupSync();

  uint uiValues[16];
  int iMin = 255;
  int iMax = 0;
  int iInnerMin = 247; // the 6 value palette can represent 0 and 255 for free, so ignore values close to those
  int iInnerMax = 9;

  uint i;
  for (i = 0; i < 16; ++i)
  {
    const uint uiValue = g_BC4Values[i];
    uiValues[i] = uiValue;

    iMin = min(iMin, int(uiValue));
    iMax = max(iMax, int(uiValue));

    if (uiValue > 8 && uiValue < 248)
    {
      iInnerMin = min(iInnerMin, int(uiValue));
      iInnerMax = max(iInnerMax, int(uiValue));
    }
  }

  uint uiBestError = 0xFFFFFFFFu;
  uint uiBestEndpoints = 0;

  // 32 x 32 combinations per palette type. The windows extend further to the inside of the value range than to the outside.
  for (i = 0; i < 32; ++i)
  {
    const uint uiCombination = (i & 15u) * NUM_THREADS + uiThread;
    const int iOffset0 = int(uiCombination & 31u);
    const int iOffset1 = int(uiCombination >> 5);

    int a0, a1;
    bool bValid;

    if (i < 16)
    {
      a0 = iMax + 11 - iOffset0;
      a1 = iMin - 11 + iOffset1;
      bValid = a0 > a1;
    }
    else
    {
      a0 = iInnerMin - 11 + iOffset0;
      a1 = iInnerMax + 11 - iOffset1;
      bValid = a0 <= a1;
    }

    if (bValid && min(a0, a1) >= 0 && max(a0, a1) <= 255)
    {
      const uint uiError = BC4Error(uiValues, uint(a0), uint(a1));
      if (uiError < uiBestError)
      {
        uiBestError = uiError;
        uiBestEndpoints = uint(a0) | (uint(a1) << 8);
      }
    }
  }

  // The error is at most 16 * 255 * 255, which leaves enough bits for the thread index
  const uint uiKey = uiBestError == 0xFFFFFFFFu ? 0xFFFFFFFFu : ((uiBestError << 6) | uiThread);
  InterlockedMin(g_BC4BestKey, uiKey);

  GroupMemoryBarrierWithGroupSync();

  if (g_BC4BestKey == uiKey && uiKey != 0xFFFFFFFFu)
    g_BC4BestEndpoints = uiBestEndpoints;

  GroupMemoryBarrierWithGroupSync();

  const uint e0 = g_BC4BestEndpoints & 0xFFu;
  const uint e1 = g_BC4BestEndpoints >> 8;

  BeginBlockBits();
  if (GET_PUSH_CONSTANT(ezBlockCompressionConstants, IsSigned) != 0)
    AppendBlockBits((e0 | (e1 << 8)) ^ 0x8080u, 16);
  else
    AppendBlockBits(e0 | (e1 << 8), 16);

  for (i = 0; i < 16; ++i)
  {
    uint uiBestIndex = 0;
    int iBestDiff = 1000;

    for (uint uiIndex = 0; uiIndex < 8; ++uiIndex)
    {
      const int iDiff = abs(int(BC4PaletteEntry(e0, e1, uiIndex)) - int(uiValues[i]));
      if (iDiff < iBestDiff)
      {
        iBestDiff = iDiff;
        uiBestIndex = uiIndex;
      }
    }

    AppendBlockBits(uiBestIndex, 3);
  }

  return s_BlockBits.xy;
}
