#include <GuiFoundation/GuiFoundationPCH.h>

#include <Foundation/Math/BoundingBox.h>
#include <Foundation/Math/Declarations.h>
#include <GuiFoundation/Widgets/WidgetUtils.h>
#include <QApplication>
#include <QRect>

QScreen& ezWidgetUtils::GetClosestScreen(const QPoint& point)
{
  QScreen* pClosestScreen = QApplication::screenAt(point);
  if (pClosestScreen == nullptr)
  {
    QList<QScreen*> screens = QApplication::screens();
    float fShortestDistance = ezMath::Infinity<float>();
    for (QScreen* pScreen : screens)
    {
      const QRect geom = pScreen->geometry();
      ezBoundingBox ezGeom = ezBoundingBox::MakeFromCenterAndHalfExtents(ezVec3(geom.center().x(), geom.center().y(), 0), ezVec3(geom.width() / 2.0f, geom.height() / 2.0f, 0));
      const ezVec3 ezPoint(point.x(), point.y(), 0);
      if (ezGeom.Contains(ezPoint))
      {
        return *pScreen;
      }
      float fDistance = ezGeom.GetDistanceSquaredTo(ezPoint);
      if (fDistance < fShortestDistance)
      {
        fShortestDistance = fDistance;
        pClosestScreen = pScreen;
      }
    }
    EZ_ASSERT_DEV(pClosestScreen != nullptr, "There are no screens connected, UI cannot function.");
  }
  return *pClosestScreen;
}

void ezWidgetUtils::AdjustGridDensity(
  double& ref_fFinestDensity, double& out_fRoughDensity, ezUInt32 uiWindowWidth, double fViewportSceneWidth, ezUInt32 uiMinPixelsForStep)
{
  struct NiceStep
  {
    double m_fFactor;
    double m_fRoughMultiplier; // Rough step = fine step * multiplier, chosen so that it is again a nice step.
  };

  // Fine steps are these factors times a power of ten, e.g. 0.1, 0.2, 0.25, 0.5, 1, 2, ...
  static constexpr NiceStep s_Steps[] = {{1.0, 5.0}, {2.0, 5.0}, {2.5, 4.0}, {5.0, 2.0}, {10.0, 5.0}};

  // Smallest step in scene units that keeps grid lines uiMinPixelsForStep apart, but at least the given lower bound.
  const double fMinStep = ezMath::Max(fViewportSceneWidth * uiMinPixelsForStep / ezMath::Max(uiWindowWidth, 1u), ref_fFinestDensity);

  // No usable step, e.g. an empty viewport without a lower bound. Keep the fine spacing.
  if (!ezMath::IsFinite(fMinStep) || fMinStep <= 0.0)
  {
    out_fRoughDensity = ref_fFinestDensity * 5.0;
    return;
  }

  // Largest power of ten not greater than fMinStep, so that fDecade <= fMinStep < 10 * fDecade.
  double fDecade = ezMath::Pow(10.0, ezMath::Floor(ezMath::Log10(fMinStep)));

  // Log10 may be off by one ULP, which can land in the wrong decade.
  if (fDecade > fMinStep)
    fDecade /= 10.0;
  else if (fDecade * 10.0 <= fMinStep)
    fDecade *= 10.0;

  // Round up to the first nice step. The factor 10 always fits, so this loop always returns.
  for (const NiceStep& step : s_Steps)
  {
    if (step.m_fFactor * fDecade >= fMinStep)
    {
      ref_fFinestDensity = step.m_fFactor * fDecade;
      out_fRoughDensity = ref_fFinestDensity * step.m_fRoughMultiplier;
      return;
    }
  }
}

void ezWidgetUtils::ComputeGridExtentsX(const QRectF& viewportSceneRect, double fGridStops, double& out_fMinX, double& out_fMaxX)
{
  out_fMinX = ezMath::RoundDown((double)viewportSceneRect.left(), fGridStops);
  out_fMaxX = ezMath::RoundUp((double)viewportSceneRect.right(), fGridStops);
}

void ezWidgetUtils::ComputeGridExtentsY(const QRectF& viewportSceneRect, double fGridStops, double& out_fMinY, double& out_fMaxY)
{
  out_fMinY = ezMath::RoundDown((double)viewportSceneRect.top(), fGridStops);
  out_fMaxY = ezMath::RoundUp((double)viewportSceneRect.bottom(), fGridStops);
}
