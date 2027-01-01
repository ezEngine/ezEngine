#pragma once

#include <Foundation/Containers/HybridArray.h>
#include <Foundation/Math/Vec2.h>
#include <Foundation/Math/Vec4.h>

/// The sources of rings on the water, the newest ones replace the oldest.
class ezRiverRipples
{
public:
  static constexpr ezUInt32 Capacity = 128;
  static constexpr ezUInt32 ShaderCount = 32;
  static constexpr float Lifetime = 3.5f;

  void Add(const ezVec2& vPosition, float fStrength, double fTime)
  {
    Source& s = m_Sources[m_uiNext];
    s = {vPosition, fStrength, fTime};
    m_uiNext = (m_uiNext + 1) % Capacity;
  }

  /// x, y, age, strength of the up to 32 sources that matter most: strong, young and near the viewer.
  ezUInt32 Collect(double fTime, const ezVec2& vViewer, ezVec4 (&ripples)[ShaderCount]) const
  {
    struct Candidate
    {
      float m_fScore;
      ezVec4 m_vValue;
      bool operator<(const Candidate& o) const { return m_fScore > o.m_fScore; }
    };
    ezHybridArray<Candidate, Capacity> candidates;
    for (const Source& s : m_Sources)
    {
      const float fAge = static_cast<float>(fTime - s.m_fTime);
      if (s.m_fStrength <= 0.0f || fAge < 0.0f || fAge > Lifetime)
        continue;
      // the same fading as in the shader
      const float fScore = s.m_fStrength * ezMath::Exp(-1.1f * fAge) / (1.0f + (s.m_vPosition - vViewer).GetLength() / 30.0f);
      candidates.PushBack({fScore, ezVec4(s.m_vPosition.x, s.m_vPosition.y, fAge, s.m_fStrength)});
    }
    candidates.Sort();
    const ezUInt32 uiCount = ezMath::Min<ezUInt32>(candidates.GetCount(), ShaderCount);
    for (ezUInt32 i = 0; i < uiCount; ++i)
      ripples[i] = candidates[i].m_vValue;
    return uiCount;
  }

  void Clear()
  {
    for (Source& s : m_Sources)
      s = {};
    m_uiNext = 0;
  }

private:
  struct Source
  {
    ezVec2 m_vPosition = ezVec2::MakeZero();
    float m_fStrength = 0.0f;
    double m_fTime = 0.0;
  };
  Source m_Sources[Capacity];
  ezUInt32 m_uiNext = 0;
};
