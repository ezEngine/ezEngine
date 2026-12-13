#pragma once

#include <Foundation/Basics.h>
#include <Foundation/Time/Time.h>
#include <Foundation/Types/Delegate.h>
#include <QWidget>

class QPainter;
class ezQtTimelineWidget;

/// Provides the data that an ezQtTimelineWidget draws.
class ezQtTimelineContent
{
public:
  virtual ~ezQtTimelineContent() = default;

  /// Returns the value range of everything that Draw() would draw for the given time span.
  ///
  /// Returns false if there is nothing to draw. Otherwise the returned range must be finite, ordered, and suitable for calculating the grid.
  virtual bool GetValueRange(const ezQtTimelineWidget& timeline, ezTime startTime, ezTime endTime, double& out_fMin, double& out_fMax) = 0;

  /// Draws the visible time span in device-pixel coordinates.
  ///
  /// Use ezQtTimelineWidget::GetTimeAtPixel() and ValueToY() to map between time, values and coordinates.
  virtual void Draw(QPainter& ref_painter, const ezQtTimelineWidget& timeline, ezTime startTime, ezTime endTime) = 0;
};

/// Draws values over time with alternating value bands and a value legend.
///
/// Time is not measured locally. The newest point in time is passed in through Advance(), which allows to use the timestamps that are sent along with the data, so the timeline stands still when no data arrives.
class ezQtTimelineWidget : public QWidget
{
  Q_OBJECT

public:
  ezQtTimelineWidget(QWidget* pParent = nullptr);

  void SetContent(ezQtTimelineContent* pContent);

  /// The time range from [now-interval, now] is displayed horizontally in the widget.
  void SetDisplayInterval(ezTime interval);

  /// Formats the values shown in the legend.
  void SetValueFormatter(ezDelegate<QString(double)> formatter);

  /// Uses power-of-two grid steps of at least one, suitable for integer quantities such as bytes.
  void SetUseBinarySteps(bool bEnable);

  /// Removes all drawn content and forgets the current time and value range.
  void Reset();

  /// Schedules a redraw when existing content changes, e.g. when a curve gets enabled or disabled.
  void Invalidate();

  /// Displays the time span up to the given time.
  ///
  /// The right edge is aligned to the last device-pixel time boundary at or before newestTime. A zero timestamp resets the timeline.
  void Advance(ezTime newestTime);

  /// Maps a value to a row in device pixels.
  double ValueToY(double fValue) const;

  /// Returns the width in device pixels.
  ezInt32 GetPixelWidth() const;

  /// Maps a device-pixel boundary to its time. The right edge is GetPixelWidth().
  ezTime GetTimeAtPixel(ezInt32 iX) const;

  /// Returns the thickness of a line in device pixels.
  ezInt32 GetLineThickness() const;

  /// Whether the mouse is currently over the timeline. GetHoverTime() is only valid in this case.
  bool IsHovered() const { return m_iHoverX >= 0; }
  ezTime GetHoverTime() const;

Q_SIGNALS:
  /// Sent when the mouse moves over the timeline, when it leaves (bValid == false) and when the time under the mouse changes because the timeline advanced.
  void HoverTimeChanged(bool bValid, ezTime hoverTime);

protected:
  virtual void paintEvent(QPaintEvent* pEvent) override;
  virtual void resizeEvent(QResizeEvent* pEvent) override;
  virtual void mouseMoveEvent(QMouseEvent* pEvent) override;
  virtual void leaveEvent(QEvent* pEvent) override;

private:
  double GetSecondsPerPixel() const;
  void UpdateValueRange(double fDataMin, double fDataMax);
  void DrawBackground(QPainter& ref_painter, ezInt32 iWidth, ezInt32 iHeight);
  void UpdateHover();
  QString FormatValue(double fValue) const;

private:
  ezQtTimelineContent* m_pContent = nullptr;
  ezDelegate<QString(double)> m_ValueFormatter;
  ezTime m_DisplayInterval = ezTime::MakeFromSeconds(60);
  bool m_bBinarySteps = false;

  // Advance
  ezTime m_NewestTime;

  // UpdateValueRange
  double m_fRangeMin = 0.0;
  double m_fRangeMax = 1.0;
  double m_fStep = 0.2;
  ezUInt32 m_uiRangeHeight = 0;

  // Hover state
  ezInt32 m_iHoverX = -1;
};
