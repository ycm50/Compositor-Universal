#include "CommandPalette.h"

#include "Search.h"
#include "Ui.h"

#include <QAction>
#include <QKeyEvent>
#include <QLineEdit>
#include <QListWidget>
#include <QVBoxLayout>
#include <QVariant>

CommandPalette::CommandPalette(QVector<QAction *> actions, QWidget *parent)
    : QDialog(parent)
    , m_actions(std::move(actions))
{
    setWindowTitle(ui::text("Search Commands"));
    setModal(true);
    resize(520, 420);

    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(8, 8, 8, 8);
    m_query = new QLineEdit(this);
    m_query->setPlaceholderText(ui::text("Type a command, a shortcut, or a tool"));
    layout->addWidget(m_query);
    m_list = new QListWidget(this);
    m_list->setAlternatingRowColors(true);
    layout->addWidget(m_list, 1);

    connect(m_query, &QLineEdit::textChanged, this, [this](const QString &text) { refilter(text); });
    connect(m_list, &QListWidget::itemActivated, this, [this] {
        if (QAction *action = currentAction()) {
            accept();
            action->trigger();
        }
    });
    refilter(QString());
    m_query->setFocus();
}

QString CommandPalette::labelFor(const QAction *action)
{
    QString text = action->text();
    text.remove(QLatin1Char('&'));
    const QKeySequence shortcut = action->shortcut();
    if (!shortcut.isEmpty())
        text += QStringLiteral("    ") + shortcut.toString(QKeySequence::NativeText);
    return text;
}

void CommandPalette::refilter(const QString &query)
{
    m_list->clear();
    QVector<QAction *> candidates;
    QVector<QString> labels;
    for (QAction *action : std::as_const(m_actions)) {
        if (!action || !action->isEnabled())
            continue;
        const QString label = labelFor(action);
        if (label.trimmed().isEmpty())
            continue;
        candidates.push_back(action);
        labels.push_back(label);
    }
    const QVector<int> ranked = comp::rankedMatches(QStringView(query), labels);
    for (int index : ranked) {
        auto *item = new QListWidgetItem(labels.at(index));
        item->setData(Qt::UserRole, QVariant::fromValue<void *>(candidates.at(index)));
        m_list->addItem(item);
    }
    if (m_list->count() > 0)
        m_list->setCurrentRow(0);
}

QAction *CommandPalette::currentAction() const
{
    const QListWidgetItem *item = m_list->currentItem();
    if (!item)
        return nullptr;
    return static_cast<QAction *>(item->data(Qt::UserRole).value<void *>());
}

void CommandPalette::keyPressEvent(QKeyEvent *event)
{
    if (event->key() == Qt::Key_Down || event->key() == Qt::Key_Up) {
        // The list keeps focus behaviour simple: arrows move the selection from anywhere.
        const int row = m_list->currentRow();
        const int next = event->key() == Qt::Key_Down ? row + 1 : row - 1;
        if (next >= 0 && next < m_list->count())
            m_list->setCurrentRow(next);
        event->accept();
        return;
    }
    if ((event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter)) {
        if (QAction *action = currentAction()) {
            accept();
            action->trigger();
        }
        event->accept();
        return;
    }
    QDialog::keyPressEvent(event);
}