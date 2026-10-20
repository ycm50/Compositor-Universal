#include "History.h"

#include <algorithm>

namespace comp {

History::History(const Project &document, int budgetMegapixels)
    : m_budgetPixels(qint64(std::max(1, budgetMegapixels)) * 1'000'000)
{
    reset(document);
}

History::State History::snapshot(const Project &document, const QString &name) const
{
    State state;
    state.manifest = document.manifest;
    state.images = document.images;
    state.masks = document.masks;
    state.name = name;
    return state;
}

void History::restore(const State &state, Project &document) const
{
    document.manifest = state.manifest;
    document.images = state.images;
    document.masks = state.masks;
}

qint64 History::pixelsOf(const State &state) const
{
    qint64 pixels = 0;
    for (const QImage &image : state.images)
        pixels += qint64(image.width()) * image.height();
    for (const QImage &image : state.masks)
        pixels += qint64(image.width()) * image.height();
    return pixels;
}

void History::reset(const Project &document)
{
    m_states.clear();
    m_states.push_back(snapshot(document, QString()));
    m_index = 0;
}

void History::push(const Project &document, const QString &name)
{
    // A new edit after undoing drops what could have been redone.
    while (m_states.size() > m_index + 1)
        m_states.removeLast();
    m_states.push_back(snapshot(document, name));
    m_index = m_states.size() - 1;
    trim();
}

QString History::undoName() const
{
    if (!canUndo())
        return {};
    return m_states.at(m_index).name;
}

QString History::redoName() const
{
    if (!canRedo())
        return {};
    return m_states.at(m_index + 1).name;
}

bool History::undo(Project &document)
{
    if (!canUndo())
        return false;
    --m_index;
    restore(m_states.at(m_index), document);
    return true;
}

bool History::redo(Project &document)
{
    if (!canRedo())
        return false;
    ++m_index;
    restore(m_states.at(m_index), document);
    return true;
}

void History::trim()
{
    // Oldest states go first, and the newest two always stay: undo has to be able to step back
    // at least once, even when a single snapshot is bigger than the whole budget.
    while (m_states.size() > 2) {
        qint64 total = 0;
        for (const State &state : m_states)
            total += pixelsOf(state);
        if (total <= m_budgetPixels)
            break;
        m_states.removeFirst();
        m_index = std::max(0, m_index - 1);
    }
}

} // namespace comp
