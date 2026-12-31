#pragma once

// Shared by the vertex and the pixel shader of RiverWater.ezShader: noise, and what the current does to the height of
// the surface (standing waves where it shoots, the swell in front of boulders).

// The mesh is drawn this much above the water, so that the water shader also covers the foot of everything that stands
// at the water line: there it draws the wet band and the lapping edge. The surface itself is computed on the view ray.
#define WATER_LIFT 0.2

float WaterHash(float2 p)
{
  float3 q = frac(float3(p.xyx) * 0.1031);
  q += dot(q, q.yzx + 33.33);
  return frac((q.x + q.y) * q.z);
}

// Three random numbers 0..1. In integers, for grids whose cells have to agree on their corners exactly: WaterHash() is rounded
// differently from place to place in a shader, that shows as a straight cut along the cells.
// PCG3D, Jarzynski and Olano
float3 WaterHash3(int3 p)
{
  uint3 v = uint3(p) * 1664525u + 1013904223u;
  v.x += v.y * v.z;
  v.y += v.z * v.x;
  v.z += v.x * v.y;
  v ^= v >> 16u;
  v.x += v.y * v.z;
  v.y += v.z * v.x;
  v.z += v.x * v.y;
  return float3(v >> 8u) / 16777216.0;
}

// value noise, 0..1
float WaterNoise(float2 p)
{
  const float2 i = floor(p);
  float2 f = frac(p);
  f = f * f * (3.0 - 2.0 * f);
  const int3 c = int3(i, 0);
  return lerp(lerp(WaterHash3(c).x, WaterHash3(c + int3(1, 0, 0)).x, f.x), lerp(WaterHash3(c + int3(0, 1, 0)).x, WaterHash3(c + int3(1, 1, 0)).x, f.x), f.y);
}

// Froude number: above about 1 the water runs faster than its waves, they stand and break
float WaterFroude(float speed, float depth)
{
  return speed / sqrt(9.81 * max(depth, 0.12));
}

struct StandingWave
{
  float height; // m
  float2 slope;
};

// Waves that stay in place while the water runs through them: crests across the flow, broken into short pieces.
StandingWave GetStandingWave(float2 pos, float2 velocity, float2 riverDir, float depth, float time, float strength)
{
  StandingWave w;
  w.height = 0.0;
  w.slope = float2(0, 0);
  const float speed = length(velocity);
  const float shoot = smoothstep(0.35, 0.85, WaterFroude(speed, depth)) * smoothstep(0.7, 1.7, speed) * strength;
  if (shoot <= 0.001 || depth <= 0.02)
    return w;
  // along the mean direction of the river: a phase built from the local direction would tear far from the origin
  const float warp = WaterNoise(pos * 0.45) * 5.0 + WaterNoise(pos * 1.15 + 5.0) * 2.2;
  const float phase = dot(pos, riverDir) * 4.6 + dot(pos, float2(riverDir.y, -riverDir.x)) * 0.7 + warp + 0.55 * sin(time * WrapSafeAngularFrequency(2.7) + warp * 2.0);
  const float mask = smoothstep(0.3, 0.75, WaterNoise(pos * float2(0.6, 0.35) + 31.0));
  const float amp = 0.045 * shoot * mask;
  float s, c;
  sincos(phase, s, c);
  w.height = amp * (s + 0.25 * s * s);
  w.slope = velocity / max(speed, 0.05) * (amp * 4.6 * c * (1.0 + 0.5 * s));
  return w;
}
