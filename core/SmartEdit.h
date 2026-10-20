#pragma once
//
// A filter edit held as a preview, the way the original's smart edits work: the layer is not
// touched until the edit is committed, and cancelling costs nothing because there is nothing to
// undo. Content-Aware Fill is the one that shows the model off, rebuilding what a selection covers
// from the pixels around it.

#include "Filters.h"
#include "Selection.h"
#include "Types.h"

#include <QImage>
#include <QString>

namespace comp {

class SmartEdit {
public:
    /// Starts an edit of `layerPixels`. When `kind` is Content-Aware Fill the selection, mapped
    /// into the layer's own grid through `placement`, is what gets rebuilt. Refuses with a reason
    /// and leaves the layer alone when there is nothing to work on.
    bool begin(const QImage &layerPixels, FilterKind kind, const FilterSettings &settings,
               const Selection &selection, const Transform &placement, QString *reason = nullptr);

    bool isActive() const { return m_active; }
    bool hasPreview() const { return !m_preview.isNull(); }
    QString error() const { return m_error; }
    /// The layer as it was when the edit began, so a preview can be taken back off the screen.
    const QImage &original() const { return m_original; }
    const QImage &preview() const { return m_preview; }

    /// Writes the preview into the layer, in the layer's own format. False when there is no
    /// preview; the layer is then unchanged.
    bool commit(QImage &layerPixels);

    /// Drops the preview. The layer was never touched, so there is nothing else to do.
    void cancel();

private:
    bool m_active = false;
    QString m_error;
    QImage m_original; // premultiplied copy the edit started from
    QImage m_preview;  // premultiplied result
    QImage m_hole;     // what the edit rebuilds, in the layer grid
};

} // namespace comp
