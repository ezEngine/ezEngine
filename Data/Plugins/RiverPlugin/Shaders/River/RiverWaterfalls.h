#pragma once

// Where falls come down on this river, see ezRiverWaterfallComponent. Two texels each: x, y of the foot, half width, strength;
// direction of the water x, y.
Texture2D WaterfallTexture BIND_GROUP(BG_MATERIAL);

#define WATERFALL_MAX 8 // ezRiverWaterfallComponent::MaxPerRiver

struct Waterfall
{
  float2 away;    // from the nearest point of its foot, m
  float range;    // length of 'away'
  float strength; // 0..1
};

int GetWaterfallCount()
{
  return min(int(GetMaterialData(WaterfallCount) + 0.5), WATERFALL_MAX);
}

Waterfall GetWaterfall(int index, float2 pos)
{
  const float4 foot = WaterfallTexture.Load(int3(index * 2, 0, 0));
  const float2 dir = WaterfallTexture.Load(int3(index * 2 + 1, 0, 0)).xy;
  const float2 across = float2(-dir.y, dir.x);
  Waterfall fall;
  fall.away = pos - foot.xy;
  fall.away -= across * clamp(dot(fall.away, across), -foot.z, foot.z);
  fall.range = length(fall.away);
  fall.strength = foot.w;
  return fall;
}
