#include "ScrubSpinBox.h"

#include <QMouseEvent>

#include <algorithm>
#include <cmath>

ScrubSpinBox::ScrubSpinBox(QWidget *parent)
    : QDoubleSpinBox(parent)
{
    setDecimals(0);
    setKeyboardTracking(false);
    setCursor(Qt::SizeHorCursor);
}

void ScrubSpinBox::setPixelsPerStep(int pixels)
{
    m_pixelsPerStep = std::max(1, pixels);
}

void ScrubSpinBox::mousePressEvent(QMouseEvent *event)
{
    if (event->button() == Qt::LeftButton && !(event->modifiers() & (Qt::ShiftModifier | Qt::ControlModifier))) {
        m_pressed = true;
        m_scrubbing = false;
        m_pressAt = event->position().toPoint();
        m_lastAt = m_pressAt;
        m_valueAtPress = value();
    }
    QDoubleSpinBox::mousePressEvent(event);
}

void ScrubSpinBox::mouseMoveEvent(QMouseEvent *event)
{
    if (m_pressed && (event->buttons() & Qt::LeftButton)) {
        const QPoint at = event->position().toPoint();
        // A few pixels of slack, so a click that wobbles still opens the editor rather than
        // nudging the value.
        if (!m_scrubbing && std::abs(at.x() - m_pressAt.x()) > 3)
            m_scrubbing = true;
        if (m_scrubbing) {
            const int steps = (at.x() - m_lastAt.x()) / m_pixelsPerStep;
            if (steps != 0) {
                setValue(value() + steps * singleStep());
                m_lastAt += QPoint(steps * m_pixelsPerStep, 0);
            }
            event->accept();
            return;
        }
    }
    QDoubleSpinBox::mouseMoveEvent(event);
}

void ScrubSpinBox::mouseReleaseEvent(QMouseEvent *event)
{
    const bool wasScrubbing = m_scrubbing;
    m_pressed = false;
    m_scrubbing = false;
    if (wasScrubbing) {
        // The drag moved the value; it should not also drop a cursor into the text.
        event->accept();
        return;
    }
    QDoubleSpinBox::mouseReleaseEvent(event);
}
