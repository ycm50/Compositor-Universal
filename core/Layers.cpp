#include "Layers.h"

#include <QPainter>

#include "DeepLayer.h"
#include "Raw.h"

#include "Compositor.h"

#include <QFileInfo>

#include <QImageReader>
#include <QRect>

#include <algorithm>

namespace comp {
namespace {

/// The adjustment an adjustment layer carries, when that is what the layer is.
std::optional<Adjustment> layerAdjustment(const LayerRecord &layer)
{
    const QJsonValue value = layer.passthrough.value(QStringLiteral("adjustment"));
    if (!value.isObject())
        return std::nullopt;
    return adjustmentFromJson(value.toObject());
}

QString uniqueName(const Manifest &manifest, const QString &base)
{
    return uniqueLayerName(manifest, base);
}

/// Where a new child of `parent` belongs: right after the parent's last existing child, or
/// right after the parent itself when it has none.
int insertIndexFor(const Manifest &manifest, QUuid parent, QUuid above = QUuid())
{
    if (!above.isNull()) {
        for (int i = 0; i < manifest.layers.size(); ++i) {
            if (manifest.layers[i].id == above)
                return i + 1;
        }
    }
    if (parent.isNull())
        return int(manifest.layers.size());
    int parentIndex = -1;
    for (int i = 0; i < manifest.layers.size(); ++i) {
        if (manifest.layers[i].id == parent) {
            parentIndex = i;
            break;
        }
    }
    if (parentIndex < 0)
        return int(manifest.layers.size());
    int last = parentIndex;
    for (int i = parentIndex + 1; i < manifest.layers.size(); ++i) {
        if (manifest.layers[i].parentID == parent)
            last = i;
        else if (manifest.layers[i].parentID.isNull() || manifest.layers[i].parentID != parent)
            break;
    }
    return last + 1;
}

LayerRecord makeLayer(const Manifest &manifest, const QString &name, QUuid parent)
{
    LayerRecord layer;
    layer.id = QUuid::createUuid();
    layer.name = uniqueName(manifest, name);
    layer.parentID = parent;
    layer.transform.origin = QPointF(0, 0);
    layer.transform.size = QSizeF(manifest.width, manifest.height);
    return layer;
}

QImage composite(Project project, QRect *bounds, QString *reason, bool allVisible)
{
    // Only what is being merged is drawn, at the document's size, then cropped to what it
    // actually covers. Flatten keeps hidden layers hidden; merging a pair does not care.
    if (allVisible) {
        for (LayerRecord &layer : project.manifest.layers)
            layer.visible = true;
    }
    Compositor compositor(project);
    const QImage rendered = compositor.render();
    if (rendered.isNull()) {
        if (reason)
            *reason = QStringLiteral("The layers could not be composited.");
        return {};
    }
    int left = rendered.width(), top = rendered.height(), right = -1, bottom = -1;
    for (int y = 0; y < rendered.height(); ++y) {
        const uchar *line = rendered.constScanLine(y);
        for (int x = 0; x < rendered.width(); ++x) {
            if (line[x * 4 + 3] == 0)
                continue;
            left = std::min(left, x);
            right = std::max(right, x);
            top = std::min(top, y);
            bottom = std::max(bottom, y);
        }
    }
    if (right < 0) {
        if (bounds)
            *bounds = QRect(0, 0, 1, 1);
        return QImage(1, 1, QImage::Format_RGBA8888);
    }
    if (bounds)
        *bounds = QRect(QPoint(left, top), QPoint(right, bottom));
    return rendered.copy(left, top, right - left + 1, bottom - top + 1);
}

} // namespace

QString uniqueLayerName(const Manifest &manifest, const QString &base)
{
    QString name = base;
    int suffix = 2;
    const auto taken = [&manifest](const QString &candidate) {
        for (const LayerRecord &layer : manifest.layers) {
            if (layer.name == candidate)
                return true;
        }
        return false;
    };
    while (taken(name))
        name = QStringLiteral("%1 %2").arg(base).arg(suffix++);
    return name;
}

LayerRecord &addBlankLayer(Project &project, const QString &name, QUuid parent)
{
    LayerRecord layer = makeLayer(project.manifest, name, parent);
    layer.imageFile = uuidString(layer.id) + QStringLiteral(".png");
    QImage pixels(project.manifest.width, project.manifest.height, QImage::Format_RGBA8888);
    pixels.fill(Qt::transparent);
    project.images.insert(layer.id, pixels);
    const int index = insertIndexFor(project.manifest, parent);
    project.manifest.layers.insert(index, layer);
    return project.manifest.layers[index];
}

LayerRecord &addRasterLayer(Project &project, const QString &name, const QImage &pixels, QPointF origin,
                            QUuid parent)
{
    LayerRecord layer = makeLayer(project.manifest, name, parent);
    layer.imageFile = uuidString(layer.id) + QStringLiteral(".png");
    layer.transform.origin = origin;
    layer.transform.size = QSizeF(std::max(1, pixels.width()), std::max(1, pixels.height()));
    project.images.insert(layer.id, pixels.convertToFormat(QImage::Format_RGBA8888));
    const int index = insertIndexFor(project.manifest, parent);
    project.manifest.layers.insert(index, layer);
    return project.manifest.layers[index];
}

LayerRecord *addImageLayer(Project &project, const QString &path, QString *reason)
{
    // A camera raw is developed at import: the document is 8-bit, so the latitude is spent here,
    // with the camera's own white balance as the starting point. A 16-bit develop keeps the deep
    // pixels the other 16-bit layers have.
    if (isRawFile(path)) {
        const auto info = readRawInfo(path, reason);
        if (!info)
            return nullptr;
        if (!info->canDecode) {
            if (reason)
                *reason = info->problem;
            return nullptr;
        }
        RawDevelopSettings settings;
        settings.temperature = info->asShotTemperature;
        settings.tint = info->asShotTint;
        settings.asShotTemperature = info->asShotTemperature;
        settings.asShotTint = info->asShotTint;
        settings.supportsHighlightRecovery = true;
        auto wide = developRaw(path, settings, true, reason);
        if (!wide)
            return nullptr;
        LayerRecord &developed = addRasterLayer(project, QFileInfo(path).completeBaseName(),
                                                ditheredFromDeep(*wide), QPointF(0, 0));
        project.deep.insert(developed.id, *wide);
        return &developed;
    }
    QImageReader reader(path);
    reader.setAutoTransform(false);
    const QImage image = reader.read();
    if (image.isNull()) {
        if (reason)
            *reason = QStringLiteral("That image could not be read: %1").arg(reader.errorString());
        return nullptr;
    }
    if (image.width() > Manifest::kMaxSide || image.height() > Manifest::kMaxSide) {
        if (reason)
            *reason = QStringLiteral("The image is larger than 30,000 pixels a side.");
        return nullptr;
    }
    // A 16-bit image keeps its precision: the layer carries the deep pixels, and the 8-bit copy the
    // tools draw on is the dithered one rather than a plain rounding.
    if (image.depth() > 32) {
        const QImage deep = canonicalDeep(image);
        const QImage eight = ditheredFromDeep(deep);
        LayerRecord &layer = addRasterLayer(project, QFileInfo(path).completeBaseName(), eight, QPointF(0, 0));
        // The layer array is not touched again, so this reference stays valid.
        project.deep.insert(layer.id, deep);
        return &layer;
    }
    return &addRasterLayer(project, QFileInfo(path).completeBaseName(), image, QPointF(0, 0));
}

QUuid duplicateLayer(Project &project, QUuid id)
{
    const auto found = layerIndex(project.manifest);
    const int index = found.value(id, -1);
    if (index < 0)
        return {};
    LayerRecord copy = project.manifest.layers[index];
    const QUuid original = copy.id;
    copy.id = QUuid::createUuid();
    copy.name = uniqueName(project.manifest, copy.name);
    if (copy.isGroup) {
        // A folder's contents are copied with it, one level down each time.
        QVector<LayerRecord> children;
        for (const LayerRecord &layer : project.manifest.layers) {
            if (layer.parentID == original) {
                LayerRecord child = layer;
                child.id = QUuid::createUuid();
                child.parentID = copy.id;
                if (!layer.imageFile.isEmpty()) {
                    child.imageFile = uuidString(child.id) + QStringLiteral(".png");
                    if (project.images.contains(layer.id))
                        project.images.insert(child.id, project.images.value(layer.id));
                    if (project.deep.contains(layer.id))
                        project.deep.insert(child.id, project.deep.value(layer.id));
                }
                if (!layer.maskFile.isEmpty()) {
                    child.maskFile = uuidString(child.id) + QStringLiteral(".mask.png");
                    if (project.masks.contains(layer.id))
                        project.masks.insert(child.id, project.masks.value(layer.id));
                }
                children.push_back(child);
            }
        }
        copy.imageFile.clear();
        project.manifest.layers.insert(index + 1, copy);
        int at = index + 2;
        for (const LayerRecord &child : std::as_const(children))
            project.manifest.layers.insert(at++, child);
        return copy.id;
    }
    if (!copy.imageFile.isEmpty()) {
        copy.imageFile = uuidString(copy.id) + QStringLiteral(".png");
        if (project.images.contains(original))
            project.images.insert(copy.id, project.images.value(original));
        // A copy of a 16-bit layer is 16-bit as well.
        if (project.deep.contains(original))
            project.deep.insert(copy.id, project.deep.value(original));
    }
    if (!copy.maskFile.isEmpty()) {
        copy.maskFile = uuidString(copy.id) + QStringLiteral(".mask.png");
        if (project.masks.contains(original))
            project.masks.insert(copy.id, project.masks.value(original));
    }
    project.manifest.layers.insert(index + 1, copy);
    return copy.id;
}

bool deleteLayer(Project &project, QUuid id)
{
    int index = -1;
    for (int i = 0; i < project.manifest.layers.size(); ++i) {
        if (project.manifest.layers[i].id == id) {
            index = i;
            break;
        }
    }
    if (index < 0)
        return false;
    // A folder takes everything inside it, however deep.
    QSet<QUuid> doomed{id};
    bool grew = true;
    while (grew) {
        grew = false;
        for (const LayerRecord &layer : project.manifest.layers) {
            if (doomed.contains(layer.parentID) && !doomed.contains(layer.id)) {
                doomed.insert(layer.id);
                grew = true;
            }
        }
    }
    for (const QUuid &gone : std::as_const(doomed)) {
        project.images.remove(gone);
        project.masks.remove(gone);
    }
    project.manifest.layers.erase(
        std::remove_if(project.manifest.layers.begin(), project.manifest.layers.end(),
                       [&doomed](const LayerRecord &layer) { return doomed.contains(layer.id); }),
        project.manifest.layers.end());
    // Anything clipped to a deleted layer is released rather than left dangling.
    for (LayerRecord &layer : project.manifest.layers) {
        if (doomed.contains(layer.maskSourceID))
            layer.maskSourceID = QUuid();
    }
    if (doomed.contains(project.manifest.activeLayerID))
        project.manifest.activeLayerID = project.manifest.layers.isEmpty()
            ? QUuid()
            : project.manifest.layers.last().id;
    return true;
}

bool renameLayer(Project &project, QUuid id, const QString &name)
{
    const QString trimmed = name.trimmed();
    if (trimmed.isEmpty())
        return false;
    for (LayerRecord &layer : project.manifest.layers) {
        if (layer.id == id) {
            layer.name = trimmed;
            return true;
        }
    }
    return false;
}

bool moveLayer(Project &project, QUuid id, QUuid newParent, QUuid aboveID)
{
    auto &layers = project.manifest.layers;
    const auto index = layerIndex(project.manifest);
    int from = index.value(id, -1);
    if (from < 0)
        return false;
    // A folder cannot be moved inside itself.
    QUuid check = newParent;
    while (!check.isNull()) {
        if (check == id)
            return false;
        const int at = index.value(check, -1);
        if (at < 0)
            return false;
        check = layers[at].parentID;
    }

    // Take the layer (and a folder's subtree) out, then put it back where asked.
    QVector<LayerRecord> moving;
    const int count = int(layers.size());
    int end = from + 1;
    if (layers[from].isGroup) {
        // A folder moves with its whole contiguous subtree.
        QSet<QUuid> inside{id};
        while (end < count && inside.contains(layers[end].parentID)) {
            if (layers[end].isGroup)
                inside.insert(layers[end].id);
            ++end;
        }
    }
    for (int i = from; i < end; ++i)
        moving.push_back(layers[i]);
    layers.erase(layers.begin() + from, layers.begin() + end);
    for (LayerRecord &layer : moving)
        layer.parentID = (layer.id == id) ? newParent : layer.parentID;

    const int target = insertIndexFor(project.manifest, newParent, aboveID);
    for (int i = 0; i < moving.size(); ++i)
        layers.insert(target + i, moving[i]);
    return true;
}

bool mergeDown(Project &project, QUuid id, QString *reason)
{
    auto &layers = project.manifest.layers;
    int index = -1;
    for (int i = 0; i < layers.size(); ++i) {
        if (layers[i].id == id) {
            index = i;
            break;
        }
    }
    if (index <= 0) {
        if (reason)
            *reason = QStringLiteral("There is no layer below this one to merge into.");
        return false;
    }
    // The nearest layer below in the same folder that is not a folder itself.
    int below = -1;
    for (int i = index - 1; i >= 0; --i) {
        if (layers[i].parentID != layers[index].parentID)
            break;
        if (!layers[i].isGroup) {
            below = i;
            break;
        }
    }
    if (below < 0) {
        if (reason)
            *reason = QStringLiteral("There is no layer below this one to merge into.");
        return false;
    }

    // A layer with 16-bit pixels keeps them when something is merged into it: the merge happens at
    // that depth, so the precision the layer had is not thrown away by an eight-bit composite.
    if (project.deep.contains(layers[below].id)) {
        const LayerRecord upper = layers[index];
        const QRectF wideBounds = layers[below].transform.documentBounds().united(upper.transform.documentBounds());
        const QRect bounds = wideBounds.toAlignedRect().intersected(
            QRect(0, 0, project.manifest.width, project.manifest.height));
        if (bounds.isEmpty()) {
            if (reason)
                *reason = QStringLiteral("Those layers do not overlap the canvas.");
            return false;
        }
        QImage wide(bounds.size(), QImage::Format_RGBA64_Premultiplied);
        if (wide.isNull())
            return false;
        wide.fill(Qt::transparent);
        {
            QPainter painter(&wide);
            painter.setRenderHint(QPainter::SmoothPixmapTransform, true);
            painter.translate(-bounds.topLeft());
            const LayerRecord &belowLayer = layers[below];
            painter.setOpacity(std::clamp(belowLayer.opacity, 0.0, 1.0));
            painter.setTransform(belowLayer.transform.localToDocument(), true);
            painter.drawImage(QRectF(0, 0, belowLayer.transform.size.width(), belowLayer.transform.size.height()),
                              canonicalDeep(project.deep.value(belowLayer.id)));
            const QImage upperPixels = project.images.value(upper.id);
            if (!layerAdjustment(upper) && !upperPixels.isNull()) {
                painter.setOpacity(std::clamp(upper.opacity, 0.0, 1.0));
                painter.setTransform(upper.transform.localToDocument(), true);
                painter.drawImage(QRectF(0, 0, upper.transform.size.width(), upper.transform.size.height()),
                                  canonicalDeep(upperPixels));
            }
        }
        if (const auto adjustment = layerAdjustment(upper)) {
            // An adjustment layer changes what is under it, at the depth of the layer below when a
            // full-precision form exists. Otherwise it runs at the precision the tools use and only
            // the pixels it changed are folded back, so the rest keeps its sixteen bits.
            if (!applyAdjustmentToDeep(*adjustment, wide)) {
                const QImage base = ditheredFromDeep(wide);
                QImage worked = base.convertToFormat(QImage::Format_RGBA8888_Premultiplied);
                AdjustmentContext context;
                context.documentOrigin = QPointF(0, 0);
                applyAdjustment(*adjustment, worked, context);
                wide = flattenedDeep(wide, worked.convertToFormat(QImage::Format_RGBA8888), base);
            }
        }

        LayerRecord &target = layers[below];
        target.imageFile = uuidString(target.id) + QStringLiteral(".png");
        target.transform.origin = QPointF(bounds.topLeft());
        target.transform.size = QSizeF(bounds.size());
        target.transform.rotation = 0;
        target.transform.flipX = false;
        target.transform.flipY = false;
        target.blendMode = BlendMode::Normal;
        target.opacity = 1;
        target.maskFile.clear();
        target.maskPlacement.reset();
        project.deep.insert(target.id, wide);
        project.images.insert(target.id, ditheredFromDeep(wide));
        project.masks.remove(target.id);

        project.images.remove(id);
        project.masks.remove(id);
        project.deep.remove(id);
        project.hdr.remove(id);
        layers.removeAt(index);
        if (project.manifest.activeLayerID == id)
            project.manifest.activeLayerID = target.id;
        return true;
    }

    // A layer with HDR pixels keeps them when something is merged into it: the merge happens in the
    // half floats, so what is past white is not clipped the way an eight-bit composite would clip it.
    if (project.hdr.contains(layers[below].id)) {
        const LayerRecord upper = layers[index];
        const QRectF wideBounds = layers[below].transform.documentBounds().united(upper.transform.documentBounds());
        const QRect bounds = wideBounds.toAlignedRect().intersected(
            QRect(0, 0, project.manifest.width, project.manifest.height));
        if (bounds.isEmpty()) {
            if (reason)
                *reason = QStringLiteral("Those layers do not overlap the canvas.");
            return false;
        }
        QImage wide(bounds.size(), QImage::Format_RGBA16FPx4_Premultiplied);
        if (wide.isNull())
            return false;
        wide.fill(Qt::transparent);
        {
            QPainter painter(&wide);
            painter.setRenderHint(QPainter::SmoothPixmapTransform, true);
            painter.translate(-bounds.topLeft());
            const LayerRecord &belowLayer = layers[below];
            painter.setOpacity(std::clamp(belowLayer.opacity, 0.0, 1.0));
            painter.setTransform(belowLayer.transform.localToDocument(), true);
            painter.drawImage(QRectF(0, 0, belowLayer.transform.size.width(), belowLayer.transform.size.height()),
                              canonicalHdr(project.hdr.value(belowLayer.id)));
            const QImage upperPixels = project.images.value(upper.id);
            if (!layerAdjustment(upper) && !upperPixels.isNull()) {
                painter.setOpacity(std::clamp(upper.opacity, 0.0, 1.0));
                painter.setTransform(upper.transform.localToDocument(), true);
                painter.drawImage(QRectF(0, 0, upper.transform.size.width(), upper.transform.size.height()),
                                  canonicalHdr(upperPixels));
            }
        }
        if (const auto adjustment = layerAdjustment(upper)) {
            // An adjustment layer changes what is under it. At the depth of the layer below, so the
            // highlights it works on are the ones the layer actually has.
            AdjustmentContext context;
            context.documentOrigin = QPointF(0, 0);
            applyAdjustmentToHdr(*adjustment, wide, context);
        }

        LayerRecord &target = layers[below];
        target.imageFile = uuidString(target.id) + QStringLiteral(".exr");
        target.transform.origin = QPointF(bounds.topLeft());
        target.transform.size = QSizeF(bounds.size());
        target.transform.rotation = 0;
        target.transform.flipX = false;
        target.transform.flipY = false;
        target.blendMode = BlendMode::Normal;
        target.opacity = 1;
        target.maskFile.clear();
        target.maskPlacement.reset();
        project.hdr.insert(target.id, wide);
        project.images.insert(target.id, ditheredFromDeep(canonicalDeep(
                                                 wide.convertToFormat(QImage::Format_RGBA64_Premultiplied))));
        project.masks.remove(target.id);
        project.deep.remove(target.id);

        project.images.remove(id);
        project.masks.remove(id);
        project.deep.remove(id);
        project.hdr.remove(id);
        layers.removeAt(index);
        if (project.manifest.activeLayerID == id)
            project.manifest.activeLayerID = target.id;
        return true;
    }

    Project temporary;
    temporary.manifest = project.manifest;
    temporary.images = project.images;
    temporary.masks = project.masks;
    temporary.manifest.layers = {layers[below], layers[index]};
    for (LayerRecord &layer : temporary.manifest.layers)
        layer.parentID = QUuid();
    QRect bounds;
    const QImage merged = composite(temporary, &bounds, reason, true);
    if (merged.isNull())
        return false;

    LayerRecord &target = layers[below];
    target.imageFile = uuidString(target.id) + QStringLiteral(".png");
    target.transform.origin = QPointF(bounds.topLeft());
    target.transform.size = QSizeF(bounds.size());
    target.transform.rotation = 0;
    target.transform.flipX = false;
    target.transform.flipY = false;
    // The merged pixels already have the blend applied, so the layer is plain.
    target.blendMode = BlendMode::Normal;
    target.opacity = 1;
    target.maskFile.clear();
    target.maskPlacement.reset();
    project.images.insert(target.id, merged.convertToFormat(QImage::Format_RGBA8888));
    project.masks.remove(target.id);

    project.images.remove(id);
    project.masks.remove(id);
    layers.removeAt(index);
    if (project.manifest.activeLayerID == id)
        project.manifest.activeLayerID = target.id;
    return true;
}

LayerRecord &groupLayers(Project &project, const QVector<QUuid> &ids)
{
    auto &layers = project.manifest.layers;
    const auto index = layerIndex(project.manifest);
    QSet<QUuid> selected;
    for (const QUuid &id : ids) {
        if (index.contains(id))
            selected.insert(id);
    }

    // Only the topmost members move: a layer whose parent is selected travels with its folder.
    QVector<QUuid> members;
    for (const LayerRecord &layer : layers) {
        if (selected.contains(layer.id) && !selected.contains(layer.parentID))
            members.push_back(layer.id);
    }

    // The wrapper sits in the nearest common parent of the members, where the lowest of them was.
    QUuid parent;
    int insertion = int(layers.size());
    if (!members.isEmpty()) {
        QVector<QUuid> common;
        QUuid walk = layers[index.value(members.first())].parentID;
        while (true) {
            common.push_back(walk);
            if (walk.isNull())
                break;
            walk = layers[index.value(walk)].parentID;
        }
        for (qsizetype m = 1; m < members.size(); ++m) {
            QSet<QUuid> chain;
            QUuid up = layers[index.value(members[m])].parentID;
            while (true) {
                chain.insert(up);
                if (up.isNull())
                    break;
                up = layers[index.value(up)].parentID;
            }
            for (QUuid candidate : common) {
                if (!chain.contains(candidate))
                    common.removeAll(candidate);
            }
        }
        if (!common.isEmpty())
            parent = common.first();
        insertion = index.value(members.first());
    }

    // Each member moves with its whole contiguous subtree; they go in in their own stacking order.
    QVector<QVector<LayerRecord>> blocks;
    QVector<int> starts;
    for (const QUuid &id : std::as_const(members)) {
        const int from = index.value(id);
        int end = from + 1;
        if (layers[from].isGroup) {
            QSet<QUuid> inside{ id };
            while (end < layers.size() && inside.contains(layers[end].parentID)) {
                if (layers[end].isGroup)
                    inside.insert(layers[end].id);
                ++end;
            }
        }
        blocks.push_back(QVector<LayerRecord>(layers.begin() + from, layers.begin() + end));
        starts.push_back(from);
    }
    // Highest start first, so the earlier indices stay true while the list shrinks.
    QVector<int> order(blocks.size());
    for (int i = 0; i < int(order.size()); ++i)
        order[i] = i;
    std::sort(order.begin(), order.end(), [&](int a, int b) { return starts[a] > starts[b]; });
    for (int i : std::as_const(order))
        layers.erase(layers.begin() + starts[i], layers.begin() + starts[i] + blocks[i].size());

    LayerRecord folder;
    folder.id = QUuid::createUuid();
    folder.name = uniqueName(project.manifest, QStringLiteral("Group"));
    folder.isGroup = true;
    folder.parentID = parent;
    folder.transform.size = QSizeF(project.manifest.width, project.manifest.height);
    layers.insert(insertion, folder);

    int at = insertion + 1;
    for (int i = 0; i < blocks.size(); ++i) {
        for (int j = 0; j < blocks[i].size(); ++j) {
            LayerRecord record = blocks[i][j];
            if (j == 0)
                record.parentID = folder.id;
            layers.insert(at + j, record);
        }
        at += blocks[i].size();
    }
    return layers[insertion];
}
bool applyLayerOrder(Project &project, const QVector<QUuid> &order, const QHash<QUuid, QUuid> &parents,
                     QString *reason)
{
    if (order.size() != project.manifest.layers.size()) {
        if (reason)
            *reason = QStringLiteral("The new order does not list every layer.");
        return false;
    }
    const auto index = layerIndex(project.manifest);
    QVector<LayerRecord> rebuilt;
    rebuilt.reserve(order.size());
    QSet<QUuid> seen;
    for (const QUuid &id : order) {
        const int at = index.value(id, -1);
        if (at < 0 || seen.contains(id)) {
            if (reason)
                *reason = QStringLiteral("The new order repeats or invents a layer.");
            return false;
        }
        seen.insert(id);
        LayerRecord layer = project.manifest.layers.at(at);
        layer.parentID = parents.value(id);
        rebuilt.push_back(layer);
    }
    // Applied only when the manifest still holds together, so a bad drop cannot corrupt it.
    Manifest candidate = project.manifest;
    candidate.layers = rebuilt;
    if (!validateManifest(candidate, reason))
        return false;
    project.manifest.layers = rebuilt;
    return true;
}
bool flatten(Project &project, QString *reason)
{
    QRect bounds;
    const QImage merged = composite(project, &bounds, reason, false);
    if (merged.isNull())
        return false;
    LayerRecord layer;
    layer.id = QUuid::createUuid();
    layer.name = QStringLiteral("Background");
    layer.imageFile = uuidString(layer.id) + QStringLiteral(".png");
    layer.transform.origin = QPointF(bounds.topLeft());
    layer.transform.size = QSizeF(bounds.size());
    project.manifest.layers = {layer};
    project.images.clear();
    project.masks.clear();
    // The flattened layer is one 8-bit picture; the 16-bit pixels that went into it are gone.
    project.deep.clear();
    project.images.insert(layer.id, merged.convertToFormat(QImage::Format_RGBA8888));
    project.manifest.activeLayerID = layer.id;
    return true;
}

bool mergeGroup(Project &project, QUuid id, QString *reason)
{
    const QHash<QUuid, int> index = layerIndex(project.manifest);
    const auto found = index.constFind(id);
    if (found == index.constEnd()) {
        if (reason)
            *reason = QStringLiteral("That layer no longer exists.");
        return false;
    }
    const int folderAt = found.value();
    const LayerRecord folder = project.manifest.layers.at(folderAt);
    if (!folder.isGroup) {
        if (reason)
            *reason = QStringLiteral("Only a folder can be merged as a group.");
        return false;
    }

    // The folder's contents are the contiguous run that follows it, which is the manifest's rule.
    QVector<QUuid> run{folder.id};
    int next = folderAt + 1;
    while (next < project.manifest.layers.size()) {
        const LayerRecord &candidate = project.manifest.layers.at(next);
        if (!run.contains(candidate.parentID))
            break;
        run.append(candidate.id);
        ++next;
    }
    if (run.size() == 1) {
        if (reason)
            *reason = QStringLiteral("That folder is empty, so there is nothing to merge.");
        return false;
    }

    // What the folder looks like on its own: the same document, holding only its contents.
    Project solo;
    solo.manifest = project.manifest;
    solo.manifest.layers.clear();
    for (const QUuid &member : std::as_const(run)) {
        LayerRecord record = project.manifest.layers.at(index.value(member));
        if (record.id == folder.id)
            record.parentID = QUuid(); // it is a root while rendering
        solo.manifest.layers.append(record);
        if (const auto image = project.images.constFind(member); image != project.images.constEnd())
            solo.images.insert(member, *image);
        if (const auto mask = project.masks.constFind(member); mask != project.masks.constEnd())
            solo.masks.insert(member, *mask);
    }
    QString soloReason;
    QRect bounds;
    const QImage merged = composite(solo, &bounds, &soloReason, false);
    if (merged.isNull()) {
        if (reason)
            *reason = soloReason.isEmpty() ? QStringLiteral("The group could not be rendered.") : soloReason;
        return false;
    }

    LayerRecord layer;
    layer.id = QUuid::createUuid();
    layer.name = folder.name;
    layer.imageFile = uuidString(layer.id) + QStringLiteral(".png");
    layer.transform.origin = QPointF(bounds.topLeft());
    layer.transform.size = QSizeF(bounds.size());
    layer.parentID = folder.parentID;
    layer.visible = folder.visible;
    layer.opacity = folder.opacity;
    layer.blendMode = folder.blendMode;
    // The folder's mask governs the result, so it moves onto the merged layer.
    layer.maskFile = folder.maskFile;
    layer.maskPlacement = folder.maskPlacement;
    layer.maskEnabled = folder.maskEnabled;
    layer.maskLinked = folder.maskLinked;
    if (!folder.maskFile.isEmpty()) {
        if (const auto mask = project.masks.constFind(folder.id); mask != project.masks.constEnd())
            project.masks.insert(layer.id, *mask);
    }

    for (const QUuid &member : std::as_const(run)) {
        project.images.remove(member);
        project.masks.remove(member);
        // The merged layer is one 8-bit picture, so the 16-bit pixels of what went into it go too.
        project.deep.remove(member);
    }
    project.manifest.layers.remove(folderAt, run.size());
    project.manifest.layers.insert(folderAt, layer);
    project.images.insert(layer.id, merged.convertToFormat(QImage::Format_RGBA8888));
    project.manifest.activeLayerID = layer.id;
    return true;
}

bool appendProjectAsGroup(Project &target, const Project &imported, const QString &name)
{
    if (imported.manifest.layers.isEmpty())
        return false;
    // The folder comes before its contents, which is the rule the manifest keeps.
    LayerRecord group = makeLayer(target.manifest, name.isEmpty() ? QStringLiteral("Imported") : name, QUuid());
    group.isGroup = true;
    group.transform.origin = QPointF(0, 0);
    group.transform.size = QSizeF(imported.manifest.width, imported.manifest.height);
    // The folder goes where its contents are about to: after everything the canvas already has, so
    // that work keeps its place in the list.
    const int at = target.manifest.layers.size();
    target.manifest.layers.insert(at, group);

    for (const LayerRecord &layer : imported.manifest.layers) {
        LayerRecord copy = layer;
        if (copy.parentID.isNull())
            copy.parentID = group.id;
        target.manifest.layers.push_back(copy);
        if (imported.images.contains(layer.id))
            target.images.insert(layer.id, imported.images.value(layer.id));
        if (imported.masks.contains(layer.id))
            target.masks.insert(layer.id, imported.masks.value(layer.id));
        if (imported.deep.contains(layer.id))
            target.deep.insert(layer.id, imported.deep.value(layer.id));
        if (imported.hdr.contains(layer.id))
            target.hdr.insert(layer.id, imported.hdr.value(layer.id));
        if (imported.shapeHashes.contains(layer.id))
            target.shapeHashes.insert(layer.id, imported.shapeHashes.value(layer.id));
    }
    return true;
}

} // namespace comp
