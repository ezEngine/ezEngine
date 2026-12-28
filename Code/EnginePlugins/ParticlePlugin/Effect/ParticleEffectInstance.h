#pragma once

#include <Core/World/Declarations.h>
#include <Foundation/Containers/HybridArray.h>
#include <Foundation/Math/Transform.h>
#include <Foundation/Threading/Mutex.h>
#include <Foundation/Threading/TaskSystem.h>
#include <Foundation/Types/SharedPtr.h>

#include <ParticlePlugin/System/ParticleSystemInstance.h>

class ezParticleEffectInstance;

class ezParticleEffectUpdateTask final : public ezTask
{
public:
  ezParticleEffectUpdateTask(ezParticleEffectInstance* pEffect);

  ezTime m_UpdateDiff;

private:
  virtual void Execute() override;

  ezParticleEffectInstance* m_pEffect;
};

class EZ_PARTICLEPLUGIN_DLL ezParticleEffectInstance
{
  friend class ezParticleWorldModule;
  friend class ezParticleEffectUpdateTask;

public:
  ezParticleEffectInstance();
  ~ezParticleEffectInstance();

  /// uiRandomSeed is the seed that was configured for the effect, zero if there is none. It is passed on to spawned effects.
  /// uiInitialSeed is what the random number generator of this instance starts with.
  void Construct(ezParticleEffectHandle hEffectHandle, const ezParticleEffectResourceHandle& hResource, ezWorld* pWorld, ezParticleWorldModule* pOwnerModule, ezUInt64 uiRandomSeed, ezUInt64 uiInitialSeed, bool bIsShared, ezArrayPtr<ezParticleEffectFloatParam> floatParams, ezArrayPtr<ezParticleEffectColorParam> colorParams);
  void Destruct();

  void Interrupt();

  const ezParticleEffectHandle& GetHandle() const { return m_hEffectHandle; }

  void SetEmitterEnabled(bool bEnable);
  bool GetEmitterEnabled() const { return m_bEmitterEnabled; }

  bool HasActiveParticles() const;

  void ClearParticleSystems();

  bool IsContinuous() const;

  ezWorld* GetWorld() const { return m_pWorld; }
  ezParticleWorldModule* GetOwnerWorldModule() const { return m_pOwnerModule; }

  const ezParticleEffectResourceHandle& GetResource() const { return m_hResource; }

  const ezSmallArray<ezParticleSystemInstance*, 4>& GetParticleSystems() const { return m_ParticleSystems; }

  void AddParticleEvent(const ezParticleEvent& pe);

  ezRandom& GetRNG() { return m_Random; }

  ezUInt64 GetRandomSeed() const { return m_uiRandomSeed; }

  /// The resolution of the grid on which wind behaviors sample the wind, see ezParticleBehavior_Wind.
  ezVec3U32 GetNumWindSamples() const { return m_vNumWindSamples; }

  /// Returns the number of currently active particles across all systems.
  ezUInt64 GetNumActiveParticles() const;

  /// Sets the object that this effect is attached to, typically by the particle component right after creating the effect.
  ///
  /// Modules get it in ezParticleModule::UpdateFromWorld(), e.g. to look for a spawn area or a mesh to spawn particles on.
  /// Invalid for effects that aren't attached to an object, such as shared effects.
  void SetOwnerObject(ezGameObjectHandle hOwner) { m_hOwnerObject = hOwner; }
  ezGameObjectHandle GetOwnerObject() const { return m_hOwnerObject; }

  /// Declares that the effect's transform is always the one of the owner object, with a different rotation.
  ///
  /// This allows an effect that is simulated in local space to keep following its owner, while its last particles fade out after it was stopped.
  /// Not set for effects that have an owner object, but a transform of their own, such as effects that are spawned by particles.
  /// If bIgnoreOwnerRotation is set, qRotation is the global rotation of the effect, otherwise it is relative to the owner.
  void SetAttachedToOwner(const ezQuat& qRotation, bool bIgnoreOwnerRotation);

  /// Computes the transform that the effect should have to follow its owner object.
  ///
  /// Fails if the effect isn't attached to its owner (see SetAttachedToOwner()) or if the owner doesn't exist anymore.
  ezResult GetAttachedTransform(ezTransform& out_transform) const;

  /// Passes a message that the owner object received on to all modules that opted in through ezParticleModule::GetReceiveOwnerMessages().
  ///
  /// Typically called by the particle component for the message types that it forwards (e.g. ezMsgAnimationPoseUpdated).
  /// May be called while the effect is being updated, see ezParticleModule::OnOwnerMessage().
  void OnOwnerMessage(const ezMessage& msg);

  /// @name Transform Related
  /// @{
public:
  /// Whether the effect is simulated around the origin and thus not affected by instance position and rotation
  bool IsSimulatedInLocalSpace() const { return m_bSimulateInLocalSpace; }

  /// Sets the transformation of this instance
  void SetTransform(const ezTransform& transform, const ezVec3& vParticleStartVelocity);

  /// Sets the transformation of this instance that should be used next frame.
  /// This function is typically used to set the transformation while the particle simulation is running to prevent race conditions.
  void SetTransformForNextFrame(const ezTransform& transform, const ezVec3& vParticleStartVelocity);

  /// Returns the transform of the main or shared instance.
  const ezTransform& GetTransform() const { return m_Transform; }

  /// Returns the transform that the next simulation step uses.
  ///
  /// Differs from GetTransform() between SetTransformForNextFrame() and the start of the next update, e.g. for effects spawned by other effects.
  /// Modules that compute data relative to the effect in ezParticleModule::UpdateFromWorld() have to use this one.
  const ezTransform& GetTransformForNextFrame() const { return m_TransformForNextFrame; }

  /// For the renderer to know whether the instance transform has to be applied to each particle position.
  bool NeedsToApplyTransform() const { return m_bSimulateInLocalSpace || m_bIsSharedEffect; }

private:
  void PassTransformToSystems();

  ezTransform m_Transform;
  ezTransform m_TransformForNextFrame;

  ezVec3 m_vVelocity;
  ezVec3 m_vVelocityForNextFrame;

  ezVec3U32 m_vNumWindSamples;

  /// @}
  /// @name Updates
  /// @{

public:
  /// Returns false when the effect is finished.
  bool Update(const ezTime& diff);

  /// Returns the total (game) time that the effect is alive and has been updated.
  ///
  /// Use this time, instead of a world clock, for time-dependent calculations. It is mostly tied to the world clock (game update),
  /// but additionally includes pre-simulation timings, which would otherwise be left out which can break some calculations.
  ezTime GetTotalEffectLifeTime() const { return m_TotalEffectLifeTime; }

private: // friend ezParticleWorldModule
  /// Whether this instance is in a state where its update task should be run
  bool ShouldBeUpdated() const;

  /// Returns the task that is used to update the effect
  const ezSharedPtr<ezTask>& GetUpdateTask() { return m_pTask; }

private: // friend ezParticleEffectUpdateTask
  friend class ezParticleEffectController;
  /// If the effect wants to skip all the initial behavior, this simulates it multiple times before it is shown the first time.
  void PreSimulate();

  /// Applies a given time step, without any restrictions.
  bool StepSimulation(const ezTime& tDiff);

private:
  ezTime m_TotalEffectLifeTime = ezTime::MakeZero();
  ezTime m_ElapsedTimeSinceUpdate = ezTime::MakeZero();


  /// @}
  /// @name Shared Instances
  /// @{
public:
  /// Returns true, if this effect is configured to be simulated once per frame, but rendered by multiple instances.
  bool IsSharedEffect() const { return m_bIsSharedEffect; }

private: // friend ezParticleWorldModule
  void AddSharedInstance(const void* pSharedInstanceOwner);
  void RemoveSharedInstance(const void* pSharedInstanceOwner);

private:
  bool m_bIsSharedEffect = false;

  /// @}
  /// \name Visibility and Culling
  /// @{
public:
  /// Marks this effect as visible from at least one view.
  /// This affects simulation update rates.
  void SetIsVisible() const;

  void SetVisibleIf(ezParticleEffectInstance* pOtherVisible);

  /// Whether the effect has been marked as visible recently.
  bool IsVisible() const;

  /// Returns the bounding volume of the effect.
  /// The volume is in the local space of the effect.
  void GetBoundingVolume(ezBoundingBoxSphere& ref_volume) const;

  /// Returns the bounding volume in the space that the particles are simulated in, i.e. world space,
  /// unless the effect is simulated in local space. May be invalid, if there are no particles.
  const ezBoundingBoxSphere& GetSimulationSpaceBoundingVolume() const { return m_BoundingVolume; }

private:
  void CombineSystemBoundingVolumes();

  ezBoundingBoxSphere m_BoundingVolume;
  mutable ezTime m_EffectIsVisible;
  ezParticleEffectInstance* m_pVisibleIf = nullptr;
  ezEnum<ezEffectInvisibleUpdateRate> m_InvisibleUpdateRate;
  ezUInt64 m_uiRandomSeed = 0;

  /// @}
  /// \name Effect Parameters
  /// @{
public:
  void SetParameter(const ezTempHashedString& sName, float value);
  void SetParameter(const ezTempHashedString& sName, const ezColor& value);

  ezInt32 FindFloatParameter(const ezTempHashedString& sName) const;
  float GetFloatParameter(const ezTempHashedString& sName, float fDefaultValue) const;
  float GetFloatParameter(ezUInt32 uiIdx) const { return m_FloatParameters[uiIdx].m_fValue; }

  ezInt32 FindColorParameter(const ezTempHashedString& sName) const;
  const ezColor& GetColorParameter(const ezTempHashedString& sName, const ezColor& defaultValue) const;
  const ezColor& GetColorParameter(ezUInt32 uiIdx) const { return m_ColorParameters[uiIdx].m_Value; }


private:
  struct FloatParameter
  {
    EZ_DECLARE_POD_TYPE();
    ezUInt64 m_uiNameHash;
    float m_fValue;
    bool m_bIsDefault; ///< Comes from the effect resource, SetParameter() was not called for it.
  };

  struct ColorParameter
  {
    EZ_DECLARE_POD_TYPE();
    ezUInt64 m_uiNameHash;
    ezColor m_Value;
    bool m_bIsDefault; ///< Comes from the effect resource, SetParameter() was not called for it.
  };

  ezSmallArray<FloatParameter, 2> m_FloatParameters;
  ezSmallArray<ColorParameter, 2> m_ColorParameters;

  /// @}


private:
  /// Sets up the effect from its resource. If this is not the first time, all parameters that were set on this instance keep their value.
  void Reconfigure(bool bFirstTime, ezArrayPtr<ezParticleEffectFloatParam> floatParams, ezArrayPtr<ezParticleEffectColorParam> colorParams);
  void ApplyDefaultParameters(const ezParticleEffectDescriptor& desc);
  void ClearParticleSystem(ezUInt32 index);
  void ProcessEventQueues();

  /// Called by the world module in the PostTransform phase, see ezParticleModule::UpdateFromWorld().
  /// After the effect was (re-)configured, it is additionally called before the next update, see m_bModulesNeedWorldUpdate.
  void UpdateModulesFromWorld();

  // for deterministic randomness
  ezRandom m_Random;

  ezHashSet<const void*> m_SharedInstances;
  ezParticleEffectHandle m_hEffectHandle;
  bool m_bEmitterEnabled = true;
  bool m_bSimulateInLocalSpace = false;
  bool m_bIsFinishing = false;

  /// Set by Reconfigure(), which resets the modules. Modules that need data from the world (e.g. a spawn area) only get it in
  /// UpdateModulesFromWorld(), so without an extra call before the next update, they would start spawning one frame late.
  bool m_bModulesNeedWorldUpdate = false;
  ezUInt8 m_uiReviveTimeout = 3;
  ezInt8 m_iMinSimStepsToDo = 0;
  float m_fApplyInstanceVelocity = 0;
  ezTime m_PreSimulateDuration;
  ezParticleEffectResourceHandle m_hResource;

  /// The content of the resource that the particle systems use. Stays alive if the resource gets reloaded, until Reconfigure() has switched over.
  ezSharedPtr<const ezParticleEffectResourceDescriptor> m_pDescriptor;

  ezParticleWorldModule* m_pOwnerModule = nullptr;
  ezWorld* m_pWorld = nullptr;
  ezSmallArray<ezParticleSystemInstance*, 4> m_ParticleSystems;

  ezSharedPtr<ezTask> m_pTask;

  ezStaticArray<ezParticleEvent, 8> m_EventQueue;

  ezGameObjectHandle m_hOwnerObject;
  ezQuat m_qAttachedRotation = ezQuat::MakeIdentity();
  bool m_bAttachedToOwner = false;
  bool m_bIgnoreOwnerRotation = false;

  /// The update task destroys finished particle systems, while OnOwnerMessage() may be called at the same time.
  ezMutex m_SystemsMutex;
};

// ezParticleModuleContext is declared in ParticleSystemInstance.h, which can't include this header, but GetRNG() needs ezParticleEffectInstance.

inline ezParticleEffectInstance* ezParticleModuleContext::GetEffect() const
{
  return m_pSystem->GetOwnerEffect();
}

inline ezRandom& ezParticleModuleContext::GetRNG() const
{
  return GetEffect()->GetRNG();
}

inline const ezTime& ezParticleModuleContext::GetTimeDiff() const
{
  return m_pSystem->GetUpdateTimeDiff();
}

inline void ezParticleModuleContext::CreateStream(const ezHashedString& sName, ezProcessingStream::DataType type, ezProcessingStream** pStream, bool bWillInitializeElements) const
{
  m_pSystem->CreateStream(sName, type, pStream, bWillInitializeElements);
}
