#pragma once

#include <string.h>

EZ_ALWAYS_INLINE ezFloat16::ezFloat16(float f)
{
  operator=(f);
}

EZ_ALWAYS_INLINE void ezFloat16::operator=(float f)
{
  ezUInt32 i;
  memcpy(&i, &f, sizeof(i));

  // biased float exponent, the normal range of float16 is [113, 142]
  const ezUInt32 e = (i >> 23) & 0xff;

  if (e - 113u < 30u)
  {
    m_uiData = static_cast<ezUInt16>(((i >> 16) & 0x8000) | ((e - 112u) << 10) | ((i & 0x007fffff) >> 13));
  }
  else if (e < 102u) // zero and everything too small for a float16 denormal
  {
    m_uiData = 0;
  }
  else
  {
    SetSlow(f);
  }
}

EZ_ALWAYS_INLINE ezFloat16::operator float() const
{
  const ezUInt32 uiAbs = m_uiData & 0x7fff;
  ezUInt32 uiResult = static_cast<ezUInt32>(m_uiData & 0x8000) << 16;

  if (uiAbs - 0x0400u < 0x7800u) // normalized numbers
  {
    uiResult |= (uiAbs << 13) + (static_cast<ezUInt32>(127 - 15) << 23);
  }
  else if (uiAbs != 0) // denormals, infinity, NaN
  {
    return ToFloatSlow();
  }

  float f;
  memcpy(&f, &uiResult, sizeof(f));
  return f;
}

//////////////////////////////////////////////////////////////////////////

EZ_ALWAYS_INLINE ezFloat16Vec2::ezFloat16Vec2(const ezVec2& vVec)
{
  operator=(vVec);
}

EZ_ALWAYS_INLINE void ezFloat16Vec2::operator=(const ezVec2& vVec)
{
  x = vVec.x;
  y = vVec.y;
}

EZ_ALWAYS_INLINE ezFloat16Vec2::operator ezVec2() const
{
  return ezVec2(x, y);
}

//////////////////////////////////////////////////////////////////////////

EZ_ALWAYS_INLINE ezFloat16Vec3::ezFloat16Vec3(const ezVec3& vVec)
{
  operator=(vVec);
}

EZ_ALWAYS_INLINE void ezFloat16Vec3::operator=(const ezVec3& vVec)
{
  x = vVec.x;
  y = vVec.y;
  z = vVec.z;
}

EZ_ALWAYS_INLINE ezFloat16Vec3::operator ezVec3() const
{
  return ezVec3(x, y, z);
}

//////////////////////////////////////////////////////////////////////////

EZ_ALWAYS_INLINE ezFloat16Vec4::ezFloat16Vec4(const ezVec4& vVec)
{
  operator=(vVec);
}

EZ_ALWAYS_INLINE void ezFloat16Vec4::operator=(const ezVec4& vVec)
{
  x = vVec.x;
  y = vVec.y;
  z = vVec.z;
  w = vVec.w;
}

EZ_ALWAYS_INLINE ezFloat16Vec4::operator ezVec4() const
{
  return ezVec4(x, y, z, w);
}
