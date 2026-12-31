#include <RiverPlugin/RiverPluginPCH.h>

#include <Core/WorldSerializer/WorldReader.h>
#include <Core/WorldSerializer/WorldWriter.h>
#include <Foundation/Configuration/CVar.h>
#include <Foundation/IO/FileSystem/FileSystem.h>
#include <Foundation/Math/Float16.h>
#include <Foundation/Memory/FrameAllocator.h>
#include <Foundation/Serialization/AbstractObjectGraph.h>
#include <RendererCore/Material/MaterialResource.h>
#include <RendererCore/Meshes/MeshComponent.h>
#include <RendererCore/Meshes/MeshResource.h>
#include <RendererCore/Pipeline/RenderDataManager.h>
#include <RendererCore/Textures/Texture2DResource.h>
#include <RendererFoundation/Device/Device.h>
#include <RiverPlugin/Components/RiverBakeAttribute.h>
#include <RiverPlugin/Components/RiverComponent.h>
#include <RiverPlugin/Components/RiverMarkerComponents.h>
#include <RiverPlugin/Components/RiverRipples.h>
#include <RiverPlugin/Components/RiverWorldModule.h>

ezCVarBool cvar_RiverWireframe("River.Wireframe", false, ezCVarFlags::Default, "Draws the edges of the triangles over the rivers.");

namespace
{
  ezAtomicInteger32 s_iResourceCounter;

  /// Length of the pieces that the surface is drawn in, m.
  constexpr float PieceLength = 60.0f;

  /// A row of values for the shader.
  ezTexture2DResourceHandle CreateDataTexture(ezStringView sName, ezArrayPtr<const ezVec4> values, bool bImmutable)
  {
    ezTexture2DResourceDescriptor desc;
    desc.m_DescGAL.m_uiWidth = values.GetCount();
    desc.m_DescGAL.m_uiHeight = 1;
    desc.m_DescGAL.m_Format = ezGALResourceFormat::RGBAFloat;
    desc.m_DescGAL.m_ResourceAccess.m_bImmutable = bImmutable;
    ezGALSystemMemoryDescription initial;
    initial.m_pData = values.ToByteArray();
    initial.m_uiRowPitch = values.GetCount() * sizeof(ezVec4);
    initial.m_uiSlicePitch = initial.m_uiRowPitch;
    desc.m_InitialContent = ezMakeArrayPtr(&initial, 1);
    ezStringBuilder sId;
    sId.SetFormat("{0}{1}", sName, s_iResourceCounter.Increment());
    return ezResourceManager::CreateResource<ezTexture2DResource>(sId, std::move(desc), sId);
  }
} // namespace

// clang-format off
EZ_BEGIN_COMPONENT_TYPE(ezRiverComponent, 1, ezComponentMode::Static)
{
  EZ_BEGIN_PROPERTIES
  {
    EZ_MEMBER_PROPERTY("Extents", m_vExtents)->AddAttributes(new ezDefaultValueAttribute(ezVec3(40, 80, 20)), new ezClampValueAttribute(ezVec3(1), ezVariant())),
    EZ_MEMBER_PROPERTY("CellSize", m_fCellSize)->AddAttributes(new ezDefaultValueAttribute(0.125f), new ezClampValueAttribute(0.1f, 2.0f), new ezSuffixAttribute(" m")),
    EZ_MEMBER_PROPERTY("Discharge", m_fDischarge)->AddAttributes(new ezDefaultValueAttribute(6.0f), new ezClampValueAttribute(0.0f, ezVariant()), new ezSuffixAttribute(" m^3/s")),
    EZ_MEMBER_PROPERTY("Roughness", m_fRoughness)->AddAttributes(new ezDefaultValueAttribute(0.035f), new ezClampValueAttribute(0.0f, 0.2f)),
    EZ_MEMBER_PROPERTY("SettleTime", m_fSettleTime)->AddAttributes(new ezDefaultValueAttribute(1800.0f), new ezClampValueAttribute(20.0f, 20000.0f), new ezSuffixAttribute(" s")),
    EZ_MEMBER_PROPERTY("AverageTime", m_fAverageTime)->AddAttributes(new ezDefaultValueAttribute(60.0f), new ezClampValueAttribute(1.0f, 600.0f), new ezSuffixAttribute(" s")),
    EZ_MEMBER_PROPERTY("MeshError", m_fMeshError)->AddAttributes(new ezDefaultValueAttribute(0.03f), new ezClampValueAttribute(0.001f, 1.0f)),
    EZ_SET_MEMBER_PROPERTY("GroundTags", m_GroundTags)->AddAttributes(new ezTagSetWidgetAttribute("Default")),
    EZ_SET_MEMBER_PROPERTY("IncludeTags", m_IncludeTags)->AddAttributes(new ezTagSetWidgetAttribute("Default")),
    EZ_SET_MEMBER_PROPERTY("ExcludeTags", m_ExcludeTags)->AddAttributes(new ezTagSetWidgetAttribute("Default")),
    EZ_ACCESSOR_PROPERTY("Material", GetMaterialFile, SetMaterialFile)->AddAttributes(new ezAssetBrowserAttribute("CompatibleAsset_Material"), new ezDefaultValueAttribute(ezStringView("{ 93ab7d4d-e72c-4350-a22c-c7e6ed90bacb }"))),
    EZ_ACCESSOR_PROPERTY("ShowFlow", GetShowFlow, SetShowFlow),
    EZ_MEMBER_PROPERTY("ResultInfo", m_sResultInfo)->AddAttributes(new ezReadOnlyAttribute(), new ezRiverBakeAttribute()),
  }
  EZ_END_PROPERTIES;
  EZ_BEGIN_MESSAGEHANDLERS
  {
    EZ_MESSAGE_HANDLER(ezMsgExtractRenderData, OnMsgExtractRenderData),
  }
  EZ_END_MESSAGEHANDLERS;
  EZ_BEGIN_FUNCTIONS
  {
    EZ_FUNCTION_PROPERTY(OnObjectCreated),
  }
  EZ_END_FUNCTIONS;
  EZ_BEGIN_ATTRIBUTES
  {
    new ezCategoryAttribute("River"),
    new ezLongOpAttribute("ezLongOpProxy_BakeRiver"),
    new ezBoxVisualizerAttribute("Extents", 1.0f, ezColorScheme::LightUI(ezColorScheme::Cyan)),
  }
  EZ_END_ATTRIBUTES;
}
EZ_END_COMPONENT_TYPE;

// clang-format on

//////////////////////////////////////////////////////////////////////////

ezRiverComponentManager::ezRiverComponentManager(ezWorld* pWorld)
  : ezComponentManager(pWorld)
{
}

void ezRiverComponentManager::Initialize()
{
  auto desc = EZ_CREATE_MODULE_UPDATE_FUNCTION_DESC(ezRiverComponentManager::Update, this);
  desc.m_Phase = ezWorldUpdatePhase::PostTransform;
  desc.m_bOnlyUpdateWhenSimulating = false; // also shown in the editor
  RegisterUpdateFunction(desc);
}

void ezRiverComponentManager::Update(const ezWorldModule::UpdateContext& context)
{
  for (auto it = this->m_ComponentStorage.GetIterator(context.m_uiFirstComponentIndex, context.m_uiComponentCount); it.IsValid(); ++it)
  {
    if (it->IsActiveAndInitialized())
      it->Update();
  }
}

//////////////////////////////////////////////////////////////////////////

ezRiverComponent::ezRiverComponent() = default;
ezRiverComponent::~ezRiverComponent() = default;

void ezRiverComponent::SerializeComponent(ezWorldWriter& inout_stream) const
{
  SUPER::SerializeComponent(inout_stream);
  ezStreamWriter& s = inout_stream.GetStream();
  s << m_BakeId;
  s << m_vExtents << m_fCellSize << m_fDischarge << m_fRoughness << m_fSettleTime << m_fAverageTime;
  s << m_hMaterial;
  s << m_bShowFlow;
  m_IncludeTags.Save(s);
  m_ExcludeTags.Save(s);
  s << m_fMeshError;
  m_GroundTags.Save(s);
}

void ezRiverComponent::DeserializeComponent(ezWorldReader& inout_stream)
{
  SUPER::DeserializeComponent(inout_stream);
  ezStreamReader& s = inout_stream.GetStream();
  s >> m_BakeId;
  s >> m_vExtents >> m_fCellSize >> m_fDischarge >> m_fRoughness >> m_fSettleTime >> m_fAverageTime;
  s >> m_hMaterial;
  s >> m_bShowFlow;
  m_IncludeTags.Load(s, ezTagRegistry::GetGlobalRegistry());
  m_ExcludeTags.Load(s, ezTagRegistry::GetGlobalRegistry());
  s >> m_fMeshError;
  m_GroundTags.Load(s, ezTagRegistry::GetGlobalRegistry());
}

void ezRiverComponent::OnObjectCreated(const ezAbstractObjectNode& node)
{
  m_BakeId = node.GetGuid();
}

void ezRiverComponent::SetBakeId(const ezUuid& id)
{
  if (m_BakeId != id)
  {
    m_BakeId = id;
    m_hRiver.Invalidate();
    m_NextLookup = ezTime::MakeZero();
  }
}

void ezRiverComponent::GetFlowFile(ezStringBuilder& out_sFile) const
{
  ezStringBuilder sId;
  ezConversionUtils::ToString(m_BakeId, sId);
  sId.Trim("{ }");
  out_sFile.SetFormat("Rivers/{0}.ezRiver", sId);
}

void ezRiverComponent::SetMaterialFile(ezStringView sFile)
{
  m_hMaterial = sFile.IsEmpty() ? ezMaterialResourceHandle() : ezResourceManager::LoadResource<ezMaterialResource>(sFile);
  m_uiRiverVersion = 0; // rebuild
}

ezStringView ezRiverComponent::GetMaterialFile() const
{
  return m_hMaterial.GetResourceID();
}

void ezRiverComponent::SetShowFlow(bool bShow)
{
  m_bShowFlow = bShow;
  m_uiRiverVersion = 0;
}

void ezRiverComponent::OnDeactivated()
{
  Clear();
  m_hRiver.Invalidate();
  m_NextLookup = ezTime::MakeZero();

  if (ezRenderDataManager* pRenderDataManager = GetWorld()->GetModule<ezRenderDataManager>())
    pRenderDataManager->DeleteInstanceData(m_InstanceDataOffset);

  SUPER::OnDeactivated();
}

void ezRiverComponent::OnSimulationStarted()
{
  SUPER::OnSimulationStarted();
  GetWorld()->GetOrCreateModule<ezRiverWorldModule>();
}

void ezRiverComponent::Clear()
{
  m_Meshes.Clear();
  m_hRuntimeMaterial.Invalidate();
  m_DebugLines.Clear();
  m_DebugTriangles.Clear();
  m_hRippleTexture.Invalidate();
  m_WorldBounds = ezBoundingBox::MakeInvalid();
  m_uiRiverVersion = 0;
}

ezResult ezRiverComponent::GetLocalBounds(ezBoundingBoxSphere& out_bounds, bool& out_bAlwaysVisible, ezMsgUpdateLocalBounds& ref_msg)
{
  if (!m_WorldBounds.IsValid())
    return EZ_FAILURE;
  ezBoundingBox box = m_WorldBounds;
  box.TransformFromOrigin(GetOwner()->GetGlobalTransform().GetAsMat4().GetInverse());
  out_bounds = ezBoundingBoxSphere::MakeFromBox(box);
  return EZ_SUCCESS;
}

void ezRiverComponent::Update()
{
  const ezTime now = ezTime::Now();
  if (!m_hRiver.IsValid())
  {
    // look for the file from time to time: it appears with the first bake
    if (now < m_NextLookup || !m_BakeId.IsValid())
      return;
    m_NextLookup = now + ezTime::MakeFromSeconds(1.0);

    ezStringBuilder sFile;
    GetFlowFile(sFile);
    if (!ezFileSystem::ExistsFile(sFile))
    {
      if (!m_bReportedMissing)
        ezLog::Info("River '{0}' is not baked yet ({1} is missing): use 'Bake River' on the component.", GetOwner()->GetName(), sFile);
      m_bReportedMissing = true;
      return;
    }
    m_hRiver = ezResourceManager::LoadResource<ezRiverResource>(sFile);
    m_uiRiverVersion = 0;
  }

  {
    ezResourceLock<ezRiverResource> pRiver(m_hRiver, ezResourceAcquireMode::BlockTillLoaded_NeverFail);
    if (pRiver.GetAcquireResult() != ezResourceAcquireResult::Final)
      return;

    ezUInt32 uiMaterialVersion = 0;
    if (m_hMaterial.IsValid())
    {
      ezResourceLock<ezMaterialResource> pMaterial(m_hMaterial, ezResourceAcquireMode::AllowLoadingFallback);
      uiMaterialVersion = pMaterial->GetCurrentResourceChangeCounter();
    }

    const bool bWaterfalls = FindWaterfalls();

    // counted from 1, 0 means that everything is built anew
    const ezUInt32 uiVersion = pRiver->GetCurrentResourceChangeCounter() + 1;
    if (uiVersion != m_uiRiverVersion)
    {
      Build(pRiver->GetData());
      m_uiRiverVersion = uiVersion;
      m_uiMaterialVersion = uiMaterialVersion;
    }
    else if (uiMaterialVersion != m_uiMaterialVersion || bWaterfalls)
    {
      BuildMaterial();
      InvalidateCachedRenderData();
      m_uiMaterialVersion = uiMaterialVersion;
    }

    if (cvar_RiverWireframe)
    {
      const ezRiverData& data = pRiver->GetData();
      ezDynamicArray<ezDebugRendererLine> lines(ezFrameAllocator::GetCurrentAllocator());
      lines.Reserve(data.m_Indices.GetCount());
      for (ezUInt32 i = 0; i < data.m_Indices.GetCount(); i += 3)
      {
        for (ezUInt32 k = 0; k < 3; ++k)
        {
          const ezVec3 vLift(0, 0, 0.03f);
          lines.PushBack(ezDebugRendererLine(data.m_Vertices[data.m_Indices[i + k]].m_vPosition + vLift, data.m_Vertices[data.m_Indices[i + (k + 1) % 3]].m_vPosition + vLift));
        }
      }
      ezDebugRenderer::DrawLines(GetWorld(), lines, ezColor::Yellow);
    }
  }

  if (m_bShowFlow)
  {
    ezDebugRenderer::DrawSolidTriangles(GetWorld(), m_DebugTriangles, ezColor::White, true);
    ezDebugRenderer::DrawLines(GetWorld(), m_DebugLines, ezColor::White);
  }
}

void ezRiverComponent::Build(const ezRiverData& data)
{
  Clear();
  if (data.IsEmpty())
    return;

  ezVec2 vFlow = ezVec2::MakeZero();
  for (const ezRiverVertex& v : data.m_Vertices)
    vFlow += v.m_vVelocity * ezMath::Max(v.m_fDepth, 0.0f);
  m_vFlowDirection = vFlow;
  m_vFlowDirection.NormalizeIfNotZero(ezVec2(0, 1)).IgnoreResult();

  BuildMaterial();
  BuildMesh(data);
  BuildDebug(data);
  TriggerLocalBoundsUpdate();
  InvalidateCachedRenderData();
}

bool ezRiverComponent::FindWaterfalls()
{
  ezHybridArray<ezVec4, 16> waterfalls;
  if (const auto* pManager = static_cast<const ezWorld*>(GetWorld())->GetComponentManager<ezRiverWaterfallComponentManager>())
  {
    for (auto it = pManager->GetComponents(); it.IsValid() && waterfalls.GetCount() < ezRiverWaterfallComponent::MaxPerRiver * 2; it.Next())
    {
      if (!it->IsActive() || it->m_fStrength <= 0.0f)
        continue;
      const ezGameObject* pObject = it->GetOwner();
      while (pObject != nullptr && pObject != GetOwner())
        pObject = pObject->GetParent();
      if (pObject == nullptr)
        continue;

      const ezVec3 vFoot = it->GetOwner()->GetGlobalPosition();
      ezVec2 vDir = (it->GetOwner()->GetGlobalRotation() * ezVec3(1, 0, 0)).GetAsVec2();
      vDir.NormalizeIfNotZero(ezVec2(1, 0)).IgnoreResult();
      waterfalls.PushBack(ezVec4(vFoot.x, vFoot.y, it->m_fWidth * 0.5f, it->m_fStrength));
      waterfalls.PushBack(ezVec4(vDir.x, vDir.y, 0, 0));
    }
  }
  if (waterfalls == m_Waterfalls)
    return false;
  m_Waterfalls = waterfalls;
  return true;
}

void ezRiverComponent::BuildMaterial()
{
  m_hRuntimeMaterial.Invalidate();
  if (!m_hMaterial.IsValid())
    return;

  ezMaterialResourceDescriptor desc;
  desc.m_hBaseMaterial = m_hMaterial;
  // the rings are written into this texture while the game runs
  if (!m_hRippleTexture.IsValid())
  {
    const ezVec4 zero[ezRiverRipples::ShaderCount] = {};
    m_hRippleTexture = CreateDataTexture("ezRiverRipples", zero, false);
  }
  auto& rings = desc.m_Texture2DBindings.ExpandAndGetRef();
  rings.m_Name.Assign("RippleTexture");
  rings.m_Value = m_hRippleTexture;

  ezVec4 waterfalls[ezRiverWaterfallComponent::MaxPerRiver * 2] = {};
  ezMemoryUtils::Copy(waterfalls, m_Waterfalls.GetData(), m_Waterfalls.GetCount());
  auto& falls = desc.m_Texture2DBindings.ExpandAndGetRef();
  falls.m_Name.Assign("WaterfallTexture");
  falls.m_Value = CreateDataTexture("ezRiverWaterfalls", waterfalls, true);
  auto& count = desc.m_Parameters.ExpandAndGetRef();
  count.m_Name.Assign("WaterfallCount");
  count.m_Value = static_cast<float>(m_Waterfalls.GetCount() / 2);

  auto& direction = desc.m_Parameters.ExpandAndGetRef();
  direction.m_Name.Assign("FlowDirection");
  direction.m_Value = m_vFlowDirection;

  ezStringBuilder sName;
  sName.SetFormat("ezRiverMaterial{0}", s_iResourceCounter.Increment());
  m_hRuntimeMaterial = ezResourceManager::CreateResource<ezMaterialResource>(sName, std::move(desc), sName);
}

void ezRiverComponent::BuildMesh(const ezRiverData& data)
{
  // pieces along the longer side, so that only those in view are drawn
  const ezVec2 vSize = data.GetMax() - data.GetMin();
  const ezUInt32 uiAxis = vSize.x > vSize.y ? 0 : 1;
  ezHybridArray<ezDynamicArray<ezUInt32>, 32> pieces;
  for (ezUInt32 i = 0; i < data.m_Indices.GetCount(); i += 3)
  {
    const float fAlong = data.m_Vertices[data.m_Indices[i]].m_vPosition.GetData()[uiAxis] - data.GetMin().GetData()[uiAxis];
    const ezUInt32 uiPiece = static_cast<ezUInt32>(fAlong / PieceLength);
    pieces.EnsureCount(uiPiece + 1);
    pieces[uiPiece].PushBackRange(data.m_Indices.GetArrayPtr().GetSubArray(i, 3));
  }

  ezDynamicArray<ezUInt32> vertexOf, vertices;
  for (ezDynamicArray<ezUInt32>& indices : pieces)
  {
    if (indices.IsEmpty())
      continue;
    vertexOf.Clear();
    vertexOf.SetCount(data.m_Vertices.GetCount(), ezInvalidIndex);
    vertices.Clear();
    for (ezUInt32& i : indices)
    {
      if (vertexOf[i] == ezInvalidIndex)
      {
        vertexOf[i] = vertices.GetCount();
        vertices.PushBack(i);
      }
      i = vertexOf[i];
    }

    ezMeshResourceDescriptor desc;
    desc.SetMaterial(0, "{ 1c47ee4c-0379-4280-85f5-b8cda61941d2 }"); // Data/Base/Materials/Common/Pattern.ezMaterialAsset
    auto& buffer = desc.MeshBufferDesc();
    buffer.AddCommonStreams(true);
    buffer.AddStream(ezMeshVertexStreamType::TexCoord1, true);
    buffer.AddStream(ezMeshVertexStreamType::Color0, true); // half floats, not only 0..1
    buffer.AddStream(ezMeshVertexStreamType::Color1, true);
    buffer.AllocateStreams(vertices.GetCount(), ezGALPrimitiveTopology::Triangles, indices.GetCount() / 3);
    for (ezUInt32 i = 0; i < vertices.GetCount(); ++i)
    {
      // RiverWater.ezShader reads them in this order
      const ezRiverVertex& v = data.m_Vertices[vertices[i]];
      buffer.SetPosition(i, v.m_vPosition);
      buffer.SetNormal(i, ezVec3(0, 0, 1));
      buffer.SetTangent(i, ezVec4(1, 0, 0, 1));
      buffer.SetTexCoord0(i, v.m_vDrift);
      buffer.SetTexCoord1(i, ezVec2(v.m_fShear, v.m_fAcceleration));
      buffer.SetColor0(i, ezColor(v.m_vVelocity.x, v.m_vVelocity.y, v.m_fDepth, v.m_fTurbulence));
      buffer.SetColor1(i, ezColor(v.m_fFoam, v.m_fSwell, v.m_fWake, 0.0f));
      m_WorldBounds.ExpandToInclude(v.m_vPosition);
    }
    for (ezUInt32 i = 0; i < indices.GetCount(); i += 3)
      buffer.SetTriangleIndices(i / 3, indices[i], indices[i + 1], indices[i + 2]);
    desc.AddSubMesh(indices.GetCount() / 3, 0, 0);
    desc.ComputeBounds();

    ezStringBuilder sName;
    sName.SetFormat("ezRiverMesh{0}", s_iResourceCounter.Increment());
    m_Meshes.PushBack(ezResourceManager::CreateResource<ezMeshResource>(sName, std::move(desc), sName));
  }
}

void ezRiverComponent::BuildDebug(const ezRiverData& data)
{
  if (!m_bShowFlow)
    return;

  // depth: the triangles, light to dark blue, with their edges
  for (ezUInt32 i = 0; i < data.m_Indices.GetCount(); i += 3)
  {
    ezVec3 p[3];
    float fDepth = 0;
    for (ezUInt32 k = 0; k < 3; ++k)
    {
      const ezRiverVertex& v = data.m_Vertices[data.m_Indices[i + k]];
      p[k] = v.m_vPosition + ezVec3(0, 0, 0.03f);
      fDepth += v.m_fDepth / 3.0f;
    }
    if (fDepth <= 0)
      continue;
    ezDebugRendererTriangle t(p[0], p[1], p[2]);
    t.m_color = ezMath::Lerp(ezColor(0.2f, 0.7f, 0.9f, 0.5f), ezColor(0.0f, 0.02f, 0.25f, 0.5f), ezMath::Saturate(fDepth / 2.0f));
    m_DebugTriangles.PushBack(t);
    for (ezUInt32 k = 0; k < 3; ++k)
      m_DebugLines.PushBack(ezDebugRendererLine(p[k], p[(k + 1) % 3], ezColor(0.1f, 0.3f, 0.4f, 0.6f)));
  }

  // velocity: an arrow every 1.5 m, from white (slow) over yellow to red
  for (float y = data.GetMin().y; y < data.GetMax().y; y += 1.5f)
  {
    for (float x = data.GetMin().x; x < data.GetMax().x; x += 1.5f)
    {
      ezRiverSample water;
      if (!data.Sample(ezVec2(x, y), water))
        continue;
      const float fSpeed = water.m_vVelocity.GetLength();
      if (fSpeed < 0.05f)
        continue;
      const ezColor color = fSpeed < 1.5f ? ezMath::Lerp(ezColor::White, ezColor::Yellow, fSpeed / 1.5f) : ezMath::Lerp(ezColor::Yellow, ezColor::Red, ezMath::Min((fSpeed - 1.5f) / 1.5f, 1.0f));
      const ezVec3 vDir = (water.m_vVelocity / fSpeed).GetAsVec3(0);
      const ezVec3 vSide(-vDir.y, vDir.x, 0);
      const float fLength = ezMath::Clamp(0.5f * fSpeed, 0.25f, 1.4f);
      const ezVec3 vStart = ezVec3(x, y, water.m_fLevel + 0.1f) - vDir * (0.5f * fLength);
      const ezVec3 vEnd = vStart + vDir * fLength;
      m_DebugLines.PushBack(ezDebugRendererLine(vStart, vEnd, color));
      m_DebugLines.PushBack(ezDebugRendererLine(vEnd, vEnd - vDir * 0.25f + vSide * 0.15f, color));
      m_DebugLines.PushBack(ezDebugRendererLine(vEnd, vEnd - vDir * 0.25f - vSide * 0.15f, color));
    }
  }
}

void ezRiverComponent::OnMsgExtractRenderData(ezMsgExtractRenderData& msg) const
{
  if (m_Meshes.IsEmpty())
    return;

  // the meshes are in world coordinates
  auto hInstanceDataBuffer = msg.m_pRenderDataManager->GetOrCreateInstanceDataAndFill(*this, false, ezTransform::MakeIdentity(), m_InstanceDataOffset, GetUniqueIdForRendering());

  for (const ezMeshResourceHandle& hMesh : m_Meshes)
  {
    ezResourceLock<ezMeshResource> pMesh(hMesh, ezResourceAcquireMode::AllowLoadingFallback);
    const ezMaterialResourceHandle hMaterial = m_hRuntimeMaterial.IsValid() ? m_hRuntimeMaterial : pMesh->GetMaterials()[0];

    ezMeshRenderData* pRenderData = msg.m_pRenderDataManager->CreateRenderDataForThisFrame<ezMeshRenderData>(GetOwner());
    pRenderData->SetFallbackGlobalBounds(GetOwner()->GetGlobalBounds());
    pRenderData->Fill(m_InstanceDataOffset, hInstanceDataBuffer, hMaterial, hMesh, 0, 0);
    // the transparent things are drawn back to front: the river first, then the falls (350), then splashes and mist
    pRenderData->m_fSortingDepthOffset = 400.0f;

    bool bDontCacheYet = false;
    const ezRenderData::Category category = ezMaterialResource::GetRenderDataCategory(hMaterial, &bDontCacheYet);
    msg.AddRenderData(pRenderData, category, bDontCacheYet ? ezRenderData::Caching::Never : ezRenderData::Caching::IfStatic);
  }
}

void ezRiverComponent::SetRipples(ezArrayPtr<const ezVec4> ripples)
{
  if (!m_hRippleTexture.IsValid() || !m_hRuntimeMaterial.IsValid())
    return;
  ezResourceLock<ezTexture2DResource> pTexture(m_hRippleTexture, ezResourceAcquireMode::AllowLoadingFallback);
  ezResourceLock<ezMaterialResource> pMaterial(m_hRuntimeMaterial, ezResourceAcquireMode::AllowLoadingFallback);
  if (pTexture.GetAcquireResult() != ezResourceAcquireResult::Final || pMaterial.GetAcquireResult() != ezResourceAcquireResult::Final)
    return;

  if (!ripples.IsEmpty())
  {
    ezGALSystemMemoryDescription content;
    content.m_pData = ripples.ToByteArray();
    content.m_uiRowPitch = ripples.GetCount() * sizeof(ezVec4);
    content.m_uiSlicePitch = content.m_uiRowPitch;
    ezBoundingBoxu32 box;
    box.m_vMin.Set(0, 0, 0);
    box.m_vMax.Set(ripples.GetCount(), 1, 1);
    ezGALDevice::GetDefaultDevice()->UpdateTextureForNextFrame(pTexture->GetGALTexture(), content, ezGALTextureSubresource(), box);
  }
  pMaterial.GetPointerNonConst()->SetParameter("RippleCount", static_cast<float>(ripples.GetCount()));
}

/// The river has water that lies above the position.
static bool IsUnderWater(const ezRiverData& data, const ezVec3& vPosition, ezRiverSample& out_water)
{
  return data.Sample(vPosition.GetAsVec2(), out_water) && out_water.m_fDepth > 0.0f && vPosition.z < out_water.m_fLevel;
}

bool ezRiverComponent::Sweep(const ezWorld& world, const ezVec3& vStart, const ezVec3& vDir, float fLength, ezRiverEntry& out_entry)
{
  constexpr float fStep = 0.5f;
  const auto* pManager = world.GetComponentManager<ezRiverComponentManager>();
  if (pManager == nullptr || fLength <= 0.0f)
    return false;

  bool bFound = false;
  const ezVec3 vEnd = vStart + vDir * fLength;
  for (auto it = pManager->GetComponents(); it.IsValid(); it.Next())
  {
    if (!it->IsActive() || !it->m_hRiver.IsValid() || !it->m_WorldBounds.IsValid())
      continue;

    // only the part inside the bounds
    ezBoundingBox bounds = it->m_WorldBounds;
    bounds.Grow(ezVec3(0.01f, 0.01f, 0.5f));
    float fFrom = 0.0f, fFromEnd = 0.0f;
    if (!bounds.Contains(vStart) && !bounds.GetLineSegmentIntersection(vStart, vEnd, &fFrom))
      continue;
    if (!bounds.Contains(vEnd) && !bounds.GetLineSegmentIntersection(vEnd, vStart, &fFromEnd))
      continue;
    fFrom *= fLength;
    const float fTo = fLength * (1.0f - fFromEnd);

    ezResourceLock<ezRiverResource> pRiver(it->m_hRiver, ezResourceAcquireMode::PointerOnly);
    if (pRiver.GetAcquireResult() == ezResourceAcquireResult::None)
      continue;
    const ezRiverData& data = pRiver->GetData();

    ezRiverSample water;
    if (IsUnderWater(data, vStart + vDir * fFrom, water))
      continue;
    for (float fAbove = fFrom; fAbove < fTo; fAbove += fStep)
    {
      float fBelow = ezMath::Min(fAbove + fStep, fTo);
      if (!IsUnderWater(data, vStart + vDir * fBelow, water))
        continue;

      for (ezUInt32 i = 0; i < 8; ++i)
      {
        const float fMid = 0.5f * (fAbove + fBelow);
        ezRiverSample mid;
        if (IsUnderWater(data, vStart + vDir * fMid, mid))
        {
          fBelow = fMid;
          water = mid;
        }
        else
        {
          fAbove = fMid;
        }
      }
      if (!bFound || fBelow < out_entry.m_fDistance)
        out_entry = {fBelow, water.m_fLevel, water.m_fDepth};
      bFound = true;
      break;
    }
  }
  return bFound;
}

bool ezRiverComponent::GetWater(const ezWorld& world, const ezVec3& vPosition, ezRiverSample& out_water)
{
  const auto* pManager = world.GetComponentManager<ezRiverComponentManager>();
  if (pManager == nullptr)
    return false;
  for (auto it = pManager->GetComponents(); it.IsValid(); it.Next())
  {
    if (!it->IsActive() || !it->m_hRiver.IsValid())
      continue;
    ezResourceLock<ezRiverResource> pRiver(it->m_hRiver, ezResourceAcquireMode::PointerOnly);
    if (pRiver.GetAcquireResult() != ezResourceAcquireResult::None && pRiver->GetData().Sample(vPosition.GetAsVec2(), out_water))
      return true;
  }
  return false;
}
