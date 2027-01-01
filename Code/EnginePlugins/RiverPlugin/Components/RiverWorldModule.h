#pragma once

#include <Core/World/World.h>
#include <Core/World/WorldModule.h>
#include <RiverPlugin/Components/RiverRipples.h>
#include <RiverPlugin/RiverPluginDLL.h>

struct ezRiverSample;

/// Lets a game interact with the water of all rivers in a world. Created by the first river when the simulation starts.
class EZ_RIVERPLUGIN_DLL ezRiverWorldModule : public ezWorldModule
{
  EZ_DECLARE_WORLD_MODULE();
  EZ_ADD_DYNAMIC_REFLECTION(ezRiverWorldModule, ezWorldModule);

public:
  ezRiverWorldModule(ezWorld* pWorld);
  ~ezRiverWorldModule();

  virtual void Initialize() override;

  /// How far a point is below the surface of a river, in meters. Zero or less means that it is not in the water.
  static float GetSubmergence(const ezWorld& world, const ezVec3& vPosition, ezRiverSample* out_pSample = nullptr);

  /// Rings that spread on the water, for instance where something hits the surface. A strength of 1 is a large splash.
  ///
  /// The water shader shows the ezRiverRipples::ShaderCount most visible ones.
  void AddRipple(const ezVec3& vSurface, float fStrength);

private:
  void Update(const ezWorldModule::UpdateContext& context);

  ezRiverRipples m_Ripples;
  double m_fTime = 0.0;
  ezUInt32 m_uiRingCount = 0;
};
