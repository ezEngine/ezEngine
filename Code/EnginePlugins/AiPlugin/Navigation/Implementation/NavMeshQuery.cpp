#include <AiPlugin/Navigation/NavMesh.h>
#include <AiPlugin/Navigation/NavMeshQuery.h>

static constexpr ezUInt32 MaxSearchNodes = 16;

ezAiNavmeshQuery::ezAiNavmeshQuery()
{
  m_uiReinitQueryBit = 1;
}

void ezAiNavmeshQuery::SetNavmesh(ezAiNavMesh* pNavmesh)
{
  if (m_pNavmesh == pNavmesh)
    return;

  m_pNavmesh = pNavmesh;
  m_uiReinitQueryBit = 1;
}

void ezAiNavmeshQuery::SetQueryFilter(const dtQueryFilter& filter)
{
  if (m_pFilter == &filter)
    return;

  m_pFilter = &filter;
}

bool ezAiNavmeshQuery::PrepareQueryArea(const ezVec3& vCenter, float fRadius)
{
  EZ_ASSERT_DEV(m_pNavmesh != nullptr, "Navmesh has not been set.");
  return m_pNavmesh->RequestSector(vCenter.GetAsVec2(), ezVec2(fRadius));
}

bool ezAiNavmeshQuery::Raycast(const ezVec3& vStart, const ezVec3& vDir, float fDistance, ezAiNavmeshRaycastHit& out_raycastHit)
{
  if (m_uiReinitQueryBit)
  {
    EZ_ASSERT_DEV(m_pNavmesh != nullptr, "Navmesh has not been set.");
    EZ_ASSERT_DEV(m_pFilter != nullptr, "Navmesh filter has not been set.");

    m_uiReinitQueryBit = 0;
    m_Query.init(m_pNavmesh->GetDetourNavMesh(), MaxSearchNodes);
  }

  // Recast is Y-up: index 1 is the vertical (ez Z) extent, 0 and 2 are horizontal (ez X/Y).
  float he[3] = {m_fSearchExtentsXY, m_fSearchExtentsZ, m_fSearchExtentsXY};

  dtPolyRef ref;
  float pt[3];

  if (dtStatusFailed(m_Query.findNearestPoly(ezRcPos(vStart), he, m_pFilter, &ref, pt)))
    return false;

  if (ref == 0)
    return false;

  dtRaycastHit hit{};
  if (dtStatusFailed(m_Query.raycast(ref, ezRcPos(vStart), ezRcPos(vStart + vDir * fDistance), m_pFilter, 0, &hit)))
    return false;

  if (hit.t > 1.0f)
    return false;

  out_raycastHit.m_fHitDistanceNormalized = hit.t;
  out_raycastHit.m_fHitDistance = hit.t * fDistance;
  out_raycastHit.m_vHitPosition = vStart + (vDir * fDistance * hit.t);

  return true;
}

thread_local ezRandom* tl_pRandom = nullptr;

static float frand()
{
  return tl_pRandom->FloatZeroToOneInclusive();
}

bool ezAiNavmeshQuery::FindRandomPointAroundCircle(const ezVec3& vStart, float fRadius, ezRandom& ref_rng, ezVec3& out_vPoint)
{
  if (m_uiReinitQueryBit)
  {
    EZ_ASSERT_DEV(m_pNavmesh != nullptr, "Navmesh has not been set.");
    EZ_ASSERT_DEV(m_pFilter != nullptr, "Navmesh filter has not been set.");

    m_uiReinitQueryBit = 0;
    m_Query.init(m_pNavmesh->GetDetourNavMesh(), MaxSearchNodes);
  }

  // Recast is Y-up: index 1 is the vertical (ez Z) extent, 0 and 2 are horizontal (ez X/Y).
  float he[3] = {m_fSearchExtentsXY, m_fSearchExtentsZ, m_fSearchExtentsXY};

  dtPolyRef ref;
  float pt[3];

  if (dtStatusFailed(m_Query.findNearestPoly(ezRcPos(vStart), he, m_pFilter, &ref, pt)))
    return false;

  if (ref == 0)
    return false;

  tl_pRandom = &ref_rng;

  dtPolyRef resultRef;
  ezRcPos resPt;
  if (dtStatusFailed(m_Query.findRandomPointAroundCircle(ref, ezRcPos(vStart), fRadius, m_pFilter, frand, &resultRef, resPt)))
    return false;

  out_vPoint = resPt;
  return true;
}

bool ezAiNavmeshQuery::FindClosestPointOnNavmesh(const ezVec3& vPos, ezVec3& out_vPoint, ezVec3* out_pNormal)
{
  if (m_uiReinitQueryBit)
  {
    EZ_ASSERT_DEV(m_pNavmesh != nullptr, "Navmesh has not been set.");
    EZ_ASSERT_DEV(m_pFilter != nullptr, "Navmesh filter has not been set.");

    m_uiReinitQueryBit = 0;
    m_Query.init(m_pNavmesh->GetDetourNavMesh(), MaxSearchNodes);
  }

  // Recast is Y-up: index 1 is the vertical (ez Z) extent, 0 and 2 are horizontal (ez X/Y).
  float he[3] = {m_fSearchExtentsXY, m_fSearchExtentsZ, m_fSearchExtentsXY};

  dtPolyRef ref;
  ezRcPos closestPt;

  if (dtStatusFailed(m_Query.findNearestPoly(ezRcPos(vPos), he, m_pFilter, &ref, closestPt)))
    return false;

  if (ref == 0)
    return false;

  out_vPoint = closestPt;

  if (out_pNormal != nullptr)
  {
    // Compare horizontally only, vPos may be above or below the navmesh surface.
    ezVec3 vInwards = out_vPoint - vPos;
    vInwards.z = 0.0f;

    if (vInwards.GetLengthSquared() > ezMath::Square(0.001f))
    {
      // vPos is outside of the navmesh, so the way to the closest point leads inwards.
      // The normal of findDistanceToWall can't be used for this, it points from the wall to the query position, so for a position
      // outside of the navmesh it points outwards. It may also belong to a different wall than the one that closestPt is on.
      vInwards.Normalize();
      *out_pNormal = vInwards;
      return true;
    }

    // vPos is inside the navmesh, so the direction from the closest wall to it points inwards.
    // If there is no wall within the search radius, findDistanceToWall still succeeds and returns the radius as the distance,
    // but the hit position is never written and the normal is computed from uninitialized data.
    float hitDist, hitPos[3], hitNormal[3];
    if (dtStatusSucceed(m_Query.findDistanceToWall(ref, ezRcPos(vPos), m_fSearchExtentsXY, m_pFilter, &hitDist, hitPos, hitNormal)) &&
        hitDist > 0.001f && hitDist < m_fSearchExtentsXY * 0.999f)
    {
      // The distance is horizontal, but the normal also contains the height difference between vPos and the wall.
      ezVec3 vNormal = ezRcPos(hitNormal);
      vNormal.z = 0.0f;

      if (vNormal.NormalizeIfNotZero(ezVec3::MakeZero()).Succeeded())
      {
        *out_pNormal = vNormal;
      }
    }
  }

  return true;
}
