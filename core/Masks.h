#pragma once
//
// Layer masks: the raster mask a layer carries, as the compositor already honours it.
//
// Adding one, inverting it, baking it into the pixels and turning it off are all edits to the
// manifest plus one grayscale image, so they stay cheap and undoable like any other edit.

#include "CompPackage.h"
#include "Selection.h"

#include <QString>

namespace comp {

/// Gives the layer a mask the size of its pixels, white (nothing hidden). With `fromSelection`
/// the selection's coverage becomes the mask instead, mapped into the layer's own grid.
bool addMask(Project &project, QUuid layerId, bool fromSelection, const Selection *selection,
             QString *reason = nullptr);

bool deleteMask(Project &project, QUuid layerId);

/// White becomes black and black white; gray is mirrored around the middle.
bool invertMask(Project &project, QUuid layerId);

/// Multiplies the layer's alpha by its mask, then removes the mask: the pixels now carry what
/// the mask used to hide.
bool applyMask(Project &project, QUuid layerId);

bool setMaskEnabled(Project &project, QUuid layerId, bool enabled);

/// Links the mask to its layer or lets it stand on its own, as clicking the chain between the layer
/// and mask thumbnails does. A linked mask has no placement of its own and so moves with the layer;
/// unlinking gives it the placement the layer has now, which is where it will stay while the layer
/// moves on. False when the layer has no mask.
bool setMaskLinked(Project &project, QUuid layerId, bool linked);

/// The mask's pixels, for painting on, or null when the layer has none.
QImage *maskFor(Project &project, QUuid layerId);

/// Whether the brush may paint: a folder, a hidden layer or a disabled mask refuses it, which is
/// what the original's session does rather than quietly painting something nobody can see. Painting
/// on a mask also needs the layer to have one.
bool canPaintOn(const Project &project, QUuid layerId, bool onMask);

/// True when the layer carries a mask that could be shown on its own.
bool hasMask(const Project &project, QUuid layerId);

/// The layer's mask as the canvas shows it alone: the document, in gray, white where the layer shows
/// and black where the mask hides it. Nil when there is no mask to show. This is Photoshop's
/// option-click on a mask thumbnail.
std::optional<QImage> maskAloneImage(const Project &project, QUuid layerId);

/// Softens the mask's edge with a separable Gaussian of the given radius, in mask pixels.
bool blurMask(Project &project, QUuid layerId, double radius, QString *reason = nullptr);

/// Loads the mask as a selection, the way Layer > Select Mask does: white is selected, black is
/// not, and the gray between becomes partial coverage. The result is in document space.
std::optional<Selection> selectionFromMask(const Project &project, QUuid layerId);

} // namespace comp
