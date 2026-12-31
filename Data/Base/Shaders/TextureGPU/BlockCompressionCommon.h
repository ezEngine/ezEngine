#pragma once

#include <Shaders/Common/Platforms.h>
#include <Shaders/TextureGPU/BlockCompressionConstants.h>

// Every block is compressed by one thread group. All threads of the group try different encodings of the same block
// and the one with the smallest squared error is stored.
#define NUM_THREADS 64

ByteAddressBuffer SourcePixels BIND_GROUP(BG_DRAW_CALL);
RWStructuredBuffer<uint> TargetBlocks BIND_GROUP(BG_DRAW_CALL);

/// Returns the byte offset of a pixel inside of a block.
uint GetPixelOffset(uint2 vBlock, uint uiPixel, uint uiBytesPerPixel)
{
  const uint2 vPixel = vBlock * 4 + uint2(uiPixel & 3, uiPixel >> 2);
  return vPixel.y * GET_PUSH_CONSTANT(ezBlockCompressionConstants, SourceRowPitch) + vPixel.x * uiBytesPerPixel;
}

/// Loads a pixel of an 8 bit per channel image. Returns integers between 0 and 255, channels that the source doesn't have are 0.
/// Signed values are offset by 128.
uint4 LoadPixel8(uint2 vBlock, uint uiPixel)
{
  const uint uiType = GET_PUSH_CONSTANT(ezBlockCompressionConstants, SourceType);
  const uint uiBytesPerPixel = 1u << uiType;
  const uint uiOffset = GetPixelOffset(vBlock, uiPixel, uiBytesPerPixel);

  uint uiValue = SourcePixels.Load(uiOffset & ~3u) >> ((uiOffset & 3u) * 8u);

  if (uiType == BLOCKCOMPRESSION_SOURCE_R8)
    uiValue &= 0xFFu;
  else if (uiType == BLOCKCOMPRESSION_SOURCE_RG8)
    uiValue &= 0xFFFFu;

  if (GET_PUSH_CONSTANT(ezBlockCompressionConstants, IsSigned) != 0)
    uiValue ^= 0x80808080u;

  return uint4(uiValue, uiValue >> 8, uiValue >> 16, uiValue >> 24) & 0xFFu;
}

/// The sums that are needed to compute the average and the covariance matrix of a set of pixels.
struct PixelMoments
{
  float m_fCount;
  float4 m_vSum;
  float4 m_vDiag;  ///< xx, yy, zz, ww
  float4 m_vOffA;  ///< xy, xz, xw, yz
  float2 m_vOffB;  ///< yw, zw
};

PixelMoments PixelMomentsInit()
{
  PixelMoments m;
  m.m_fCount = 0;
  m.m_vSum = float4(0, 0, 0, 0);
  m.m_vDiag = float4(0, 0, 0, 0);
  m.m_vOffA = float4(0, 0, 0, 0);
  m.m_vOffB = float2(0, 0);
  return m;
}

/// fWeight has to be 0 or 1.
void PixelMomentsAdd(inout PixelMoments m, float4 vPixel, float fWeight)
{
  const float4 v = vPixel * fWeight;
  m.m_fCount += fWeight;
  m.m_vSum += v;
  m.m_vDiag += v * v;
  m.m_vOffA += v.xxxy * v.yzwz;
  m.m_vOffB += v.yz * v.ww;
}

/// Removes a subset of the pixels.
PixelMoments PixelMomentsSubtract(PixelMoments a, PixelMoments b)
{
  PixelMoments m;
  m.m_fCount = a.m_fCount - b.m_fCount;
  m.m_vSum = a.m_vSum - b.m_vSum;
  m.m_vDiag = a.m_vDiag - b.m_vDiag;
  m.m_vOffA = a.m_vOffA - b.m_vOffA;
  m.m_vOffB = a.m_vOffB - b.m_vOffB;
  return m;
}

/// Computes the direction with the largest variance, or a null vector, if all pixels are the same.
///
/// fTotalVariance is the sum of the squared distances of all pixels to the average.
/// fAxisVariance is the part of it that is along the returned axis.
float4 ComputePrincipalAxis(PixelMoments m, uint uiNumIterations, out float fTotalVariance, out float fAxisVariance)
{
  const float4 vScaledSum = m.m_vSum / max(m.m_fCount, 1.0f);
  const float4 vDiag = max(m.m_vDiag - m.m_vSum * vScaledSum, 0.0f);
  const float4 vOffA = m.m_vOffA - m.m_vSum.xxxy * vScaledSum.yzwz;
  const float2 vOffB = m.m_vOffB - m.m_vSum.yz * vScaledSum.ww;

  const float4 r0 = float4(vDiag.x, vOffA.x, vOffA.y, vOffA.z);
  const float4 r1 = float4(vOffA.x, vDiag.y, vOffA.w, vOffB.x);
  const float4 r2 = float4(vOffA.y, vOffA.w, vDiag.z, vOffB.y);
  const float4 r3 = float4(vOffA.z, vOffB.x, vOffB.y, vDiag.w);

  // Start with the row that has the largest variance, it can't be orthogonal to the result
  const float fMax = max(max(vDiag.x, vDiag.y), max(vDiag.z, vDiag.w));
  float4 vAxis = vDiag.x == fMax ? r0 : (vDiag.y == fMax ? r1 : (vDiag.z == fMax ? r2 : r3));

  fTotalVariance = dot(vDiag, float4(1, 1, 1, 1));
  fAxisVariance = 0;

  // The subtraction isn't exact, so the variance of identical pixels may be slightly above zero
  if (fMax <= dot(m.m_vDiag, float4(1, 1, 1, 1)) * 0.000001f)
    return float4(0, 0, 0, 0);

  vAxis /= length(vAxis);

  for (uint i = 0; i < uiNumIterations; ++i)
  {
    vAxis = float4(dot(r0, vAxis), dot(r1, vAxis), dot(r2, vAxis), dot(r3, vAxis));
    fAxisVariance = length(vAxis);
    vAxis /= fAxisVariance;
  }

  return vAxis;
}

/// The sums that are needed to compute the endpoints with the least squared error for given interpolation weights.
struct LeastSquares
{
  float m_fAA;
  float m_fAB;
  float m_fBB;
  float4 m_vA;
  float4 m_vB;
};

LeastSquares LeastSquaresInit()
{
  LeastSquares ls;
  ls.m_fAA = 0;
  ls.m_fAB = 0;
  ls.m_fBB = 0;
  ls.m_vA = float4(0, 0, 0, 0);
  ls.m_vB = float4(0, 0, 0, 0);
  return ls;
}

/// fWeight is the weight of endpoint B.
void LeastSquaresAdd(inout LeastSquares ls, float4 vPixel, float fWeight)
{
  const float a = 1.0f - fWeight;
  ls.m_fAA += a * a;
  ls.m_fAB += a * fWeight;
  ls.m_fBB += fWeight * fWeight;
  ls.m_vA += a * vPixel;
  ls.m_vB += fWeight * vPixel;
}

/// Returns false if there is no unique solution, because all pixels use the same weight.
bool LeastSquaresSolve(LeastSquares ls, out float4 vEndpointA, out float4 vEndpointB)
{
  const float fDet = ls.m_fAA * ls.m_fBB - ls.m_fAB * ls.m_fAB;
  const float fInvDet = fDet > 0.0001f ? 1.0f / fDet : 0.0f;

  vEndpointA = (ls.m_fBB * ls.m_vA - ls.m_fAB * ls.m_vB) * fInvDet;
  vEndpointB = (ls.m_fAA * ls.m_vB - ls.m_fAB * ls.m_vA) * fInvDet;
  return fDet > 0.0001f;
}

static uint4 s_BlockBits;
static uint s_BlockBitPos;

void BeginBlockBits()
{
  s_BlockBits = uint4(0, 0, 0, 0);
  s_BlockBitPos = 0;
}

/// Appends up to 16 bits to the block. uiValue must not have any higher bits set.
void AppendBlockBits(uint uiValue, uint uiNumBits)
{
  if (uiNumBits == 0)
    return;

  const uint uiWord = s_BlockBitPos >> 5;
  const uint uiShift = s_BlockBitPos & 31u;
  const uint uiLow = uiValue << uiShift;
  const uint uiHigh = uiShift > 16u ? (uiValue >> (32u - uiShift)) : 0u;

  // Dynamic indexing of vector components isn't supported by all compilers
  s_BlockBits.x |= uiWord == 0u ? uiLow : 0u;
  s_BlockBits.y |= uiWord == 1u ? uiLow : (uiWord == 0u ? uiHigh : 0u);
  s_BlockBits.z |= uiWord == 2u ? uiLow : (uiWord == 1u ? uiHigh : 0u);
  s_BlockBits.w |= uiWord == 3u ? uiLow : (uiWord == 2u ? uiHigh : 0u);
  s_BlockBitPos += uiNumBits;
}
