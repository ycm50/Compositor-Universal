#pragma once
//
// Undo and redo: whole-document snapshots.
//
// A snapshot is the manifest plus the pixels it refers to. QImage shares its buffer until
// something writes to it, so a snapshot of a document whose layers were not touched costs a
// few pointers, and a filter that rewrote one layer costs one layer's pixels.
//
// The original keeps an undo stack too, with the same granularity: one entry per edit, named
// after the edit ("Undo Brush Stroke"). History is session-only there, and here.

#include "CompPackage.h"

#include <QString>
#include <QVector>

namespace comp {

class History {
public:
    /// `budget` caps the pixels kept, in megapixels, so a long session cannot eat the machine.
    explicit History(const Project &document, int budgetMegapixels = 512);

    /// Records the document as it stands after an edit named `name`.
    void push(const Project &document, const QString &name);

    /// Forgets everything and starts again from `document` (opening a project).
    void reset(const Project &document);

    bool canUndo() const { return m_index > 0; }
    bool canRedo() const { return m_index + 1 < m_states.size(); }
    /// The edit that undo would take back, or redo would put back. Empty when there is none.
    QString undoName() const;
    QString redoName() const;

    /// Restores the neighbouring snapshot into `document`. False when there is none.
    bool undo(Project &document);
    bool redo(Project &document);

    int depth() const { return m_states.size(); }
    int position() const { return m_index; }

private:
    struct State {
        Manifest manifest;
        QHash<QUuid, QImage> images;
        QHash<QUuid, QImage> masks;
        QString name;
    };

    State snapshot(const Project &document, const QString &name) const;
    void restore(const State &state, Project &document) const;
    qint64 pixelsOf(const State &state) const;
    void trim();

    QVector<State> m_states;
    int m_index = 0;
    qint64 m_budgetPixels = 0;
};

} // namespace comp
