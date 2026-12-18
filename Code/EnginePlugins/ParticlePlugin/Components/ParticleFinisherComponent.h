#pragma once

#include <Core/World/World.h>
#include <ParticlePlugin/Effect/ParticleEffectController.h>
#include <ParticlePlugin/Effect/ParticleEffectInstance.h>
#include <ParticlePlugin/ParticlePluginDLL.h>
#include <RendererCore/Components/RenderComponent.h>

struct ezMsgExtractRenderData;
struct ezMsgInterruptPlaying;

class EZ_PARTICLEPLUGIN_DLL ezParticleFinisherComponentManager final : public ezComponentManager<class ezParticleFinisherComponent, ezBlockStorageType::Compact>
{
  using SUPER = ezComponentManager<class ezParticleFinisherComponent, ezBlockStorageType::Compact>;

public:
  ezParticleFinisherComponentManager(ezWorld* pWorld);

  void UpdateBounds();
};

/// Automatically created by the particle system to finish playing a particle effect.
///
/// This is needed to play a particle effect to the end, when a game object with a particle effect on it gets deleted.
/// If the effect is simulated in local space, the finisher follows the object that the effect was played on, as long as that exists.
/// Otherwise the remaining particles would suddenly stop moving with it. Once that object is gone, the finisher stays where it is.
/// This component should never be instantiated manually.
class EZ_PARTICLEPLUGIN_DLL ezParticleFinisherComponent final : public ezRenderComponent
{
  EZ_DECLARE_COMPONENT_TYPE(ezParticleFinisherComponent, ezRenderComponent, ezParticleFinisherComponentManager);

  //////////////////////////////////////////////////////////////////////////
  // ezComponent

protected:
  virtual void OnDeactivated() override;

  //////////////////////////////////////////////////////////////////////////
  // ezRenderComponent

public:
  virtual ezResult GetLocalBounds(ezBoundingBoxSphere& ref_bounds, bool& ref_bAlwaysVisible, ezMsgUpdateLocalBounds& ref_msg) override;

  //////////////////////////////////////////////////////////////////////////
  // ezParticleFinisherComponent

public:
  ezParticleFinisherComponent();
  ~ezParticleFinisherComponent();

  /// Forwards to InterruptEffect().
  void OnMsgInterruptPlaying(ezMsgInterruptPlaying& ref_msg); // [ msg handler ]

  ezParticleEffectController m_EffectController;

  /// Whether to copy the transform of the object that the effect is attached to. Requires that the owner of this component is dynamic.
  bool m_bFollowEffectOwner = false;

protected:
  void OnMsgExtractRenderData(ezMsgExtractRenderData& msg) const;

  void UpdateBounds();
};
