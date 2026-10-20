#include "Shortcuts.h"

#include <QJsonValue>

namespace comp {
namespace {

/// Photoshop's keys, as far as this build has commands for them.
const QVector<Shortcut> &defaultCatalog()
{
    static const QVector<Shortcut> catalog = {
        {QStringLiteral("file.new"), QStringLiteral("New Canvas"), QStringLiteral("Menus"),
         QKeySequence::New},
        {QStringLiteral("file.open"), QStringLiteral("Open Project"), QStringLiteral("Menus"),
         QKeySequence::Open},
        {QStringLiteral("file.save"), QStringLiteral("Save"), QStringLiteral("Menus"), QKeySequence::Save},
        {QStringLiteral("file.saveAs"), QStringLiteral("Save As"), QStringLiteral("Menus"),
         QKeySequence::SaveAs},
        {QStringLiteral("file.exportPng"), QStringLiteral("Export PNG"), QStringLiteral("Menus"),
         QKeySequence(QStringLiteral("Ctrl+Shift+E"))},
        {QStringLiteral("file.exportJpeg"), QStringLiteral("Export JPEG"), QStringLiteral("Menus"),
         QKeySequence(QStringLiteral("Ctrl+Alt+Shift+S"))},
        {QStringLiteral("edit.undo"), QStringLiteral("Undo"), QStringLiteral("Menus"), QKeySequence::Undo},
        {QStringLiteral("edit.redo"), QStringLiteral("Redo"), QStringLiteral("Menus"), QKeySequence::Redo},
        {QStringLiteral("edit.deselect"), QStringLiteral("Deselect"), QStringLiteral("Canvas & Layers"),
         QKeySequence(QStringLiteral("Ctrl+D"))},
        {QStringLiteral("edit.searchCommands"), QStringLiteral("Search Commands"), QStringLiteral("Menus"),
         QKeySequence(QStringLiteral("Ctrl+F"))},
        {QStringLiteral("view.zoomIn"), QStringLiteral("Zoom In"), QStringLiteral("Canvas & Layers"),
         QKeySequence::ZoomIn},
        {QStringLiteral("view.zoomOut"), QStringLiteral("Zoom Out"), QStringLiteral("Canvas & Layers"),
         QKeySequence::ZoomOut},
        {QStringLiteral("view.fit"), QStringLiteral("Fit Canvas"), QStringLiteral("Canvas & Layers"),
         QKeySequence(QStringLiteral("Ctrl+0"))},
        {QStringLiteral("view.actual"), QStringLiteral("Actual Pixels"), QStringLiteral("Canvas & Layers"),
         QKeySequence(QStringLiteral("Ctrl+1"))},
        {QStringLiteral("layer.new"), QStringLiteral("New Layer"), QStringLiteral("Canvas & Layers"),
         QKeySequence(QStringLiteral("Ctrl+Shift+N"))},
        {QStringLiteral("layer.duplicate"), QStringLiteral("Duplicate Layer"),
         QStringLiteral("Canvas & Layers"), QKeySequence(QStringLiteral("Ctrl+J"))},
        {QStringLiteral("layer.mergeDown"), QStringLiteral("Merge Down"), QStringLiteral("Canvas & Layers"),
         QKeySequence(QStringLiteral("Ctrl+E"))},
        {QStringLiteral("tool.marquee"), QStringLiteral("Rectangular Marquee"), QStringLiteral("Tools"),
         QKeySequence(QStringLiteral("M"))},
        {QStringLiteral("tool.ellipse"), QStringLiteral("Elliptical Marquee"), QStringLiteral("Tools"),
         QKeySequence(QStringLiteral("Shift+M"))},
        {QStringLiteral("tool.lasso"), QStringLiteral("Lasso"), QStringLiteral("Tools"),
         QKeySequence(QStringLiteral("L"))},
        {QStringLiteral("tool.polygon"), QStringLiteral("Polygonal Lasso"), QStringLiteral("Tools"),
         QKeySequence(QStringLiteral("Shift+L"))},
        {QStringLiteral("tool.move"), QStringLiteral("Move"), QStringLiteral("Tools"),
         QKeySequence(QStringLiteral("V"))},
        {QStringLiteral("tool.wand"), QStringLiteral("Magic Wand"), QStringLiteral("Tools"),
         QKeySequence(QStringLiteral("W"))},
        {QStringLiteral("tool.brush"), QStringLiteral("Brush"), QStringLiteral("Tools"),
         QKeySequence(QStringLiteral("B"))},
        {QStringLiteral("tool.eyedropper"), QStringLiteral("Eyedropper"), QStringLiteral("Tools"),
         QKeySequence(QStringLiteral("I"))},
        {QStringLiteral("tool.zoom"), QStringLiteral("Zoom"), QStringLiteral("Tools"),
         QKeySequence(QStringLiteral("Z"))},
        {QStringLiteral("tool.hand"), QStringLiteral("Hand"), QStringLiteral("Tools"),
         QKeySequence(QStringLiteral("H"))},
    };
    return catalog;
}

} // namespace

ShortcutMap::ShortcutMap() = default;

const QVector<Shortcut> &ShortcutMap::catalog()
{
    return defaultCatalog();
}

QKeySequence ShortcutMap::key(const QString &id) const
{
    if (const auto found = m_overrides.constFind(id); found != m_overrides.constEnd())
        return *found;
    for (const Shortcut &shortcut : catalog()) {
        if (shortcut.id == id)
            return shortcut.defaultKey;
    }
    return {};
}

bool ShortcutMap::isCustomised(const QString &id) const
{
    const auto found = m_overrides.constFind(id);
    if (found == m_overrides.constEnd())
        return false;
    // Compared with the catalogue's own key: asking `key()` would read the override back.
    for (const Shortcut &shortcut : catalog()) {
        if (shortcut.id == id)
            return *found != shortcut.defaultKey;
    }
    return true;
}

bool ShortcutMap::assign(const QString &id, const QKeySequence &key, QString *reason)
{
    bool known = false;
    for (const Shortcut &shortcut : catalog()) {
        if (shortcut.id == id) {
            known = true;
            break;
        }
    }
    if (!known) {
        if (reason)
            *reason = QStringLiteral("There is no command called “%1”.").arg(id);
        return false;
    }
    if (!key.isEmpty()) {
        // A key can only run one command: say which one already has it.
        for (const Shortcut &shortcut : catalog()) {
            if (shortcut.id == id)
                continue;
            if (this->key(shortcut.id) == key) {
                if (reason)
                    *reason = QStringLiteral("%1 is already used by “%2”.")
                                  .arg(key.toString(QKeySequence::NativeText), shortcut.title);
                return false;
            }
        }
    }
    m_overrides.insert(id, key);
    return true;
}

void ShortcutMap::reset(const QString &id)
{
    m_overrides.remove(id);
}

void ShortcutMap::resetAll()
{
    m_overrides.clear();
}

QJsonObject ShortcutMap::toJson() const
{
    QJsonObject json;
    for (auto it = m_overrides.constBegin(); it != m_overrides.constEnd(); ++it)
        json.insert(it.key(), it.value().toString(QKeySequence::PortableText));
    return json;
}

void ShortcutMap::fromJson(const QJsonObject &json)
{
    m_overrides.clear();
    for (auto it = json.constBegin(); it != json.constEnd(); ++it) {
        if (!it.value().isString())
            continue;
        const QKeySequence key(it.value().toString());
        if (!key.isEmpty())
            m_overrides.insert(it.key(), key);
    }
}

} // namespace comp
