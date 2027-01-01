#pragma once

#include <Core/World/World.h>
#include <RiverPlugin/RiverPluginDLL.h>

using ezRiverInflowComponentManager = ezComponentManager<class ezRiverInflowComponent, ezBlockStorageType::Compact>;

/// Where the river gets its water: it appears within the box and moves along the object's X axis.
class EZ_RIVERPLUGIN_DLL ezRiverInflowComponent : public ezComponent
{
  EZ_DECLARE_COMPONENT_TYPE(ezRiverInflowComponent, ezComponent, ezRiverInflowComponentManager);

public:
  virtual void SerializeComponent(ezWorldWriter& inout_stream) const override;
  virtual void DeserializeComponent(ezWorldReader& inout_stream) override;

  ezVec3 m_vExtents = ezVec3(3, 8, 3);
  float m_fDischarge = 6.0f;
  float m_fSpeed = 1.5f;
};

using ezRiverOutflowComponentManager = ezComponentManager<class ezRiverOutflowComponent, ezBlockStorageType::Compact>;

/// Where water leaves the river: as over a weir along the object's X axis, or with the water level held at the object's height.
class EZ_RIVERPLUGIN_DLL ezRiverOutflowComponent : public ezComponent
{
  EZ_DECLARE_COMPONENT_TYPE(ezRiverOutflowComponent, ezComponent, ezRiverOutflowComponentManager);

public:
  virtual void SerializeComponent(ezWorldWriter& inout_stream) const override;
  virtual void DeserializeComponent(ezWorldReader& inout_stream) override;

  ezVec3 m_vExtents = ezVec3(3, 10, 3);
  bool m_bKeepWaterLevel = false;
};

using ezRiverWaterfallComponentManager = ezComponentManager<class ezRiverWaterfallComponent, ezBlockStorageType::Compact>;

/// The foot of a waterfall of the river: there the water churns, foams and sends out rings. The object's X axis is the
/// direction of the water, the falls are 'Width' wide across it. Adds no water, that is what an inflow is for.
class EZ_RIVERPLUGIN_DLL ezRiverWaterfallComponent : public ezComponent
{
  EZ_DECLARE_COMPONENT_TYPE(ezRiverWaterfallComponent, ezComponent, ezRiverWaterfallComponentManager);

public:
  static constexpr ezUInt32 MaxPerRiver = 8;

  virtual void SerializeComponent(ezWorldWriter& inout_stream) const override;
  virtual void DeserializeComponent(ezWorldReader& inout_stream) override;

  float m_fWidth = 5.0f;
  float m_fStrength = 1.0f;
};
