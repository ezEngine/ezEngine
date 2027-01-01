#include <RiverPlugin/RiverPluginPCH.h>

#include <Foundation/IO/CompressedStreamZstd.h>
#include <Foundation/Math/Float16.h>
#include <RiverPlugin/Resources/RiverData.h>

namespace
{
  constexpr ezUInt32 RiverFileMagic = 0x56525A45; // "EZRV"
  constexpr ezUInt32 RiverFileVersion = 1;
  constexpr float RiverLookupBlockSize = 2.0f;    // m, of the lookup
} // namespace

ezResult ezRiverData::Write(ezStreamWriter& inout_stream) const
{
#ifdef BUILDSYSTEM_ENABLE_ZSTD_SUPPORT
  const ezUInt32 n = m_Vertices.GetCount();
  inout_stream << RiverFileMagic << RiverFileVersion << n << m_Indices.GetCount() << m_fCellSize << m_vOrigin.x << m_vOrigin.y;
  inout_stream << m_fMinLevel << m_fMaxLevel << m_fDischarge << m_fSimulatedTime << m_fMaxSpeed;

  ezCompressedStreamWriterZstd compressed(&inout_stream, 4, ezCompressedStreamWriterZstd::Compression::Average, 256);
  ezDynamicArray<ezUInt16> plane;
  plane.SetCountUninitialized(n);
  const float fToLevel = 65535.0f / ezMath::Max(m_fMaxLevel - m_fMinLevel, 1e-3f);
  for (ezUInt32 p = 0; p < 3 + ezRiverVertex::ValueCount; ++p)
  {
    for (ezUInt32 i = 0; i < n; ++i)
    {
      const ezRiverVertex& v = m_Vertices[i];
      if (p < 2)
        plane[i] = static_cast<ezUInt16>((v.m_vPosition.GetData()[p] - m_vOrigin.GetData()[p]) / m_fCellSize);
      else if (p == 2)
        plane[i] = static_cast<ezUInt16>(ezMath::Clamp((v.m_vPosition.z - m_fMinLevel) * fToLevel + 0.5f, 0.0f, 65535.0f));
      else
        plane[i] = ezFloat16(v.GetValues()[p - 3]).GetRawData();
    }
    EZ_SUCCEED_OR_RETURN(compressed.WriteBytes(plane.GetData(), n * sizeof(ezUInt16)));
  }

  ezDynamicArray<ezUInt32> differences;
  differences.SetCountUninitialized(m_Indices.GetCount());
  for (ezUInt32 i = 0; i < m_Indices.GetCount(); ++i)
    differences[i] = m_Indices[i] - (i > 0 ? m_Indices[i - 1] : 0);
  EZ_SUCCEED_OR_RETURN(compressed.WriteBytes(differences.GetData(), differences.GetCount() * sizeof(ezUInt32)));
  return compressed.FinishCompressedStream();
#else
  return EZ_FAILURE;
#endif
}

ezResult ezRiverData::Read(ezStreamReader& inout_stream)
{
#ifdef BUILDSYSTEM_ENABLE_ZSTD_SUPPORT
  ezUInt32 uiMagic = 0, uiVersion = 0, n = 0, uiIndices = 0;
  inout_stream >> uiMagic >> uiVersion;
  if (uiMagic != RiverFileMagic || uiVersion != RiverFileVersion)
    return EZ_FAILURE;
  inout_stream >> n >> uiIndices >> m_fCellSize >> m_vOrigin.x >> m_vOrigin.y;
  inout_stream >> m_fMinLevel >> m_fMaxLevel >> m_fDischarge >> m_fSimulatedTime >> m_fMaxSpeed;
  if (n > 100000000 || uiIndices > 600000000 || uiIndices % 3 != 0 || !(m_fCellSize > 0))
    return EZ_FAILURE;

  m_Vertices.SetCountUninitialized(n);
  ezCompressedStreamReaderZstd compressed(&inout_stream);
  ezDynamicArray<ezUInt16> plane;
  plane.SetCountUninitialized(n);
  const float fFromLevel = ezMath::Max(m_fMaxLevel - m_fMinLevel, 1e-3f) / 65535.0f;
  for (ezUInt32 p = 0; p < 3 + ezRiverVertex::ValueCount; ++p)
  {
    if (compressed.ReadBytes(plane.GetData(), n * sizeof(ezUInt16)) != n * sizeof(ezUInt16))
      return EZ_FAILURE;
    for (ezUInt32 i = 0; i < n; ++i)
    {
      ezRiverVertex& v = m_Vertices[i];
      if (p < 2)
      {
        v.m_vPosition.GetData()[p] = m_vOrigin.GetData()[p] + (plane[i] + 0.5f) * m_fCellSize;
      }
      else if (p == 2)
      {
        v.m_vPosition.z = m_fMinLevel + plane[i] * fFromLevel;
      }
      else
      {
        ezFloat16 half;
        half.SetRawData(plane[i]);
        v.GetValues()[p - 3] = half;
      }
    }
  }

  m_Indices.SetCountUninitialized(uiIndices);
  if (compressed.ReadBytes(m_Indices.GetData(), uiIndices * sizeof(ezUInt32)) != uiIndices * sizeof(ezUInt32))
    return EZ_FAILURE;
  for (ezUInt32 i = 0; i < uiIndices; ++i)
  {
    m_Indices[i] += i > 0 ? m_Indices[i - 1] : 0;
    if (m_Indices[i] >= n)
      return EZ_FAILURE;
  }
  BuildLookup();
  return EZ_SUCCESS;
#else
  return EZ_FAILURE;
#endif
}

void ezRiverData::BuildLookup()
{
  m_BlockStart.Clear();
  m_BlockTriangles.Clear();
  m_uiBlocksX = m_uiBlocksY = 0;
  m_vMin = m_vMax = ezVec2::MakeZero();
  if (IsEmpty())
    return;

  m_vMin = ezVec2(ezMath::MaxValue<float>());
  m_vMax = -m_vMin;
  for (const ezRiverVertex& v : m_Vertices)
  {
    m_vMin = m_vMin.CompMin(v.m_vPosition.GetAsVec2());
    m_vMax = m_vMax.CompMax(v.m_vPosition.GetAsVec2());
  }
  m_uiBlocksX = static_cast<ezUInt32>((m_vMax.x - m_vMin.x) / RiverLookupBlockSize) + 1;
  m_uiBlocksY = static_cast<ezUInt32>((m_vMax.y - m_vMin.y) / RiverLookupBlockSize) + 1;

  auto forBlocks = [&](ezUInt32 uiTriangle, auto&& func)
  {
    const ezVec2 a = m_Vertices[m_Indices[uiTriangle * 3]].m_vPosition.GetAsVec2(), b = m_Vertices[m_Indices[uiTriangle * 3 + 1]].m_vPosition.GetAsVec2(), c = m_Vertices[m_Indices[uiTriangle * 3 + 2]].m_vPosition.GetAsVec2();
    const ezVec2 lo = (a.CompMin(b).CompMin(c) - m_vMin) / RiverLookupBlockSize, hi = (a.CompMax(b).CompMax(c) - m_vMin) / RiverLookupBlockSize;
    for (ezUInt32 y = static_cast<ezUInt32>(lo.y); y <= static_cast<ezUInt32>(hi.y); ++y)
      for (ezUInt32 x = static_cast<ezUInt32>(lo.x); x <= static_cast<ezUInt32>(hi.x); ++x)
        func(y * m_uiBlocksX + x);
  };
  // count, then fill from the back
  const ezUInt32 uiTriangles = m_Indices.GetCount() / 3;
  m_BlockStart.SetCount(m_uiBlocksX * m_uiBlocksY + 1);
  for (ezUInt32 t = 0; t < uiTriangles; ++t)
    forBlocks(t, [&](ezUInt32 uiBlock)
      { ++m_BlockStart[uiBlock]; });
  ezUInt32 uiSum = 0;
  for (ezUInt32& uiStart : m_BlockStart)
  {
    uiSum += uiStart;
    uiStart = uiSum;
  }
  m_BlockTriangles.SetCountUninitialized(uiSum);
  for (ezUInt32 t = 0; t < uiTriangles; ++t)
    forBlocks(t, [&](ezUInt32 uiBlock)
      { m_BlockTriangles[--m_BlockStart[uiBlock]] = t; });
}

bool ezRiverData::Sample(const ezVec2& vWorldPos, ezRiverSample& out_sample) const
{
  if (m_BlockStart.IsEmpty() || !(vWorldPos.x >= m_vMin.x && vWorldPos.y >= m_vMin.y && vWorldPos.x <= m_vMax.x && vWorldPos.y <= m_vMax.y))
    return false;
  const ezVec2 vBlock = (vWorldPos - m_vMin) / RiverLookupBlockSize;
  const ezUInt32 uiBlock = static_cast<ezUInt32>(vBlock.y) * m_uiBlocksX + static_cast<ezUInt32>(vBlock.x);
  for (ezUInt32 k = m_BlockStart[uiBlock]; k < m_BlockStart[uiBlock + 1]; ++k)
  {
    const ezUInt32 t = m_BlockTriangles[k] * 3;
    const ezRiverVertex& a = m_Vertices[m_Indices[t]];
    const ezRiverVertex& b = m_Vertices[m_Indices[t + 1]];
    const ezRiverVertex& c = m_Vertices[m_Indices[t + 2]];
    const ezVec3 ab = b.m_vPosition - a.m_vPosition, ac = c.m_vPosition - a.m_vPosition;
    const float px = vWorldPos.x - a.m_vPosition.x, py = vWorldPos.y - a.m_vPosition.y;
    const float fArea = ab.x * ac.y - ab.y * ac.x;
    if (fArea <= 0)
      continue;
    const float wb = (px * ac.y - py * ac.x) / fArea, wc = (ab.x * py - ab.y * px) / fArea, wa = 1.0f - wb - wc;
    if (ezMath::Min(wa, wb, wc) < -1e-4f)
      continue;

    const float fDepth = wa * a.m_fDepth + wb * b.m_fDepth + wc * c.m_fDepth;
    if (fDepth <= 0.01f)
      return false;
    out_sample.m_fDepth = fDepth;
    out_sample.m_fLevel = a.m_vPosition.z + wb * ab.z + wc * ac.z;
    out_sample.m_vVelocity = a.m_vVelocity * wa + b.m_vVelocity * wb + c.m_vVelocity * wc;
    out_sample.m_fTurbulence = wa * a.m_fTurbulence + wb * b.m_fTurbulence + wc * c.m_fTurbulence;
    out_sample.m_vNormal = ab.CrossRH(ac).GetNormalized();
    return true;
  }
  return false;
}
