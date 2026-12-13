#include <RendererCore/RendererCorePCH.h>

#include <Core/Graphics/Geometry.h>
#include <RendererCore/Rasterizer/RasterizerObject.h>

ezMutex ezRasterizerObject::s_Mutex;
ezMap<ezString, ezSharedPtr<ezRasterizerObject>> ezRasterizerObject::s_Objects;

ezRasterizerObject::ezRasterizerObject() = default;
ezRasterizerObject::~ezRasterizerObject() = default;

void ezRasterizerObject::CreateMesh(const ezGeometry& geo)
{
  const auto& vertices = geo.GetVertices();

  m_Vertices.SetCountUninitialized(vertices.GetCount());
  m_LocalBounds = ezBoundingBox::MakeInvalid();

  for (ezUInt32 i = 0; i < vertices.GetCount(); ++i)
  {
    const ezVec3& vPos = vertices[i].m_vPosition;
    // z goes into the fourth component: with the vertex layout (stride 16, y at 4, z at 12) MOC loads each vertex
    // as one 16 byte vector and uses its fast gather path. It ignores the third component.
    m_Vertices[i].Set(vPos.x, vPos.y, 0.0f, vPos.z);
    m_LocalBounds.ExpandToInclude(vPos);
  }

  m_Indices.Clear();

  // Triangle fan, polygons are expected to be convex.
  for (const auto& poly : geo.GetPolygons())
  {
    for (ezUInt32 i = 2; i < poly.m_Vertices.GetCount(); ++i)
    {
      m_Indices.PushBack(poly.m_Vertices[0]);
      m_Indices.PushBack(poly.m_Vertices[i - 1]);
      m_Indices.PushBack(poly.m_Vertices[i]);
    }
  }
}

ezSharedPtr<const ezRasterizerObject> ezRasterizerObject::GetObject(ezStringView sUniqueName)
{
  EZ_LOCK(s_Mutex);

  auto it = s_Objects.Find(sUniqueName);

  if (it.IsValid())
    return it.Value();

  return nullptr;
}

ezSharedPtr<const ezRasterizerObject> ezRasterizerObject::GetOrCreate(ezStringView sUniqueName, ezDelegate<void(ezRasterizerObject&)> init)
{
  EZ_LOCK(s_Mutex);

  ezSharedPtr<ezRasterizerObject>& pObj = s_Objects[sUniqueName];

  if (pObj == nullptr)
  {
    pObj = EZ_NEW(ezFoundation::GetAlignedAllocator(), ezRasterizerObject);

    init(*pObj);
  }

  return pObj;
}

ezSharedPtr<const ezRasterizerObject> ezRasterizerObject::CreateBox(const ezVec3& vFullExtents)
{
  ezStringBuilder sName;
  sName.SetFormat("Box-{}-{}-{}", vFullExtents.x, vFullExtents.y, vFullExtents.z);

  return GetOrCreate(sName, [&](ezRasterizerObject& ref_obj)
    {
      ezGeometry geometry;
      geometry.AddBox(vFullExtents, false, {});
      ref_obj.CreateMesh(geometry); });
}

ezSharedPtr<const ezRasterizerObject> ezRasterizerObject::CreateQuadX(const ezVec2& vYZExtents)
{
  ezStringBuilder sName;
  sName.SetFormat("Quad-{}-{}", vYZExtents.x, vYZExtents.y);

  return GetOrCreate(sName, [&](ezRasterizerObject& ref_obj)
    {
      ezGeometry::GeoOptions opt;
      opt.m_MainAxis = ezBasisAxis::PositiveX;

      ezGeometry geometry;
      geometry.AddRect(vYZExtents, 1, 1, opt);
      ref_obj.CreateMesh(geometry); });
}

ezSharedPtr<const ezRasterizerObject> ezRasterizerObject::CreateMesh(ezStringView sUniqueName, const ezGeometry& geometry)
{
  return GetOrCreate(sUniqueName, [&](ezRasterizerObject& ref_obj)
    { ref_obj.CreateMesh(geometry); });
}
