#pragma once

#ifndef USE_WORLDPOS
#  define USE_WORLDPOS
#endif

#ifndef USE_DATAOFFSETS
#  define USE_DATAOFFSETS
#endif

#include <Shaders/Common/GlobalConstants.h>
#include <Shaders/Common/ObjectConstants.h>
#include <Shaders/Materials/MaterialInterpolator.h>

struct VS_GLOBALS
{
  VS_IN Input;
};
static VS_GLOBALS G;

#if defined(USE_OBJECT_POSITION_OFFSET)
float3 GetObjectPositionOffset(ezPerInstanceData data);
#endif

#if defined(USE_WORLD_POSITION_OFFSET)
float3 GetWorldPositionOffset(ezPerInstanceData data, float3 worldPosition);
#endif

#if defined(USE_VERTEX_DEPTH_BIAS)
float GetVertexDepthBias();
#endif

#if defined(USE_SKINNING)

float3x4 GetSkinningMatrix(float4 BoneWeights, uint4 BoneIndices)
{
  float3x4 result = (float3x4)0;

  [unroll] for (uint i = 0; i < 4; ++i)
  {
    Transform bone = skinningTransforms[BoneIndices[i]];
    result += float3x4(bone.r0, bone.r1, bone.r2) * BoneWeights[i];
  }

  return result;
}

// Bones can have non-uniform scale, therefore normals have to be transformed with the inverse transpose of the matrix.
// The cofactor matrix is the inverse transpose multiplied by the determinant. It doesn't need a division.
// If the matrix flattens the geometry (scale of zero along an axis), only normals with a component along that axis have a valid result, all others become zero.
// MirrorSign has to be -1 for matrices with a negative determinant, which would otherwise flip the normal.
// The result is not normalized.
float3 SkinNormal(float3 ObjectSpaceNormal, float3x3 SkinningMatrix, float MirrorSign)
{
  float3 c0 = cross(SkinningMatrix[1], SkinningMatrix[2]);
  float3 c1 = cross(SkinningMatrix[2], SkinningMatrix[0]);
  float3 c2 = cross(SkinningMatrix[0], SkinningMatrix[1]);

  return mul(float3x3(c0, c1, c2), ObjectSpaceNormal) * MirrorSign;
}

#endif

VS_OUT FillVertexData(VS_IN Input)
{
#if CAMERA_MODE == CAMERA_MODE_STEREO
  s_ActiveCameraEyeIndex = Input.InstanceID % 2;
#endif

  G.Input = Input;

  ezPerInstanceData data = GetInstanceData();

  float4x4 objectToWorld = TransformToMatrix(data.ObjectToWorld);
  float3x3 objectToWorldNormal = TransformToRotation(data.ObjectToWorldNormal);

  float3 objectPosition = Input.Position;
#if defined(USE_OBJECT_POSITION_OFFSET)
  objectPosition += GetObjectPositionOffset(data);
#endif

#if defined(USE_SKINNING)
  float3x4 skinningMatrix = GetSkinningMatrix(Input.BoneWeights, Input.BoneIndices + Input.DataOffsets.w);
  float skinningMirrorSign = determinant((float3x3)skinningMatrix) < 0.0 ? -1.0 : 1.0;
  objectPosition = mul(skinningMatrix, float4(objectPosition, 1.0));
#endif

  VS_OUT Output;
  Output.WorldPosition = mul(objectToWorld, float4(objectPosition, 1.0)).xyz;
#if defined(USE_WORLD_POSITION_OFFSET)
  Output.WorldPosition += GetWorldPositionOffset(data, Output.WorldPosition);
#endif

  Output.Position = mul(GetWorldToScreenMatrix(), float4(Output.WorldPosition, 1.0));

#if defined(USE_VERTEX_DEPTH_BIAS)
  float depthBiasScale = 1.5f / (1 << 16);
  Output.Position.z -= GetVertexDepthBias() * depthBiasScale * Output.Position.w;
#endif

  Output.Position.z = SelectFarthestDeviceDepth(Output.Position.z, MaxZValue);

#if defined(USE_NORMAL)
  float3 normal = Input.Normal * 2.0 - 1.0;

#  if defined(USE_SKINNING)
  normal = SkinNormal(normal, (float3x3)skinningMatrix, skinningMirrorSign);
#  endif

  Output.Normal = normalize(mul(objectToWorldNormal, normal));
#endif

#if defined(USE_TANGENT)
  float3 tangent = Input.Tangent.xyz * 2.0 - 1.0;

#  if defined(USE_SKINNING)
  tangent = mul((float3x3)skinningMatrix, tangent);
#  endif

  float handednessCorrection = Input.Tangent.w * 2.0 - 1.0;
#  if defined(USE_SKINNING)
  handednessCorrection *= skinningMirrorSign; // mirroring bones change the handedness of the tangent space
#  endif
  float3 bitangent = cross(normal, tangent) * handednessCorrection;

  Output.Tangent = normalize(mul(objectToWorldNormal, tangent));
  Output.BiTangent = normalize(mul(objectToWorldNormal, bitangent));
#endif

#if defined(USE_NORMAL) && defined(USE_TWO_SIDED_LIGHTING) && defined(FLIP_WINDING)
#  if FLIP_WINDING == TRUE
  Output.Normal = -Output.Normal;
#  endif
#endif

#if defined(USE_TEXCOORD0)
  Output.TexCoord0 = Input.TexCoord0;
#  if defined(USE_TEXCOORD1)
  Output.TexCoord1 = Input.TexCoord1;
#  endif
#endif

#if defined(USE_COLOR0)
  Output.Color0 = Input.Color0;
#  if defined(USE_COLOR1)
  Output.Color1 = Input.Color1;
#  endif
#endif

  Output.DataOffsets = Input.DataOffsets.xyz;

#if defined(USE_DEBUG_INTERPOLATOR)
  Output.DebugInterpolator = float4(0.1, 0.1, 0.1, 1.0);

#  if defined(USE_SKINNING)
  if (RenderPass == EDITOR_RENDER_PASS_BONE_WEIGHTS)
  {
    Output.DebugInterpolator = Input.BoneWeights;
  }
#  endif
#endif

#if defined(PASS_THROUGH_INSTANCE_ID)
  Output.InstanceID = Input.InstanceID;
#endif

#if defined(CAMERA_MODE)
#  if CAMERA_MODE == CAMERA_MODE_STEREO
  Output.RenderTargetArrayIndex = s_ActiveCameraEyeIndex;
#  endif
#endif

  return Output;
}
