#include <ParticlePlugin/ParticlePluginPCH.h>

#include <Foundation/Profiling/Profiling.h>
#include <ParticlePlugin/Effect/ParticleEffectInstance.h>
#include <ParticlePlugin/Resources/ParticleEffectResource.h>
#include <ParticlePlugin/Type/Effect/ParticleTypeEffect.h>
#include <ParticlePlugin/WorldModule/ParticleWorldModule.h>

// clang-format off
EZ_BEGIN_DYNAMIC_REFLECTED_TYPE(ezParticleTypeEffect, 1, ezRTTIDefaultAllocator<ezParticleTypeEffect>)
{
  EZ_BEGIN_PROPERTIES
  {
    EZ_MEMBER_PROPERTY("Effect", m_sEffect)->AddAttributes(new ezAssetBrowserAttribute("CompatibleAsset_Particle_Effect"), new ezRequiredAttribute()),
    // EZ_MEMBER_PROPERTY("Shared Instance Name", m_sSharedInstanceName), // there is currently no way (I can think of) to uniquely identify each sub-system for the 'shared owner'
  }
  EZ_END_PROPERTIES;
}
EZ_END_DYNAMIC_REFLECTED_TYPE;
// clang-format on

ezParticleTypeEffect::ezParticleTypeEffect() = default;
ezParticleTypeEffect::~ezParticleTypeEffect() = default;

enum class TypeEffectVersion
{
  Version_0 = 0,
  Version_1,
  Version_2,

  // insert new version numbers above
  Version_Count,
  Version_Current = Version_Count - 1
};

void ezParticleTypeEffect::Save(ezStreamWriter& inout_stream) const
{
  const ezUInt8 uiVersion = (int)TypeEffectVersion::Version_Current;
  inout_stream << uiVersion;

  ezUInt64 m_uiRandomSeed = 0;

  inout_stream << m_sEffect;
  inout_stream << m_uiRandomSeed;
  inout_stream << m_sSharedInstanceName;
}

void ezParticleTypeEffect::Load(ezStreamReader& inout_stream, const ezParticleEffectDescriptor& ownerEffectDescriptor, const ezParticleSystemDescriptor& ownerSystemDescriptor)
{
  ezUInt8 uiVersion = 0;
  inout_stream >> uiVersion;

  EZ_ASSERT_DEV(uiVersion <= (int)TypeEffectVersion::Version_Current, "Invalid version {0}", uiVersion);

  inout_stream >> m_sEffect;

  if (uiVersion >= 2)
  {
    ezUInt64 m_uiRandomSeed = 0;

    inout_stream >> m_uiRandomSeed;
    inout_stream >> m_sSharedInstanceName;
  }

  if (!m_sEffect.IsEmpty())
  {
    m_hEffect = ezResourceManager::LoadResource<ezParticleEffectResource>(m_sEffect);
  }
}


bool ezParticleTypeEffect::GetInstanceDataDesc(ezInstanceDataDesc& out_desc) const
{
  out_desc.FillFromType<InstanceData>();
  return true;
}

void ezParticleTypeEffect::CreateRequiredStreams(const ezParticleModuleContext& ctx) const
{
  InstanceData& data = ctx.GetInstanceData<InstanceData>();

  ctx.CreateStream(ezParticleStreamNames::s_sPosition, ezProcessingStream::DataType::Float4, &data.m_pStreamPosition, false);
  ctx.CreateStream(ezParticleStreamNames::s_sEffectID, ezProcessingStream::DataType::Int, &data.m_pStreamEffectID, false);
}

void ezParticleTypeEffect::ExtractTypeRenderData(const ezParticleModuleContext& ctx, ezMsgExtractRenderData& ref_msg, const ezTransform& instanceTransform) const
{
  InstanceData& data = ctx.GetInstanceData<InstanceData>();

  EZ_PROFILE_SCOPE("PFX: Effect");

  const ezUInt32 numParticles = (ezUInt32)ctx.m_pSystem->GetNumActiveParticles();

  if (numParticles == 0)
    return;

  const ezUInt32* pEffectID = data.m_pStreamEffectID->GetData<ezUInt32>();

  const ezParticleWorldModule* pWorldModule = ctx.GetEffect()->GetOwnerWorldModule();

  for (ezUInt32 i = 0; i < numParticles; ++i)
  {
    ezParticleEffectHandle hInstance = ezParticleEffectHandle(ezParticleEffectId(pEffectID[i]));

    const ezParticleEffectInstance* pEffect = nullptr;
    if (pWorldModule->TryGetEffectInstance(hInstance, pEffect))
    {
      pWorldModule->ExtractEffectRenderData(pEffect, ref_msg, pEffect->GetTransform());
    }
  }
}

void ezParticleTypeEffect::OnFinalize(const ezParticleModuleContext& ctx) const
{
  ClearEffects(ctx, true);
}

void ezParticleTypeEffect::OnDeinitialize(const ezParticleModuleContext& ctx) const
{
  ClearEffects(ctx, true);
}

void ezParticleTypeEffect::Process(const ezParticleModuleContext& ctx, ezUInt64 uiNumElements) const
{
  InstanceData& data = ctx.GetInstanceData<InstanceData>();

  EZ_PROFILE_SCOPE("PFX: Effect");

  if (!m_hEffect.IsValid())
    return;

  const ezVec4* pPosition = data.m_pStreamPosition->GetData<ezVec4>();
  ezUInt32* pEffectID = data.m_pStreamEffectID->GetWritableData<ezUInt32>();

  ezParticleWorldModule* pWorldModule = ctx.GetEffect()->GetOwnerWorldModule();

  data.m_fMaxEffectRadius = 0.0f;

  const ezUInt64 uiRandomSeed = ctx.GetEffect()->GetRandomSeed();

  for (ezUInt32 i = 0; i < uiNumElements; ++i)
  {
    if (pEffectID[i] == 0) // always an invalid ID
    {
      const void* pDummy = nullptr;
      ezParticleEffectHandle hInstance = pWorldModule->CreateEffectInstance(m_hEffect, uiRandomSeed, ctx.GetRNG(), /*m_sSharedInstanceName*/ nullptr, pDummy, ezArrayPtr<ezParticleEffectFloatParam>(), ezArrayPtr<ezParticleEffectColorParam>());

      pEffectID[i] = hInstance.GetInternalID().m_Data;
    }

    ezParticleEffectHandle hInstance = ezParticleEffectHandle(ezParticleEffectId(pEffectID[i]));

    ezParticleEffectInstance* pEffect = nullptr;
    if (pWorldModule->TryGetEffectInstance(hInstance, pEffect))
    {
      ezTransform t;
      t.m_qRotation.SetIdentity();
      t.m_vScale.Set(1.0f);
      t.m_vPosition = pPosition[i].GetAsVec3();

      // TODO: pass through velocity
      pEffect->SetVisibleIf(ctx.GetEffect());

      // so that the modules of the spawned effect can use the owner as well, e.g. its mesh
      // owner messages (e.g. animation poses) are not forwarded to spawned effects
      pEffect->SetOwnerObject(ctx.GetEffect()->GetOwnerObject());
      pEffect->SetTransformForNextFrame(t, ezVec3::MakeZero());

      ezBoundingBoxSphere bounds;
      pEffect->GetBoundingVolume(bounds);

      data.m_fMaxEffectRadius = ezMath::Max(data.m_fMaxEffectRadius, bounds.m_fSphereRadius);
    }
  }
}

void ezParticleTypeEffect::OnParticleDeath(const ezParticleModuleContext& ctx, ezUInt64 uiElementIndex) const
{
  InstanceData& data = ctx.GetInstanceData<InstanceData>();

  ezParticleWorldModule* pWorldModule = ctx.GetEffect()->GetOwnerWorldModule();

  const ezUInt32* pEffectID = data.m_pStreamEffectID->GetData<ezUInt32>();

  ezParticleEffectHandle hInstance = ezParticleEffectHandle(ezParticleEffectId(pEffectID[uiElementIndex]));

  pWorldModule->DestroyEffectInstance(hInstance, false, nullptr);
}

void ezParticleTypeEffect::ClearEffects(const ezParticleModuleContext& ctx, bool bInterruptImmediately)
{
  InstanceData& data = ctx.GetInstanceData<InstanceData>();

  // delete all effects that are still in the processing group

  ezParticleWorldModule* pWorldModule = ctx.GetEffect()->GetOwnerWorldModule();
  const ezUInt64 uiNumParticles = ctx.m_pSystem->GetNumActiveParticles();

  if (uiNumParticles == 0 || data.m_pStreamEffectID == nullptr)
    return;

  ezUInt32* pEffectID = data.m_pStreamEffectID->GetWritableData<ezUInt32>();

  for (ezUInt32 elemIdx = 0; elemIdx < uiNumParticles; ++elemIdx)
  {
    ezParticleEffectHandle hInstance = ezParticleEffectHandle(ezParticleEffectId(pEffectID[elemIdx]));
    pEffectID[elemIdx] = 0;

    pWorldModule->DestroyEffectInstance(hInstance, bInterruptImmediately, nullptr);
  }
}

EZ_STATICLINK_FILE(ParticlePlugin, ParticlePlugin_Type_Effect_ParticleTypeEffect);
