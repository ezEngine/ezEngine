#pragma once

#include <Foundation/Math/Vec3.h>

/// Quaternions can be used to represent rotations in 3D space.
///
/// Quaternions are useful to represent 3D rotations, as they are smaller and more efficient than matrices
/// and can be concatenated easily, without having the 'Gimbal Lock' problem of Euler Angles.
/// Either use a full blown transformation (e.g. a 4x4 matrix) to represent a object, or use a Quaternion
/// bundled with a position vector, if (non-uniform) scale is not required.
/// Quaternions can also easily be interpolated (via Slerp).
/// This implementation also allows to convert back and forth between Quaternions and Matrices easily.
///
/// Quaternions have no 'IsIdentical' or 'IsEqual' function, as there can be different representations for the
/// same rotation, and it is rather difficult to check this. So to not convey any false notion of being equal
/// (or rather unequal), those functions are not provided.
///
/// Implementation notes:
/// - Components (x, y, z, w) do NOT directly represent axis and angle
/// - Use factory methods like MakeFromAxisAndAngle() for construction
/// - No equality operators due to dual representation (q and -q are equivalent)
/// - Always maintain unit length for proper rotation representation
template <typename Type>
class ezQuatTemplate
{
public:
  // Means this object can be copied using memcpy instead of copy construction.
  EZ_DECLARE_POD_TYPE();

  using ComponentType = Type;

  // *** Data ***
public:
  Type x;
  Type y;
  Type z;
  Type w;

  // *** Constructors ***
public:
  ezQuatTemplate(); // [tested]

  /// For internal use. You should never construct quaternions this way.
  ezQuatTemplate(Type x, Type y, Type z, Type w); // [tested]

#if EZ_ENABLED(EZ_MATH_CHECK_FOR_NAN)
  void AssertNotNaN() const
  {
    EZ_ASSERT_ALWAYS(!IsNaN(), "This object contains NaN values. This can happen when you forgot to initialize it before using it. Please check that "
                               "all code-paths properly initialize this object.");
  }
#endif

  /// Static function that returns a quaternion that represents the identity rotation (none).
  [[nodiscard]] static const ezQuatTemplate<Type> MakeIdentity(); // [tested]

  // *** Functions to create a quaternion ***
public:
  /// Sets the Quaternion to the identity.
  void SetIdentity(); // [tested]

  /// Sets the individual elements of the quaternion directly. Note that x,y,z do NOT represent a rotation axis, and w does NOT represent an
  /// angle.
  ///
  /// Use this function only if you have good understanding of quaternion math and know exactly what you are doing.
  [[nodiscard]] static ezQuatTemplate<Type> MakeFromElements(Type x, Type y, Type z, Type w); // [tested]

  /// Creates a quaternion from a rotation-axis and an angle.
  [[nodiscard]] static ezQuatTemplate<Type> MakeFromAxisAndAngle(const ezVec3Template<Type>& vRotationAxis, ezAngleTemplate<Type> angle); // [tested]

  /// Creates a quaternion, that rotates through the shortest arc from "vDirFrom" to "vDirTo".
  [[nodiscard]] static ezQuatTemplate<Type> MakeShortestRotation(const ezVec3Template<Type>& vDirFrom, const ezVec3Template<Type>& vDirTo); // [tested]

  /// Creates a quaternion from the given matrix.
  [[nodiscard]] static ezQuatTemplate<Type> MakeFromMat3(const ezMat3Template<Type>& m); // [tested]

  /// Creates a quaternion that rotates +X to vAxisX, +Y to vAxisY and +Z to their (right-handed) cross product.
  ///
  /// Both axes must be normalized and orthogonal to each other, otherwise the result is not a meaningful rotation.
  [[nodiscard]] static ezQuatTemplate<Type> MakeFromAxes(const ezVec3Template<Type>& vAxisX, const ezVec3Template<Type>& vAxisY); // [tested]

  /// Reconstructs a rotation quaternion from a matrix that may contain scaling and mirroring.
  ///
  /// In skeletal animation it is possible that matrices with mirroring are used, that need to be converted to a
  /// proper quaternion, even though a rotation with mirroring can't be represented by a quaternion.
  /// This function reconstructs a valid quaternion from such matrices. Obviously the mirroring information gets lost,
  /// but it is typically not needed any further anway.
  void ReconstructFromMat3(const ezMat3Template<Type>& m);

  /// Reconstructs a rotation quaternion from a matrix that may contain scaling and mirroring.
  ///
  /// \sa ReconstructFromMat3()
  void ReconstructFromMat4(const ezMat4Template<Type>& m);

  /// Returns a quaternion that is the spherical linear interpolation of the other two.
  [[nodiscard]] static ezQuatTemplate<Type> MakeSlerp(const ezQuatTemplate& qFrom, const ezQuatTemplate& qTo, Type t); // [tested]

  // *** Common Functions ***
public:
  /// Normalizes the quaternion to unit length. ALL rotation-quaternions should be normalized at all times (automatically).
  void Normalize(); // [tested]

  /// Returns the data as an array.
  const Type* GetData() const { return &x; }

  /// Returns the data as an array.
  Type* GetData() { return &x; }

  /// Returns the rotation-axis and angle, that this quaternion rotates around.
  void GetRotationAxisAndAngle(ezVec3Template<Type>& out_vAxis, ezAngleTemplate<Type>& out_angle, Type fEpsilon = ezMath::DefaultEpsilon<Type>()) const; // [tested]

  /// Returns the x,y,z components as a vector.
  ezVec3Template<Type> GetVectorPart() const { return ezVec3Template<Type>(x, y, z); }

  /// Returns the Quaternion as a matrix.
  const ezMat3Template<Type> GetAsMat3() const; // [tested]

  /// Returns the Quaternion as a matrix.
  const ezMat4Template<Type> GetAsMat4() const; // [tested]

  /// Checks whether all components are neither NaN nor infinite and that the quaternion is normalized.
  bool IsValid(Type fEpsilon = ezMath::DefaultEpsilon<Type>()) const; // [tested]

  /// Checks whether any component is NaN.
  bool IsNaN() const; // [tested]

  /// Determines whether \a this and \a qOther represent the same rotation. This is a rather slow operation.
  ///
  /// Currently it fails when one of the given quaternions is identity (so no rotation, at all), as it tries to
  /// compare rotation axis' and angles, which is undefined for the identity quaternion (also there are infinite
  /// representations for 'identity', so it's difficult to check for it).
  bool IsEqualRotation(const ezQuatTemplate& qOther, Type fEpsilon) const; // [tested]

  /// Inverts the rotation, so instead of rotating N degrees around an axis, the quaternion will rotate -N degrees around its axis.
  ///
  /// This modifies the quaternion in place. If you want to get the inverse as a copy, use GetInverse().
  void Invert();

  /// Returns a quaternion that represents the negative / inverted rotation. E.g. the one that would rotate back to identity.
  const ezQuatTemplate<Type> GetInverse() const; // [tested]

  /// Returns the Quaternion with all 4 components negated. This is not the same as the inverted rotation!
  const ezQuatTemplate<Type> GetNegated() const;

  /// Returns the dot-product of the two quaternions (commutative, order does not matter).
  Type Dot(const ezQuatTemplate& rhs) const; // [tested]

  /// Returns v rotated by the quaternion. Same as operator*.
  ezVec3Template<Type> Rotate(const ezVec3Template<Type>& v) const;

  // *** Euler Angle Conversions ***
public:
  /// Converts the quaternion to Euler angles
  void GetAsEulerAngles(ezAngleTemplate<Type>& out_x, ezAngleTemplate<Type>& out_y, ezAngleTemplate<Type>& out_z) const; // [tested]

  /// Sets the quaternion from Euler angles
  [[nodiscard]] static ezQuatTemplate<Type> MakeFromEulerAngles(const ezAngleTemplate<Type>& x, const ezAngleTemplate<Type>& y, const ezAngleTemplate<Type>& z); // [tested]
};

/// Rotates v by q
template <typename Type>
const ezVec3Template<Type> operator*(const ezQuatTemplate<Type>& q, const ezVec3Template<Type>& v); // [tested]

/// Concatenates the rotations of q1 and q2
template <typename Type>
const ezQuatTemplate<Type> operator*(const ezQuatTemplate<Type>& q1, const ezQuatTemplate<Type>& q2); // [tested]

template <typename Type>
bool operator==(const ezQuatTemplate<Type>& q1, const ezQuatTemplate<Type>& q2);                      // [tested]

template <typename Type>
bool operator!=(const ezQuatTemplate<Type>& q1, const ezQuatTemplate<Type>& q2);                      // [tested]

#include <Foundation/Math/Implementation/Quat_inl.h>
