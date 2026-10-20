#include "CompPackage.h"

#include "Shapes.h"

#include "DeepLayer.h"
#include "Exr.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QImageReader>
#include <QImageWriter>
#include <QJsonDocument>
#include <QSaveFile>
#include <QStringList>

#include <algorithm>

namespace comp {
namespace {

constexpr qint64 kMaxManifestBytes = 4 * 1024 * 1024;
constexpr qint64 kMaxAssetBytes = 512 * 1024 * 1024;
constexpr int kMaxSide = 30'000;

QString readManifestText(const QString &path, QString *error)
{
    QFile file(QDir(path).filePath(QStringLiteral("manifest.json")));
    if (!file.exists()) {
        if (error)
            *error = QStringLiteral("This folder is not a Compositor project: it has no manifest.json.");
        return {};
    }
    if (file.size() > kMaxManifestBytes) {
        if (error)
            *error = QStringLiteral("The project's manifest is larger than 4 MB, which this build rejects.");
        return {};
    }
    if (!file.open(QIODevice::ReadOnly)) {
        if (error)
            *error = QStringLiteral("The project's manifest could not be read.");
        return {};
    }
    return QString::fromUtf8(file.readAll());
}

std::optional<QImage> readImage(const QString &file, QString *error)
{
    const qint64 size = QFileInfo(file).size();
    if (size <= 0 || size > kMaxAssetBytes) {
        if (error)
            *error = QStringLiteral("An image inside the project is missing or larger than 512 MB.");
        return std::nullopt;
    }
    QImageReader reader(file);
    reader.setAutoTransform(false);
    reader.setDecideFormatFromContent(true);
    const QImage image = reader.read();
    if (image.isNull()) {
        if (error)
            *error = QStringLiteral("An image inside the project is missing or damaged: %1")
                         .arg(QFileInfo(file).fileName());
        return std::nullopt;
    }
    if (image.width() > kMaxSide || image.height() > kMaxSide
        || qint64(image.width()) * image.height() > 100'000'000) {
        if (error)
            *error = QStringLiteral("An image inside the project is larger than the supported 30,000 pixels a side.");
        return std::nullopt;
    }
    return image;
}

} // namespace

QStringList readableImagePatterns()
{
    QStringList patterns;
    const QList<QByteArray> formats = QImageReader::supportedImageFormats();
    for (const QByteArray &format : formats)
        patterns << QStringLiteral("*.%1").arg(QString::fromLatin1(format.toLower()));
    patterns.removeDuplicates();
    return patterns;
}

std::optional<QImage> loadImageFile(const QString &path, QString *error)
{
    return readImage(path, error);
}

std::optional<Project> loadProject(const QString &path, QString *error)
{
    const QDir directory(path);
    if (!directory.exists()) {
        if (error)
            *error = QStringLiteral("That project folder is not there.");
        return std::nullopt;
    }

    const QString text = readManifestText(path, error);
    if (text.isEmpty())
        return std::nullopt;

    QJsonParseError parseError{};
    const QJsonDocument document = QJsonDocument::fromJson(text.toUtf8(), &parseError);
    if (parseError.error != QJsonParseError::NoError || !document.isObject()) {
        if (error)
            *error = QStringLiteral("The project's manifest is not valid JSON.");
        return std::nullopt;
    }

    auto manifest = manifestFromJson(document.object(), error);
    if (!manifest)
        return std::nullopt;

    Project project;
    project.manifest = *manifest;
    project.path = path;
    const QDir imagesDirectory = directory.filePath(QStringLiteral("images"));

    for (const LayerRecord &layer : std::as_const(project.manifest.layers)) {
        // An HDR layer's asset is an EXR, which only version 13 and later may hold.
        const bool exr = layer.imageFile.endsWith(QLatin1String(".exr"), Qt::CaseInsensitive);
        if (exr && project.manifest.version < 13) {
            if (error)
                *error = QStringLiteral("Layer “%1” is an HDR layer, which needs format version 13 or "
                                        "later; this project is version %2.")
                             .arg(layer.name)
                             .arg(project.manifest.version);
            return std::nullopt;
        }
        if (!layer.imageFile.isEmpty()) {
            if (!imagesDirectory.exists(layer.imageFile)) {
                if (error)
                    *error = QStringLiteral("Layer “%1”'s pixels are missing from the project.").arg(layer.name);
                return std::nullopt;
            }
            if (exr) {
                auto wide = readExr(imagesDirectory.filePath(layer.imageFile), error);
                if (!wide)
                    return std::nullopt;
                // The half floats are the layer; the 8-bit copy the tools use is that picture with
                // its highlights brought down to white and dithered, which is what the canvas shows.
                project.hdr.insert(layer.id, wide->pixels);
                project.images.insert(layer.id, ditheredFromDeep(canonicalDeep(
                                                       wide->pixels.convertToFormat(QImage::Format_RGBA64_Premultiplied))));
            } else {
                auto image = readImage(imagesDirectory.filePath(layer.imageFile), error);
                if (!image)
                    return std::nullopt;
                project.images.insert(layer.id, image->convertToFormat(QImage::Format_RGBA8888));
            }
        }

        // A shape layer loads live: the pixels in the project are what its shape drew, so the record
        // and the drawing agree until something else edits them.
        if (layer.shape && project.images.contains(layer.id))
            project.shapeHashes.insert(layer.id, shapeImageHash(project.images.value(layer.id)));

        // A 16-bit asset beside the 8-bit one is the layer's precision; the copy in `images` stays
        // the 8-bit version the tools and the canvas use. Version 12 is where 16-bit pixels arrived.
        if (!layer.imageFile.isEmpty() && !exr) {
            const QString deepName = layer.imageFile.left(layer.imageFile.size() - 4) + QStringLiteral(".deep.png");
            if (imagesDirectory.exists(deepName)) {
                if (project.manifest.version < 12) {
                    if (error)
                        *error = QStringLiteral("Layer “%1” holds 16-bit pixels, which need format version "
                                                "12 or later; this project is version %2.")
                                     .arg(layer.name)
                                     .arg(project.manifest.version);
                    return std::nullopt;
                }
                auto deep = readImage(imagesDirectory.filePath(deepName), error);
                if (!deep)
                    return std::nullopt;
                project.deep.insert(layer.id, canonicalDeep(*deep));
            }
        }
        if (!layer.maskFile.isEmpty()) {
            if (!imagesDirectory.exists(layer.maskFile)) {
                if (error)
                    *error = QStringLiteral("Layer “%1”'s mask is missing from the project.").arg(layer.name);
                return std::nullopt;
            }
            auto mask = readImage(imagesDirectory.filePath(layer.maskFile), error);
            if (!mask)
                return std::nullopt;
            if (mask->width() > kMaxSide || mask->height() > kMaxSide) {
                if (error)
                    *error = QStringLiteral("A mask is larger than the supported 30,000 pixels a side.");
                return std::nullopt;
            }
            project.masks.insert(layer.id, mask->convertToFormat(QImage::Format_Grayscale8));
        }
    }
    return project;
}

bool saveProject(const Project &project, const QString &path, QString *error)
{
    Manifest manifest = project.manifest;
    // The format's own rules: 16-bit pixels arrived in version 12 and HDR layers in version 13, so a
    // document that holds them cannot be written as an older format.
    if (!project.deep.isEmpty() && project.manifest.version < 12) {
        if (error)
            *error = QStringLiteral("16-bit layer pixels need format version 12 or later; this document "
                                    "is version %1.").arg(project.manifest.version);
        return false;
    }
    if (!project.hdr.isEmpty() && project.manifest.version < 13) {
        if (error)
            *error = QStringLiteral("HDR layers need format version 13 or later; this document is "
                                    "version %1.").arg(project.manifest.version);
        return false;
    }
    // An HDR layer's own asset is the EXR, as the original stores it.
    for (LayerRecord &layer : manifest.layers) {
        if (project.hdr.contains(layer.id))
            layer.imageFile = uuidString(layer.id) + QStringLiteral(".exr");
    }
    manifest.version = Manifest::kCurrentVersion;
    if (!validateManifest(manifest, error))
        return false;

    const QFileInfo target(path);
    if (target.exists() && !target.isDir()) {
        if (error)
            *error = QStringLiteral("A file with that name is already there.");
        return false;
    }

    const QString parent = target.absolutePath();
    const QString staging = parent + QStringLiteral("/.") + target.fileName()
        + QStringLiteral(".saving");
    QDir().mkpath(staging);
    QDir stagingDirectory(staging);
    if (!stagingDirectory.exists()) {
        if (error)
            *error = QStringLiteral("The project could not be written beside %1.").arg(parent);
        return false;
    }
    // A run that died midway leaves its staging folder behind; start from scratch.
    for (const QString &entry : stagingDirectory.entryList(QDir::Files | QDir::Dirs | QDir::NoDotAndDotDot)) {
        const QString stale = stagingDirectory.filePath(entry);
        if (QFileInfo(stale).isDir())
            QDir(stale).removeRecursively();
        else
            QFile::remove(stale);
    }
    stagingDirectory.mkpath(QStringLiteral("images"));

    for (const LayerRecord &layer : manifest.layers) {
        const auto writeAsset = [&](const QString &name, const QImage &image) {
            QImageWriter writer(stagingDirectory.filePath(QStringLiteral("images/") + name), "png");
            writer.setCompression(6);
            return writer.write(image);
        };
        // An HDR layer's asset is the EXR itself: half floats keep what a PNG would clip.
        if (const auto hdr = project.hdr.constFind(layer.id); hdr != project.hdr.constEnd()) {
            if (layer.imageFile.isEmpty()) {
                if (error)
                    *error = QStringLiteral("Layer “%1” has nowhere to save its HDR pixels.").arg(layer.name);
                return false;
            }
            QString exrReason;
            if (!writeExrHalf(*hdr, stagingDirectory.filePath(QStringLiteral("images/") + layer.imageFile),
                              &exrReason)) {
                if (error)
                    *error = QStringLiteral("Layer “%1”'s HDR pixels could not be encoded: %2")
                                 .arg(layer.name, exrReason);
                return false;
            }
        } else if (!layer.imageFile.isEmpty()) {
            const auto found = project.images.constFind(layer.id);
            if (found == project.images.constEnd()) {
                if (error)
                    *error = QStringLiteral("Layer “%1” has no pixels to save.").arg(layer.name);
                return false;
            }
            if (!writeAsset(layer.imageFile, *found)) {
                if (error)
                    *error = QStringLiteral("Layer “%1” could not be encoded.").arg(layer.name);
                return false;
            }
        }
        // 16-bit pixels go beside the 8-bit copy, so the precision survives a save and reload.
        // A 16-bit layer keeps a copy beside its asset; an HDR one is already an EXR, so it needs none.
        if (const auto deep = project.deep.constFind(layer.id);
            deep != project.deep.constEnd() && !project.hdr.contains(layer.id)) {
            const QString base = layer.imageFile.isEmpty()
                ? uuidString(layer.id) + QStringLiteral(".png")
                : layer.imageFile;
            const QString name = base.left(base.size() - 4) + QStringLiteral(".deep.png");
            if (!writeAsset(name, *deep)) {
                if (error)
                    *error = QStringLiteral("Layer “%1”'s 16-bit pixels could not be encoded.").arg(layer.name);
                return false;
            }
        }

        if (!layer.maskFile.isEmpty()) {
            const auto found = project.masks.constFind(layer.id);
            if (found == project.masks.constEnd()) {
                if (error)
                    *error = QStringLiteral("Layer “%1”'s mask has no pixels to save.").arg(layer.name);
                return false;
            }
            if (!writeAsset(layer.maskFile, *found)) {
                if (error)
                    *error = QStringLiteral("Layer “%1”'s mask could not be encoded.").arg(layer.name);
                return false;
            }
        }
    }

    const QByteArray metadata = QJsonDocument(manifestToJson(manifest)).toJson(QJsonDocument::Indented);
    if (metadata.size() > kMaxManifestBytes) {
        if (error)
            *error = QStringLiteral("The project's manifest grew past 4 MB.");
        return false;
    }
    QSaveFile manifestFile(stagingDirectory.filePath(QStringLiteral("manifest.json")));
    if (!manifestFile.open(QIODevice::WriteOnly) || manifestFile.write(metadata) != metadata.size()
        || !manifestFile.commit()) {
        if (error)
            *error = QStringLiteral("The project's manifest could not be written.");
        return false;
    }

    // Quick Look's Space-bar preview: carried over rather than regenerated.
    const QDir oldPackage(path);
    if (oldPackage.exists(QStringLiteral("QuickLook")))
        QDir().rename(oldPackage.filePath(QStringLiteral("QuickLook")),
                      stagingDirectory.filePath(QStringLiteral("QuickLook")));

    // Swap: the old package aside, the new one in, then the old one gone. Any failure in
    // the middle puts the old package back.
    const QString previous = parent + QStringLiteral("/.") + target.fileName()
        + QStringLiteral(".previous");
    QDir().remove(previous);
    const bool hadOld = QDir(path).exists();
    if (hadOld && !QDir().rename(path, previous)) {
        if (error)
            *error = QStringLiteral("The existing project could not be moved aside to replace it.");
        return false;
    }
    if (!QDir().rename(staging, path)) {
        if (hadOld)
            QDir().rename(previous, path);
        if (error)
            *error = QStringLiteral("The project could not be put in place.");
        return false;
    }
    if (hadOld)
        QDir(previous).removeRecursively();
    return true;
}

} // namespace comp
