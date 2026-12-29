#pragma once

#include <KrautGenerator/KrautGeneratorDLL.h>

#include <KrautFoundation/Math/Vec3.h>

namespace Kraut
{
  using namespace AE_NS_FOUNDATION;

  struct TreeStructureDesc;
  struct TreeStructureLod;
  struct TreeStructure;
  struct LodDesc;
  struct BranchStructure;
  struct TreeMesh;
  struct SpawnNodeDesc;
  struct BranchStructureLod;

  class KRAUT_DLL TreeMeshGenerator
  {
  public:
    const Kraut::TreeStructureDesc* m_pTreeStructureDesc = nullptr;
    const Kraut::TreeStructureLod* m_pTreeStructureLod = nullptr;
    const Kraut::TreeStructure* m_pTreeStructure = nullptr;
    const Kraut::LodDesc* m_pLodDesc = nullptr;

    TreeMesh* m_pTreeMesh = nullptr;

    void GenerateTreeMesh();

  private:
    void GenerateCapTriangles(Kraut::BranchMesh& mesh, const Kraut::VertexRing& vertexRing);

    /// \brief Adds triangles to connect vertexRing0 and vertexRing1.
    ///
    /// Modifies vertexRing0 and vertexRing1 to write back the shared vertex index.
    void GenerateSegmentTriangles(Kraut::BranchMesh& mesh, const Kraut::BranchStructure& branchStructure, Kraut::VertexRing& vertexRing0, Kraut::VertexRing& vertexRing1, float fTexCoordV0, float fTexCoordV1, float fTexCoordUOffset1, float fTexCoordUOffset2, bool bIsLastSegment, aeUInt32 uiBranchNodeID0, aeUInt32 uiBranchNodeID1);

    /// \brief Adds a smooth transition from the surface of the parent branch to the branch.
    ///
    /// Its vertices store in m_uiColorVariation how close they are to the parent (255: on its surface, 0: on the branch), so that a material can give the joint its own look.
    void GenerateJointTriangles(Kraut::BranchMesh& mesh, const Kraut::BranchMesh& parentMesh, const Kraut::SpawnNodeDesc& spawnDesc, const Kraut::BranchStructure& branchStructure, const Kraut::BranchStructureLod& branchStructureLod, const Kraut::LodDesc& lodDesc);

    /// \brief Adds a healed knot to the surface of the parent branch, where the branch would come out of it.
    ///
    /// The texture wraps once around it, U starts below the hole. V goes from the outer edge (0) to the center of the hole (1).
    void GenerateKnotTriangles(Kraut::BranchMesh& mesh, const Kraut::BranchMesh& parentMesh, const Kraut::BranchStructure& parentStructure, const Kraut::SpawnNodeDesc& spawnDesc, const Kraut::BranchStructure& branchStructure, const Kraut::BranchStructureLod& branchStructureLod, const Kraut::LodDesc& lodDesc);

    /// \brief Adds leaves that grow from the sides of the branch.
    ///
    /// Each one is a kite that is folded along its middle, it fills the texture from the stalk at the bottom to the tip at the top.
    void AddAttachedLeafTriangles(Kraut::BranchMesh& mesh, const Kraut::SpawnNodeDesc& spawnDesc, const Kraut::BranchStructure& branchStructure);

    void AddStaticLeafTriangles(Kraut::BranchMesh& mesh, const Kraut::BranchStructure& branchStructure, aeUInt32 uiNodeID, float fSize, aeUInt8 uiTilingX, aeUInt8 uiTilingY);

    void AddBillboardLeafTriangles(Kraut::BranchMesh& mesh, const Kraut::BranchStructure& branchStructure, aeUInt32 uiNodeID, float fSize, aeUInt8 uiTilingX, aeUInt8 uiTilingY);

    void AddUmbrellaTriangles(Kraut::BranchMesh& mesh, const Kraut::TreeStructureDesc& treeStructureDesc, const Kraut::BranchStructure& branchStructure, const aeArray<aeVec3>& Positions1, const aeArray<aeVec3>& Positions2, const aeArray<aeVec3>& Normals1, const aeArray<aeVec3>& Normals2, aeUInt32 uiFirstVertex, aeUInt32 uiSlice, aeUInt32 uiMaxSlices, float fTexCoordBase, float fTexCoordFraction, const aeVec3& vTexCoordDir0, const aeVec3& vTexCoordDir1, const aeArray<aeUInt32>& nodeIDs);

    void GenerateUmbrellaTriangles(Kraut::BranchMesh& mesh, const Kraut::TreeStructureDesc& treeStructureDesc, const Kraut::TreeStructure& treeStructure, const Kraut::TreeStructureLod& treeStructureLod, aeUInt32 uiBranch);

    void GenerateLeafTriangles(Kraut::BranchMesh& mesh, const Kraut::TreeStructureDesc& treeStructureDesc, const Kraut::BranchStructure& branchStructure, const Kraut::BranchStructureLod& branchStructureLod, const Kraut::LodDesc& lodDesc);

    void GenerateSingleFrondTriangles(Kraut::BranchMesh& mesh, const Kraut::TreeStructureDesc& treeStructureDesc, const Kraut::BranchStructure& branchStructure, const Kraut::BranchStructureLod& branchStructureLod, const Kraut::LodDesc& lodDesc, const aeVec3& vStartUpDirection, aeInt32 iCurFrondIndex);

    void GenerateAllFrondTriangles(Kraut::BranchMesh& mesh, const Kraut::TreeStructureDesc& treeStructureDesc, const Kraut::BranchStructure& branchStructure, const Kraut::BranchStructureLod& branchStructureLod, const Kraut::LodDesc& lodDesc);

    void GenerateBranchTriangles(Kraut::BranchMesh& mesh, const Kraut::TreeStructureDesc& treeStructureDesc, const Kraut::BranchStructure& branchStructure, const Kraut::BranchStructureLod& branchStructureLod, const Kraut::LodDesc& lodDesc);

    Kraut::RandomNumberGenerator m_RNG;
  };

} // namespace Kraut
