#pragma once

#include <ParticlePlugin/Effect/ParticleEffectInstance.h>
#include <ParticlePlugin/ParticlePluginDLL.h>

class EZ_PARTICLEPLUGIN_DLL ezParticleEffectController
{
public:
  ezParticleEffectController();
  ezParticleEffectController(const ezParticleEffectController& rhs);
  void operator=(const ezParticleEffectController& rhs);

  void Create(const ezParticleEffectResourceHandle& hEffectResource, ezParticleWorldModule* pModule, ezUInt64 uiRandomSeed, ezRandom& ref_seedGenerator,
    const char* szSharedName /*= nullptr*/, const void* pSharedInstanceOwner /*= nullptr*/, ezArrayPtr<ezParticleEffectFloatParam> floatParams,
    ezArrayPtr<ezParticleEffectColorParam> colorParams);

  bool IsValid() const;
  void Invalidate();

  bool IsAlive() const;
  bool IsSharedInstance() const { return m_pSharedInstanceOwner != nullptr; }

  bool IsContinuousEffect() const { return GetInstance()->IsContinuous(); }

  void SetTransform(const ezTransform& t, const ezVec3& vParticleStartVelocity) const;

  /// See ezParticleEffectInstance::SetOwnerObject(). Ignored for shared effect instances, since they have no single owner.
  void SetOwnerObject(ezGameObjectHandle hOwner) const;

  /// See ezParticleEffectInstance::SetAttachedToOwner(). Ignored for shared effect instances.
  void SetAttachedToOwner(const ezQuat& qRotation, bool bIgnoreOwnerRotation) const;

  /// See ezParticleEffectInstance::GetAttachedTransform(). Fails for shared effect instances.
  ezResult GetAttachedTransform(ezTransform& out_transform) const;

  /// See ezParticleEffectInstance::OnOwnerMessage(). Ignored for shared effect instances.
  void ForwardOwnerMessage(const ezMessage& msg) const;

  void CombineSystemBoundingVolumes();

  /// Updates the effect directly on the calling thread, independent of the world update. Requires write access to the world.
  ///
  /// Used to step an effect while the world doesn't simulate, e.g. for thumbnails.
  /// A reconfiguration requested by an initializer (see ezParticleInitializer::GetInstanceSpawnCountMultiplier()) is only applied by the next
  /// world update. Until then such an effect doesn't spawn anything.
  void Tick(const ezTime& diff) const;

  void ExtractRenderData(ezMsgExtractRenderData& ref_msg, const ezTransform& systemTransform) const;

  void StopImmediate();

  /// Returns the bounding volume of the effect.
  /// The volume is in the local space of the effect.
  void GetBoundingVolume(ezBoundingBoxSphere& ref_volume) const;

  /// Ensures that the effect is considered to be 'visible', which affects the update rate.
  void ForceVisible();

  ezUInt64 GetNumActiveParticles() const;

  /// \name Effect Parameters
  ///@{
public:
  /// Passes an effect parameter on to the effect instance
  void SetParameter(const ezTempHashedString& sName, float value);

  /// Passes an effect parameter on to the effect instance
  void SetParameter(const ezTempHashedString& sName, const ezColor& value);

  ///@}

private:
  friend class ezParticleWorldModule;

  ezParticleEffectController(ezParticleWorldModule* pModule, ezParticleEffectHandle hEffect);
  ezParticleEffectInstance* GetInstance() const;

  const void* m_pSharedInstanceOwner = nullptr;
  ezParticleWorldModule* m_pModule = nullptr;
  ezParticleEffectHandle m_hEffect;
};
