#include <RiverPlugin/RiverPluginPCH.h>

#include <Foundation/Threading/TaskSystem.h>
#include <Foundation/Utilities/Progress.h>
#include <RiverPlugin/Baking/RiverMeshBuilder.h>
#include <meshoptimizer/meshoptimizer.h>

namespace
{
  constexpr float ShoreMargin = 3.0f;  // m that the surface reaches under banks and boulders
  constexpr float WaveSpacing = 0.5f;  // m between vertices that stay where the shader lifts and lowers the water
  constexpr float StripLength = 32.0f; // m of the river that are simplified at once

  // What counts as equally bad for the level (m) and the values of ezRiverVertex.
  constexpr float Tolerances[] = {0.015f, 0.12f, 0.12f, 0.08f, 0.05f, 0.1f, 0.15f, 0.06f, 0.012f, 0.1f, 0.1f, 0.12f};
  // How much an error at the tolerance weighs against the shape of the triangles, m: moving a vertex by ten times that, or
  // the hidden edge under the banks by a third of it, is as bad.
  constexpr float ShapeTolerance = 1.0f;
  static_assert(EZ_ARRAY_SIZE(Tolerances) == 1 + ezRiverVertex::ValueCount);

  /// Values of the flow between the cells, 0 on land and outside.
  struct FlowReader
  {
    const ezRiverFlow& m_Flow;

    /// velocity x, y, depth, turbulence at a position in cells, 0.5 = centre of the first one
    ezVec4 At(float x, float y) const
    {
      const float w = static_cast<float>(m_Flow.m_uiWidth), h = static_cast<float>(m_Flow.m_uiHeight);
      const float px = ezMath::Clamp(x - 0.5f, 0.0f, w - 1.001f), py = ezMath::Clamp(y - 0.5f, 0.0f, h - 1.001f);
      const ezUInt32 x0 = static_cast<ezUInt32>(px), y0 = static_cast<ezUInt32>(py);
      const float fx = px - x0, fy = py - y0;
      const ezUInt32 i = y0 * m_Flow.m_uiWidth + x0;
      return (Cell(i) * (1 - fx) + Cell(i + 1) * fx) * (1 - fy) + (Cell(i + m_Flow.m_uiWidth) * (1 - fx) + Cell(i + m_Flow.m_uiWidth + 1) * fx) * fy;
    }

    /// The same for values of the cells.
    float Interpolate(ezArrayPtr<const float> values, float x, float y) const
    {
      const ezUInt32 w = m_Flow.m_uiWidth;
      const float px = ezMath::Clamp(x - 0.5f, 0.0f, w - 1.001f), py = ezMath::Clamp(y - 0.5f, 0.0f, m_Flow.m_uiHeight - 1.001f);
      const ezUInt32 x0 = static_cast<ezUInt32>(px), y0 = static_cast<ezUInt32>(py), i = y0 * w + x0;
      return ezMath::Lerp(ezMath::Lerp(values[i], values[i + 1], px - x0), ezMath::Lerp(values[i + w], values[i + w + 1], px - x0), py - y0);
    }

    ezVec4 Cell(ezUInt32 i) const { return ezVec4(m_Flow.m_Velocity[i].x, m_Flow.m_Velocity[i].y, m_Flow.m_Depth[i], m_Flow.m_Turbulence[i]); }
  };

  /// 0..1, where the current shears within a few decimetres: along stones and banks and in the seams of their wakes.
  float GetShearing(const FlowReader& flow, ezUInt32 x, ezUInt32 y, float fDx)
  {
    const float px = x + 0.5f, py = y + 0.5f, r = 0.2f / fDx;
    const ezVec4 xp = flow.At(px + r, py), xm = flow.At(px - r, py), yp = flow.At(px, py + r), ym = flow.At(px, py - r);
    const float fVorticity = ezMath::Abs((xp.y - xm.y) - (yp.x - ym.x)) / 0.4f;
    float fSpeed = 0;
    for (const ezVec4& f : {xp, xm, yp, ym})
      fSpeed = ezMath::Max(fSpeed, ezVec2(f.x, f.y).GetLength());
    return ezMath::Saturate((fVorticity - 0.5f) / 2.0f) * ezMath::Saturate(fSpeed * 1.8f - 0.25f);
  }

  /// Everything a vertex in the centre of a wet cell knows. Distances in metres, independent of the grid.
  void FillWetVertex(const FlowReader& flow, ezArrayPtr<const float> shearing, ezUInt32 x, ezUInt32 y, float fDx, ezRiverVertex& out_vertex)
  {
    const float px = x + 0.5f, py = y + 0.5f;
    const ezVec4 here = flow.Cell(y * flow.m_Flow.m_uiWidth + x);
    const ezVec2 velocity(here.x, here.y);
    const float speed = velocity.GetLength();
    const ezVec2 dir = velocity / ezMath::Max(speed, 0.05f);

    // the current around: how it turns and speeds up, and its average weighted with how much water there is
    ezVec3 around = ezVec3::MakeZero();
    auto add = [&](const ezVec4& f)
    { around += ezVec3(f.x, f.y, 1.0f) * ezMath::Saturate(f.z * 5.0f); };
    const float half = 0.5f / fDx;
    const ezVec4 xp = flow.At(px + half, py), xm = flow.At(px - half, py), yp = flow.At(px, py + half), ym = flow.At(px, py - half);
    for (const ezVec4& f : {here, xp, xm, yp, ym})
      add(f);
    for (int i = 0; i < 4; ++i)
      add(flow.At(px + ((i & 1) ? 1.0f : -1.0f) / fDx, py + ((i & 2) ? 1.0f : -1.0f) / fDx));

    // at the edge of land the velocity drops to zero, that is no shear worth showing
    const float inside = ezMath::Saturate(ezMath::Min(xp.z, xm.z, yp.z, ym.z) * 5.0f);
    const ezVec2 ddx(xp.x - xm.x, xp.y - xm.y), ddy(yp.x - ym.x, yp.y - ym.y);
    const float vorticity = (ddx.y - ddy.x) * inside;

    // What the water brings along from upstream, thinning out: foam that turbulence made, and the wakes of stones. The way
    // back follows every bend of the current.
    float foam = here.w, wake = shearing[y * flow.m_Flow.m_uiWidth + x];
    {
      ezVec2 p(px, py);
      float fSeconds = 0;
      for (float fDistance = fDx; fDistance < 6.0f; fDistance += fDx)
      {
        const ezVec4 a = flow.At(p.x, p.y);
        const float fSpeedA = ezVec2(a.x, a.y).GetLength();
        if (fSpeedA < 0.04f)
          break;
        const ezVec4 b = flow.At(p.x - 0.5f * a.x / fSpeedA, p.y - 0.5f * a.y / fSpeedA);
        const float fSpeedB = ezVec2(b.x, b.y).GetLength();
        if (fSpeedB < 0.04f)
          break;
        p -= ezVec2(b.x, b.y) / fSpeedB;
        fSeconds += fDx / fSpeedB;
        foam = ezMath::Max(foam, flow.At(p.x, p.y).w * ezMath::Exp(-0.26f * fSeconds));
        wake = ezMath::Max(wake, flow.Interpolate(shearing, p.x, p.y) * ezMath::Exp(-fDistance / 2.2f));
      }
    }

    // water piles up where it runs against a boulder: the current slows down ahead
    float swell = 0;
    if (speed > 0.2f)
    {
      const ezVec2 step = velocity / speed * (0.7f / fDx);
      const ezVec4 ahead = flow.At(px + step.x, py + step.y), behind = flow.At(px - step.x, py - step.y);
      swell = 0.07f * ezMath::Saturate((ezVec2(behind.x, behind.y).GetLength() - ezVec2(ahead.x, ahead.y).GetLength()) * 0.7f) * ezMath::SmoothStep(speed, 0.3f, 1.5f);
    }

    out_vertex.m_vVelocity = velocity;
    out_vertex.m_fDepth = here.z;
    out_vertex.m_fTurbulence = here.w;
    out_vertex.m_fShear = ezMath::Saturate((ezMath::Abs(vorticity) - 0.35f) * 0.8f) * ezMath::Saturate(speed * 1.5f);
    out_vertex.m_fAcceleration = dir.Dot(ddx * dir.x + ddy * dir.y) * inside;
    out_vertex.m_fFoam = foam;
    out_vertex.m_fSwell = swell;
    out_vertex.m_fWake = wake;
    out_vertex.m_vDrift = ezVec2(around.x, around.y) / ezMath::Max(around.z, 0.01f);
  }

  /// The vertex shader raises waves here (GetStandingWave() and 'broken' in RiverWater.ezShader).
  bool HasWaves(const ezRiverVertex& v)
  {
    if (v.m_fDepth <= 0.02f)
      return false;
    const float speed = v.m_vVelocity.GetLength(), froude = speed / ezMath::Sqrt(9.81f * ezMath::Max(v.m_fDepth, 0.12f));
    return v.m_fTurbulence > 0.6f || ezMath::SmoothStep(froude, 0.35f, 0.85f) * ezMath::SmoothStep(speed, 0.7f, 1.7f) > 0.15f;
  }

  /// Simplifies strips of the river, independent of each other: the vertices they share stay.
  void SimplifyStrips(ezArrayPtr<const ezRiverVertex> vertices, float fCellSize, float fMeshError, ezArrayPtr<const ezUInt8> keep, ezUInt32 uiAxis, float fStart, ezUInt32 uiStrips, ezDynamicArray<ezUInt32>& ref_indices)
  {
    ezDynamicArray<ezDynamicArray<ezUInt32>> strips;
    strips.SetCount(uiStrips);
    ezDynamicArray<ezUInt32> stripOf;
    stripOf.SetCount(vertices.GetCount(), ezInvalidIndex);
    ezDynamicArray<ezUInt8> shared;
    shared.SetCount(vertices.GetCount());
    for (ezUInt32 i = 0; i < ref_indices.GetCount(); i += 3)
    {
      float fAlong = 0;
      for (ezUInt32 k = 0; k < 3; ++k)
        fAlong += vertices[ref_indices[i + k]].m_vPosition.GetData()[uiAxis] / 3.0f;
      const ezUInt32 uiStrip = ezMath::Min(static_cast<ezUInt32>(ezMath::Max(fAlong - fStart, 0.0f) / StripLength), uiStrips - 1);
      for (ezUInt32 k = 0; k < 3; ++k)
      {
        const ezUInt32 v = ref_indices[i + k];
        strips[uiStrip].PushBack(v);
        shared[v] |= stripOf[v] != ezInvalidIndex && stripOf[v] != uiStrip ? 1 : 0;
        stripOf[v] = uiStrip;
      }
    }

    ezParallelForParams params;
    params.m_uiMaxTasksPerThread = 4;
    ezTaskSystem::ParallelForIndexed(0, uiStrips, [&](ezUInt32 uiFirst, ezUInt32 uiEnd)
      {
        for (ezUInt32 s = uiFirst; s < uiEnd; ++s)
        {
          ezDynamicArray<ezUInt32>& indices = strips[s];
          if (indices.IsEmpty())
            continue;

          // only the vertices of the strip, that also keeps the numbers of the simplifier small and exact
          ezDynamicArray<ezUInt32> remap, global;
          remap.SetCount(vertices.GetCount(), ezInvalidIndex);
          for (ezUInt32& i : indices)
          {
            if (remap[i] == ezInvalidIndex)
            {
              remap[i] = global.GetCount();
              global.PushBack(i);
            }
            i = remap[i];
          }
          // The simplifier sees a flat surface, the level is one of the values. Its positions are numbers of cells: with an extent
          // that is a power of two it computes without rounding, otherwise triangles turn over that are nearly a line.
          struct Point
          {
            EZ_DECLARE_POD_TYPE();
            ezVec3 m_vPosition;
            float m_Values[1 + ezRiverVertex::ValueCount];
          };
          ezDynamicArray<Point> points;
          points.SetCount(global.GetCount() + 2); // two more, without triangles, for the extent
          ezDynamicArray<ezUInt8> lock;
          lock.SetCount(points.GetCount());
          const ezVec2 vFirst = vertices[global[0]].m_vPosition.GetAsVec2();
          ezBoundingBox box = ezBoundingBox::MakeInvalid();
          for (ezUInt32 i = 0; i < global.GetCount(); ++i)
          {
            const ezRiverVertex& v = vertices[global[i]];
            points[i].m_vPosition.Set(ezMath::Round((v.m_vPosition.x - vFirst.x) / fCellSize), ezMath::Round((v.m_vPosition.y - vFirst.y) / fCellSize), 0);
            points[i].m_Values[0] = v.m_vPosition.z;
            ezMemoryUtils::Copy(points[i].m_Values + 1, v.GetValues(), ezRiverVertex::ValueCount);
            lock[i] = shared[global[i]] || keep[global[i]] ? meshopt_SimplifyVertex_Lock : 0;
            box.ExpandToInclude(points[i].m_vPosition);
          }

          // it scales the positions to 0..1 but not the values
          const float fExtent = static_cast<float>(ezMath::PowerOfTwo_Ceil(static_cast<ezUInt32>(ezMath::Max(box.GetExtents().x, box.GetExtents().y))));
          points[global.GetCount()].m_vPosition = box.m_vMin;
          points[global.GetCount() + 1].m_vPosition = box.m_vMin + ezVec3(fExtent, fExtent, 0);
          const float fTolerance = ShapeTolerance / fCellSize;
          float weights[EZ_ARRAY_SIZE(Tolerances)];
          for (ezUInt32 k = 0; k < EZ_ARRAY_SIZE(Tolerances); ++k)
            weights[k] = fTolerance / (Tolerances[k] * fMeshError * fExtent);

          const size_t uiCount = meshopt_simplifyWithAttributes(indices.GetData(), indices.GetData(), indices.GetCount(), &points[0].m_vPosition.x, points.GetCount(), sizeof(Point), points[0].m_Values,
            sizeof(Point), weights, EZ_ARRAY_SIZE(weights), lock.GetData(), 0, fTolerance, meshopt_SimplifyErrorAbsolute | meshopt_SimplifyRegularizeLight, nullptr);
          indices.SetCount(static_cast<ezUInt32>(uiCount));
          for (ezUInt32& i : indices)
            i = global[i];
        } //
      },
      "Simplify river", ezTaskNesting::Never, params);

    ref_indices.Clear();
    for (const auto& strip : strips)
      ref_indices.PushBackRange(strip);
  }

  ezRiverMeshError Compare(const ezRiverFlow& flow, const ezRiverData& data)
  {
    const ezUInt32 w = flow.m_uiWidth, h = flow.m_uiHeight;
    ezMutex mutex;
    ezRiverMeshError sum;
    ezTaskSystem::ParallelForIndexed(0, h, [&](ezUInt32 uiFirst, ezUInt32 uiEnd)
      {
        ezRiverMeshError part;
        for (ezUInt32 y = uiFirst; y < uiEnd; ++y)
        {
          for (ezUInt32 x = 0; x < w; ++x)
          {
            const ezUInt32 i = y * w + x;
            if (flow.m_Depth[i] <= 0.05f)
              continue;
            ezRiverSample s; // all zero where the surface has no water
            s.m_fLevel = flow.m_Level[i];
            data.Sample(data.m_vOrigin + ezVec2(x + 0.5f, y + 0.5f) * data.m_fCellSize, s);
            ++part.m_uiPoints;
            part.m_fLevel += ezMath::Square(s.m_fLevel - flow.m_Level[i]);
            part.m_fLargestLevel = ezMath::Max(part.m_fLargestLevel, ezMath::Abs(s.m_fLevel - flow.m_Level[i]));
            part.m_fVelocity += (s.m_vVelocity - flow.m_Velocity[i]).GetLengthSquared();
            part.m_fDepth += ezMath::Square(s.m_fDepth - flow.m_Depth[i]);
            part.m_fTurbulence += ezMath::Square(s.m_fTurbulence - flow.m_Turbulence[i]);
          }
        }
        EZ_LOCK(mutex);
        sum.m_uiPoints += part.m_uiPoints;
        sum.m_fLevel += part.m_fLevel;
        sum.m_fVelocity += part.m_fVelocity;
        sum.m_fDepth += part.m_fDepth;
        sum.m_fTurbulence += part.m_fTurbulence;
        sum.m_fLargestLevel = ezMath::Max(sum.m_fLargestLevel, part.m_fLargestLevel); //
      },
      "Compare river");
    for (float* f : {&sum.m_fLevel, &sum.m_fVelocity, &sum.m_fDepth, &sum.m_fTurbulence})
      *f = ezMath::Sqrt(*f / ezMath::Max(sum.m_uiPoints, 1u));
    return sum;
  }
} // namespace

ezResult ezRiverBaking::BuildMesh(const ezRiverFlow& flow, const ezRiverBed& bed, const ezRiverFlowSettings& settings, const ezVec2& vOrigin, float fMeshError, ezRiverData& out_data, ezRiverMeshError* out_pError, ezProgress* pProgress)
{
  const ezUInt32 w = flow.m_uiWidth, h = flow.m_uiHeight;
  const float dx = flow.m_fCellSize;
  auto canceled = [&]()
  { return pProgress != nullptr && pProgress->WasCanceled(); };

  out_data = ezRiverData();
  out_data.m_fCellSize = dx;
  out_data.m_vOrigin = vOrigin;
  out_data.m_fSimulatedTime = flow.m_fSimulatedTime;
  out_data.m_fMaxSpeed = flow.m_fMaxSpeed;
  for (const ezRiverInflow& inflow : settings.m_Inflows)
    out_data.m_fDischarge += inflow.m_fDischarge;

  // the wet cells, and the land around them that the surface reaches under, ring by ring
  ezDynamicArray<ezUInt32> vertexOf, cells;
  vertexOf.SetCount(w * h, ezInvalidIndex);
  for (ezUInt32 i = 0; i < w * h; ++i)
  {
    if (flow.m_Depth[i] > 0)
    {
      vertexOf[i] = cells.GetCount();
      cells.PushBack(i);
    }
  }
  const ezUInt32 uiWet = cells.GetCount();
  ezHybridArray<ezUInt32, 64> rings;
  rings.PushBack(uiWet);
  const int iMargin = ezMath::CeilToInt(ShoreMargin / dx);
  for (int ring = 0, iFirst = 0; ring < iMargin; ++ring)
  {
    const ezUInt32 uiEnd = cells.GetCount();
    for (ezUInt32 k = iFirst; k < uiEnd; ++k)
    {
      const ezInt32 x = cells[k] % w, y = cells[k] / w;
      for (ezInt32 ny = ezMath::Max(y - 1, 0); ny <= ezMath::Min<ezInt32>(y + 1, h - 1); ++ny)
      {
        for (ezInt32 nx = ezMath::Max(x - 1, 0); nx <= ezMath::Min<ezInt32>(x + 1, w - 1); ++nx)
        {
          const ezUInt32 i = ny * w + nx;
          // A dry hollow beside the river must not show water. Next to the water small ones do not matter, but where the
          // ground breaks off the surface would stick out into the air.
          if (vertexOf[i] != ezInvalidIndex || bed.m_Height[i] < flow.m_Level[i] - (ring > 1 ? 0.02f : 0.25f))
            continue;
          vertexOf[i] = cells.GetCount();
          cells.PushBack(i);
        }
      }
    }
    iFirst = uiEnd;
    rings.PushBack(cells.GetCount());
  }

  // what the vertices know: on land the flow of the nearest water goes on
  ezDynamicArray<ezRiverVertex> vertices;
  vertices.SetCountUninitialized(cells.GetCount());
  const FlowReader reader{flow};
  ezDynamicArray<float> shearing;
  shearing.SetCount(w * h);
  ezTaskSystem::ParallelForIndexed(0u, uiWet, [&](ezUInt32 uiFirst, ezUInt32 uiEnd)
    {
      for (ezUInt32 k = uiFirst; k < uiEnd; ++k)
        shearing[cells[k]] = GetShearing(reader, cells[k] % w, cells[k] / w, dx); //
    },
    "River wakes");
  ezTaskSystem::ParallelForIndexed(0, vertices.GetCount(), [&](ezUInt32 uiFirst, ezUInt32 uiEnd)
    {
      for (ezUInt32 k = uiFirst; k < uiEnd; ++k)
      {
        const ezUInt32 x = cells[k] % w, y = cells[k] / w;
        vertices[k].m_vPosition = (vOrigin + ezVec2(x + 0.5f, y + 0.5f) * dx).GetAsVec3(flow.m_Level[cells[k]]);
        if (k < uiWet)
          FillWetVertex(reader, shearing, x, y, dx, vertices[k]);
      } //
    },
    "River vertices");
  for (ezUInt32 ring = 1; ring < rings.GetCount(); ++ring)
  {
    for (ezUInt32 k = rings[ring - 1]; k < rings[ring]; ++k)
    {
      const ezInt32 x = cells[k] % w, y = cells[k] / w;
      float* pValues = vertices[k].GetValues();
      ezMemoryUtils::ZeroFill(pValues, ezRiverVertex::ValueCount);
      ezUInt32 uiCount = 0;
      for (ezInt32 ny = ezMath::Max(y - 1, 0); ny <= ezMath::Min<ezInt32>(y + 1, h - 1); ++ny)
      {
        for (ezInt32 nx = ezMath::Max(x - 1, 0); nx <= ezMath::Min<ezInt32>(x + 1, w - 1); ++nx)
        {
          const ezUInt32 n = vertexOf[ny * w + nx];
          if (n >= rings[ring - 1]) // also true for ezInvalidIndex
            continue;
          for (ezUInt32 v = 0; v < ezRiverVertex::ValueCount; ++v)
            pValues[v] += vertices[n].GetValues()[v];
          ++uiCount;
        }
      }
      for (ezUInt32 v = 0; v < ezRiverVertex::ValueCount; ++v)
        pValues[v] /= ezMath::Max(uiCount, 1u);
      vertices[k].m_fDepth = ezMath::Clamp(flow.m_Level[cells[k]] - bed.m_Height[cells[k]], -0.3f, 0.0f);
    }
  }
  if (canceled())
    return EZ_FAILURE;

  // the full surface: two triangles between the centres of four cells
  ezDynamicArray<ezUInt32>& indices = out_data.m_Indices;
  for (ezUInt32 y = 0; y + 1 < h; ++y)
  {
    for (ezUInt32 x = 0; x + 1 < w; ++x)
    {
      const ezUInt32 i = y * w + x;
      const ezUInt32 a = vertexOf[i], b = vertexOf[i + 1], c = vertexOf[i + w + 1], d = vertexOf[i + w];
      if (a == ezInvalidIndex || b == ezInvalidIndex || c == ezInvalidIndex || d == ezInvalidIndex)
        continue;
      for (ezUInt32 v : {a, b, c, a, c, d})
        indices.PushBack(v);
    }
  }
  if (indices.IsEmpty())
    return EZ_FAILURE;
  const ezUInt32 uiFullTriangles = indices.GetCount() / 3;

  // vertices that stay: a loose grid where waves move the surface, also where the falls come down
  ezDynamicArray<ezUInt8> keep;
  keep.SetCount(vertices.GetCount());
  const ezUInt32 uiSpacing = ezMath::Max<ezUInt32>(1, ezMath::RoundToInt(WaveSpacing / dx));
  for (ezUInt32 k = 0; k < uiWet; ++k)
  {
    const ezUInt32 x = cells[k] % w, y = cells[k] / w;
    if (x % uiSpacing != 0 || y % uiSpacing != 0)
      continue;
    bool bKeep = HasWaves(vertices[k]);
    for (ezRiverRect rect : settings.m_Waterfalls)
    {
      rect.m_vHalfSize += ezVec2(4.5f); // the shader moves it up to 4 m around the foot
      bKeep |= rect.Contains(ezVec2(x + 0.5f, y + 0.5f) * dx);
    }
    keep[k] = bKeep ? 1 : 0;
  }

  // Twice, the second time with strips that lie across the borders of the first ones.
  const ezUInt32 uiAxis = w > h ? 0 : 1; // across the longer side
  const ezUInt32 uiStrips = static_cast<ezUInt32>(ezMath::Max(w, h) * dx / StripLength) + 2;
  for (float fShift : {0.0f, 0.5f})
  {
    SimplifyStrips(vertices, dx, fMeshError, keep, uiAxis, vOrigin.GetData()[uiAxis] - fShift * StripLength, uiStrips, indices);
    if (canceled())
      return EZ_FAILURE;
  }

  // order for the graphics card, without the vertices that are not used any more
  meshopt_optimizeVertexCache(indices.GetData(), indices.GetData(), indices.GetCount(), vertices.GetCount());
  out_data.m_Vertices.SetCountUninitialized(vertices.GetCount());
  const size_t uiUsed = meshopt_optimizeVertexFetch(out_data.m_Vertices.GetData(), indices.GetData(), indices.GetCount(), vertices.GetData(), vertices.GetCount(), sizeof(ezRiverVertex));
  out_data.m_Vertices.SetCount(static_cast<ezUInt32>(uiUsed));

  out_data.m_fMinLevel = ezMath::MaxValue<float>();
  out_data.m_fMaxLevel = -ezMath::MaxValue<float>();
  for (const ezRiverVertex& v : out_data.m_Vertices)
  {
    out_data.m_fMinLevel = ezMath::Min(out_data.m_fMinLevel, v.m_vPosition.z);
    out_data.m_fMaxLevel = ezMath::Max(out_data.m_fMaxLevel, v.m_vPosition.z);
  }
  out_data.BuildLookup();

  const ezRiverMeshError error = Compare(flow, out_data);
  ezLog::Dev("River: surface of {0} triangles, simplified from {1}. Mean error: level {2} m, velocity {3} m/s, depth {4} m, turbulence {5}", indices.GetCount() / 3, uiFullTriangles,
    ezArgF(error.m_fLevel, 4), ezArgF(error.m_fVelocity, 3), ezArgF(error.m_fDepth, 3), ezArgF(error.m_fTurbulence, 3));
  if (out_pError != nullptr)
    *out_pError = error;
  return EZ_SUCCESS;
}
