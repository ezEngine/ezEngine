#include <RiverPlugin/RiverPluginPCH.h>

#include <RiverPlugin/Baking/RiverBedBuilder.h>

void ezRiverBedBuilder::Init(ezUInt32 uiWidth, ezUInt32 uiHeight, float fCellSize, float fBoxTop, float fGap, ezUInt32 uiSamples)
{
  m_uiWidth = uiWidth;
  m_uiHeight = uiHeight;
  m_fCellSize = fCellSize;
  m_fBoxTop = fBoxTop;
  m_fGap = fGap;
  m_uiSamples = uiSamples;
  m_Sample.Clear();
  m_Sample.SetCountUninitialized(uiWidth * uiHeight * uiSamples * uiSamples);
  for (float& f : m_Sample)
    f = -ezMath::MaxValue<float>();
  m_Spans.Clear();
}

template <typename Func>
void ezRiverBedBuilder::Rasterize(ezArrayPtr<const ezVec3> positions, ezArrayPtr<const ezUInt32> indices, Func&& func) const
{
  const ezInt32 w = m_uiWidth * m_uiSamples, h = m_uiHeight * m_uiSamples;
  const float fScale = m_uiSamples / m_fCellSize;
  for (ezUInt32 t = 0; t + 2 < indices.GetCount(); t += 3)
  {
    // in sample coordinates, sample (i, j) at the point (i, j)
    ezVec3 p[3];
    for (int i = 0; i < 3; ++i)
    {
      const ezVec3& v = positions[indices[t + i]];
      p[i].Set(v.x * fScale - 0.5f, v.y * fScale - 0.5f, v.z);
    }
    const float fArea = (p[1].x - p[0].x) * (p[2].y - p[0].y) - (p[2].x - p[0].x) * (p[1].y - p[0].y);
    if (ezMath::Abs(fArea) < 1e-6f)
      continue;
    const float fInv = 1.0f / fArea;
    const ezInt32 x0 = ezMath::Max(0, ezMath::CeilToInt(ezMath::Min(p[0].x, p[1].x, p[2].x) - 1e-3f));
    const ezInt32 x1 = ezMath::Min(w - 1, ezMath::FloorToInt(ezMath::Max(p[0].x, p[1].x, p[2].x) + 1e-3f));
    const ezInt32 y0 = ezMath::Max(0, ezMath::CeilToInt(ezMath::Min(p[0].y, p[1].y, p[2].y) - 1e-3f));
    const ezInt32 y1 = ezMath::Min(h - 1, ezMath::FloorToInt(ezMath::Max(p[0].y, p[1].y, p[2].y) + 1e-3f));
    for (ezInt32 y = y0; y <= y1; ++y)
    {
      for (ezInt32 x = x0; x <= x1; ++x)
      {
        const float a = ((p[1].x - x) * (p[2].y - y) - (p[2].x - x) * (p[1].y - y)) * fInv;
        const float b = ((p[2].x - x) * (p[0].y - y) - (p[0].x - x) * (p[2].y - y)) * fInv;
        const float c = 1.0f - a - b;
        // generous on the edges, so that no sample falls between two triangles
        if (a < -1e-4f || b < -1e-4f || c < -1e-4f)
          continue;
        func(x, y, a * p[0].z + b * p[1].z + c * p[2].z, fArea < 0);
      }
    }
  }
}

void ezRiverBedBuilder::AddGround(ezArrayPtr<const ezVec3> positions, ezArrayPtr<const ezUInt32> indices)
{
  const ezUInt32 w = m_uiWidth * m_uiSamples;
  Rasterize(positions, indices, [&](ezInt32 x, ezInt32 y, float z, bool)
    { m_Sample[y * w + x] = ezMath::Max(m_Sample[y * w + x], z); });
}

void ezRiverBedBuilder::AddSolid(ezArrayPtr<const ezVec3> positions, ezArrayPtr<const ezUInt32> indices)
{
  if (positions.IsEmpty())
    return;
  ezVec3 vMin = positions[0], vMax = positions[0];
  for (const ezVec3& v : positions)
  {
    vMin = vMin.CompMin(v);
    vMax = vMax.CompMax(v);
  }
  const float fScale = m_uiSamples / m_fCellSize;
  const ezInt32 w = m_uiWidth * m_uiSamples, h = m_uiHeight * m_uiSamples;
  const ezInt32 x0 = ezMath::Max(0, static_cast<ezInt32>(vMin.x * fScale) - 1), x1 = ezMath::Min(w, static_cast<ezInt32>(vMax.x * fScale) + 2);
  const ezInt32 y0 = ezMath::Max(0, static_cast<ezInt32>(vMin.y * fScale) - 1), y1 = ezMath::Min(h, static_cast<ezInt32>(vMax.y * fScale) + 2);
  if (x0 >= x1 || y0 >= y1 || vMin.z > m_fBoxTop)
    return;

  struct Hit
  {
    EZ_DECLARE_POD_TYPE();
    float m_fMin, m_fMax;
    bool m_bBelow;
  };
  ezDynamicArray<Hit> hits;
  hits.SetCount((x1 - x0) * (y1 - y0), {ezMath::MaxValue<float>(), -ezMath::MaxValue<float>(), false});
  Rasterize(positions, indices, [&](ezInt32 x, ezInt32 y, float z, bool bDown)
    {
      Hit& hit = hits[(y - y0) * (x1 - x0) + x - x0];
      hit.m_fMin = ezMath::Min(hit.m_fMin, z);
      hit.m_fMax = ezMath::Max(hit.m_fMax, z);
      hit.m_bBelow |= bDown; //
    });
  for (ezInt32 y = y0; y < y1; ++y)
  {
    for (ezInt32 x = x0; x < x1; ++x)
    {
      const Hit& hit = hits[(y - y0) * (x1 - x0) + x - x0];
      if (hit.m_fMax < hit.m_fMin)
        continue;
      // without a face below it the object reaches down to its lowest point
      const float fBottom = hit.m_bBelow ? hit.m_fMin : vMin.z;
      m_Spans.PushBack({fBottom, hit.m_fMax, static_cast<ezUInt32>(y * w + x)});
    }
  }
}

void ezRiverBedBuilder::Finalize(ezRiverBed& out_bed)
{
  // stacked solids: the lowest first
  m_Spans.Sort([](const Span& a, const Span& b)
    { return a.m_uiSample != b.m_uiSample ? a.m_uiSample < b.m_uiSample : (a.m_fBottom != b.m_fBottom ? a.m_fBottom < b.m_fBottom : a.m_fTop < b.m_fTop); });
  for (const Span& span : m_Spans)
  {
    float& g = m_Sample[span.m_uiSample];
    if (g == -ezMath::MaxValue<float>() || span.m_fBottom <= g + m_fGap)
      g = ezMath::Max(g, span.m_fTop);
  }
  m_Spans.Clear();

  const ezUInt32 s = m_uiSamples, w = m_uiWidth * s;
  out_bed.Init(m_uiWidth, m_uiHeight, m_fCellSize, ezRiverBed::WallHeight);
  for (ezUInt32 y = 0; y < m_uiHeight; ++y)
  {
    for (ezUInt32 x = 0; x < m_uiWidth; ++x)
    {
      float fSum = 0;
      ezUInt32 uiCount = 0;
      for (ezUInt32 j = 0; j < s; ++j)
      {
        for (ezUInt32 i = 0; i < s; ++i)
        {
          const float f = m_Sample[(y * s + j) * w + x * s + i];
          if (f > -ezMath::MaxValue<float>())
          {
            fSum += f;
            ++uiCount;
          }
        }
      }
      if (uiCount * 2 >= s * s)
        out_bed.At(x, y) = fSum / uiCount;
    }
  }
}
