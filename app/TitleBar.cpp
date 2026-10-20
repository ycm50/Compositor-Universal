#include "TitleBar.h"

#include <QApplication>
#include <QFont>
#include <QHBoxLayout>
#include <QLabel>
#include <QMouseEvent>
#include <QPainter>
#include <QToolButton>
#include <QWindow>

namespace {

constexpr int kTitleBarHeight = 34;
constexpr int kButtonWidth = 46;

} // namespace

TitleBar::TitleBar(QWidget *parent)
    : QWidget(parent)
{
    setObjectName(QStringLiteral("titleBar"));
    setFixedHeight(kTitleBarHeight);
    setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);

    m_appName = new QLabel(QStringLiteral("Compositor"), this);
    m_appName->setObjectName(QStringLiteral("titleBarAppName"));
    QFont appFont = m_appName->font();
    appFont.setBold(true);
    m_appName->setFont(appFont);

    m_documentName = new QLabel(this);
    m_documentName->setObjectName(QStringLiteral("titleBarDocumentName"));
    // A long name should not widen the strip; it is clipped and the tooltip has the whole of it.
    m_documentName->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    m_documentName->setMinimumWidth(0);

    const auto makeButton = [this](const QString &text, const QString &tooltip, const QString &name) {
        auto *button = new QToolButton(this);
        button->setObjectName(name);
        button->setText(text);
        button->setToolTip(tooltip);
        button->setFixedSize(kButtonWidth, kTitleBarHeight - 4);
        button->setAutoRaise(true);
        button->setFocusPolicy(Qt::NoFocus);
        return button;
    };
    m_minimizeButton = makeButton(QStringLiteral("—"), QStringLiteral("Minimize"),
                                  QStringLiteral("windowMinimizeButton"));
    m_maximizeButton = makeButton(QStringLiteral("□"), QStringLiteral("Maximize"),
                                  QStringLiteral("windowMaximizeButton"));
    m_closeButton = makeButton(QStringLiteral("✕"), QStringLiteral("Close"),
                               QStringLiteral("windowCloseButton"));

    connect(m_minimizeButton, &QToolButton::clicked, this, &TitleBar::minimizeRequested);
    connect(m_maximizeButton, &QToolButton::clicked, this, &TitleBar::maximizeRequested);
    connect(m_closeButton, &QToolButton::clicked, this, &TitleBar::closeRequested);

    auto *layout = new QHBoxLayout(this);
    layout->setContentsMargins(12, 0, 8, 0);
    layout->setSpacing(10);
    layout->addWidget(m_appName);
    layout->addWidget(m_documentName);
    layout->addStretch(1);
    layout->addWidget(m_minimizeButton);
    layout->addWidget(m_maximizeButton);
    layout->addWidget(m_closeButton);

    setStyleSheet(QStringLiteral(
        "QToolButton { border: none; background: transparent; padding: 0px; }"
        "QToolButton:hover { background: rgba(127, 127, 127, 60); }"
        "QToolButton#windowCloseButton:hover { background: #c42b1c; color: white; }"));
}

void TitleBar::setDocumentName(const QString &name)
{
    m_documentName->setText(name);
    m_documentName->setToolTip(name);
}

QString TitleBar::documentName() const
{
    return m_documentName->text();
}

void TitleBar::setMaximized(bool maximized)
{
    m_maximizeButton->setText(maximized ? QStringLiteral("❐") : QStringLiteral("□"));
    m_maximizeButton->setToolTip(maximized ? QStringLiteral("Restore") : QStringLiteral("Maximize"));
}

void TitleBar::paintEvent(QPaintEvent *event)
{
    Q_UNUSED(event);
    QPainter painter(this);
    painter.fillRect(rect(), palette().color(QPalette::Window));
    painter.setPen(palette().color(QPalette::Mid));
    painter.drawLine(0, height() - 1, width() - 1, height() - 1);
}

void TitleBar::mousePressEvent(QMouseEvent *event)
{
    if (event->button() == Qt::LeftButton) {
        // The move is started on the first movement, not on the press: the press is also the first
        // half of the double-click that zooms the window.
        m_pressGlobal = event->globalPosition().toPoint();
        m_armed = true;
        m_dragging = false;
        event->accept();
        return;
    }
    QWidget::mousePressEvent(event);
}

void TitleBar::mouseMoveEvent(QMouseEvent *event)
{
    if (!m_armed || !(event->buttons() & Qt::LeftButton)) {
        QWidget::mouseMoveEvent(event);
        return;
    }
    const QPoint globalPoint = event->globalPosition().toPoint();
    if (!m_dragging) {
        if ((globalPoint - m_pressGlobal).manhattanLength() < QApplication::startDragDistance())
            return;
        // Ask the window manager first: that keeps the native drag, including its snap behavior.
        // Where the platform cannot do it (the offscreen platform, for one), the window is moved
        // by hand.
        QWindow *handle = window()->windowHandle();
        if (handle && handle->startSystemMove()) {
            m_armed = false;
            return;
        }
        m_dragging = true;
        m_dragOffset = m_pressGlobal - window()->frameGeometry().topLeft();
    }
    window()->move(globalPoint - m_dragOffset);
    event->accept();
}

void TitleBar::mouseReleaseEvent(QMouseEvent *event)
{
    m_armed = false;
    m_dragging = false;
    QWidget::mouseReleaseEvent(event);
}

void TitleBar::mouseDoubleClickEvent(QMouseEvent *event)
{
    if (event->button() != Qt::LeftButton) {
        QWidget::mouseDoubleClickEvent(event);
        return;
    }
    m_armed = false;
    m_dragging = false;
    // The double-click zooms, as the original's title bar does: maximized back to normal, and
    // normal to maximized.
    QWidget *target = window();
    if (target->isMaximized() || target->isFullScreen())
        target->showNormal();
    else
        target->showMaximized();
    event->accept();
}
