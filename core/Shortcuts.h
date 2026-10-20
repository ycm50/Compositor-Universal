#pragma once
//
// Keyboard shortcuts: one catalog of every command that can have a key, the keys Photoshop
// gives them, and whatever the person has changed them to.
//
// The map is the source of truth; the menus ask it for their keys instead of hard-coding
// them, so remapping a command in the shortcuts dialog changes the menu too.

#include <QHash>
#include <QJsonObject>
#include <QKeySequence>
#include <QString>
#include <QVector>

namespace comp {

struct Shortcut {
    QString id;    // stable, saved in the preferences
    QString title; // what the dialog lists
    QString group; // Menus, Tools, Canvas & Layers…
    QKeySequence defaultKey;
};

class ShortcutMap {
public:
    ShortcutMap();

    /// Every command that can be assigned a key, in menu order.
    static const QVector<Shortcut> &catalog();

    /// The key in force: the person's choice, or the default.
    QKeySequence key(const QString &id) const;
    bool isCustomised(const QString &id) const;

    /// Assigns a key. An empty sequence clears the binding. Refuses a key already taken by
    /// another command, naming it in `reason`.
    bool assign(const QString &id, const QKeySequence &key, QString *reason = nullptr);

    /// Returns one command, or all of them, to their defaults.
    void reset(const QString &id);
    void resetAll();

    QJsonObject toJson() const;
    void fromJson(const QJsonObject &json);

private:
    QHash<QString, QKeySequence> m_overrides;
};

} // namespace comp
