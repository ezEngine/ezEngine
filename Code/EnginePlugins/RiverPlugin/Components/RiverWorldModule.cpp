#include <RiverPlugin/RiverPluginPCH.h>

#include <RendererCore/Pipeline/View.h>
#include <RendererCore/RenderWorld/RenderWorld.h>
#include <RiverPlugin/Components/RiverComponent.h>
#include <RiverPlugin/Components/RiverWorldModule.h>

// clang-format off
EZ_IMPLEMENT_WORLD_MODULE(ezRiverWorldModule);
EZ_BEGIN_DYNAMIC_REFLECTED_TYPE(ezRiverWorldModule, 1, ezRTTINoAllocator)
EZ_END_DYNAMIC_REFLECTED_TYPE;
// clang-format on

ezRiverWorldModule::ezRiverWorldModule(ezWorld* pWorld)
  : ezWorldModule(pWorld)
{
}

ezRiverWorldModule::~ezRiverWorldModule() = default;

void ezRiverWorldModule::Initialize()
{
  auto desc = EZ_CREATE_MODULE_UPDATE_FUNCTION_DESC(ezRiverWorldModule::Update, this);
  desc.m_Phase = ezWorldUpdatePhase::PostTransform;
  desc.m_bOnlyUpdateWhenSimulating = true;
  RegisterUpdateFunction(desc);
}

float ezRiverWorldModule::GetSubmergence(const ezWorld& world, const ezVec3& vPosition, ezRiverSample* out_pSample)
{
  ezRiverSample water;
  if (!ezRiverComponent::GetWater(world, vPosition, water))
    return -1.0f;
  if (out_pSample != nullptr)
    *out_pSample = water;
  return water.m_fLevel - vPosition.z;
}

void ezRiverWorldModule::AddRipple(const ezVec3& vSurface, float fStrength)
{
  m_Ripples.Add(vSurface.GetAsVec2(), fStrength, m_fTime);
}

void ezRiverWorldModule::Update(const ezWorldModule::UpdateContext& context)
{
  m_fTime += GetWorld()->GetClock().GetTimeDiff().GetSeconds();

  ezVec2 vViewer = ezVec2::MakeZero();
  if (const ezView* pView = ezRenderWorld::GetViewByUsageHint(ezCameraUsageHint::MainView, ezCameraUsageHint::EditorView, GetWorld()))
    vViewer = pView->GetCullingCamera()->GetCenterPosition().GetAsVec2();

  ezVec4 rings[ezRiverRipples::ShaderCount];
  const ezUInt32 uiCount = m_Ripples.Collect(m_fTime, vViewer, rings);
  if (uiCount == 0 && m_uiRingCount == 0)
    return;
  m_uiRingCount = uiCount;

  if (auto* pManager = GetWorld()->GetComponentManager<ezRiverComponentManager>())
  {
    for (auto it = pManager->GetComponents(); it.IsValid(); it.Next())
    {
      if (it->IsActive())
        it->SetRipples(ezMakeArrayPtr(rings, uiCount));
    }
  }
}
