#pragma once
//
// Search Commands: every menu command in one list, filtered as you type, run with Return —
// the counterpart of the original's ⌘F palette.

#include <QDialog>
#include <QVector>

class QAction;
class QLineEdit;
class QListWidget;

class CommandPalette : public QDialog {
    Q_OBJECT

public:
    explicit CommandPalette(QVector<QAction *> actions, QWidget *parent = nullptr);

    /// The action the palette would run: what Return does.
    QAction *currentAction() const;

protected:
    void keyPressEvent(QKeyEvent *event) override;

private:
    void refilter(const QString &query);
    static QString labelFor(const QAction *action);

    QVector<QAction *> m_actions;
    QLineEdit *m_query = nullptr;
    QListWidget *m_list = nullptr;
};
