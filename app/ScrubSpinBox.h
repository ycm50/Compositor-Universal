#pragma once
//
// A number field that can be dragged, the way the original's tool headers work: press and drag
// left or right and the value follows the pointer. A plain click still selects the text for
// typing, so nothing is lost.

#include <QDoubleSpinBox>
#include <QPoint>

class ScrubSpinBox : public QDoubleSpinBox {
    Q_OBJECT

public:
    explicit ScrubSpinBox(QWidget *parent = nullptr);

    /// How many pixels of dragging change the value by one step.
    void setPixelsPerStep(int pixels);

protected:
    void mousePressEvent(QMouseEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
    void mouseReleaseEvent(QMouseEvent *event) override;

private:
    bool m_pressed = false;
    bool m_scrubbing = false;
    QPoint m_pressAt;
    QPoint m_lastAt;
    double m_valueAtPress = 0;
    int m_pixelsPerStep = 2;
};
