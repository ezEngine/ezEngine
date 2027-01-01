#include <ModelImporter2/ModelImporterPCH.h>

#include <Foundation/Logging/Log.h>
#include <ModelImporter2/ImporterAssimp/ImporterAssimp.h>

#include <RendererCore/AnimationSystem/EditableSkeleton.h>
#include <RendererCore/Meshes/MeshBufferResource.h>
#include <RendererCore/Meshes/MeshResourceDescriptor.h>
#include <assimp/DefaultLogger.hpp>
#include <assimp/LogStream.hpp>
#include <assimp/postprocess.h>
#include <assimp/scene.h>

namespace ezModelImporter2
{
  ImporterAssimp::ImporterAssimp() = default;
  ImporterAssimp::~ImporterAssimp() = default;

  class aiLogStreamError : public Assimp::LogStream
  {
  public:
    void write(const char* szMessage)
    {
      if (ezStringUtils::FindSubString(szMessage, "unexpected illumination model") != nullptr)
        return;
      if (ezStringUtils::FindSubString(szMessage, "This algorithm works on triangle meshes only") != nullptr)
        return;

      ezLog::Warning("AssImp: {0}", szMessage);
    }
  };

  class aiLogStreamWarning : public Assimp::LogStream
  {
  public:
    void write(const char* szMessage)
    {
      ezLog::Warning("AssImp: {0}", szMessage);
    }
  };

  class aiLogStreamInfo : public Assimp::LogStream
  {
  public:
    void write(const char* szMessage)
    {
      ezLog::Debug("AssImp: {0}", szMessage);
    }
  };

  ezResult ImporterAssimp::DoImport()
  {
    Assimp::DefaultLogger::create("", Assimp::Logger::NORMAL);

    Assimp::DefaultLogger::get()->attachStream(new aiLogStreamError(), Assimp::Logger::Err);
    Assimp::DefaultLogger::get()->attachStream(new aiLogStreamWarning(), Assimp::Logger::Warn);
    Assimp::DefaultLogger::get()->attachStream(new aiLogStreamInfo(), Assimp::Logger::Info);

    // Note: ReadFileFromMemory is not able to read dependent files even if we use our own Assimp::IOSystem.
    // It is possible to use ReadFile instead but this leads to a lot of code...
    // Triangulate:           Our mesh format cannot handle anything else.
    // JoinIdenticalVertices: Assimp doesn't use index buffer at all if this is not specified.
    // TransformUVCoords:     As of now we do not have a concept for uv transforms.
    // Process_FlipUVs:       Assimp assumes OpenGl style UV coordinate system otherwise.
    //
    // Note: aiProcess_ImproveCacheLocality is deliberately not used. It optimizes every mesh in the source file
    // on its own, whereas the importer merges those meshes into a single mesh buffer afterwards. The result is
    // optimized with meshoptimizer once the merged buffer exists, which also produces better results.

    ezUInt32 uiAssimpFlags = 0;
    if (m_Options.m_pMeshOutput != nullptr)
    {
      uiAssimpFlags |= aiProcess_Triangulate | aiProcess_TransformUVCoords | aiProcess_FlipUVs;

      if (!m_Options.m_bImportSkinningData)
      {
        // joining vertices doesn't take into account that two vertices might have different bone assignments
        // so in case of a mesh that is cut into multiple pieces (breakable object),
        // it will re-join vertices that are supposed to stay separate
        // therefore don't do this for skinned meshes
        uiAssimpFlags |= aiProcess_JoinIdenticalVertices;
      }
    }

    if (m_Options.m_pSkeletonOutput != nullptr)
    {
      // meshes without any triangles are skipped, which would ignore bone colliders that only consist of quads
      uiAssimpFlags |= aiProcess_Triangulate;
    }


    m_pScene = m_Importer.ReadFile(m_Options.m_sSourceFile, uiAssimpFlags);
    if (m_pScene == nullptr)
    {
      ezLog::Error("Assimp failed to import '{}'", m_Options.m_sSourceFile);
      return EZ_FAILURE;
    }

    if (m_pScene->mMetaData != nullptr)
    {
      float fUnitScale = 1.0f;

      if (m_pScene->mMetaData->Get("UnitScaleFactor", fUnitScale))
      {
        // Only FBX files have this unit scale factor and the default unit for FBX is cm. We want meters.
        fUnitScale /= 100.0f;

        ezMat3 s = ezMat3::MakeScaling(ezVec3(fUnitScale));

        m_Options.m_RootTransform = s * m_Options.m_RootTransform;
      }
    }

    if (aiNode* node = m_pScene->mRootNode)
    {
      // the position offset is only meant for static geometry,
      // applying it to skinned meshes would move them away from their skeleton
      const ezVec3 vRootPosition = m_Options.m_bImportSkinningData ? ezVec3::MakeZero() : m_Options.m_vRootPosition;

      ezMat4 tmp;
      tmp.SetIdentity();
      tmp.SetRotationalPart(m_Options.m_RootTransform);
      tmp.SetTranslationVector(vRootPosition);
      tmp.Transpose(); // aiMatrix4x4 is row-major

      const aiMatrix4x4 transform = reinterpret_cast<aiMatrix4x4&>(tmp);

      node->mTransformation = transform * node->mTransformation;
    }

    EZ_SUCCEED_OR_RETURN(ImportMaterials());

    EZ_SUCCEED_OR_RETURN(TraverseAiScene());

    EZ_SUCCEED_OR_RETURN(PrepareOutputMesh());

    EZ_SUCCEED_OR_RETURN(ImportAnimations());

    EZ_SUCCEED_OR_RETURN(ImportBoneColliders());

    if (m_Options.m_pMeshOutput)
    {
      if (m_Options.m_bRecomputeNormals)
      {
        if (m_Options.m_pMeshOutput->MeshBufferDesc().RecomputeNormals().Failed())
        {
          ezLog::Warning("Recomputing some mesh normals failed.");
          // do not return failure here, because we can still continue
        }
      }

      if (m_Options.m_bRecomputeTangents)
      {
        if (RecomputeTangents().Failed())
        {
          ezLog::Error("Recomputing the mesh tangents failed.");
          // do not return failure here, because we can still continue
        }
      }
    }

    if (m_pScene->mNumTextures > 0 && m_pScene->mTextures)
    {
      ezStringBuilder refName;

      for (ezUInt32 i = 0; i < m_pScene->mNumTextures; ++i)
      {
        const auto& st = *m_pScene->mTextures[i];

        refName.SetFormat("*{}", i);

        auto& tex = m_OutputTextures[refName];
        tex.m_sFilename = st.mFilename.C_Str();
        if (tex.m_sFilename.IsEmpty())
        {
          tex.m_sFilename = refName;
        }

        if (st.mHeight == 0 && st.mWidth > 0)
        {
          tex.m_sFileFormatExtension = st.achFormatHint;
          tex.m_RawData = ezMakeArrayPtr((const ezUInt8*)st.pcData, st.mWidth);
        }
      }
    }

    return EZ_SUCCESS;
  }

  ezResult ImporterAssimp::TraverseAiScene()
  {
    if (m_Options.m_pSkeletonOutput != nullptr)
    {
      m_Options.m_pSkeletonOutput->m_Children.PushBack(EZ_DEFAULT_NEW(ezEditableSkeletonJoint));
      EZ_SUCCEED_OR_RETURN(TraverseAiNode(m_pScene->mRootNode, ezMat4::MakeIdentity(), m_Options.m_pSkeletonOutput->m_Children.PeekBack()));
    }
    else
    {
      EZ_SUCCEED_OR_RETURN(TraverseAiNode(m_pScene->mRootNode, ezMat4::MakeIdentity(), nullptr));
    }

    return EZ_SUCCESS;
  }

  ezResult ImporterAssimp::TraverseAiNode(aiNode* pNode, const ezMat4& parentTransform, ezEditableSkeletonJoint* pCurJoint)
  {
    ezMat4 invTrans = parentTransform;
    EZ_ASSERT_DEBUG(invTrans.Invert(0.0f).Succeeded(), "inversion failed");

    const ezMat4 localTransform = ConvertAssimpType(pNode->mTransformation);
    const ezMat4 globalTransform = parentTransform * localTransform;

    if (pCurJoint)
    {
      pCurJoint->m_sName.Assign(pNode->mName.C_Str());
      pCurJoint->m_LocalTransform = ezTransform::MakeFromMat4(localTransform);
    }

    if (pNode->mNumMeshes > 0)
    {
      for (ezUInt32 meshIdx = 0; meshIdx < pNode->mNumMeshes; ++meshIdx)
      {
        const ezStringView sNodeName = pNode->mName.C_Str();
        EZ_SUCCEED_OR_RETURN(ProcessAiMesh(m_pScene->mMeshes[pNode->mMeshes[meshIdx]], globalTransform, sNodeName));
      }
    }

    for (ezUInt32 childIdx = 0; childIdx < pNode->mNumChildren; ++childIdx)
    {
      if (pCurJoint)
      {
        pCurJoint->m_Children.PushBack(EZ_DEFAULT_NEW(ezEditableSkeletonJoint));

        EZ_SUCCEED_OR_RETURN(TraverseAiNode(pNode->mChildren[childIdx], globalTransform, pCurJoint->m_Children.PeekBack()));
      }
      else
      {
        EZ_SUCCEED_OR_RETURN(TraverseAiNode(pNode->mChildren[childIdx], globalTransform, nullptr));
      }
    }

    return EZ_SUCCESS;
  }


  /// Removes the prefix that specifies the collider type from the name. Uses the same prefixes as Unreal Engine.
  static bool ParseColliderPrefix(ezStringView& ref_sName, ezSkeletonColliderType::Enum& out_type)
  {
    if (ref_sName.TrimWordStart("UCX_"))
      out_type = ezSkeletonColliderType::ConvexMesh;
    else if (ref_sName.TrimWordStart("UBX_"))
      out_type = ezSkeletonColliderType::Box;
    else if (ref_sName.TrimWordStart("USP_"))
      out_type = ezSkeletonColliderType::Sphere;
    else if (ref_sName.TrimWordStart("UCP_"))
      out_type = ezSkeletonColliderType::Capsule;
    else
      return false;

    return true;
  }

  /// Searches for the joint that a collider with the given name (without prefix) belongs to.
  ///
  /// The name has to be "BoneName" or "BoneName_xyz".
  /// The suffix ".001", which Blender appends to duplicated objects, is not accepted, since bones are commonly named like that as well.
  /// If multiple joints match, the one with the longest name is used, so "Arm_L" is attached to the bone "Arm_L", even if there is also a bone "Arm".
  static void FindColliderJoint(ezEditableSkeletonJoint* pJoint, ezStringView sColliderName, ezEditableSkeletonJoint*& ref_pBestJoint)
  {
    const ezStringView sJointName = pJoint->m_sName.GetView();

    ezStringView sRemainder = sColliderName;
    if (!sJointName.IsEmpty() && sRemainder.TrimWordStart(sJointName) && (sRemainder.IsEmpty() || sRemainder.StartsWith("_")))
    {
      if (ref_pBestJoint == nullptr || sJointName.GetElementCount() > ref_pBestJoint->m_sName.GetView().GetElementCount())
        ref_pBestJoint = pJoint;
    }

    for (ezEditableSkeletonJoint* pChild : pJoint->m_Children)
    {
      FindColliderJoint(pChild, sColliderName, ref_pBestJoint);
    }
  }

  ezResult ImporterAssimp::ImportBoneColliders()
  {
    if (m_Options.m_pSkeletonOutput == nullptr)
      return EZ_SUCCESS;

    for (auto meshIt : m_MeshInstances)
    {
      for (const MeshInstance& meshInst : meshIt.Value())
      {
        const aiMesh* pMesh = meshInst.m_pMesh;

        // The node is the object that is visible in most modeling tools, the mesh may have an unrelated name.
        const ezStringView names[] = {meshInst.m_sNodeName, ezStringView(pMesh->mName.C_Str())};

        ezStringView sIdentifier;
        ezSkeletonColliderType::Enum type = ezSkeletonColliderType::ConvexMesh;
        ezEditableSkeletonJoint* pJoint = nullptr;

        for (ezStringView sName : names)
        {
          ezStringView sColliderName = sName;
          if (!ParseColliderPrefix(sColliderName, type))
            continue;

          sIdentifier = sName;

          for (ezEditableSkeletonJoint* pRootJoint : m_Options.m_pSkeletonOutput->m_Children)
          {
            FindColliderJoint(pRootJoint, sColliderName, pJoint);
          }

          if (pJoint != nullptr)
            break;
        }

        if (sIdentifier.IsEmpty())
          continue; // not a collider

        if (pJoint == nullptr)
        {
          ezLog::Warning("Collider mesh '{}' is ignored, because there is no bone with a matching name.", sIdentifier);
          continue;
        }

        if (!pMesh->HasPositions() || !pMesh->HasFaces())
        {
          ezLog::Warning("Collider mesh '{}' is ignored, because it has no geometry.", sIdentifier);
          continue;
        }

        ezDynamicArray<ezVec3> positions;
        positions.Reserve(pMesh->mNumVertices);

        for (ezUInt32 v = 0; v < pMesh->mNumVertices; ++v)
        {
          positions.PushBack(meshInst.m_GlobalTransform * ConvertAssimpType(pMesh->mVertices[v]));
        }

        ezDynamicArray<ezUInt32> indices;
        indices.Reserve(pMesh->mNumFaces * 3);

        for (ezUInt32 f = 0; f < pMesh->mNumFaces; ++f)
        {
          const aiFace& face = pMesh->mFaces[f];

          // the mesh is triangulated, but may still contain points and lines
          if (face.mNumIndices != 3)
            continue;

          indices.PushBack(face.mIndices[0]);
          indices.PushBack(face.mIndices[1]);
          indices.PushBack(face.mIndices[2]);
        }

        ezEditableSkeletonBoneCollider collider;
        collider.m_sIdentifier = sIdentifier;

        if (type == ezSkeletonColliderType::ConvexMesh)
        {
          collider.m_TriangleIndices.Reserve(indices.GetCount());
          for (ezUInt32 uiIndex : indices)
          {
            collider.m_TriangleIndices.PushBack(static_cast<ezUInt8>(uiIndex));
          }

          collider.m_VertexPositions = std::move(positions);
        }
        else if (collider.FitShape(type, positions, indices).Failed())
        {
          ezLog::Warning("Collider mesh '{}' is ignored, because it has no size.", sIdentifier);
          continue;
        }

        pJoint->m_BoneColliders.PushBack(std::move(collider));
      }
    }

    return EZ_SUCCESS;
  }

} // namespace ezModelImporter2
