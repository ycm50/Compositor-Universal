#pragma once
//
// The project manifest: a document's pixels are PNGs beside it, and everything about how
// they are arranged lives in one JSON file. The format is the original app's, version 14,
// and this reader accepts versions 1 to 14 as it does.
//
// Keys this build does not interpret yet — adjustment layers, effects, editable text,
// shape styles — are kept in `passthrough` and written back unchanged, so a project edited
// here and opened in the Swift build loses nothing.

#include "Types.h"

#include <QColor>
#include <QHash>
#include <QJsonObject>
#include <QSizeF>
#include <QString>
#include <QVector>
#include <QUuid>

#include <optional>

namespace comp {

/// A user-placed alignment line. Horizontal guides sit at a document Y, vertical at an X.
struct Guide {
    QUuid id;
    QString axis; // "horizontal" or "vertical"
    double position = 0;
};

/// One stretch of a text layer's string with its own color, family or size, for the letters a
/// selection was styled with. Anything left unset takes the layer's own style.
struct TextRun {
    int start = 0;  // index into the whole string, in UTF-16 units
    int length = 0;
    std::optional<QColor> color;
    std::optional<QString> fontFamily;
    std::optional<double> pointSize;

    bool operator==(const TextRun &other) const
    {
        return start == other.start && length == other.length && color == other.color
            && fontFamily == other.fontFamily && pointSize == other.pointSize;
    }
};

/// An editable text layer: its pixels are drawn from these rather than being the only copy, so the
/// string can be set again. The family is the one Photoshop named, which this build's Qt text engine
/// may or may not have. A paragraph text carries the box it wraps inside; point text has none.
struct TextLayerRecord {
    QString text;
    QString fontFamily;
    double pointSize = 12;
    QColor color{ Qt::black };
    double lineSpacing = 1.0;
    double letterSpacing = 0;
    std::optional<QSizeF> frame;
    bool antialias = true;
    TextAlign alignment = TextAlign::Left;
    /// Styled stretches of the string, in order, overriding the layer's own style where they sit.
    QVector<TextRun> runs;
};

struct LayerRecord {
    QUuid id;
    QString name;
    bool visible = true;
    Transform transform;
    QString imageFile; // empty when the layer holds no pixels (a folder, an adjustment)
    QString maskFile;
    bool maskEnabled = true;
    std::optional<Transform> maskPlacement;
    bool maskLinked = true;
    QUuid parentID; // null for a root layer
    bool isGroup = false;
    double opacity = 1;
    BlendMode blendMode = BlendMode::Normal;
    QUuid maskSourceID; // the clipping mask's base
    /// Set when the layer is text: its pixels are this text drawn, and stay editable.
    std::optional<TextLayerRecord> text;
    /// The shape this layer still is, so it can be drawn again at a new size. Dropped once its pixels
    /// are edited another way.
    std::optional<ShapeStyle> shape;
    QJsonObject passthrough;
};

struct Manifest {
    /// 15 adds editable text layers.
    static constexpr int kCurrentVersion = 16;
    static constexpr int kMinimumVersion = 1;
    /// 30,000 pixels a side, as the original's DocumentLimits allows.
    static constexpr int kMaxSide = 30'000;

    QString format = QStringLiteral("com.compositor.project");
    int version = kCurrentVersion;
    QString colorSpace = QStringLiteral("sRGB");
    double resolution = 72;
    QUuid documentID;
    int width = 1;
    int height = 1;
    QUuid activeLayerID;
    /// Flat, in the manifest's own order: siblings bottom to top, a folder's contents a
    /// contiguous run right after it.
    QVector<LayerRecord> layers;
    QVector<Guide> guides;
    QJsonObject passthrough;
};

/// The UUID as the original spells it in asset filenames: uppercase, no braces.
QString uuidString(const QUuid &id);

/// Parses a manifest; on failure `error` says what was wrong in the user's terms.
std::optional<Manifest> manifestFromJson(const QJsonObject &json, QString *error);

QJsonObject manifestToJson(const Manifest &manifest);

/// Accepts or rejects a manifest by the same rules the original applies before replacing
/// the live document: known version, sRGB, sane dimensions, unique ids, a valid tree.
bool validateManifest(const Manifest &manifest, QString *error);

// --- Tree helpers -----------------------------------------------------------------

/// Layer index by id.
QHash<QUuid, int> layerIndex(const Manifest &manifest);

/// Ids in drawing order — each folder before its contents, bottom to top — with the ones
/// that show. Folders are listed too; callers that draw skip them.
struct OrderResult {
    QVector<QUuid> order;
    QHash<QUuid, bool> visible;
    QVector<QUuid> drawn; // non-folder layers that show, bottom to top
};
OrderResult resolveOrder(const Manifest &manifest);

/// The opacity a layer is drawn at: its own, times every folder above it.
double effectiveOpacity(const Manifest &manifest, const QHash<QUuid, int> &index, int layerIndex);

} // namespace comp
