#include <RiverPlugin/RiverPluginPCH.h>

#include <Foundation/Containers/Deque.h>
#include <Foundation/Threading/TaskSystem.h>
#include <Foundation/Utilities/Progress.h>
#include <RiverPlugin/Baking/ShallowWaterSolver.h>

#include <Shaders/River/Bake/RiverBakeConstants.h>

void ezRiverBed::Init(ezUInt32 uiWidth, ezUInt32 uiHeight, float fCellSize, float fHeight)
{
  m_uiWidth = uiWidth;
  m_uiHeight = uiHeight;
  m_fCellSize = fCellSize;
  m_Height.Clear();
  m_Height.SetCountUninitialized(uiWidth * uiHeight);
  for (float& f : m_Height)
    f = fHeight;
}

void ezRiverBed::Downsample(ezUInt32 uiFactor, ezRiverBed& out_coarse) const
{
  out_coarse.Init((m_uiWidth + uiFactor - 1) / uiFactor, (m_uiHeight + uiFactor - 1) / uiFactor, m_fCellSize * uiFactor, ezRiverBed::WallHeight);
  for (ezUInt32 y = 0; y < out_coarse.m_uiHeight; ++y)
  {
    for (ezUInt32 x = 0; x < out_coarse.m_uiWidth; ++x)
    {
      double fSum = 0;
      ezUInt32 uiCount = 0, uiWall = 0;
      for (ezUInt32 j = y * uiFactor; j < ezMath::Min((y + 1) * uiFactor, m_uiHeight); ++j)
      {
        for (ezUInt32 i = x * uiFactor; i < ezMath::Min((x + 1) * uiFactor, m_uiWidth); ++i)
        {
          const float z = At(i, j);
          if (z >= ezRiverBed::WallHeight * 0.5f)
            ++uiWall;
          else
          {
            fSum += z;
            ++uiCount;
          }
        }
      }
      if (uiCount > 0 && uiWall <= uiCount)
        out_coarse.At(x, y) = static_cast<float>(fSum / uiCount);
    }
  }
}

bool ezRiverRect::Contains(const ezVec2& vPos) const
{
  const ezVec2 d = vPos - m_vCenter;
  return ezMath::Abs(d.Dot(m_vAxis)) <= m_vHalfSize.x && ezMath::Abs(d.Dot(ezVec2(-m_vAxis.y, m_vAxis.x))) <= m_vHalfSize.y;
}

//////////////////////////////////////////////////////////////////////////

namespace
{
  struct BakeProgress
  {
    ezProgress* m_pProgress;
    float m_fStart = 0, m_fRange = 0;

    /// False if the user canceled.
    bool Set(double fPart)
    {
      if (m_pProgress == nullptr)
        return true;
      m_pProgress->SetCompletion(m_fStart + m_fRange * ezMath::Saturate(static_cast<float>(fPart)));
      return !m_pProgress->WasCanceled();
    }
  };

  /// Runs until the outflow matches the inflow and the volume stays, at most fMaxTime.
  ezResult Settle(ezShallowWaterSolver& inout_water, float fDischarge, bool bHasOutflow, float fMinTime, float fMaxTime, bool bCorrectVolume, float fPoolLevel, BakeProgress& inout_progress)
  {
    constexpr double Window = 20.0;
    double fVolume = 0, fOutflow = 0;
    ezUInt32 uiSteady = 0, uiWindows = 0;
    double fSurplus = 0; // outflow - inflow, averaged over some windows
    while (inout_water.GetTime() < fMaxTime)
    {
      const double fStart = inout_water.GetTime(), fSeconds = ezMath::Min(Window, fMaxTime - fStart);
      EZ_SUCCEED_OR_RETURN(inout_water.Run(fSeconds, [&](double fDone)
        { return inout_progress.Set((fStart + fDone) / fMaxTime); }));

      const double fNewVolume = inout_water.GetVolume();
      const double fOut = (inout_water.GetOutflowVolume() - fOutflow) / fSeconds;
      const double fChange = (fNewVolume - fVolume) / fSeconds;
      const bool bSteady = bHasOutflow && fDischarge > 0 && ezMath::Abs(fOut - fDischarge) < 0.02 * fDischarge && ezMath::Abs(fChange) < 0.02 * fDischarge;
      uiSteady = bSteady ? uiSteady + 1 : 0;
      fVolume = fNewVolume;
      fOutflow = inout_water.GetOutflowVolume();

      // A river drains its surplus over many minutes. Take it away at once: the flow adapts to that much faster.
      if (bCorrectVolume && bHasOutflow && fDischarge > 0 && ++uiWindows > 1)
      {
        fSurplus += (fOut - fDischarge) / 3.0;
        if (uiWindows % 3 == 1)
        {
          if (ezMath::Abs(fSurplus) > 0.01 * fDischarge && fNewVolume > 0)
          {
            EZ_SUCCEED_OR_RETURN(inout_water.ScaleDepth(static_cast<float>(ezMath::Clamp(1.0 - fSurplus * 300.0 / fNewVolume, 0.97, 1.03)), fPoolLevel));
            fVolume = inout_water.GetVolume();
            uiSteady = 0;
          }
          fSurplus = 0;
        }
      }
      if (uiSteady >= 2 && inout_water.GetTime() >= fMinTime)
        break;
    }
    return EZ_SUCCESS;
  }

  float Saturate(float f)
  {
    return ezMath::Saturate(f);
  }

  void FinishFlow(const ezRiverBed& bed, const ezRiverBakeSettings& settings, ezRiverFlow& inout_flow, ezArrayPtr<const float> fluctuation)
  {
    const ezInt32 w = inout_flow.m_uiWidth, h = inout_flow.m_uiHeight;
    const float dx = inout_flow.m_fCellSize;
    const ezUInt32 n = w * h;
    auto wet = [&](ezInt32 x, ezInt32 y)
    { return x >= 0 && y >= 0 && x < w && y < h && inout_flow.m_Depth[y * w + x] > 0; };
    // Derivative along one axis, using wet neighbours only. Always over the same distance: on a finer grid the edges are
    // steeper, that must not make the water whiter.
    const ezInt32 iReach = ezMath::Max(1, ezMath::RoundToInt(0.25f / dx));
    auto diff = [&](auto&& value, ezInt32 x, ezInt32 y, ezInt32 ax, ezInt32 ay)
    {
      ax *= iReach;
      ay *= iReach;
      const bool a = wet(x - ax, y - ay), b = wet(x + ax, y + ay);
      const float c = value(y * w + x);
      const float lo = a ? value((y - ay) * w + x - ax) : c;
      const float hi = b ? value((y + ay) * w + x + ax) : c;
      return (hi - lo) / (iReach * dx * ezMath::Max(1, (a ? 1 : 0) + (b ? 1 : 0)));
    };

    // turbulence: fluctuation of the velocity, shear, Froude number and loss of energy head
    ezDynamicArray<float> source, energy;
    source.SetCount(n);
    energy.SetCount(n);
    for (ezUInt32 i = 0; i < n; ++i)
      energy[i] = inout_flow.m_Level[i] + inout_flow.m_Velocity[i].GetLengthSquared() / (2 * ezRiverBaking::Gravity);
    for (ezInt32 y = 0; y < h; ++y)
    {
      for (ezInt32 x = 0; x < w; ++x)
      {
        const ezUInt32 i = y * w + x;
        if (!wet(x, y))
          continue;
        auto u = [&](ezUInt32 k)
        { return inout_flow.m_Velocity[k].x; };
        auto v = [&](ezUInt32 k)
        { return inout_flow.m_Velocity[k].y; };
        auto e = [&](ezUInt32 k)
        { return energy[k]; };
        const float dudx = diff(u, x, y, 1, 0), dudy = diff(u, x, y, 0, 1);
        const float dvdx = diff(v, x, y, 1, 0), dvdy = diff(v, x, y, 0, 1);
        const float shear = ezMath::Sqrt(2 * (dudx * dudx + dvdy * dvdy) + (dudy + dvdx) * (dudy + dvdx));
        const ezVec2 U = inout_flow.m_Velocity[i];
        const float speed = U.GetLength();
        const float froude = speed / ezMath::Sqrt(ezRiverBaking::Gravity * ezMath::Max(inout_flow.m_Depth[i], 0.05f));
        float slope = 0;
        if (speed > 0.05f)
          slope = -(U.x * diff(e, x, y, 1, 0) + U.y * diff(e, x, y, 0, 1)) / speed;
        // White water only where it breaks: shooting over the critical speed, losing head fast, wakes and shear at speed.
        // Slow water over a stone stays clear.
        const float t1 = 0.4f * Saturate((fluctuation[i] - 0.3f) / 0.6f);
        const float t2 = 0.4f * Saturate((shear - 1.2f) / 2.5f);
        const float t3 = Saturate((froude - 0.85f) / 0.5f);
        const float t4 = Saturate((slope - 0.02f) / 0.07f) * Saturate((froude - 0.35f) / 0.4f);
        const float t = 1 - (1 - t1) * (1 - t2) * (1 - t3) * (1 - t4);
        source[i] = t * Saturate((speed - 0.7f) / 0.8f);
      }
    }

    // air does not gather in spots: average over a metre and a half of wet water, so that a single stone makes little of it
    {
      const ezInt32 r = ezMath::Max(1, static_cast<ezInt32>(0.75f / dx));
      ezDynamicArray<float> raw = source;
      for (int axis = 0; axis < 2; ++axis)
      {
        for (ezInt32 y = 0; y < h; ++y)
        {
          for (ezInt32 x = 0; x < w; ++x)
          {
            if (!wet(x, y))
              continue;
            float fSum = 0;
            ezInt32 iCount = 0;
            for (ezInt32 k = -r; k <= r; ++k)
            {
              const ezInt32 xx = axis == 0 ? x + k : x, yy = axis == 1 ? y + k : y;
              if (wet(xx, yy))
              {
                fSum += raw[yy * w + xx];
                ++iCount;
              }
            }
            source[y * w + x] = axis == 0 ? fSum / iCount : ezMath::Min(1.0f, 1.45f * fSum / iCount);
          }
        }
        raw = source;
      }
    }

    // foam drifts downstream and dies off over a few metres
    inout_flow.m_Turbulence = source;
    ezDynamicArray<float> previous;
    const float fDecay = ezMath::Exp(-dx / 2.5f);
    const ezUInt32 uiPasses = static_cast<ezUInt32>(6.0f / dx);
    for (ezUInt32 pass = 0; pass < uiPasses; ++pass)
    {
      previous = inout_flow.m_Turbulence;
      for (ezInt32 y = 0; y < h; ++y)
      {
        for (ezInt32 x = 0; x < w; ++x)
        {
          const ezUInt32 i = y * w + x;
          const ezVec2 U = inout_flow.m_Velocity[i];
          const float speed = U.GetLength();
          if (!wet(x, y) || speed < 0.1f)
            continue;
          const float px = ezMath::Clamp(x - U.x / speed, 0.0f, w - 1.001f);
          const float py = ezMath::Clamp(y - U.y / speed, 0.0f, h - 1.001f);
          const ezInt32 x0 = static_cast<ezInt32>(px), y0 = static_cast<ezInt32>(py);
          const float fx = px - x0, fy = py - y0;
          const float upstream = ezMath::Lerp(ezMath::Lerp(previous[y0 * w + x0], previous[y0 * w + x0 + 1], fx),
            ezMath::Lerp(previous[(y0 + 1) * w + x0], previous[(y0 + 1) * w + x0 + 1], fx), fy);
          inout_flow.m_Turbulence[i] = ezMath::Max(source[i], upstream * fDecay);
        }
      }
    }

    // On a fine grid the water stands in steps where it runs against a boulder, and thin sheets of it climb over the stones.
    // So the surface is the mean over half a metre, twice, weighted with the depth. What then lies above it is dry.
    {
      const ezInt32 r = ezMath::RoundToInt(0.25f / dx);
      ezDynamicArray<ezVec2> sum, raw; // level * weight, weight
      sum.SetCount(n);
      for (ezUInt32 i = 0; i < n; ++i)
      {
        const float fWeight = ezMath::Min(inout_flow.m_Depth[i], 0.5f);
        sum[i].Set(inout_flow.m_Level[i] * fWeight, fWeight);
      }
      for (ezUInt32 pass = 0; pass < 4; ++pass)
      {
        raw = sum;
        const ezInt32 iStride = pass % 2 == 0 ? 1 : w;
        ezTaskSystem::ParallelForIndexed(0u, inout_flow.m_uiHeight, [&](ezUInt32 uiFirst, ezUInt32 uiEnd)
          {
            for (ezInt32 y = uiFirst; y < static_cast<ezInt32>(uiEnd); ++y)
            {
              for (ezInt32 x = 0; x < w; ++x)
              {
                const ezInt32 iAt = pass % 2 == 0 ? x : y, iLast = (pass % 2 == 0 ? w : h) - 1;
                ezVec2 v = ezVec2::MakeZero();
                for (ezInt32 k = ezMath::Max(-r, -iAt); k <= ezMath::Min(r, iLast - iAt); ++k)
                  v += raw[y * w + x + k * iStride];
                sum[y * w + x] = v;
              }
            } //
          },
          "River surface");
      }
      for (ezUInt32 i = 0; i < n; ++i)
      {
        if (inout_flow.m_Depth[i] <= 0)
          continue;
        inout_flow.m_Level[i] = sum[i].x / sum[i].y;
        inout_flow.m_Depth[i] = inout_flow.m_Level[i] - bed.m_Height[i];
        if (inout_flow.m_Depth[i] < 0.005f)
        {
          inout_flow.m_Depth[i] = 0;
          inout_flow.m_Velocity[i].SetZero();
          inout_flow.m_Turbulence[i] = 0;
        }
      }
    }

    // continue the level under the land
    ezDeque<ezUInt32> queue;
    ezDynamicArray<ezUInt8> done;
    done.SetCount(n);
    for (ezUInt32 i = 0; i < n; ++i)
    {
      if (inout_flow.m_Depth[i] > 0)
      {
        done[i] = 1;
        queue.PushBack(i);
      }
    }
    while (!queue.IsEmpty())
    {
      const ezUInt32 i = queue.PeekFront();
      queue.PopFront();
      const ezInt32 x = i % w, y = i / w;
      const ezInt32 neighbours[4][2] = {{x - 1, y}, {x + 1, y}, {x, y - 1}, {x, y + 1}};
      for (const auto& nb : neighbours)
      {
        if (nb[0] < 0 || nb[1] < 0 || nb[0] >= w || nb[1] >= h)
          continue;
        const ezUInt32 j = nb[1] * w + nb[0];
        if (done[j])
          continue;
        done[j] = 1;
        inout_flow.m_Level[j] = inout_flow.m_Level[i];
        queue.PushBack(j);
      }
    }
    ezDynamicArray<float> level;
    const ezUInt32 uiSmooth = 4 * iReach * iReach; // the width grows with the root of the passes
    for (ezUInt32 pass = 0; pass < uiSmooth; ++pass)
    {
      level = inout_flow.m_Level;
      for (ezInt32 y = 1; y + 1 < h; ++y)
      {
        for (ezInt32 x = 1; x + 1 < w; ++x)
        {
          const ezUInt32 i = y * w + x;
          if (inout_flow.m_Depth[i] <= 0)
            inout_flow.m_Level[i] = 0.25f * (level[i - 1] + level[i + 1] + level[i - w] + level[i + w]);
        }
      }
    }
  }
} // namespace

ezResult ezRiverBaking::ComputeFlow(const ezRiverBed& bed, const ezRiverBakeSettings& settings, ezRiverFlow& out_flow, ezProgress* pProgress)
{
  float fDischarge = 0;
  for (const ezRiverInflow& inflow : settings.m_Flow.m_Inflows)
    fDischarge += inflow.m_fDischarge;
  const bool bHasOutflow = !settings.m_Flow.m_Outflows.IsEmpty();
  // a held level fixes the volume of its pool, scaling the depth there only starts it sloshing
  float fPoolLevel = -ezMath::HighValue<float>();
  for (const ezRiverOutflow& outflow : settings.m_Flow.m_Outflows)
  {
    if (!outflow.m_bFree)
      fPoolLevel = ezMath::Max(fPoolLevel, outflow.m_fLevel + 0.05f);
  }

  // coarse to fine
  ezUInt32 uiLevels = ezMath::Clamp<ezUInt32>(settings.m_uiLevels, 1, 4);
  while (uiLevels > 1 && ezMath::Min(bed.m_uiWidth, bed.m_uiHeight) >> (uiLevels - 1) < 8)
    --uiLevels;

  BakeProgress progress{pProgress};
  ezUniquePtr<ezShallowWaterSolver> pWater;
  ezUInt64 uiCellUpdates = 0;
  float fSimulated = 0;
  const float fSettleShare = 0.65f;
  float fDone = 0;
  for (ezUInt32 level = 0; level < uiLevels; ++level)
  {
    const ezUInt32 uiFactor = 1u << (uiLevels - 1 - level);
    ezRiverBed coarse;
    if (uiFactor > 1)
      bed.Downsample(uiFactor, coarse);

    ezUniquePtr<ezShallowWaterSolver> pNext = EZ_DEFAULT_NEW(ezShallowWaterSolver);
    pNext->Init(uiFactor > 1 ? coarse : bed, settings.m_Flow);
    if (pWater != nullptr)
    {
      EZ_SUCCEED_OR_RETURN(pWater->Fetch());
      pNext->InitFromCoarse(*pWater);
    }
    pWater = std::move(pNext);

    // the first grid fills the river, the finer ones only correct it
    const float fShare[4] = {1.0f, 0.5f, 0.25f, 0.25f};
    const float fMaxTime = ezMath::Max(settings.m_fSettleTime * fShare[level], 20.0f);
    const float fMinTime = ezMath::Min(level == 0 ? 60.0f : 200.0f, fMaxTime);
    progress.m_fStart = fDone;
    progress.m_fRange = fSettleShare * (level + 1) / (uiLevels * (uiLevels + 1) / 2);
    EZ_SUCCEED_OR_RETURN(Settle(*pWater, fDischarge, bHasOutflow, fMinTime, fMaxTime, level + 1 == uiLevels, fPoolLevel, progress));
    fDone += progress.m_fRange;
    ezLog::Dev("River: cell size {0} m steady after {1} of {2} s", pWater->GetCellSize(), ezArgF(pWater->GetTime(), 0), ezArgF(fMaxTime, 0));
    fSimulated += static_cast<float>(pWater->GetTime());
    if (level + 1 < uiLevels)
      uiCellUpdates += pWater->GetCellUpdates();
  }

  // average
  const ezUInt32 w = bed.m_uiWidth, h = bed.m_uiHeight, n = w * h;
  const double fStart = pWater->GetTime(), fIn = pWater->GetInflowVolume(), fOut = pWater->GetOutflowVolume();
  progress.m_fStart = fDone;
  progress.m_fRange = 1.0f - fDone - 0.03f;
  // long enough for at least one sample
  const float fAverageTime = ezMath::Max(settings.m_fAverageTime, 8.0f * settings.m_Flow.m_fCfl * bed.m_fCellSize);
  pWater->StartAverage();
  EZ_SUCCEED_OR_RETURN(pWater->Run(fAverageTime, [&](double fTime)
    { return progress.Set(fTime / fAverageTime); }));
  ezDynamicArray<ezRiverBakeSum> sums;
  ezUInt32 uiSamples = 0;
  EZ_SUCCEED_OR_RETURN(pWater->GetAverage(sums, uiSamples));

  out_flow = ezRiverFlow();
  out_flow.m_uiWidth = w;
  out_flow.m_uiHeight = h;
  out_flow.m_fCellSize = bed.m_fCellSize;
  // zero on land: the shader and the queries interpolate across the shore line (ezVec2 would stay uninitialized)
  out_flow.m_Velocity.SetCount(n, ezVec2::MakeZero());
  out_flow.m_Depth.SetCount(n);
  out_flow.m_Level.SetCount(n);
  ezDynamicArray<float> fluctuation;
  fluctuation.SetCount(n);
  for (ezUInt32 i = 0; i < n; ++i)
  {
    const ezRiverBakeSum& s = sums[i];
    if (s.Wet * 2 <= uiSamples)
      continue;
    out_flow.m_Depth[i] = s.Depth / uiSamples;
    out_flow.m_Velocity[i] = s.Discharge / ezMath::Max(s.Depth, 0.02f * s.Wet);
    out_flow.m_Level[i] = s.Level / s.Wet;
    fluctuation[i] = ezMath::Sqrt(ezMath::Max(0.0f, s.VelocitySq / s.Wet - (s.Velocity / s.Wet).GetLengthSquared()));
    out_flow.m_fMaxSpeed = ezMath::Max(out_flow.m_fMaxSpeed, out_flow.m_Velocity[i].GetLength());
    ++out_flow.m_uiWetCells;
  }
  if (out_flow.m_uiWetCells == 0)
  {
    ezLog::Error("River: no water anywhere. Check that the inflow lies over the river bed.");
    return EZ_FAILURE;
  }

  const double fTime = pWater->GetTime() - fStart;
  out_flow.m_fInflow = static_cast<float>((pWater->GetInflowVolume() - fIn) / fTime);
  out_flow.m_fOutflow = static_cast<float>((pWater->GetOutflowVolume() - fOut) / fTime);
  out_flow.m_fSimulatedTime = fSimulated + static_cast<float>(fTime);
  out_flow.m_uiCellUpdates = uiCellUpdates + pWater->GetCellUpdates();

  FinishFlow(bed, settings, out_flow, fluctuation);
  progress.m_fStart = 0;
  progress.m_fRange = 1;
  progress.Set(1);
  return EZ_SUCCESS;
}
