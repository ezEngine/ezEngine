#include <Inspector/InspectorPCH.h>

#include <Inspector/TimelineWidget.moc.h>
#include <QMouseEvent>
#include <QPainter>
#include <cmath>

ezQtTimelineWidget::ezQtTimelineWidget(QWidget* pParent)
  : QWidget(pParent)
{
  setMouseTracking(true);
  setAttribute(Qt::WA_OpaquePaintEvent);
  setMinimumSize(64, 32);
}

void ezQtTimelineWidget::SetContent(ezQtTimelineContent* pContent)
{
  m_pContent = pContent;
  Invalidate();
}

void ezQtTimelineWidget::SetDisplayInterval(ezTime interval)
{
  if (m_DisplayInterval == interval)
    return;

  m_DisplayInterval = interval;
  m_bRedrawAll = true;

  if (m_bHasTime)
    Advance(m_NewestTime);
}

void ezQtTimelineWidget::SetUseBinarySteps(bool bBinary)
{
  m_bBinarySteps = bBinary;
  Invalidate();
}

void ezQtTimelineWidget::SetValueFormatter(std::function<QString(double)> formatter)
{
  m_ValueFormatter = std::move(formatter);
  update();
}

void ezQtTimelineWidget::Reset()
{
  m_bHasTime = false;
  m_bRedrawAll = true;
  m_NewestTime = ezTime::MakeZero();
  m_iNextColumn = 0;
  m_uiWriteIndex = 0;
  m_fRangeMin = 0.0;
  m_fRangeMax = 1.0;
  m_fStep = 0.2;

  Q_EMIT HoverTimeChanged(false, ezTime::MakeZero());
  update();
}

void ezQtTimelineWidget::Invalidate()
{
  m_bRedrawAll = true;
  update();
}

void ezQtTimelineWidget::Advance(ezTime newestTime)
{
  if (m_pContent == nullptr)
    return;

  m_NewestTime = newestTime;

  if (UpdateImage())
  {
    UpdateHover();
    update();
  }
}

bool ezQtTimelineWidget::UpdateImage()
{
  const bool bHadTime = m_bHasTime;
  m_bHasTime = true;

  if (!EnsureImage())
    return false;

  const ezInt64 iNewNextColumn = static_cast<ezInt64>(std::floor(m_NewestTime.GetSeconds() / GetColumnDuration()));
  const ezInt64 iNumColumns = m_Image.width();

  if (m_bRedrawAll || !bHadTime || iNewNextColumn < m_iNextColumn || iNewNextColumn - m_iNextColumn >= iNumColumns)
  {
    RedrawAll(iNewNextColumn);
    return true;
  }

  if (iNewNextColumn == m_iNextColumn)
    return false;

  const ezUInt32 uiNumNewColumns = static_cast<ezUInt32>(iNewNextColumn - m_iNextColumn);

  for (ezUInt32 i = 0; i < uiNumNewColumns; ++i)
  {
    ComputeColumnRange(m_iNextColumn + i, (m_uiWriteIndex + i) % iNumColumns);
  }

  if (UpdateValueRange())
  {
    RedrawAll(iNewNextColumn);
  }
  else
  {
    DrawColumns(m_iNextColumn, uiNumNewColumns);
    m_iNextColumn = iNewNextColumn;
  }

  return true;
}

double ezQtTimelineWidget::ValueToY(double fValue) const
{
  const double fHeight = ezMath::Max(m_Image.height() - 1, 1);
  return (m_fRangeMax - fValue) / (m_fRangeMax - m_fRangeMin) * fHeight;
}

ezTime ezQtTimelineWidget::GetHoverTime() const
{
  const double fRightEdge = m_iNextColumn * GetColumnDuration();
  const double fWidth = ezMath::Max(width(), 1);
  return ezTime::MakeFromSeconds(fRightEdge - (fWidth - m_iHoverX) / fWidth * m_DisplayInterval.GetSeconds());
}

void ezQtTimelineWidget::paintEvent(QPaintEvent* pEvent)
{
  if (m_bRedrawAll && m_bHasTime && m_pContent != nullptr)
    UpdateImage();

  QPainter painter(this);

  if (m_Image.isNull() || !m_bHasTime)
  {
    painter.fillRect(rect(), palette().color(QPalette::Base));
    return;
  }

  // the image may be outdated after a resize, until the next Advance() call
  const double fScaleX = static_cast<double>(width()) / m_Image.width();
  const ezInt32 iImageWidth = m_Image.width();
  const ezInt32 iOldestWidth = iImageWidth - static_cast<ezInt32>(m_uiWriteIndex);

  painter.drawImage(QRectF(0, 0, iOldestWidth * fScaleX, height()), m_Image, QRectF(m_uiWriteIndex, 0, iOldestWidth, m_Image.height()));

  if (m_uiWriteIndex > 0)
  {
    painter.drawImage(QRectF(iOldestWidth * fScaleX, 0, m_uiWriteIndex * fScaleX, height()), m_Image, QRectF(0, 0, m_uiWriteIndex, m_Image.height()));
  }

  const double fScaleY = static_cast<double>(height()) / m_Image.height();
  const QColor textColor = palette().color(QPalette::Text);
  const QColor labelBackground(0, 0, 0, 140);

  if (m_fRangeMin < 0.0)
  {
    const double fY = ValueToY(0.0) * fScaleY;
    painter.setPen(QPen(textColor, 1));
    painter.drawLine(QPointF(0, fY), QPointF(width(), fY));
  }

  // value legend
  {
    const QFontMetrics fm = painter.fontMetrics();
    const ezInt64 iFirstStep = static_cast<ezInt64>(std::ceil(m_fRangeMin / m_fStep - 0.001));
    const ezInt64 iLastStep = static_cast<ezInt64>(std::floor(m_fRangeMax / m_fStep + 0.001));
    double fLastLabelY = -1000.0;

    // draw from top to bottom, so that the maximum value is always visible
    for (ezInt64 iStep = iLastStep; iStep >= iFirstStep; --iStep)
    {
      const double fValue = iStep * m_fStep;
      const double fY = ValueToY(fValue) * fScaleY;

      if (fY - fLastLabelY < fm.height())
        continue;

      const QString sText = FormatValue(fValue);
      QRectF textRect(4, fY - fm.height() * 0.5, fm.horizontalAdvance(sText) + 6, fm.height());
      textRect.moveTop(ezMath::Clamp<double>(textRect.top(), 0.0, ezMath::Max<double>(height() - textRect.height(), 0.0)));

      fLastLabelY = textRect.center().y();

      painter.fillRect(textRect, labelBackground);
      painter.setPen(textColor);
      painter.drawText(textRect, Qt::AlignCenter, sText);
    }
  }

  if (m_iHoverX >= 0)
  {
    painter.setPen(QPen(QColor(255, 255, 255, 160), 1));
    painter.drawLine(QPointF(m_iHoverX + 0.5, 0), QPointF(m_iHoverX + 0.5, height()));
  }
}

void ezQtTimelineWidget::resizeEvent(QResizeEvent* pEvent)
{
  QWidget::resizeEvent(pEvent);

  if (m_bHasTime)
    Advance(m_NewestTime);
}

void ezQtTimelineWidget::mouseMoveEvent(QMouseEvent* pEvent)
{
  m_iHoverX = ezMath::Clamp(static_cast<ezInt32>(pEvent->position().x()), 0, ezMath::Max(width() - 1, 0));
  UpdateHover();
  update();
}

void ezQtTimelineWidget::leaveEvent(QEvent* pEvent)
{
  QWidget::leaveEvent(pEvent);

  m_iHoverX = -1;
  Q_EMIT HoverTimeChanged(false, ezTime::MakeZero());
  update();
}

bool ezQtTimelineWidget::EnsureImage()
{
  const double fPixelRatio = devicePixelRatioF();
  const ezInt32 iWidth = static_cast<ezInt32>(std::round(width() * fPixelRatio));
  const ezInt32 iHeight = static_cast<ezInt32>(std::round(height() * fPixelRatio));

  if (iWidth <= 0 || iHeight <= 0)
  {
    m_Image = QImage();
    return false;
  }

  if (m_Image.width() == iWidth && m_Image.height() == iHeight)
    return true;

  m_Image = QImage(iWidth, iHeight, QImage::Format_RGB32);
  m_ColumnMin.SetCount(iWidth);
  m_ColumnMax.SetCount(iWidth);
  m_ColumnHasData.SetCount(iWidth);
  m_iLineThickness = ezMath::Max(1, static_cast<ezInt32>(std::round(fPixelRatio)));
  m_bRedrawAll = true;
  return true;
}

double ezQtTimelineWidget::GetColumnDuration() const
{
  return m_DisplayInterval.GetSeconds() / ezMath::Max(m_Image.width(), 1);
}

bool ezQtTimelineWidget::UpdateValueRange()
{
  double fDataMin = 0.0;
  double fDataMax = 0.0;

  for (ezUInt32 i = 0; i < m_ColumnHasData.GetCount(); ++i)
  {
    if (!m_ColumnHasData[i])
      continue;

    fDataMin = ezMath::Min(fDataMin, m_ColumnMin[i]);
    fDataMax = ezMath::Max(fDataMax, m_ColumnMax[i]);
  }

  // grow immediately, but only shrink once the values occupy less than half of the range
  const bool bFitsMax = fDataMax <= m_fRangeMax && (m_fRangeMax <= 0.0 || fDataMax >= m_fRangeMax * 0.5);
  const bool bFitsMin = fDataMin >= m_fRangeMin && (m_fRangeMin >= 0.0 || fDataMin <= m_fRangeMin * 0.5);

  if (bFitsMax && bFitsMin)
    return false;

  if (fDataMax - fDataMin <= 0.0)
    fDataMax = fDataMin + 1.0;

  const double fTargetStep = (fDataMax - fDataMin) / 5.0;
  double fStep = fTargetStep;

  if (m_bBinarySteps)
  {
    fStep = std::pow(2.0, std::ceil(std::log2(fTargetStep)));
  }
  else
  {
    const double fPower = std::pow(10.0, std::floor(std::log10(fTargetStep)));
    for (double fFactor : {1.0, 2.0, 2.5, 5.0, 10.0})
    {
      fStep = fFactor * fPower;
      if (fStep >= fTargetStep * (1.0 - 1e-9))
        break;
    }
  }

  const double fNewMin = std::floor(fDataMin / fStep + 1e-9) * fStep;
  double fNewMax = std::ceil(fDataMax / fStep - 1e-9) * fStep;

  if (fNewMax <= fNewMin)
    fNewMax = fNewMin + fStep;

  if (fNewMin == m_fRangeMin && fNewMax == m_fRangeMax && fStep == m_fStep)
    return false;

  m_fRangeMin = fNewMin;
  m_fRangeMax = fNewMax;
  m_fStep = fStep;
  return true;
}

void ezQtTimelineWidget::ComputeColumnRange(ezInt64 iColumn, ezUInt32 uiRingIndex)
{
  const double fColumnDuration = GetColumnDuration();
  const ezTime startTime = ezTime::MakeFromSeconds(iColumn * fColumnDuration);
  const ezTime endTime = ezTime::MakeFromSeconds((iColumn + 1) * fColumnDuration);

  double fMin = 0.0;
  double fMax = 0.0;
  m_ColumnHasData[uiRingIndex] = m_pContent->GetColumnRange(startTime, endTime, fMin, fMax);
  m_ColumnMin[uiRingIndex] = fMin;
  m_ColumnMax[uiRingIndex] = fMax;
}

void ezQtTimelineWidget::DrawColumns(ezInt64 iFirstColumn, ezUInt32 uiNumColumns)
{
  const ezUInt32 uiImageWidth = m_Image.width();
  const double fColumnDuration = GetColumnDuration();

  QPainter painter(&m_Image);

  // the new columns are at most split into two parts by the end of the ring buffer
  {
    const ezUInt32 uiFirstPart = ezMath::Min(uiNumColumns, uiImageWidth - m_uiWriteIndex);
    DrawBackground(painter, m_uiWriteIndex, uiFirstPart);

    if (uiFirstPart < uiNumColumns)
      DrawBackground(painter, 0, uiNumColumns - uiFirstPart);
  }

  for (ezUInt32 i = 0; i < uiNumColumns; ++i)
  {
    const ezUInt32 uiIndex = (m_uiWriteIndex + i) % uiImageWidth;

    if (!m_ColumnHasData[uiIndex])
      continue;

    const ezInt64 iColumn = iFirstColumn + i;
    m_pContent->DrawColumn(painter, *this, ezTime::MakeFromSeconds(iColumn * fColumnDuration), ezTime::MakeFromSeconds((iColumn + 1) * fColumnDuration), uiIndex);
  }

  m_uiWriteIndex = (m_uiWriteIndex + uiNumColumns) % uiImageWidth;
}

void ezQtTimelineWidget::DrawBackground(QPainter& ref_painter, ezInt32 iX, ezInt32 iWidth)
{
  const QColor base = palette().color(QPalette::Base);
  const QColor alternate = base.lightness() < 128 ? base.lighter(130) : base.darker(110);

  const ezInt64 iFirstBand = static_cast<ezInt64>(std::floor(m_fRangeMin / m_fStep + 1e-9));
  const ezInt64 iLastBand = static_cast<ezInt64>(std::ceil(m_fRangeMax / m_fStep - 1e-9));

  for (ezInt64 iBand = iFirstBand; iBand < iLastBand; ++iBand)
  {
    const ezInt32 iTop = static_cast<ezInt32>(std::round(ValueToY((iBand + 1) * m_fStep)));
    const ezInt32 iBottom = iBand == iFirstBand ? m_Image.height() : static_cast<ezInt32>(std::round(ValueToY(iBand * m_fStep)));
    const bool bOdd = (iBand % 2) != 0;

    ref_painter.fillRect(QRect(iX, iTop, iWidth, iBottom - iTop), bOdd ? alternate : base);
  }
}

void ezQtTimelineWidget::RedrawAll(ezInt64 iNextColumn)
{
  const ezUInt32 uiImageWidth = m_Image.width();
  const ezInt64 iFirstColumn = iNextColumn - uiImageWidth;

  m_iNextColumn = iNextColumn;
  m_uiWriteIndex = 0;

  for (ezUInt32 i = 0; i < uiImageWidth; ++i)
  {
    ComputeColumnRange(iFirstColumn + i, i);
  }

  UpdateValueRange();
  DrawColumns(iFirstColumn, uiImageWidth);

  m_bRedrawAll = false;
}

void ezQtTimelineWidget::UpdateHover()
{
  if (IsHovered() && m_bHasTime)
  {
    Q_EMIT HoverTimeChanged(true, GetHoverTime());
  }
}

QString ezQtTimelineWidget::FormatValue(double fValue) const
{
  if (m_ValueFormatter)
    return m_ValueFormatter(fValue);

  if (ezMath::Abs(fValue) >= 1000.0)
  {
    static const char* const suffixes[] = {"", "k", "M", "G", "T", "P"};
    ezStringBuilder sValue;
    sValue.SetFormat("{}", ezArgHumanReadable(fValue, 1000u, suffixes, EZ_ARRAY_SIZE(suffixes)));
    return QString::fromUtf8(sValue.GetData());
  }

  return QString::number(fValue, 'g', 6);
}
