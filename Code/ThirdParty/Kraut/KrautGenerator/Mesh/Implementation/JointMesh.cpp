#include <KrautGenerator/PCH.h>

#include <KrautGenerator/Description/LodDesc.h>
#include <KrautGenerator/Description/TreeStructureDesc.h>
#include <KrautGenerator/Lod/BranchStructureLod.h>
#include <KrautGenerator/Mesh/BranchMesh.h>
#include <KrautGenerator/Mesh/TreeMesh.h>
#include <KrautGenerator/Mesh/TreeMeshGenerator.h>
#include <KrautGenerator/TreeStructure/TreeStructure.h>

namespace Kraut
{
  namespace
  {
    struct SurfacePoint
    {
      aeVec3 m_vPosition;
      aeVec3 m_vNormal;
    };

    /// The part of a parent branch's mesh that lies around a joint.
    struct ParentSurface
    {
      struct Tri
      {
        aeVec3 m_vPos[3];
        aeVec3 m_vNormal[3];
      };

      aeDeque<Tri> m_Triangles;

      void Collect(const Kraut::Mesh& mesh, const aeVec3& vCenter, float fRadius)
      {
        const aeVec3 vMin = vCenter - aeVec3(fRadius);
        const aeVec3 vMax = vCenter + aeVec3(fRadius);

        for (aeUInt32 t = 0; t < mesh.m_Triangles.size(); ++t)
        {
          Tri tri;
          for (aeUInt32 v = 0; v < 3; ++v)
          {
            const Kraut::Vertex& vtx = mesh.m_Vertices[mesh.m_Triangles[t].m_uiVertexIDs[v]];
            tri.m_vPos[v] = vtx.m_vPosition;
            tri.m_vNormal[v] = vtx.m_vNormal;
          }

          const aeVec3 vTriMin = tri.m_vPos[0].CompMin(tri.m_vPos[1]).CompMin(tri.m_vPos[2]);
          const aeVec3 vTriMax = tri.m_vPos[0].CompMax(tri.m_vPos[1]).CompMax(tri.m_vPos[2]);

          if (vTriMin.x <= vMax.x && vTriMin.y <= vMax.y && vTriMin.z <= vMax.z && vTriMax.x >= vMin.x && vTriMax.y >= vMin.y && vTriMax.z >= vMin.z)
            m_Triangles.push_back(tri);
        }
      }

      static SurfacePoint Interpolate(const Tri& tri, float u, float v)
      {
        const float w = 1.0f - u - v;

        SurfacePoint p;
        p.m_vPosition = tri.m_vPos[0] * w + tri.m_vPos[1] * u + tri.m_vPos[2] * v;
        p.m_vNormal = (tri.m_vNormal[0] * w + tri.m_vNormal[1] * u + tri.m_vNormal[2] * v).GetNormalizedSafe();
        return p;
      }

      /// Finds the first hit within fMaxDistance. With bLeaving only surfaces count that the ray passes from the inside, otherwise only those that it enters.
      bool CastRay(const aeVec3& vStart, const aeVec3& vDir, float fMaxDistance, bool bLeaving, float& out_fDistance, SurfacePoint& out_point) const
      {
        bool bHit = false;

        for (aeUInt32 t = 0; t < m_Triangles.size(); ++t)
        {
          const Tri& tri = m_Triangles[t];
          const aeVec3 vEdge1 = tri.m_vPos[1] - tri.m_vPos[0];
          const aeVec3 vEdge2 = tri.m_vPos[2] - tri.m_vPos[0];
          const aeVec3 vP = vDir.Cross(vEdge2);
          const float fDet = vEdge1.Dot(vP);

          if (aeMath::Abs(fDet) < 1e-12f)
            continue;

          const aeVec3 vToStart = vStart - tri.m_vPos[0];
          const float u = vToStart.Dot(vP) / fDet;
          if (u < 0.0f || u > 1.0f)
            continue;

          const aeVec3 vQ = vToStart.Cross(vEdge1);
          const float v = vDir.Dot(vQ) / fDet;
          if (v < 0.0f || u + v > 1.0f)
            continue;

          const float fDistance = vEdge2.Dot(vQ) / fDet;
          if (fDistance < 0.0f || fDistance > fMaxDistance)
            continue;

          const SurfacePoint p = Interpolate(tri, u, v);
          if ((p.m_vNormal.Dot(vDir) > 0.0f) != bLeaving)
            continue;

          bHit = true;
          fMaxDistance = fDistance;
          out_fDistance = fDistance;
          out_point = p;
        }

        return bHit;
      }

      /// Finds the point of the surface that is closest to vPos.
      SurfacePoint GetClosestPoint(const aeVec3& vPos) const
      {
        SurfacePoint best;
        float fBestDistance = 1e20f;

        for (aeUInt32 t = 0; t < m_Triangles.size(); ++t)
        {
          float u, v;
          GetClosestBarycentric(m_Triangles[t], vPos, u, v);

          const SurfacePoint p = Interpolate(m_Triangles[t], u, v);
          const float fDistance = (p.m_vPosition - vPos).GetLengthSquared();

          if (fDistance < fBestDistance)
          {
            fBestDistance = fDistance;
            best = p;
          }
        }

        return best;
      }

    private:
      static float Ratio(float a, float b) { return b > 1e-12f ? aeMath::Clamp(a / b, 0.0f, 1.0f) : 0.0f; }

      /// Weights of the second and third corner for the point of the triangle that is closest to vPos.
      static void GetClosestBarycentric(const Tri& tri, const aeVec3& vPos, float& out_u, float& out_v)
      {
        const aeVec3 ab = tri.m_vPos[1] - tri.m_vPos[0];
        const aeVec3 ac = tri.m_vPos[2] - tri.m_vPos[0];
        const aeVec3 ap = vPos - tri.m_vPos[0];

        const float d00 = ab.Dot(ab), d01 = ab.Dot(ac), d11 = ac.Dot(ac), d20 = ap.Dot(ab), d21 = ap.Dot(ac);
        const float fDenom = d00 * d11 - d01 * d01;

        if (fDenom > 1e-14f)
        {
          out_u = (d11 * d20 - d01 * d21) / fDenom;
          out_v = (d00 * d21 - d01 * d20) / fDenom;

          if (out_u >= 0.0f && out_v >= 0.0f && out_u + out_v <= 1.0f)
            return;
        }

        // outside, thus the closest point lies on one of the three edges
        const float fAB = Ratio(d20, d00);
        const float fAC = Ratio(d21, d11);
        const aeVec3 bc = ac - ab;
        const float fBC = Ratio((ap - ab).Dot(bc), bc.Dot(bc));

        const float fDistAB = (ap - ab * fAB).GetLengthSquared();
        const float fDistAC = (ap - ac * fAC).GetLengthSquared();
        const float fDistBC = (ap - ab - bc * fBC).GetLengthSquared();

        if (fDistAB <= fDistAC && fDistAB <= fDistBC)
        {
          out_u = fAB;
          out_v = 0.0f;
        }
        else if (fDistAC <= fDistBC)
        {
          out_u = 0.0f;
          out_v = fAC;
        }
        else
        {
          out_u = 1.0f - fBC;
          out_v = fBC;
        }
      }
    };

    /// The center line of a branch at the detail of one LOD.
    struct BranchAxis
    {
      const Kraut::BranchStructure& m_Structure;
      const Kraut::BranchStructureLod& m_Lod;

      const Kraut::BranchNode& GetNode(aeUInt32 uiIndex) const { return m_Structure.m_Nodes[m_Lod.m_NodeIDs[uiIndex]]; }

      struct Sample
      {
        aeVec3 m_vPosition;
        aeVec3 m_vDirection;
        float m_fRadius;
        float m_fTexCoordV;
        aeUInt32 m_uiNodeID;
      };

      Sample GetSample(float fDistance) const
      {
        aeUInt32 n = 0;
        float fLength = 0.0f;

        for (;; ++n)
        {
          fLength = (GetNode(n + 1).m_vPosition - GetNode(n).m_vPosition).GetLength();

          if (fDistance <= fLength || n + 2 >= m_Lod.m_NodeIDs.size())
            break;

          fDistance -= fLength;
        }

        const Kraut::BranchNode& node0 = GetNode(n);
        const Kraut::BranchNode& node1 = GetNode(n + 1);
        const float f = aeMath::Clamp(fDistance / aeMath::Max(fLength, 0.0001f), 0.0f, 1.0f);

        Sample s;
        s.m_vPosition = aeMath::Lerp(node0.m_vPosition, node1.m_vPosition, f);
        s.m_vDirection = (node1.m_vPosition - node0.m_vPosition).GetNormalized();
        s.m_fRadius = aeMath::Lerp(node0.m_fThickness, node1.m_fThickness, f) * 0.5f;
        s.m_fTexCoordV = aeMath::Lerp(node0.m_fTexCoordV, node1.m_fTexCoordV, f);
        s.m_uiNodeID = m_Lod.m_NodeIDs[n];
        return s;
      }
    };

    /// A branch starts at the center of its parent, this finds the distance at which it comes out.
    bool FindExit(const Kraut::Mesh& parent, const BranchAxis& axis, float& out_fExit)
    {
      out_fExit = 0.0f;

      for (aeUInt32 n = 0; n + 1 < axis.m_Lod.m_NodeIDs.size(); ++n)
      {
        const aeVec3 vStart = axis.GetNode(n).m_vPosition;
        const aeVec3 vSegment = axis.GetNode(n + 1).m_vPosition - vStart;
        const float fLength = vSegment.GetLength();

        ParentSurface around;
        around.Collect(parent, vStart + vSegment * 0.5f, fLength * 0.5f + 0.01f);

        SurfacePoint p;
        float fDistance = 0.0f;
        if (around.CastRay(vStart, vSegment.GetNormalized(), fLength, true, fDistance, p))
        {
          out_fExit += fDistance;
          return true;
        }

        out_fExit += fLength;
      }

      return false;
    }

    /// Computes smooth normals for the rows in between the first and the last one, and tangents for all of them.
    void FinishGrid(aeArray<Kraut::Vertex>& grid, aeUInt32 uiRows, aeUInt32 uiSides)
    {
      for (aeUInt32 row = 0; row < uiRows; ++row)
      {
        for (aeUInt32 side = 0; side < uiSides; ++side)
        {
          Kraut::Vertex& vtx = grid[row * uiSides + side];
          const aeUInt32 uiNext = (side + 1) % uiSides;
          const aeUInt32 uiPrev = (side + uiSides - 1) % uiSides;

          // the last row can be a single point
          const aeUInt32 uiTangentRow = row + 1 < uiRows ? row : row - 1;
          const aeVec3 vTangent = grid[uiTangentRow * uiSides + uiNext].m_vPosition - grid[uiTangentRow * uiSides + uiPrev].m_vPosition;

          if (row > 0 && row + 1 < uiRows)
          {
            const aeVec3 vAlong = grid[(row + 1) * uiSides + side].m_vPosition - grid[(row - 1) * uiSides + side].m_vPosition;
            const aeVec3 vNormal = vAlong.Cross(vTangent).GetNormalizedSafe();

            if (!vNormal.IsZeroVector())
              vtx.m_vNormal = vNormal;
          }

          vtx.m_vBiTangent = vtx.m_vNormal.Cross(vTangent).GetNormalizedSafe();
          vtx.m_vTangent = vtx.m_vBiTangent.Cross(vtx.m_vNormal).GetNormalizedSafe();
        }
      }
    }

    void AddGrid(Kraut::Mesh& target, const aeArray<Kraut::Vertex>& grid, aeUInt32 uiRows, aeUInt32 uiSides)
    {
      const aeUInt32 uiFirstVertex = target.m_Vertices.size();

      // the first column is needed twice, because the texture coordinates end there
      for (aeUInt32 row = 0; row < uiRows; ++row)
      {
        for (aeUInt32 side = 0; side <= uiSides; ++side)
        {
          Kraut::Vertex vtx = grid[row * uiSides + side % uiSides];

          if (side == uiSides)
            vtx.m_vTexCoord.x = 1.0f;

          target.AddVertex(vtx);
        }
      }

      for (aeUInt32 row = 0; row + 1 < uiRows; ++row)
      {
        for (aeUInt32 side = 0; side < uiSides; ++side)
        {
          const aeUInt32 ui0 = uiFirstVertex + row * (uiSides + 1) + side;
          const aeUInt32 ui1 = ui0 + uiSides + 1;

          Kraut::Triangle t;
          t.m_uiVertexIDs[0] = ui0;
          t.m_uiVertexIDs[1] = ui1;
          t.m_uiVertexIDs[2] = ui0 + 1;
          target.m_Triangles.push_back(t);

          t.m_uiVertexIDs[0] = ui0 + 1;
          t.m_uiVertexIDs[1] = ui1;
          t.m_uiVertexIDs[2] = ui1 + 1;
          target.m_Triangles.push_back(t);
        }
      }
    }
  } // namespace

  void TreeMeshGenerator::GenerateJointTriangles(Kraut::BranchMesh& mesh, const Kraut::BranchMesh& parentMesh, const Kraut::SpawnNodeDesc& spawnDesc, const Kraut::BranchStructure& branchStructure, const Kraut::BranchStructureLod& branchStructureLod, const Kraut::LodDesc& lodDesc)
  {
    if (spawnDesc.m_fJointSize <= 0.0f || (lodDesc.m_AllowJoints & (1 << branchStructure.m_Type)) == 0)
      return;

    Kraut::Mesh& target = mesh.m_Mesh[Kraut::BranchGeometryType::Branch];
    const Kraut::Mesh& parent = parentMesh.m_Mesh[Kraut::BranchGeometryType::Branch];

    if (target.m_Triangles.empty() || parent.m_Triangles.empty())
      return;

    const BranchAxis axis = {branchStructure, branchStructureLod};

    float fExit = 0.0f;
    if (!FindExit(parent, axis, fExit))
      return;

    const BranchAxis::Sample exit = axis.GetSample(fExit);
    const float fRadius = exit.m_fRadius;
    const float fSize = spawnDesc.m_fJointSize * fRadius;
    const float fRayLength = 6.0f * fRadius + fSize;

    ParentSurface surface;
    surface.Collect(parent, exit.m_vPosition, fRayLength + fSize);

    if (surface.m_Triangles.empty())
      return;

    const float fCircumference = fRadius * aeMath::PI() * 2.0f;
    const aeUInt32 uiSides = aeMath::Clamp((int)(fCircumference * 2.0f / lodDesc.m_fVertexRingDetail), 6, 24);
    const aeUInt32 uiRows = uiSides > 8 ? 5 : 4;

    aeArray<Kraut::Vertex> grid;
    grid.resize(uiRows * uiSides);

    aeQuaternion qExit;
    qExit.CreateQuaternion(aeVec3(0, 1, 0), exit.m_vDirection);

    // every column of the grid is a curve that starts tangentially to the parent and ends on the side of the branch
    for (aeUInt32 side = 0; side < uiSides; ++side)
    {
      const float fAngle = side * 360.0f / uiSides;
      const aeVec3 vAround(aeMath::CosDeg(fAngle), 0, aeMath::SinDeg(fAngle));
      const aeVec3 vOutwards = qExit * vAround;

      const aeVec3 vEdge = exit.m_vPosition + vOutwards * fRadius;

      // where this side of the branch meets the parent
      SurfacePoint corner;
      float fRayHit = 0.0f;
      if (!surface.CastRay(vEdge + exit.m_vDirection * fRayLength, -exit.m_vDirection, 2.0f * fRayLength, false, fRayHit, corner))
        corner = surface.GetClosestPoint(vEdge);

      aeVec3 vAlongParent = vOutwards - corner.m_vNormal * corner.m_vNormal.Dot(vOutwards);
      vAlongParent.NormalizeSafe();

      const float fUneven = 1.0f + 0.12f * aeMath::SinDeg(fAngle * 3.0f + branchStructure.m_fFrondColorVariation * 360.0f);
      const SurfacePoint start = surface.GetClosestPoint(corner.m_vPosition + vAlongParent * (fSize * fUneven));

      const float fCornerDistance = fExit + (corner.m_vPosition - exit.m_vPosition).Dot(exit.m_vDirection);
      const BranchAxis::Sample end = axis.GetSample(aeMath::Max(fCornerDistance, 0.0f) + fSize);

      aeQuaternion qEnd;
      qEnd.CreateQuaternion(aeVec3(0, 1, 0), end.m_vDirection);
      const aeVec3 vEndNormal = qEnd * vAround;
      const aeVec3 vEnd = end.m_vPosition + vEndNormal * (end.m_fRadius * 1.01f);

      float fTexCoordV = end.m_fTexCoordV;

      for (aeUInt32 row = uiRows; row-- > 0;)
      {
        const float f = row / (float)(uiRows - 1);
        const float g = 1.0f - f;

        Kraut::Vertex& vtx = grid[row * uiSides + side];
        vtx.m_vPosition = start.m_vPosition * (g * g) + corner.m_vPosition * (2.0f * f * g) + vEnd * (f * f);
        vtx.m_vNormal = (start.m_vNormal * g + vEndNormal * f).GetNormalizedSafe();

        // both surfaces are made of flat pieces, stay above them
        vtx.m_vPosition += vtx.m_vNormal * (0.12f * fRadius * f * g);

        if (row + 1 < uiRows)
          fTexCoordV -= (vtx.m_vPosition - grid[(row + 1) * uiSides + side].m_vPosition).GetLength() / fCircumference;

        vtx.m_vTexCoord.SetVector(side / (float)uiSides, fTexCoordV, 1.0f);
        vtx.m_uiColorVariation = (aeUInt8)(255.0f * g);
        vtx.m_uiBranchNodeIdx = row == 0 ? 0 : exit.m_uiNodeID;
      }
    }

    FinishGrid(grid, uiRows, uiSides);
    AddGrid(target, grid, uiRows, uiSides);
  }

  void TreeMeshGenerator::GenerateKnotTriangles(Kraut::BranchMesh& mesh, const Kraut::BranchMesh& parentMesh, const Kraut::BranchStructure& parentStructure, const Kraut::SpawnNodeDesc& spawnDesc, const Kraut::BranchStructure& branchStructure, const Kraut::BranchStructureLod& branchStructureLod, const Kraut::LodDesc& lodDesc)
  {
    if ((lodDesc.m_AllowTypes[Kraut::BranchGeometryType::Branch] & (1 << branchStructure.m_Type)) == 0)
      return;

    const Kraut::Mesh& parent = parentMesh.m_Mesh[Kraut::BranchGeometryType::Branch];

    if (parent.m_Triangles.empty() || branchStructureLod.m_NodeIDs.size() < 2)
      return;

    const BranchAxis axis = {branchStructure, branchStructureLod};

    float fExit = 0.0f;
    if (!FindExit(parent, axis, fExit))
      return;

    const BranchAxis::Sample exit = axis.GetSample(fExit);

    // the shape from the outer edge over the swollen parent and the callus into the hole: distance from the center and height, in multiples of the radius
    struct Profile
    {
      float m_fDistance;
      float m_fHeight;
    };

    const float fOuter = 1.5f + spawnDesc.m_fJointSize;
    const Profile profile[] = {
      {fOuter, 0.0f},
      {1.5f + spawnDesc.m_fJointSize * 0.45f, 0.10f},
      {1.36f, 0.24f},
      {1.22f, 0.46f},
      {1.02f, 0.60f},
      {0.82f, 0.54f},
      {0.70f, 0.32f},
      {0.60f, 0.10f},
      {0.0f, 0.05f},
    };
    const aeUInt32 uiRows = sizeof(profile) / sizeof(profile[0]);

    const float fRadius = exit.m_fRadius;
    const float fRandom = branchStructure.m_fFrondColorVariation;
    const float fStretch = 1.15f + 0.45f * fRandom; // along the parent
    const float fHeight = 0.7f + 0.6f * aeMath::Mod(fRandom * 7.31f, 1.0f);

    ParentSurface surface;
    surface.Collect(parent, exit.m_vPosition, fRadius * (fOuter * fStretch + 0.5f));

    if (surface.m_Triangles.empty())
      return;

    const SurfacePoint center = surface.GetClosestPoint(exit.m_vPosition);

    aeVec3 vUp = parentStructure.GetDirectionAtNode(branchStructure.m_uiParentBranchNodeID);
    vUp = (vUp - center.m_vNormal * center.m_vNormal.Dot(vUp)).GetNormalizedSafe();
    if (vUp.IsZeroVector())
      return;

    const aeVec3 vRight = center.m_vNormal.Cross(vUp).GetNormalized();

    const float fCircumference = fRadius * aeMath::PI() * 2.0f;
    const aeUInt32 uiSides = aeMath::Clamp((int)(fCircumference * 3.0f / lodDesc.m_fVertexRingDetail), 8, 28);

    aeArray<Kraut::Vertex> grid;
    grid.resize(uiRows * uiSides);

    for (aeUInt32 side = 0; side < uiSides; ++side)
    {
      // starts below the hole
      const float fAngle = side * 360.0f / uiSides;
      const float fUneven = 1.0f + 0.07f * aeMath::SinDeg(fAngle * 2.0f + fRandom * 360.0f) + 0.05f * aeMath::SinDeg(fAngle * 5.0f + fRandom * 2000.0f);
      const aeVec3 vOutwards = (vRight * aeMath::SinDeg(fAngle) - vUp * (aeMath::CosDeg(fAngle) * fStretch)) * (fRadius * fUneven);

      for (aeUInt32 row = 0; row < uiRows; ++row)
      {
        const SurfacePoint p = surface.GetClosestPoint(center.m_vPosition + vOutwards * profile[row].m_fDistance);

        Kraut::Vertex& vtx = grid[row * uiSides + side];
        vtx.m_vNormal = p.m_vNormal;
        vtx.m_vPosition = p.m_vPosition + (p.m_vNormal + center.m_vNormal).GetNormalizedSafe() * (profile[row].m_fHeight * fHeight * fUneven * fRadius);
        vtx.m_vTexCoord.SetVector(side / (float)uiSides, 1.0f - profile[row].m_fDistance / fOuter, 1.0f);
        vtx.m_uiColorVariation = (aeUInt8)(255.0f * fRandom);
        vtx.m_uiBranchNodeIdx = 0;
      }
    }

    // all sides meet in the center
    for (aeUInt32 side = 1; side < uiSides; ++side)
      grid[(uiRows - 1) * uiSides + side].m_vPosition = grid[(uiRows - 1) * uiSides].m_vPosition;

    FinishGrid(grid, uiRows, uiSides);
    AddGrid(mesh.m_Mesh[Kraut::BranchGeometryType::Branch], grid, uiRows, uiSides);
  }

} // namespace Kraut
