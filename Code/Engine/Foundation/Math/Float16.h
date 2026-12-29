#pragma once

#include <Foundation/Basics.h>
#include <Foundation/Math/Declarations.h>
#include <Foundation/Math/Vec2.h>
#include <Foundation/Math/Vec3.h>
#include <Foundation/Math/Vec4.h>

/// A 16 bit IEEE float class. Often called "half"
///
/// This class only contains functions to convert between float and float16. It does not support any mathematical operations.
/// It is only intended for conversion, always do all mathematical operations on regular floats (or let the GPU do them on halfs).
class EZ_FOUNDATION_DLL ezFloat16
{
public:
  // Means that vectors can be copied using memcpy instead of copy construction.
  EZ_DECLARE_POD_TYPE();

  /// Default constructor does not initialize the value.
  ezFloat16() = default;

  /// Create float16 from float.
  ezFloat16(float f); // [tested]

  /// Create float16 from float.
  void operator=(float f); // [tested]

  /// Create float16 from raw data.
  void SetRawData(ezUInt16 uiData) { m_uiData = uiData; } // [tested]

  /// Returns the raw 16 Bit data.
  ezUInt16 GetRawData() const { return m_uiData; } // [tested]

  /// Convert float16 to float.
  operator float() const; // [tested]

  /// Returns true, if both values are identical.
  bool operator==(const ezFloat16& c2) { return m_uiData == c2.m_uiData; } // [tested]

  /// Returns true, if both values are not identical.
  bool operator!=(const ezFloat16& c2) { return m_uiData != c2.m_uiData; } // [tested]

private:
  // Out of line conversions for the rare values that the inline functions don't handle.
  void SetSlow(float f);
  float ToFloatSlow() const;

  /// Raw 16 float data.
  ezUInt16 m_uiData;
};

/// A simple helper class to use half-precision floats (ezFloat16) as vectors
class EZ_FOUNDATION_DLL ezFloat16Vec2
{
public:
  // Means that vectors can be copied using memcpy instead of copy construction.
  EZ_DECLARE_POD_TYPE();

  ezFloat16Vec2() = default;
  ezFloat16Vec2(const ezVec2& vVec);

  void operator=(const ezVec2& vVec);
  operator ezVec2() const;

  ezFloat16 x, y;
};

/// A simple helper class to use half-precision floats (ezFloat16) as vectors
class EZ_FOUNDATION_DLL ezFloat16Vec3
{
public:
  // Means that vectors can be copied using memcpy instead of copy construction.
  EZ_DECLARE_POD_TYPE();

  ezFloat16Vec3() = default;
  ezFloat16Vec3(const ezVec3& vVec);

  void operator=(const ezVec3& vVec);
  operator ezVec3() const;

  ezFloat16 x, y, z;
};

/// A simple helper class to use half-precision floats (ezFloat16) as vectors
class EZ_FOUNDATION_DLL ezFloat16Vec4
{
public:
  // Means that vectors can be copied using memcpy instead of copy construction.
  EZ_DECLARE_POD_TYPE();

  ezFloat16Vec4() = default;
  ezFloat16Vec4(const ezVec4& vVec);

  void operator=(const ezVec4& vVec);
  operator ezVec4() const;

  ezFloat16 x, y, z, w;
};

#include <Foundation/Math/Implementation/Float16_inl.h>
