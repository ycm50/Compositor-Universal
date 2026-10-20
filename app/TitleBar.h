#pragma once
//
// The window's own title bar. The main window is frameless, so this strip stands in for the
// system title bar: it names the app and the open document, holds the minimize, zoom and close
// buttons, and takes the two gestures the original's title bar has — dragging moves the window,
// and a double-click zooms it.

#include <QPoint>
#include <QString>
#include <QWidget>

class QLabel;
class QToolButton;

class TitleBar : public QWidget {
    Q_OBJECT

public:
    explicit TitleBar(QWidget *parent = nullptr);

    /// The document the window is showing, or empty when nothing is open.
    void setDocumentName(const QString &name);
    QString documentName() const;
    /// Keeps the zoom button's glyph and tooltip in step with the window's state.
    void setMaximized(bool maximized);

signals:
    void minimizeRequested();
    /// Asks for the window to switch between maximized and its normal size.
    void maximizeRequested();
    void closeRequested();

protected:
    void mousePressEvent(QMouseEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
    void mouseReleaseEvent(QMouseEvent *event) override;
    void mouseDoubleClickEvent(QMouseEvent *event) override;
    void paintEvent(QPaintEvent *event) override;

private:
    QLabel *m_appName = nullptr;
    QLabel *m_documentName = nullptr;
    QToolButton *m_minimizeButton = nullptr;
    QToolButton *m_maximizeButton = nullptr;
    QToolButton *m_closeButton = nullptr;

    /// Where the press that may become a drag started, and how far the window's corner sat from
    /// the pointer when the drag began. `m_armed` is a press that has not moved yet; `m_dragging`
    /// is a manual move, used only where the platform will not start one for us.
    QPoint m_pressGlobal;
    QPoint m_dragOffset;
    bool m_armed = false;
    bool m_dragging = false;
};
