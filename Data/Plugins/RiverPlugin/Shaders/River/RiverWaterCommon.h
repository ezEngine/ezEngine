#pragma once

// Shared by RiverWater.ezShader and Waterfall.ezShader: what the lights of the scene give a water surface.
// The material pixel shader of the engine is not used, water composes what is behind it and what it mirrors itself.

#include <Shaders/Common/Lighting.h>
#include <Shaders/Common/ObjectConstants.h>
#include <Shaders/Materials/MaterialInterpolator.h>
#include <Shaders/River/RiverWaterFlow.h>

struct PS_GLOBALS
{
  PS_IN Input;
};
static PS_GLOBALS G;

struct WaterSun
{
  float3 direction; // towards the sun
  float3 color;     // irradiance, the shadow applied
  float3 sky;       // radiance of a white surface facing up, lit by the sky alone
};

float WaterSunShadow(float3 worldPos, float3 screenPos)
{
  if (BrightestDirectionalLightIndex == 0xFFFFFFFF)
    return 1.0;
  const ezPerLightData light = perLightDataBuffer[BrightestDirectionalLightIndex];
  if (light.shadowDataOffsetAndFadeOut == 0)
    return 1.0;
  const float noise = InterleavedGradientNoise(screenPos.xy);
  float2 sc;
  sincos(noise * 2.0 * PI, sc.x, sc.y);
  const float2x2 rot = {sc.x, -sc.y, sc.y, sc.x};
  float subsurface = 1.0;
  float3 debugColor;
  return CalculateShadowTerm(worldPos, float3(0, 0, 1), GetLightDirection(light), 1.0, LIGHT_TYPE_DIR, light.shadowDataOffsetAndFadeOut, noise, rot, 1.0, subsurface, debugColor);
}

WaterSun GetWaterSun(float3 worldPos, float3 screenPos)
{
  WaterSun sun;
  sun.direction = float3(0, 0, 1);
  sun.color = 0;
  sun.sky = EvaluateAmbientCube(SkyIrradianceTexture, SkyIrradianceIndex, float3(0, 0, 1)).rgb;

  if (BrightestDirectionalLightIndex != 0xFFFFFFFF)
  {
    const ezPerLightData light = perLightDataBuffer[BrightestDirectionalLightIndex];
    sun.direction = GetLightDirection(light);
    sun.color = GetLightColor(light) * (light.intensity * WaterSunShadow(worldPos, screenPos));
  }
  return sun;
}

// point and spot lights on foam: diffuse, without shadows
float3 WaterLocalLights(float3 worldPos, float3 normal, float3 screenPos)
{
  float3 result = 0;
  const ezPerClusterData cluster = GetClusterData(screenPos);
  const uint last = cluster.offset + GET_LIGHT_INDEX(cluster.counts);
  const float3 V = normalize(GetCameraPosition() - worldPos);
  [loop] for (uint i = cluster.offset; i < last; ++i)
  {
    const ezPerLightData light = perLightDataBuffer[GET_LIGHT_INDEX(clusterItemBuffer[i])];
    const uint type = GetLightType(light);
    [branch] if (type == LIGHT_TYPE_POINT || type == LIGHT_TYPE_SPOT)
    {
      float3 shadowVec, diffuseVec, specVec;
      float attenuation = 1.0;
      float dist = 1.0;
      float roughness = 1.0;
      float energy = 1.0;
      const float NdotL = saturate(EvaluatePBRLight(worldPos, normal, light, type, V, shadowVec, diffuseVec, specVec, attenuation, dist, roughness, energy));
      result += GetLightColor(light) * (light.intensity * attenuation * NdotL / PI);
    }
  }
  return result;
}

// what a render pass other than the lit ones shows
#if RENDER_PASS == RENDER_PASS_DEPTH_ONLY
void WaterOtherPasses() {}
#elif (RENDER_PASS == RENDER_PASS_PICKING || RENDER_PASS == RENDER_PASS_PICKING_WIREFRAME)
float4 WaterPickingColor()
{
  uint fullId = GetInstanceData().GameObjectID & 0x00FFFFFF;
  fullId |= G.Input.DataOffsets.z & 0xFF000000;
  return RGBA8ToFloat4(fullId);
}
#endif
