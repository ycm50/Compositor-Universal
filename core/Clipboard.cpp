#include "Clipboard.h"

#include "Layers.h"

#include <QSet>

namespace comp {
namespace {

/// The layers asked for, plus everything inside a folder among them, in document order.
QVector<QUuid> withContents(const Project &project, const QVector<QUuid> &ids)
{
    QSet<QUuid> wanted;
    for (const QUuid &id : ids) {
        for (const LayerRecord &layer : project.manifest.layers) {
            if (layer.id == id)
                wanted.insert(id);
        }
    }
    bool grew = true;
    while (grew) {
        grew = false;
        for (const LayerRecord &layer : project.manifest.layers) {
            if (!wanted.contains(layer.id) && wanted.contains(layer.parentID)) {
                wanted.insert(layer.id);
                grew = true;
            }
        }
    }
    QVector<QUuid> ordered;
    for (const LayerRecord &layer : project.manifest.layers) {
        if (wanted.contains(layer.id))
            ordered.push_back(layer.id);
    }
    return ordered;
}

} // namespace

void LayerClipboard::clear()
{
    layers.clear();
    images.clear();
    masks.clear();
}

LayerClipboard copyLayers(const Project &project, const QVector<QUuid> &ids)
{
    LayerClipboard clipboard;
    const QVector<QUuid> ordered = withContents(project, ids);
    if (ordered.isEmpty())
        return clipboard;

    const QSet<QUuid> present(ordered.begin(), ordered.end());
    for (const LayerRecord &layer : project.manifest.layers) {
        if (!present.contains(layer.id))
            continue;
        LayerRecord copied = layer;
        // Everything outside the copied set becomes top level; a clip whose base stayed behind is
        // released rather than left naming a layer that is not there.
        if (!present.contains(copied.parentID))
            copied.parentID = QUuid();
        if (!copied.maskSourceID.isNull() && !present.contains(copied.maskSourceID))
            copied.maskSourceID = QUuid();
        clipboard.layers.push_back(copied);
        if (const auto image = project.images.constFind(layer.id); image != project.images.constEnd())
            clipboard.images.insert(layer.id, *image);
        if (const auto mask = project.masks.constFind(layer.id); mask != project.masks.constEnd())
            clipboard.masks.insert(layer.id, *mask);
    }
    return clipboard;
}

QVector<QUuid> pasteLayers(Project &project, const LayerClipboard &clipboard, QUuid parent, bool centre)
{
    QVector<QUuid> pasted;
    if (clipboard.isEmpty())
        return pasted;

    // New ids, and a map from the old ones so parents and clips still point inside the paste.
    QHash<QUuid, QUuid> remapped;
    for (const LayerRecord &layer : clipboard.layers)
        remapped.insert(layer.id, QUuid::createUuid());

    // Where the paste starts: after the last child of `parent`, or at the top of the document.
    int insertAt = int(project.manifest.layers.size());
    if (!parent.isNull()) {
        for (int index = 0; index < project.manifest.layers.size(); ++index) {
            if (project.manifest.layers[index].id == parent)
                insertAt = index + 1;
        }
        for (int index = 0; index < project.manifest.layers.size(); ++index) {
            if (project.manifest.layers[index].parentID == parent && index >= insertAt)
                insertAt = index + 1;
        }
    }

    for (const LayerRecord &source : clipboard.layers) {
        LayerRecord layer = source;
        layer.id = remapped.value(source.id);
        layer.parentID = source.parentID.isNull() ? parent : remapped.value(source.parentID, parent);
        layer.maskSourceID = source.maskSourceID.isNull() ? QUuid() : remapped.value(source.maskSourceID);
        layer.name = uniqueLayerName(project.manifest, source.name);
        if (!layer.imageFile.isEmpty()) {
            layer.imageFile = uuidString(layer.id) + QStringLiteral(".png");
            if (const auto image = clipboard.images.constFind(source.id); image != clipboard.images.constEnd())
                project.images.insert(layer.id, *image);
        }
        if (!layer.maskFile.isEmpty()) {
            layer.maskFile = uuidString(layer.id) + QStringLiteral(".mask.png");
            if (const auto mask = clipboard.masks.constFind(source.id); mask != clipboard.masks.constEnd())
                project.masks.insert(layer.id, *mask);
        }
        project.manifest.layers.insert(insertAt, layer);
        pasted.push_back(layer.id);
        ++insertAt;
    }
    if (!pasted.isEmpty())
        project.manifest.activeLayerID = pasted.last();

    if (centre && !pasted.isEmpty()) {
        // Aimed at another document: the paste's own middle goes to the canvas's middle, so a layer
        // from a much larger document does not land off the edge of a small one.
        QRectF covered;
        for (const LayerRecord &layer : project.manifest.layers) {
            if (!pasted.contains(layer.id))
                continue;
            covered = covered.isNull() ? layer.transform.documentBounds()
                                       : covered.united(layer.transform.documentBounds());
        }
        if (!covered.isNull()) {
            const QPointF shift(project.manifest.width / 2.0 - covered.center().x(),
                                project.manifest.height / 2.0 - covered.center().y());
            if (!shift.isNull()) {
                for (LayerRecord &layer : project.manifest.layers) {
                    if (!pasted.contains(layer.id))
                        continue;
                    layer.transform.origin += shift;
                    if (layer.maskPlacement)
                        layer.maskPlacement->origin += shift;
                }
            }
        }
    }
    return pasted;
}

std::optional<Project> newProjectFromLayers(const LayerClipboard &clipboard)
{
    if (clipboard.isEmpty())
        return std::nullopt;
    // What the layers cover decides the canvas, so the new document is exactly their size.
    QRectF covered;
    for (const LayerRecord &layer : clipboard.layers) {
        if (layer.isGroup)
            continue;
        covered = covered.isNull() ? layer.transform.documentBounds()
                                   : covered.united(layer.transform.documentBounds());
    }
    if (covered.isNull())
        return std::nullopt;

    Project project;
    project.manifest.documentID = QUuid::createUuid();
    project.manifest.width = std::max(1, int(std::lround(covered.width())));
    project.manifest.height = std::max(1, int(std::lround(covered.height())));
    project.manifest.layers.clear();
    pasteLayers(project, clipboard);
    // The paste keeps its own coordinates, so the covered corner is brought to the new origin.
    const QPointF shift(-covered.topLeft().x(), -covered.topLeft().y());
    if (!shift.isNull()) {
        for (LayerRecord &layer : project.manifest.layers) {
            layer.transform.origin += shift;
            if (layer.maskPlacement)
                layer.maskPlacement->origin += shift;
        }
    }
    return project;
}

} // namespace comp
