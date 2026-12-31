#pragma once

#include <Foundation/Types/TagSet.h>
#include <Foundation/Types/Uuid.h>
#include <RendererCore/Components/RenderComponent.h>
#include <RendererCore/Debug/DebugRenderer.h>
#include <RendererCore/Pipeline/RenderData.h>
#include <RiverPlugin/Resources/RiverResource.h>

struct ezMsgExtractRenderData;
class ezAbstractObjectNode;
using ezMaterialResourceHandle = ezTypedResourceHandle<class ezMaterialResource>;
using ezMeshResourceHandle = ezTypedResourceHandle<class ezMeshResource>;
using ezTexture2DResourceHandle = ezTypedResourceHandle<class ezTexture2DResource>;

class ezRiverComponentManager : public ezComponentManager<class ezRiverComponent, ezBlockStorageType::Compact>
{
public:
  ezRiverComponentManager(ezWorld* pWorld);
  virtual void Initialize() override;

private:
  void Update(const ezWorldModule::UpdateContext& context);
};

/// Where a segment enters the water of a river.
struct ezRiverEntry
{
  float m_fDistance = 0.0f; ///< along the segment
  float m_fLevel = 0.0f;    ///< height of the surface there
  float m_fDepth = 0.0f;    ///< of the water there
};

/// A river with a precomputed flow.
///
/// 'Extents' is the simulated area. The box is aligned to the world axes, the rotation of the object is ignored. Child objects
/// with ezRiverInflowComponent and ezRiverOutflowComponent say where water enters and leaves, those with
/// ezRiverWaterfallComponent where falls come down.
///
/// "Bake River" in the editor solves the flow over the static geometry inside the box and writes the water surface, whose
/// vertices hold the flow, to 'Rivers/<guid of the component>.ezRiver' in the project. The component loads this file and draws
/// it with its material, which has to use the shader 'Shaders/River/RiverWater.ezShader'. The bake has to be repeated when the
/// ground, obstacles or markers have changed.
///
/// One component describes one reach without a vertical drop. For a waterfall use a second component that starts at its foot.
class EZ_RIVERPLUGIN_DLL ezRiverComponent : public ezRenderComponent
{
  EZ_DECLARE_COMPONENT_TYPE(ezRiverComponent, ezRenderComponent, ezRiverComponentManager);

public:
  ezRiverComponent();
  ~ezRiverComponent();

  virtual void SerializeComponent(ezWorldWriter& inout_stream) const override;
  virtual void DeserializeComponent(ezWorldReader& inout_stream) override;
  virtual ezResult GetLocalBounds(ezBoundingBoxSphere& out_bounds, bool& out_bAlwaysVisible, ezMsgUpdateLocalBounds& ref_msg) override;

  /// Water at a position of the world, false where there is none. The height of the position is ignored.
  static bool GetWater(const ezWorld& world, const ezVec3& vPosition, ezRiverSample& out_water);

  /// Where a segment enters the water of a river of the world, false if it does not.
  /// A segment that starts under water has no entry. vDir has to be normalized.
  static bool Sweep(const ezWorld& world, const ezVec3& vStart, const ezVec3& vDir, float fLength, ezRiverEntry& out_entry);

  /// Rings on the water for the shader: x, y, age, strength of at most ezRiverRipples::ShaderCount sources. ezRiverWorldModule calls this.
  void SetRipples(ezArrayPtr<const ezVec4> ripples);
  /// Path of the result file, relative to the project. The id is that of the component in the editor.
  void GetFlowFile(ezStringBuilder& out_sFile) const;
  void SetBakeId(const ezUuid& id);

  ezVec3 m_vExtents = ezVec3(40, 80, 20);
  float m_fCellSize = 0.125f;
  float m_fDischarge = 6.0f;
  float m_fRoughness = 0.035f;
  float m_fSettleTime = 1800.0f;
  float m_fAverageTime = 60.0f;
  float m_fMeshError = 0.03f; ///< see ezRiverBaking::BuildMesh()
  ezTagSet m_GroundTags;      ///< these objects and their children are the ground, taken as they are drawn
  ezTagSet m_IncludeTags;     ///< render meshes of these objects count as solid too
  ezTagSet m_ExcludeTags;     ///< these objects and their children do not count
  ezString m_sResultInfo;

  void SetMaterialFile(ezStringView sFile);
  ezStringView GetMaterialFile() const;
  void SetShowFlow(bool bShow);
  bool GetShowFlow() const { return m_bShowFlow; }

protected:
  virtual void OnDeactivated() override;
  virtual void OnSimulationStarted() override;

private:
  friend class ezRiverComponentManager;

  void OnObjectCreated(const ezAbstractObjectNode& node);
  void OnMsgExtractRenderData(ezMsgExtractRenderData& msg) const;
  void Update();
  void Clear();
  void Build(const ezRiverData& data);
  void BuildMesh(const ezRiverData& data);
  void BuildMaterial();
  /// The waterfalls among the children, true if they changed.
  bool FindWaterfalls();
  void BuildDebug(const ezRiverData& data);

  ezUuid m_BakeId;
  ezMaterialResourceHandle m_hMaterial;
  bool m_bShowFlow = false;

  ezRiverResourceHandle m_hRiver;
  ezUInt32 m_uiRiverVersion = 0;
  ezUInt32 m_uiMaterialVersion = 0;
  ezTime m_NextLookup;
  bool m_bReportedMissing = false;

  ezMaterialResourceHandle m_hRuntimeMaterial;
  ezDynamicArray<ezMeshResourceHandle> m_Meshes;
  ezVec2 m_vFlowDirection = ezVec2(0, 1); ///< mean direction of the current
  ezBoundingBox m_WorldBounds = ezBoundingBox::MakeInvalid();
  mutable ezInstanceDataOffset m_InstanceDataOffset;

  ezDynamicArray<ezDebugRendererLine> m_DebugLines;
  ezDynamicArray<ezDebugRendererTriangle> m_DebugTriangles;

  ezTexture2DResourceHandle m_hRippleTexture;
  ezHybridArray<ezVec4, 16> m_Waterfalls; ///< as in WaterfallTexture of the shader: two for each
};
