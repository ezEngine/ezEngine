#include <Inspector/InspectorPCH.h>

#include <GuiFoundation/Widgets/WidgetUtils.h>
#include <Inspector/Widgets/TimelineWidget.moc.h>
#include <QMouseEvent>
#include <QPainter>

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
  UpdateHover();
  update();
}

void ezQtTimelineWidget::SetValueFormatter(ezDelegate<QString(double)> formatter)
{
  m_ValueFormatter = std::move(formatter);
  update();
}

void ezQtTimelineWidget::SetUseBinarySteps(bool bEnable)
{
  if (m_bBinarySteps == bEnable)
    return;

  m_bBinarySteps = bEnable;
  m_uiRangeHeight = 0;
  update();
}

void ezQtTimelineWidget::Reset()
{
  m_NewestTime = ezTime::MakeZero();
  m_fRangeMin = 0.0;
  m_fRangeMax = 1.0;
  m_fStep = 0.2;
  m_uiRangeHeight = 0;

  Q_EMIT HoverTimeChanged(false, ezTime::MakeZero());
  update();
}

void ezQtTimelineWidget::Invalidate()
{
  update();
}

void ezQtTimelineWidget::Advance(ezTime newestTime)
{
  if (newestTime.IsZero())
  {
    Reset();
    return;
  }

  if (m_pContent == nullptr)
    return;

  m_NewestTime = newestTime;
  UpdateHover();
  update();
}

double ezQtTimelineWidget::ValueToY(double fValue) const
{
  const ezInt32 iHeight = static_cast<ezInt32>(ezMath::Round(height() * devicePixelRatioF()));
  const double fHeight = ezMath::Max(iHeight - 1, 1);
  return (m_fRangeMax - fValue) / (m_fRangeMax - m_fRangeMin) * fHeight;
}

ezInt32 ezQtTimelineWidget::GetLineThickness() const
{
  return ezMath::Max(1, static_cast<ezInt32>(ezMath::Round(devicePixelRatioF())));
}

ezInt32 ezQtTimelineWidget::GetPixelWidth() const
{
  return static_cast<ezInt32>(ezMath::Round(width() * devicePixelRatioF()));
}

ezTime ezQtTimelineWidget::GetTimeAtPixel(ezInt32 iX) const
{
  const double fSecondsPerPixel = GetSecondsPerPixel();
  const ezInt64 iFirstPixel = static_cast<ezInt64>(ezMath::Floor(m_NewestTime.GetSeconds() / fSecondsPerPixel)) - GetPixelWidth();
  return ezTime::MakeFromSeconds((iFirstPixel + iX) * fSecondsPerPixel);
}

ezTime ezQtTimelineWidget::GetHoverTime() const
{
  const double fSecondsPerPixel = GetSecondsPerPixel();
  const double fRightEdge = ezMath::Floor(m_NewestTime.GetSeconds() / fSecondsPerPixel) * fSecondsPerPixel;
  const double fWidth = ezMath::Max(width(), 1);
  return ezTime::MakeFromSeconds(fRightEdge - (fWidth - m_iHoverX) / fWidth * m_DisplayInterval.GetSeconds());
}

void ezQtTimelineWidget::paintEvent(QPaintEvent* pEvent)
{
  QPainter painter(this);
  const ezInt32 iPixelWidth = GetPixelWidth();
  const ezInt32 iPixelHeight = static_cast<ezInt32>(ezMath::Round(height() * devicePixelRatioF()));
  if (iPixelWidth <= 0 || iPixelHeight <= 0 || m_NewestTime.IsZero() || m_pContent == nullptr)
  {
    painter.fillRect(rect(), palette().color(QPalette::Base));
    return;
  }

  const ezTime visibleStart = GetTimeAtPixel(0);
  const ezTime visibleEnd = GetTimeAtPixel(iPixelWidth);
  double fDataMin = 0.0;
  double fDataMax = 0.0;

  const bool bHasData = m_pContent->GetValueRange(*this, visibleStart, visibleEnd, fDataMin, fDataMax);

  UpdateValueRange(bHasData ? ezMath::Min(0.0, fDataMin) : 0.0, bHasData ? ezMath::Max(0.0, fDataMax) : 0.0);

  const double fScaleX = static_cast<double>(width()) / iPixelWidth;
  const double fScaleY = static_cast<double>(height()) / iPixelHeight;
  painter.save();
  painter.scale(fScaleX, fScaleY);
  DrawBackground(painter, iPixelWidth, iPixelHeight);

  if (bHasData)
    m_pContent->Draw(painter, *this, visibleStart, visibleEnd);
  painter.restore();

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
    const ezInt64 iFirstStep = static_cast<ezInt64>(ezMath::Ceil(m_fRangeMin / m_fStep - 0.001));
    const ezInt64 iLastStep = static_cast<ezInt64>(ezMath::Floor(m_fRangeMax / m_fStep + 0.001));
    double fLastLabelY = -1000.0;

    // draw from top to bottom, so that the maximum value is always visible
    for (ezInt64 iStep = iLastStep; iStep >= iFirstStep;)
    {
      const double fValue = iStep * m_fStep;
      const double fY = ValueToY(fValue) * fScaleY;

      if (fY - fLastLabelY >= fm.height())
      {
        const QString sText = FormatValue(fValue);
        QRectF textRect(4, fY - fm.height() * 0.5, fm.horizontalAdvance(sText) + 6, fm.height());
        textRect.moveTop(ezMath::Clamp<double>(textRect.top(), 0.0, ezMath::Max<double>(height() - textRect.height(), 0.0)));

        fLastLabelY = textRect.center().y();

        painter.fillRect(textRect, labelBackground);
        painter.setPen(textColor);
        painter.drawText(textRect, Qt::AlignCenter, sText);
      }

      if (iStep == iFirstStep)
        break;
      --iStep;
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
  UpdateHover();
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

double ezQtTimelineWidget::GetSecondsPerPixel() const
{
  return m_DisplayInterval.GetSeconds() / ezMath::Max(GetPixelWidth(), 1);
}

void ezQtTimelineWidget::UpdateValueRange(double fDataMin, double fDataMax)
{
  // grow immediately, but only shrink once the values occupy less than 80% of the range
  const bool bFitsMax = fDataMax <= m_fRangeMax && (m_fRangeMax <= 0.0 || fDataMax >= m_fRangeMax * 0.80);
  const bool bFitsMin = fDataMin >= m_fRangeMin && (m_fRangeMin >= 0.0 || fDataMin <= m_fRangeMin * 0.80);

  const ezUInt32 uiGridHeight = static_cast<ezUInt32>(ezMath::Max(height(), 40));
  if (bFitsMax && bFitsMin && m_uiRangeHeight == uiGridHeight)
    return;

  if (fDataMax - fDataMin <= 0.0)
    fDataMax = fDataMin + 1.0;

  double fStep = 0.001;
  if (m_bBinarySteps)
  {
    const double fMinStep = ezMath::Max((fDataMax - fDataMin) / uiGridHeight * 40.0, 1.0);
    fStep = ezMath::Pow2(ezMath::Floor(ezMath::Log2(fMinStep)));
    if (fStep < fMinStep)
      fStep *= 2.0;
  }
  else
  {
    double fRoughStep = fStep;
    ezWidgetUtils::AdjustGridDensity(fStep, fRoughStep, uiGridHeight, fDataMax - fDataMin, 40);
  }

  const QRectF dataRect(QPointF(0.0, fDataMin), QPointF(0.0, fDataMax));
  double fNewMin, fNewMax;
  ezWidgetUtils::ComputeGridExtentsY(dataRect, fStep, fNewMin, fNewMax);

  if (fNewMax <= fNewMin)
    fNewMax = fNewMin + fStep;

  m_fRangeMin = fNewMin;
  m_fRangeMax = fNewMax;
  m_fStep = fStep;
  m_uiRangeHeight = uiGridHeight;
}

void ezQtTimelineWidget::DrawBackground(QPainter& ref_painter, ezInt32 iWidth, ezInt32 iHeight)
{
  const QColor base = palette().color(QPalette::Base);
  const QColor alternate = base.lightness() < 128 ? base.lighter(130) : base.darker(110);

  const QRectF rangeRect(QPointF(0.0, m_fRangeMin), QPointF(0.0, m_fRangeMax));
  double fFirstValue, fLastValue;
  ezWidgetUtils::ComputeGridExtentsY(rangeRect, m_fStep, fFirstValue, fLastValue);

  const ezInt64 iFirstBand = static_cast<ezInt64>(ezMath::Round(fFirstValue / m_fStep));
  const ezInt64 iLastBand = static_cast<ezInt64>(ezMath::Round(fLastValue / m_fStep));

  for (ezInt64 iBand = iFirstBand; iBand < iLastBand; ++iBand)
  {
    const ezInt32 iTop = static_cast<ezInt32>(ezMath::Round(ValueToY(double(iBand + 1) * m_fStep)));
    const ezInt32 iBottom = iBand == iFirstBand ? iHeight : static_cast<ezInt32>(ezMath::Round(ValueToY(iBand * m_fStep)));
    const bool bOdd = (iBand % 2) != 0;
    ref_painter.fillRect(QRect(0, iTop, iWidth, iBottom - iTop), bOdd ? alternate : base);
  }
}

void ezQtTimelineWidget::UpdateHover()
{
  if (IsHovered() && !m_NewestTime.IsZero())
  {
    Q_EMIT HoverTimeChanged(true, GetHoverTime());
  }
}

QString ezQtTimelineWidget::FormatValue(double fValue) const
{
  if (m_ValueFormatter.IsValid())
    return m_ValueFormatter(fValue);

  if (ezMath::Abs(fValue) >= 1000.0)
  {
    static const char* const suffixes[] = {"", "k", "M", "G", "T", "P"};
    ezStringBuilder sValue;
    sValue.SetFormat("{}", ezArgHumanReadable(fValue, 1000u, suffixes, EZ_ARRAY_SIZE(suffixes)));
    return ezMakeQString(sValue);
  }
  return QString::number(fValue, 'g', 6);
}
