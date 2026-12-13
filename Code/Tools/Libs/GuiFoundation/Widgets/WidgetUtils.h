#pragma once

#include <GuiFoundation/GuiFoundationDLL.h>

class QRectF;
class QScreen;

namespace ezWidgetUtils
{
  /// Contrary to QApplication::screenAt() this function will always succeed with a valid cursor positions
  /// and also with out of bounds cursor positions.
  EZ_GUIFOUNDATION_DLL QScreen& GetClosestScreen(const QPoint& point);

  /// Chooses the fine and rough grid spacing (in scene units) for one axis.
  ///
  /// The fine spacing is the smallest 1, 2, 2.5 or 5 multiple of a power of ten that satisfies both the lower bound and the minimum pixel distance.
  /// \param ref_fFinestDensity In: lower bound for the fine spacing. Out: the chosen fine spacing.
  /// \param out_fRoughDensity Spacing for major grid lines or labels, an integer multiple of the fine spacing.
  /// \param uiWindowWidth Size of the axis in pixels. Zero is treated as one pixel.
  /// \param fViewportSceneWidth Visible range of the axis in scene units.
  /// \param uiMinPixelsForStep Minimum distance between fine grid lines in pixels.
  EZ_GUIFOUNDATION_DLL void AdjustGridDensity(
    double& ref_fFinestDensity, double& out_fRoughDensity, ezUInt32 uiWindowWidth, double fViewportSceneWidth, ezUInt32 uiMinPixelsForStep);

  EZ_GUIFOUNDATION_DLL void ComputeGridExtentsX(const QRectF& viewportSceneRect, double fGridStops, double& out_fMinX, double& out_fMaxX);

  EZ_GUIFOUNDATION_DLL void ComputeGridExtentsY(const QRectF& viewportSceneRect, double fGridStops, double& out_fMinY, double& out_fMaxY);
} // namespace ezWidgetUtils
