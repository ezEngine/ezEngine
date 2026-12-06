#pragma once

#include <Foundation/Basics.h>
#include <Foundation/Containers/DynamicArray.h>
#include <Foundation/Time/Time.h>
#include <QImage>
#include <QWidget>
#include <functional>

class QPainter;
class ezQtTimelineWidget;

/// Provides the data that an ezQtTimelineWidget draws.
///
/// The timeline is divided into pixel columns that each cover a fixed time span. Each column is drawn exactly once
/// while it scrolls through the view, unless the timeline gets invalidated. Therefore the content must return the
/// same result for a column whenever it is asked again, i.e. data must never be added for time spans that the timeline
/// has already advanced past.
class ezQtTimelineContent
{
public:
  virtual ~ezQtTimelineContent() = default;

  /// Returns the value range of everything that DrawColumn() would draw for the given time span.
  ///
  /// Returns false, if there is nothing to draw in that column.
  virtual bool GetColumnRange(ezTime startTime, ezTime endTime, double& out_fMin, double& out_fMax) = 0;

  /// Draws a single column of the timeline.
  ///
  /// iX is the column in device pixels in the target image. Use ezQtTimelineWidget::ValueToY() to map values to rows.
  virtual void DrawColumn(QPainter& ref_painter, const ezQtTimelineWidget& timeline, ezTime startTime, ezTime endTime, ezInt32 iX) = 0;
};

/// Draws values over time with alternating value bands and a value legend.
///
/// The drawn content is cached in an image with one column per device pixel. The image is used as a ring buffer, so
/// when time advances only the new columns get drawn. Everything gets redrawn when the value range changes,
/// the widget is resized, the display interval changes or Invalidate() is called.
///
/// Time is not measured locally. The newest point in time is passed in through Advance(), which allows
/// to use the timestamps that are sent along with the data, so the timeline stands still when no data arrives.
class ezQtTimelineWidget : public QWidget
{
  Q_OBJECT

public:
  ezQtTimelineWidget(QWidget* pParent = nullptr);

  void SetContent(ezQtTimelineContent* pContent);
  void SetDisplayInterval(ezTime interval);

  /// When enabled, the value bands use power-of-two steps instead of 1, 2, 2.5 and 5 times a power of ten.
  void SetUseBinarySteps(bool bBinary);

  /// Formats the values shown in the legend.
  void SetValueFormatter(std::function<QString(double)> formatter);

  /// Removes all drawn content and forgets the current time and value range.
  void Reset();

  /// Redraws everything with the next call to Advance(). Call this when existing content changes, e.g. when a curve
  /// gets enabled or disabled.
  void Invalidate();

  /// Draws all columns up to the given time.
  ///
  /// Only columns that end at or before newestTime are drawn, so the content must not receive data with a timestamp
  /// before newestTime afterwards. Going back in time redraws the entire timeline.
  void Advance(ezTime newestTime);

  /// Maps a value to a row in the device pixel space of the ring buffer image.
  double ValueToY(double fValue) const;

  /// Returns the thickness of a line in device pixels.
  ezInt32 GetLineThickness() const { return m_iLineThickness; }

  /// Whether the mouse is currently over the timeline. GetHoverTime() is only valid in this case.
  bool IsHovered() const { return m_iHoverX >= 0; }
  ezTime GetHoverTime() const;

Q_SIGNALS:
  /// Sent when the mouse moves over the timeline, when it leaves (bValid == false) and when the time under the mouse
  /// changes because the timeline advanced.
  void HoverTimeChanged(bool bValid, ezTime hoverTime);

protected:
  virtual void paintEvent(QPaintEvent* pEvent) override;
  virtual void resizeEvent(QResizeEvent* pEvent) override;
  virtual void mouseMoveEvent(QMouseEvent* pEvent) override;
  virtual void leaveEvent(QEvent* pEvent) override;

private:
  /// Draws all columns up to m_NewestTime. Returns true, if the image changed.
  bool UpdateImage();
  bool EnsureImage();
  double GetColumnDuration() const;
  bool UpdateValueRange();
  void ComputeColumnRange(ezInt64 iColumn, ezUInt32 uiRingIndex);
  void DrawColumns(ezInt64 iFirstColumn, ezUInt32 uiNumColumns);
  void DrawBackground(QPainter& ref_painter, ezInt32 iX, ezInt32 iWidth);
  void RedrawAll(ezInt64 iNextColumn);
  void UpdateHover();
  QString FormatValue(double fValue) const;

  ezQtTimelineContent* m_pContent = nullptr;
  std::function<QString(double)> m_ValueFormatter;

  QImage m_Image;
  ezDynamicArray<double> m_ColumnMin;
  ezDynamicArray<double> m_ColumnMax;
  ezDynamicArray<bool> m_ColumnHasData;

  ezTime m_DisplayInterval = ezTime::MakeFromSeconds(60);
  ezTime m_NewestTime;
  ezInt64 m_iNextColumn = 0;   ///< The absolute index of the next column that will be drawn.
  ezUInt32 m_uiWriteIndex = 0; ///< Where the next column goes in the ring buffer. The oldest column is drawn there, too.
  bool m_bHasTime = false;
  bool m_bRedrawAll = true;
  bool m_bBinarySteps = false;
  ezInt32 m_iLineThickness = 1;

  double m_fRangeMin = 0.0;
  double m_fRangeMax = 1.0;
  double m_fStep = 0.2;

  ezInt32 m_iHoverX = -1;
};
