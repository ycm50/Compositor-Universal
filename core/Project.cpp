#include "Project.h"

#include <QJsonArray>
#include <QJsonValue>
#include <QSet>

#include <algorithm>
#include <cmath>
#include <functional>

namespace comp {
namespace {

inline QString key(const char *name) { return QString::fromLatin1(name); }

std::optional<double> readNumber(const QJsonObject &object, const char *name)
{
    const QJsonValue value = object.value(key(name));
    if (!value.isDouble())
        return std::nullopt;
    const double number = value.toDouble();
    if (!std::isfinite(number))
        return std::nullopt;
    return number;
}

/// A point saved as {"x": …, "y": …}, as Core Graphics' Codable writes it.
std::optional<QPointF> readPoint(const QJsonObject &object, const char *name)
{
    const QJsonValue value = object.value(key(name));
    if (!value.isObject())
        return std::nullopt;
    const QJsonObject point = value.toObject();
    const auto x = readNumber(point, "x"), y = readNumber(point, "y");
    if (!x || !y)
        return std::nullopt;
    return QPointF(*x, *y);
}

std::optional<Transform> readTransform(const QJsonObject &object, const char *name)
{
    const QJsonValue value = object.value(key(name));
    if (!value.isObject())
        return std::nullopt;
    const QJsonObject json = value.toObject();
    const auto origin = readPoint(json, "origin");
    if (!origin)
        return std::nullopt;
    const QJsonValue sizeValue = json.value(key("size"));
    if (!sizeValue.isObject())
        return std::nullopt;
    const QJsonObject sizeObject = sizeValue.toObject();
    const auto width = readNumber(sizeObject, "width"), height = readNumber(sizeObject, "height");
    if (!width || !height)
        return std::nullopt;

    Transform transform;
    transform.origin = *origin;
    transform.size = QSizeF(*width, *height);
    transform.rotation = readNumber(json, "rotation").value_or(0);
    transform.flipX = json.value(key("flipX")).toBool(false);
    transform.flipY = json.value(key("flipY")).toBool(false);
    const auto sampling = samplingFromName(QStringView(json.value(key("sampling")).toString()));
    transform.sampling = sampling.value_or(Sampling::High);
    return transform;
}

QJsonObject writePoint(const QPointF &point)
{
    QJsonObject json;
    json.insert(key("x"), point.x());
    json.insert(key("y"), point.y());
    return json;
}

QJsonObject writeTransform(const Transform &transform)
{
    QJsonObject size;
    size.insert(key("width"), transform.size.width());
    size.insert(key("height"), transform.size.height());
    QJsonObject json;
    json.insert(key("origin"), writePoint(transform.origin));
    json.insert(key("size"), size);
    json.insert(key("rotation"), transform.rotation);
    json.insert(key("flipX"), transform.flipX);
    json.insert(key("flipY"), transform.flipY);
    json.insert(key("sampling"), samplingName(transform.sampling));
    return json;
}

} // namespace

QString uuidString(const QUuid &id)
{
    return id.toString(QUuid::WithoutBraces).toUpper();
}

std::optional<Manifest> manifestFromJson(const QJsonObject &json, QString *error)
{
    const auto fail = [error](const QString &message) -> std::optional<Manifest> {
        if (error)
            *error = message;
        return std::nullopt;
    };

    Manifest manifest;
    manifest.format = json.value(key("format")).toString();
    if (manifest.format != QLatin1StringView("com.compositor.project"))
        return fail(QStringLiteral("This is not a Compositor project."));

    manifest.version = json.value(key("version")).toInt(0);
    if (manifest.version < Manifest::kMinimumVersion || manifest.version > Manifest::kCurrentVersion) {
        return fail(QStringLiteral("This project uses format version %1. This build supports versions %2–%3.")
                        .arg(manifest.version)
                        .arg(Manifest::kMinimumVersion)
                        .arg(Manifest::kCurrentVersion));
    }

    manifest.colorSpace = json.value(key("colorSpace")).toString(QStringLiteral("sRGB"));
    manifest.resolution = json.value(key("resolution")).toDouble(72);
    manifest.documentID = QUuid(json.value(key("documentID")).toString());
    manifest.width = json.value(key("width")).toInt(0);
    manifest.height = json.value(key("height")).toInt(0);
    manifest.activeLayerID = QUuid(json.value(key("activeLayerID")).toString());

    const QJsonValue layersValue = json.value(key("layers"));
    if (!layersValue.isArray())
        return fail(QStringLiteral("The project's layer list is missing or damaged."));
    const QJsonArray layerArray = layersValue.toArray();
    manifest.layers.reserve(layerArray.size());
    for (const QJsonValue &value : layerArray) {
        if (!value.isObject())
            return fail(QStringLiteral("A layer record is damaged."));
        const QJsonObject object = value.toObject();
        LayerRecord layer;
        layer.id = QUuid(object.value(key("id")).toString());
        if (layer.id.isNull())
            return fail(QStringLiteral("A layer record has no identifier."));
        layer.name = object.value(key("name")).toString();
        layer.visible = object.value(key("isVisible")).toBool(true);
        const auto transform = readTransform(object, "transform");
        if (!transform)
            return fail(QStringLiteral("Layer “%1” has no valid position.").arg(layer.name));
        layer.transform = *transform;
        layer.imageFile = object.value(key("imageFile")).toString();
        if (const auto placement = readTransform(object, "maskPlacement"))
            layer.maskPlacement = *placement;
        layer.maskFile = object.value(key("maskFile")).toString();
        layer.maskEnabled = object.value(key("maskEnabled")).toBool(true);
        layer.maskLinked = object.value(key("maskLinked")).toBool(true);
        layer.parentID = QUuid(object.value(key("parentID")).toString());
        layer.isGroup = object.value(key("isGroup")).toBool(false);
        layer.opacity = object.value(key("opacity")).toDouble(1);
        layer.blendMode = blendModeFromName(QStringView(object.value(key("blendMode")).toString()))
                              .value_or(BlendMode::Normal);
        layer.maskSourceID = QUuid(object.value(key("maskSourceID")).toString());

        // An editable text layer: the string and the style its pixels were drawn from.
        if (const QJsonValue text = object.value(key("text")); text.isObject()) {
            const QJsonObject block = text.toObject();
            TextLayerRecord record;
            record.text = block.value(key("string")).toString();
            record.fontFamily = block.value(key("font")).toString();
            record.pointSize = block.value(key("size")).toDouble(12);
            const QJsonObject color = block.value(key("color")).toObject();
            record.color = QColor::fromRgbF(color.value(key("red")).toDouble(),
                                            color.value(key("green")).toDouble(),
                                            color.value(key("blue")).toDouble());
            record.lineSpacing = block.value(key("lineSpacing")).toDouble(1);
            record.letterSpacing = block.value(key("letterSpacing")).toDouble(0);
            record.antialias = block.value(key("antialias")).toBool(true);
            record.alignment = textAlignFromName(QStringView(block.value(key("alignment")).toString()))
                                   .value_or(TextAlign::Left);
            if (const QJsonValue runs = block.value(key("runs")); runs.isArray()) {
                for (const QJsonValue &entry : runs.toArray()) {
                    const QJsonObject object = entry.toObject();
                    TextRun run;
                    run.start = object.value(key("start")).toInt();
                    run.length = object.value(key("length")).toInt();
                    if (object.contains(key("color"))) {
                        const QJsonObject color = object.value(key("color")).toObject();
                        run.color = QColor::fromRgbF(color.value(key("red")).toDouble(),
                                                     color.value(key("green")).toDouble(),
                                                     color.value(key("blue")).toDouble());
                    }
                    if (object.contains(key("font")))
                        run.fontFamily = object.value(key("font")).toString();
                    if (object.contains(key("size")))
                        run.pointSize = object.value(key("size")).toDouble();
                    record.runs.push_back(run);
                }
            }
            if (block.contains(key("frameWidth")) || block.contains(key("frameHeight"))) {
                record.frame = QSizeF(block.value(key("frameWidth")).toDouble(),
                                      block.value(key("frameHeight")).toDouble());
            }
            layer.text = record;
        }

        // A live shape record: the shape this layer still is, so it can be drawn again at a new size.
        if (const QJsonValue shape = object.value(key("shape")); shape.isObject()) {
            const QJsonObject shapeObject = shape.toObject();
            ShapeStyle style;
            style.kind = shapeKindFromName(QStringView(shapeObject.value(key("kind")).toString()))
                             .value_or(ShapeKind::Rectangle);
            style.color = QColor(shapeObject.value(key("red")).toInt(255), shapeObject.value(key("green")).toInt(255),
                                 shapeObject.value(key("blue")).toInt(255));
            style.cornerRadius = shapeObject.value(key("cornerRadius")).toDouble();
            // Older projects have no smoothing: ordinary circular corners.
            style.smoothing = shapeObject.value(key("smoothing")).toBool(false);
            layer.shape = style;
        }

        // Everything this build does not read yet travels back out unharmed.
        static const QSet<QString> known = {
            key("id"), key("name"), key("isVisible"), key("transform"), key("imageFile"),
            key("parentID"), key("isGroup"), key("opacity"), key("blendMode"), key("maskFile"),
            key("maskEnabled"), key("maskSourceID"), key("maskPlacement"), key("maskLinked"),
            key("text"),
                key("shape"),
        };
        for (auto it = object.begin(); it != object.end(); ++it) {
            if (!known.contains(it.key()))
                layer.passthrough.insert(it.key(), it.value());
        }
        manifest.layers.push_back(layer);
    }

    if (const QJsonValue guidesValue = json.value(key("guides")); guidesValue.isArray()) {
        for (const QJsonValue &value : guidesValue.toArray()) {
            if (!value.isObject())
                continue;
            const QJsonObject object = value.toObject();
            Guide guide;
            guide.id = QUuid(object.value(key("id")).toString());
            guide.axis = object.value(key("axis")).toString();
            guide.position = object.value(key("position")).toDouble(0);
            manifest.guides.push_back(guide);
        }
    }

    static const QSet<QString> knownTop = {
        key("format"), key("version"), key("colorSpace"), key("resolution"), key("documentID"),
        key("width"), key("height"), key("activeLayerID"), key("layers"), key("guides"),
    };
    for (auto it = json.begin(); it != json.end(); ++it) {
        if (!knownTop.contains(it.key()))
            manifest.passthrough.insert(it.key(), it.value());
    }

    if (!validateManifest(manifest, error))
        return std::nullopt;
    return manifest;
}

QJsonObject manifestToJson(const Manifest &manifest)
{
    QJsonObject json = manifest.passthrough;
    json.insert(key("format"), manifest.format);
    json.insert(key("version"), manifest.version);
    json.insert(key("colorSpace"), manifest.colorSpace);
    json.insert(key("resolution"), manifest.resolution);
    json.insert(key("documentID"), uuidString(manifest.documentID));
    json.insert(key("width"), manifest.width);
    json.insert(key("height"), manifest.height);
    if (manifest.activeLayerID.isNull())
        json.remove(key("activeLayerID"));
    else
        json.insert(key("activeLayerID"), uuidString(manifest.activeLayerID));

    QJsonArray layers;
    for (const LayerRecord &layer : manifest.layers) {
        QJsonObject object = layer.passthrough;
        object.insert(key("id"), uuidString(layer.id));
        object.insert(key("name"), layer.name);
        object.insert(key("isVisible"), layer.visible);
        object.insert(key("transform"), writeTransform(layer.transform));
        if (layer.imageFile.isEmpty())
            object.remove(key("imageFile"));
        else
            object.insert(key("imageFile"), layer.imageFile);
        if (layer.parentID.isNull())
            object.remove(key("parentID"));
        else
            object.insert(key("parentID"), uuidString(layer.parentID));
        if (layer.isGroup)
            object.insert(key("isGroup"), true);
        object.insert(key("opacity"), layer.opacity);
        object.insert(key("blendMode"), blendModeName(layer.blendMode));
        if (layer.maskFile.isEmpty()) {
            object.remove(key("maskFile"));
        } else {
            object.insert(key("maskFile"), layer.maskFile);
            object.insert(key("maskEnabled"), layer.maskEnabled);
            if (layer.maskPlacement)
                object.insert(key("maskPlacement"), writeTransform(*layer.maskPlacement));
            if (!layer.maskLinked)
                object.insert(key("maskLinked"), false);
        }
        if (!layer.maskSourceID.isNull())
            object.insert(key("maskSourceID"), uuidString(layer.maskSourceID));
        if (layer.text) {
            const TextLayerRecord &record = *layer.text;
            QJsonObject block;
            block.insert(key("string"), record.text);
            if (!record.fontFamily.isEmpty())
                block.insert(key("font"), record.fontFamily);
            block.insert(key("size"), record.pointSize);
            QJsonObject color;
            color.insert(key("red"), record.color.redF());
            color.insert(key("green"), record.color.greenF());
            color.insert(key("blue"), record.color.blueF());
            block.insert(key("color"), color);
            if (record.lineSpacing != 1.0)
                block.insert(key("lineSpacing"), record.lineSpacing);
            if (record.letterSpacing != 0.0)
                block.insert(key("letterSpacing"), record.letterSpacing);
            if (record.frame) {
                block.insert(key("frameWidth"), record.frame->width());
                block.insert(key("frameHeight"), record.frame->height());
            }
            if (!record.antialias)
                block.insert(key("antialias"), false);
            if (!record.runs.isEmpty()) {
                QJsonArray runs;
                for (const TextRun &run : record.runs) {
                    QJsonObject entry;
                    entry.insert(key("start"), run.start);
                    entry.insert(key("length"), run.length);
                    if (run.color) {
                        QJsonObject color;
                        color.insert(key("red"), run.color->redF());
                        color.insert(key("green"), run.color->greenF());
                        color.insert(key("blue"), run.color->blueF());
                        entry.insert(key("color"), color);
                    }
                    if (run.fontFamily)
                        entry.insert(key("font"), *run.fontFamily);
                    if (run.pointSize)
                        entry.insert(key("size"), *run.pointSize);
                    runs.append(entry);
                }
                block.insert(key("runs"), runs);
            }
            if (record.alignment != TextAlign::Left)
                block.insert(key("alignment"), textAlignName(record.alignment));
            object.insert(key("text"), block);
        } else {
            object.remove(key("text"));
        }
        // A live shape is a layer-level record: the shape the layer still is, if it is still it.
        if (layer.shape) {
            QJsonObject shape;
            shape.insert(key("kind"), shapeKindName(layer.shape->kind));
            shape.insert(key("red"), layer.shape->color.red());
            shape.insert(key("green"), layer.shape->color.green());
            shape.insert(key("blue"), layer.shape->color.blue());
            shape.insert(key("cornerRadius"), layer.shape->cornerRadius);
            if (layer.shape->smoothing)
                shape.insert(key("smoothing"), true);
            object.insert(key("shape"), shape);
        } else {
            object.remove(key("shape"));
        }
        layers.append(object);
    }
    json.insert(key("layers"), layers);

    if (!manifest.guides.isEmpty()) {
        QJsonArray guides;
        for (const Guide &guide : manifest.guides) {
            QJsonObject object;
            object.insert(key("id"), uuidString(guide.id));
            object.insert(key("axis"), guide.axis);
            object.insert(key("position"), guide.position);
            guides.append(object);
        }
        json.insert(key("guides"), guides);
    }
    return json;
}

bool validateManifest(const Manifest &manifest, QString *error)
{
    const auto fail = [error](const QString &message) {
        if (error)
            *error = message;
        return false;
    };

    if (manifest.format != QLatin1StringView("com.compositor.project"))
        return fail(QStringLiteral("This is not a Compositor project."));
    if (manifest.colorSpace != QLatin1StringView("sRGB"))
        return fail(QStringLiteral("Only sRGB projects are supported."));
    if (!(manifest.resolution >= 1 && manifest.resolution <= 9600))
        return fail(QStringLiteral("The project's resolution is out of range."));
    if (manifest.width < 1 || manifest.width > Manifest::kMaxSide || manifest.height < 1
        || manifest.height > Manifest::kMaxSide)
        return fail(QStringLiteral("The canvas is larger than this build supports."));
    if (manifest.layers.size() > 10'000)
        return fail(QStringLiteral("The project has more than 10,000 layers."));

    QSet<QUuid> ids;
    for (const LayerRecord &layer : manifest.layers) {
        if (layer.id.isNull() || ids.contains(layer.id))
            return fail(QStringLiteral("Two layers share an identifier, or one has none."));
        ids.insert(layer.id);
    }
    QHash<QUuid, const LayerRecord *> byID;
    for (const LayerRecord &layer : manifest.layers)
        byID.insert(layer.id, &layer);

    for (const LayerRecord &layer : manifest.layers) {
        if (layer.name.trimmed().isEmpty())
            return fail(QStringLiteral("A layer has no name."));
        if (!layer.transform.isValid())
            return fail(QStringLiteral("Layer “%1” is placed outside the supported range.").arg(layer.name));
        if (!std::isfinite(layer.opacity) || layer.opacity < 0 || layer.opacity > 1)
            return fail(QStringLiteral("Layer “%1” has an opacity outside 0–100%.").arg(layer.name));
        if (layer.isGroup && !layer.imageFile.isEmpty())
            return fail(QStringLiteral("The folder “%1” holds pixels, which folders cannot.").arg(layer.name));
        if (!layer.imageFile.isEmpty()) {
            const QString expectedPNG = uuidString(layer.id) + QStringLiteral(".png");
            const QString expectedEXR = uuidString(layer.id) + QStringLiteral(".exr");
            if (layer.imageFile != expectedPNG && layer.imageFile != expectedEXR)
                return fail(QStringLiteral("Layer “%1” refers to an unexpected image file.").arg(layer.name));
        }
        if (!layer.maskFile.isEmpty()) {
            const int required = layer.isGroup ? 6 : 4;
            if (manifest.version < required)
                return fail(QStringLiteral("This project uses a mask in a version that predates masks."));
            if (layer.maskFile != uuidString(layer.id) + QStringLiteral(".mask.png"))
                return fail(QStringLiteral("Layer “%1” refers to an unexpected mask file.").arg(layer.name));
        }
        if (layer.maskPlacement && layer.maskFile.isEmpty())
            return fail(QStringLiteral("Layer “%1” places a mask it does not have.").arg(layer.name));
        if (!layer.parentID.isNull()) {
            const auto parent = byID.constFind(layer.parentID);
            if (parent == byID.constEnd())
                return fail(QStringLiteral("Layer “%1” sits in a folder that is not there.").arg(layer.name));
            if (!(*parent)->isGroup)
                return fail(QStringLiteral("Layer “%1” sits in a layer that is not a folder.").arg(layer.name));
        }
        if (!layer.maskSourceID.isNull()) {
            if (layer.maskSourceID == layer.id)
                return fail(QStringLiteral("Layer “%1” is clipped to itself.").arg(layer.name));
            const auto source = byID.constFind(layer.maskSourceID);
            if (source == byID.constEnd())
                return fail(QStringLiteral("Layer “%1” is clipped to a layer that is not there.").arg(layer.name));
            if ((*source)->isGroup)
                return fail(QStringLiteral("Layer “%1” is clipped to a folder.").arg(layer.name));
        }
    }

    // A folder cannot contain itself, directly or through others, and nesting stops at 64.
    for (const LayerRecord &layer : manifest.layers) {
        int depth = 0;
        QUuid current = layer.parentID;
        while (!current.isNull()) {
            if (current == layer.id)
                return fail(QStringLiteral("The folder “%1” contains itself.").arg(layer.name));
            if (++depth > 64)
                return fail(QStringLiteral("Folders are nested more than 64 deep."));
            const auto parent = byID.constFind(current);
            if (parent == byID.constEnd())
                break;
            current = (*parent)->parentID;
        }
    }

    // Each folder's contents must be one contiguous run in the array, right after it:
    // that is what makes one pass over the array a correct bottom-to-top traversal.
    {
        QVector<int> open; // folder indices whose contents have not ended yet
        for (int i = 0; i < manifest.layers.size(); ++i) {
            const LayerRecord &layer = manifest.layers[i];
            while (!open.isEmpty() && manifest.layers[open.back()].id != layer.parentID)
                open.pop_back();
            if (!layer.parentID.isNull() && open.isEmpty())
                return fail(QStringLiteral("The folder “%1”'s contents are not stored together.")
                                .arg(manifest.layers[i].name));
            if (layer.isGroup)
                open.push_back(i);
        }
    }

    if (!manifest.activeLayerID.isNull() && !byID.contains(manifest.activeLayerID))
        return fail(QStringLiteral("The layer the project had selected is not there."));
    if (manifest.guides.size() > 1'000)
        return fail(QStringLiteral("The project has more than 1,000 guides."));
    QSet<QUuid> guideIDs;
    for (const Guide &guide : manifest.guides) {
        if (guideIDs.contains(guide.id) || !std::isfinite(guide.position)
            || std::abs(guide.position) > 1'000'000)
            return fail(QStringLiteral("A guide is damaged or out of range."));
        if (guide.axis != QLatin1StringView("horizontal") && guide.axis != QLatin1StringView("vertical"))
            return fail(QStringLiteral("A guide has an unknown direction."));
        guideIDs.insert(guide.id);
    }
    return true;
}

QHash<QUuid, int> layerIndex(const Manifest &manifest)
{
    QHash<QUuid, int> index;
    index.reserve(manifest.layers.size());
    for (int i = 0; i < manifest.layers.size(); ++i)
        index.insert(manifest.layers[i].id, i);
    return index;
}

OrderResult resolveOrder(const Manifest &manifest)
{
    OrderResult result;
    QHash<QUuid, QVector<int>> children;
    QVector<int> roots;
    for (int i = 0; i < manifest.layers.size(); ++i) {
        const LayerRecord &layer = manifest.layers[i];
        if (layer.parentID.isNull())
            roots.push_back(i);
        else
            children[layer.parentID].push_back(i);
    }

    std::function<void(int, int, bool)> visit = [&](int index, int depth, bool shown) {
        if (depth > 64)
            return;
        const LayerRecord &layer = manifest.layers[index];
        const bool visible = shown && layer.visible;
        result.order.push_back(layer.id);
        result.visible.insert(layer.id, visible);
        if (visible && !layer.isGroup)
            result.drawn.push_back(layer.id);
        if (layer.isGroup) {
            const auto found = children.constFind(layer.id);
            if (found != children.constEnd()) {
                for (int child : *found)
                    visit(child, depth + 1, visible);
            }
        }
    };
    for (int root : roots)
        visit(root, 0, true);
    return result;
}

double effectiveOpacity(const Manifest &manifest, const QHash<QUuid, int> &index, int layerIndexValue)
{
    double opacity = 1;
    int depth = 0;
    int current = layerIndexValue;
    while (current >= 0 && depth <= 64) {
        const LayerRecord &layer = manifest.layers[current];
        opacity *= layer.opacity;
        if (layer.parentID.isNull())
            break;
        const auto parent = index.constFind(layer.parentID);
        if (parent == index.constEnd())
            break;
        current = *parent;
        ++depth;
    }
    return opacity;
}

} // namespace comp
