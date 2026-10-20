#pragma once
//
// Copying layers out of one document and into another.
//
// The clipboard holds records with their pixels and masks, keyed by the ids they had in the
// document they came from; pasting gives them fresh ids so the same clipboard can be pasted twice,
// or into a document already holding the original.

#include "CompPackage.h"

#include <QHash>
#include <QImage>
#include <QVector>

namespace comp {

struct LayerClipboard {
    QVector<LayerRecord> layers; // in the source document's order
    QHash<QUuid, QImage> images;
    QHash<QUuid, QImage> masks;

    bool isEmpty() const { return layers.isEmpty(); }
    void clear();
};

/// Copies the layers, and a folder's contents with it. Clipped layers keep pointing at their base
/// when the base came along too, and are unclipped when it did not.
LayerClipboard copyLayers(const Project &project, const QVector<QUuid> &ids);

/// Adds the clipboard's layers to `project`, inside `parent`, and returns their new ids — top
/// layer last, as the rest of the manifest is ordered. `centre` moves the whole paste so its middle
/// lands on the canvas's middle, which is what a paste aimed at another document does: a layer copied
/// out of a 4000 × 4000 project lands in the middle of a 200 × 200 one rather than hanging off it.
QVector<QUuid> pasteLayers(Project &project, const LayerClipboard &clipboard, QUuid parent = QUuid(),
                           bool centre = false);

/// A new document holding just these layers, its canvas the size of what they cover: dropping a layer
/// into a new tab makes that tab its own size with the layer filling it. Nil when the clipboard is
/// empty.
std::optional<Project> newProjectFromLayers(const LayerClipboard &clipboard);

} // namespace comp
