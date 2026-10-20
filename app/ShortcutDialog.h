#pragma once
//
// Edit > Keyboard Shortcuts: every command with its key, grouped, editable in place.
//
// The dialog edits a copy of the map: Cancel leaves the person's keys as they were.

#include "Shortcuts.h"

#include <QDialog>

class QTreeWidget;
class QTreeWidgetItem;

class ShortcutDialog : public QDialog {
    Q_OBJECT

public:
    explicit ShortcutDialog(const comp::ShortcutMap &map, QWidget *parent = nullptr);

    /// The map as edited, once the dialog is accepted.
    comp::ShortcutMap result() const { return m_map; }

private:
    void populate();
    void editItem(QTreeWidgetItem *item);
    void resetSelected();
    void resetAll();
    void refreshRow(QTreeWidgetItem *item);

    comp::ShortcutMap m_map;
    QTreeWidget *m_tree = nullptr;
};
