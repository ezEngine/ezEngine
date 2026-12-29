#pragma once

#include <Core/ResourceManager/ResourceHandle.h>
#include <Core/World/WorldModule.h>
#include <Foundation/Containers/IdTable.h>
#include <Foundation/Strings/HashedString.h>
#include <ParticlePlugin/Effect/ParticleEffectInstance.h>
#include <ParticlePlugin/Events/ParticleEvent.h>
#include <ParticlePlugin/ParticlePluginDLL.h>

using ezParticleEffectResourceHandle = ezTypedResourceHandle<class ezParticleEffectResource>;
class ezParticleEffectInstance;
struct ezResourceEvent;
class ezTaskGroupID;
class ezParticleStream;

/// This world module stores all particle effect data that is active in a given ezWorld instance
///
/// It is used to update all effects in one world and also to render them.
/// When an effect is stopped, it only stops emitting new particles, but it lives on until all particles are dead.
/// Therefore particle effects need to be managed outside of components. When a component dies, it only tells the
/// world module to 'destroy' it's effect, the rest is handled behind the scenes.
class EZ_PARTICLEPLUGIN_DLL ezParticleWorldModule final : public ezWorldModule
{
  EZ_DECLARE_WORLD_MODULE();
  EZ_ADD_DYNAMIC_REFLECTION(ezParticleWorldModule, ezWorldModule);

public:
  ezParticleWorldModule(ezWorld* pWorld);
  ~ezParticleWorldModule();

  virtual void Initialize() override;
  virtual void Deinitialize() override;

  /// If uiRandomSeed is zero, a non-shared effect draws its initial seed from ref_seedGenerator.
  ezParticleEffectHandle CreateEffectInstance(const ezParticleEffectResourceHandle& hResource, ezUInt64 uiRandomSeed, ezRandom& ref_seedGenerator, const char* szSharedName /*= nullptr*/, const void*& inout_pSharedInstanceOwner, ezArrayPtr<ezParticleEffectFloatParam> floatParams, ezArrayPtr<ezParticleEffectColorParam> colorParams);

  /// This does not actually the effect, it first stops it from emitting and destroys it once all particles have actually died of old age.
  ///
  /// With bInterruptImmediately all particles are removed as well. If the simulation tasks are running, that happens once they are finished,
  /// which is still before the effect would be rendered again. Thread-safe.
  void DestroyEffectInstance(const ezParticleEffectHandle& hEffect, bool bInterruptImmediately, const void* pSharedInstanceOwner);

  /// Thread-safe. The returned pointer stays valid until the next PreAsync update, effects are only destroyed there.
  bool TryGetEffectInstance(const ezParticleEffectHandle& hEffect, ezParticleEffectInstance*& out_pEffect);
  bool TryGetEffectInstance(const ezParticleEffectHandle& hEffect, const ezParticleEffectInstance*& out_pEffect) const;

  /// The effect is reconfigured at the start of the next update, before the simulation tasks run. Thread-safe.
  void QueueEffectReconfigure(ezParticleEffectInstance* pEffect);

  /// Returns data that is shared between all particle effects in this world, e.g. data that a module computes from a resource.
  ///
  /// If there is no data for sKey yet, createFunc is called to create it. Thread-safe, but createFunc is called while a lock is held,
  /// so it blocks other callers until it is done.
  /// The key has to contain everything that the data depends on, e.g. the resource change counter for data computed from a resource.
  /// Data that is only referenced by the cache anymore is released after a short time, so that it can be reused, e.g. when an effect restarts.
  ezSharedPtr<ezRefCounted> GetOrCreateSharedData(ezStringView sKey, ezDelegate<ezSharedPtr<ezRefCounted>()> createFunc);

  /// Extracts render data for the given effect.
  void ExtractEffectRenderData(const ezParticleEffectInstance* pEffect, ezMsgExtractRenderData& ref_msg, const ezTransform& systemTransform) const;

  ezParticleSystemInstance* CreateSystemInstance(ezUInt32 uiMaxParticles, ezWorld* pWorld, ezParticleEffectInstance* pOwnerEffect, float fSpawnMultiplier);
  void DestroySystemInstance(ezParticleSystemInstance* pInstance);

  /// Returns the default initializer for the stream with the given name, or nullptr if there is none.
  const ezParticleStream* GetParticleStream(ezTempHashedString sStreamName) const;

  /// Can be called at any time (e.g. during ezParticleModule::OnFinalize()) to query a previously cached world module,
  /// even if that happens on a thread which would not be allowed to query this from the ezWorld at that time.
  ezWorldModule* GetCachedWorldModule(const ezRTTI* pRtti) const;

  /// Should be called by ezParticleModule::RequestRequiredWorldModulesForCache() to cache a pointer to a world module that is needed later.
  template <class T>
  void CacheWorldModule()
  {
    CacheWorldModule(ezGetStaticRTTI<T>());
  }

  /// Should be called by ezParticleModule::RequestRequiredWorldModulesForCache() to cache a pointer to a world module that is needed later.
  void CacheWorldModule(const ezRTTI* pRtti);

private:
  virtual void WorldClear() override;

  void UpdateEffects(const ezWorldModule::UpdateContext& context);
  void EnsureUpdatesFinished(const ezWorldModule::UpdateContext& context);

  void DestroyFinishedEffects();
  void InterruptEffects();
  void CreateFinisherComponent(ezParticleEffectInstance* pEffect);
  void ResourceEventHandler(const ezResourceEvent& e);
  void ReconfigureEffects();
  ezParticleEffectHandle InternalCreateSharedEffectInstance(const char* szSharedName, const ezParticleEffectResourceHandle& hResource, ezUInt64 uiRandomSeed, const void* pSharedInstanceOwner);
  ezParticleEffectHandle InternalCreateEffectInstance(const ezParticleEffectResourceHandle& hResource, ezUInt64 uiRandomSeed, ezUInt64 uiInitialSeed, bool bIsShared, ezArrayPtr<ezParticleEffectFloatParam> floatParams, ezArrayPtr<ezParticleEffectColorParam> colorParams);

  void ConfigureParticleStreams();
  void ClearParticleStreams();
  void ReleaseUnusedSharedData();

  mutable ezMutex m_Mutex;
  ezDeque<ezParticleEffectInstance> m_ParticleEffects;
  ezDynamicArray<ezParticleEffectInstance*> m_FinishingEffects;
  ezDynamicArray<ezParticleEffectInstance*> m_NeedFinisherComponent;
  ezDynamicArray<ezParticleEffectInstance*> m_EffectsToInterrupt;
  ezDynamicArray<ezParticleEffectInstance*> m_EffectsToReconfigure;
  ezDynamicArray<ezParticleEffectInstance*> m_ParticleEffectsFreeList;
  ezMap<ezString, ezParticleEffectHandle> m_SharedEffects;
  ezIdTable<ezParticleEffectId, ezParticleEffectInstance*> m_ActiveEffects;
  ezDeque<ezParticleSystemInstance> m_ParticleSystems;
  ezDynamicArray<ezParticleSystemInstance*> m_ParticleSystemFreeList;
  ezTaskGroupID m_EffectUpdateTaskGroup;
  ezHashTable<ezTempHashedString, ezParticleStream*> m_ParticleStreams;
  ezHashTable<const ezRTTI*, ezWorldModule*> m_WorldModuleCache;

  struct SharedData
  {
    ezSharedPtr<ezRefCounted> m_pData;
    ezTime m_LastUsed;
  };

  ezMutex m_SharedDataMutex;
  ezHashTable<ezString, SharedData> m_SharedData;
};
