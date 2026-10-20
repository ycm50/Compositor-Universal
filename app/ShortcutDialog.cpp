#include "ShortcutDialog.h"

#include <QDialogButtonBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QKeySequenceEdit>
#include <QMessageBox>
#include <QPushButton>
#include <QTreeWidget>
#include <QVBoxLayout>

namespace {

constexpr int kIdRole = Qt::UserRole;

QString keyText(const QKeySequence &key)
{
    return key.isEmpty() ? QStringLiteral("—") : key.toString(QKeySequence::NativeText);
}

} // namespace

ShortcutDialog::ShortcutDialog(const comp::ShortcutMap &map, QWidget *parent)
    : QDialog(parent)
    , m_map(map)
{
    setWindowTitle(QStringLiteral("Keyboard Shortcuts"));
    resize(560, 620);

    auto *layout = new QVBoxLayout(this);
    m_tree = new QTreeWidget(this);
    m_tree->setHeaderLabels({QStringLiteral("Command"), QStringLiteral("Shortcut")});
    m_tree->setRootIsDecorated(true);
    m_tree->setUniformRowHeights(true);
    m_tree->header()->setStretchLastSection(false);
    m_tree->header()->setSectionResizeMode(0, QHeaderView::Stretch);
    m_tree->header()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
    layout->addWidget(m_tree, 1);

    auto *buttons = new QHBoxLayout;
    auto *edit = new QPushButton(QStringLiteral("Change…"), this);
    auto *resetOne = new QPushButton(QStringLiteral("Reset Selected"), this);
    auto *resetEvery = new QPushButton(QStringLiteral("Reset All"), this);
    buttons->addWidget(edit);
    buttons->addWidget(resetOne);
    buttons->addWidget(resetEvery);
    buttons->addStretch(1);
    layout->addLayout(buttons);

    auto *dialogButtons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    layout->addWidget(dialogButtons);

    connect(dialogButtons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(dialogButtons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    connect(edit, &QPushButton::clicked, this, [this] {
        if (m_tree->currentItem() && m_tree->currentItem()->parent())
            editItem(m_tree->currentItem());
    });
    connect(m_tree, &QTreeWidget::itemActivated, this, [this](QTreeWidgetItem *item, int) {
        if (item && item->parent())
            editItem(item);
    });
    connect(resetOne, &QPushButton::clicked, this, [this] { resetSelected(); });
    connect(resetEvery, &QPushButton::clicked, this, [this] { resetAll(); });

    populate();
}

void ShortcutDialog::populate()
{
    m_tree->clear();
    QHash<QString, QTreeWidgetItem *> groups;
    for (const comp::Shortcut &shortcut : comp::ShortcutMap::catalog()) {
        QTreeWidgetItem *group = groups.value(shortcut.group);
        if (!group) {
            group = new QTreeWidgetItem(m_tree, {shortcut.group});
            groups.insert(shortcut.group, group);
        }
        auto *item = new QTreeWidgetItem(group, {shortcut.title, keyText(m_map.key(shortcut.id))});
        item->setData(0, kIdRole, shortcut.id);
        if (m_map.isCustomised(shortcut.id))
            item->setForeground(1, QBrush(QColor(30, 110, 200)));
    }
    m_tree->expandAll();
}

void ShortcutDialog::refreshRow(QTreeWidgetItem *item)
{
    const QString id = item->data(0, kIdRole).toString();
    item->setText(1, keyText(m_map.key(id)));
    item->setForeground(1, m_map.isCustomised(id) ? QBrush(QColor(30, 110, 200)) : QBrush());
}

void ShortcutDialog::editItem(QTreeWidgetItem *item)
{
    const QString id = item->data(0, kIdRole).toString();

    QDialog editor(this);
    editor.setWindowTitle(QStringLiteral("Shortcut for %1").arg(item->text(0)));
    auto *layout = new QVBoxLayout(&editor);
    auto *sequence = new QKeySequenceEdit(m_map.key(id), &editor);
    layout->addWidget(sequence);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &editor);
    layout->addWidget(buttons);
    connect(buttons, &QDialogButtonBox::accepted, &editor, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &editor, &QDialog::reject);
    if (editor.exec() != QDialog::Accepted)
        return;

    // A sequence editor can capture up to four chords; only the first is used, as menus do.
    const QKeySequence pressed = sequence->keySequence();
    const QKeySequence single = pressed.isEmpty() ? QKeySequence() : QKeySequence(pressed[0]);
    QString reason;
    if (!m_map.assign(id, single, &reason)) {
        QMessageBox::warning(this, QStringLiteral("Keyboard Shortcuts"), reason);
        return;
    }
    refreshRow(item);
}

void ShortcutDialog::resetSelected()
{
    QTreeWidgetItem *item = m_tree->currentItem();
    if (!item || !item->parent())
        return;
    m_map.reset(item->data(0, kIdRole).toString());
    refreshRow(item);
}

void ShortcutDialog::resetAll()
{
    m_map.resetAll();
    populate();
}
