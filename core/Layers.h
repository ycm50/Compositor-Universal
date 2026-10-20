#pragma once
//
// Layer management: adding, duplicating, deleting, renaming, reordering, merging and
// flattening. Every function keeps the manifest's rules intact — a folder's contents stay a
// contiguous run right after it, and an only-child's parent is a real folder.
//
// Merging composites through `Compositor`, so a merged pair looks exactly like the two layers
// did on the canvas: masks, effects, blend modes and all.

#include "CompPackage.h"

#include <QString>

namespace comp {

/// `base`, or `base 2`, `base 3`…: whichever no layer in `manifest` is already called.
QString uniqueLayerName(const Manifest &manifest, const QString &base);

/// A new, empty raster layer the size of the canvas, on top of `above` (or of its folder).
LayerRecord &addBlankLayer(Project &project, const QString &name, QUuid parent = QUuid());

/// A layer holding the given pixels, placed at `origin` in document pixels.
LayerRecord &addRasterLayer(Project &project, const QString &name, const QImage &pixels, QPointF origin,
                            QUuid parent = QUuid());

/// Loads an image file as a new layer, at the top of the stack and at the document origin.
LayerRecord *addImageLayer(Project &project, const QString &path, QString *reason = nullptr);

/// A copy right above the original, with its pixels, mask and placement.
QUuid duplicateLayer(Project &project, QUuid id);

/// Removes the layer, and a folder's contents with it. False when nothing matched.
bool deleteLayer(Project &project, QUuid id);

bool renameLayer(Project &project, QUuid id, const QString &name);

/// Moves `id` to sit inside `newParent`, just above `aboveID` (or at the bottom when null).
bool moveLayer(Project &project, QUuid id, QUuid newParent, QUuid aboveID = QUuid());

/// Merges `id` into the layer below it in the same folder. False when there is nothing below.
bool mergeDown(Project &project, QUuid id, QString *reason = nullptr);

/// Puts the layers in `order` (bottom first) with `parents` as the nesting, refusing an order the
/// manifest rules do not allow (a folder must come before its contents).
bool applyLayerOrder(Project &project, const QVector<QUuid> &order, const QHash<QUuid, QUuid> &parents,
                     QString *reason = nullptr);

/// Flattens everything into one raster layer, as Image > Flatten does.
bool flatten(Project &project, QString *reason = nullptr);

/// Replaces a folder with one raster layer holding what the folder looked like, as Layer > Merge
/// Group does. The folder's opacity, blend mode and mask move onto the merged layer, which takes
/// the folder's place and parent.
bool mergeGroup(Project &project, QUuid id, QString *reason = nullptr);

/// Wraps the given layers in a new folder, as Layer > Group Layers does. A layer whose parent is also
/// in the set comes in with its folder rather than being moved twice, so `[folder, its child, sibling]`
/// gives a folder holding the folder and the sibling in their stacking order. Layers from different
/// folders are grouped in their nearest common parent, and an empty set makes an empty folder there.
/// The wrapper takes the place of the lowest member and is returned.
LayerRecord &groupLayers(Project &project, const QVector<QUuid> &ids);

/// Adds another project's layers to this one inside a new folder, which is what importing a file into
/// a canvas that already has work does rather than throwing that work away. The imported layers keep
/// their own transforms, pixels, masks and depth. False when there is nothing to add.
bool appendProjectAsGroup(Project &target, const Project &imported, const QString &name);

} // namespace comp
