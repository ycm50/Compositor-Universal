#include "RawShadows.h"

#include <QCoreApplication>
#include <QFile>
#include <QFileInfo>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <vector>

namespace comp {
namespace {

double decodeSrgb(double value)
{
    return value <= 0.04045 ? value / 12.92 : std::pow((value + 0.055) / 1.055, 2.4);
}

double encodeSrgb(double value)
{
    value = std::clamp(value, 0.0, 1.0);
    return value <= 0.0031308 ? value * 12.92 : 1.055 * std::pow(value, 1.0 / 2.4) - 0.055;
}

double luminanceOf(double red, double green, double blue)
{
    return 0.2126 * red + 0.7152 * green + 0.0722 * blue;
}

/// The mean of a square window, separable and running, as `box_mean_plane` does it.
void boxMeanPlane(const std::vector<float> &source, std::vector<float> &target, int width, int height, int radius)
{
    std::vector<float> temp(size_t(width) * size_t(height));
    for (int y = 0; y < height; ++y) {
        const float *row = source.data() + size_t(y) * size_t(width);
        double sum = 0;
        size_t low = 0, high = 0;
        for (int x = 0; x < width; ++x) {
            const size_t wantLow = x > radius ? size_t(x - radius) : 0;
            const size_t wantHigh = x + radius + 1 < width ? size_t(x + radius + 1) : size_t(width);
            while (high < wantHigh)
                sum += row[high++];
            while (low < wantLow)
                sum -= row[low++];
            temp[size_t(y) * size_t(width) + size_t(x)] = float(sum / double(high - low));
        }
    }
    for (int x = 0; x < width; ++x) {
        double sum = 0;
        size_t low = 0, high = 0;
        for (int y = 0; y < height; ++y) {
            const size_t wantLow = y > radius ? size_t(y - radius) : 0;
            const size_t wantHigh = y + radius + 1 < height ? size_t(y + radius + 1) : size_t(height);
            while (high < wantHigh)
                sum += temp[high++ * size_t(width) + size_t(x)];
            while (low < wantLow)
                sum -= temp[low++ * size_t(width) + size_t(x)];
            target[size_t(y) * size_t(width) + size_t(x)] = float(sum / double(high - low));
        }
    }
}

QString assetPath;

} // namespace

void RawShadows::setAssetPath(const QString &path)
{
    assetPath = path;
}

const RawShadows &RawShadows::shared()
{
    static RawShadows shadows;
    static bool tried = false;
    if (!tried) {
        tried = true;
        QStringList candidates;
        if (!assetPath.isEmpty())
            candidates << assetPath;
        if (const QByteArray fromEnv = qgetenv("COMP_RAWSHADOWS"); !fromEnv.isEmpty())
            candidates << QString::fromLocal8Bit(fromEnv);
        const QString base = QCoreApplication::applicationDirPath();
        candidates << base + QStringLiteral("/assets/rawshadows.bin")
                   << base + QStringLiteral("/../assets/rawshadows.bin")
#ifdef COMP_ASSET_DIR
                   << QStringLiteral(COMP_ASSET_DIR) + QStringLiteral("/rawshadows.bin")
#endif
            ;
        for (const QString &candidate : candidates) {
            if (QFileInfo::exists(candidate) && shadows.load(candidate))
                break;
        }
    }
    return shadows;
}

bool RawShadows::load(const QString &path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return false;
    const QByteArray data = file.readAll();
    if (data.size() < 34 || !data.startsWith("CRS2"))
        return false;
    const auto *bytes = reinterpret_cast<const quint8 *>(data.constData());
    const auto int16At = [bytes](int at) { return int(qint16(quint16(bytes[at]) | quint16(bytes[at + 1]) << 8)); };
    const auto floatAt = [bytes](int at) {
        const quint32 bits = quint32(bytes[at]) | quint32(bytes[at + 1]) << 8 | quint32(bytes[at + 2]) << 16
            | quint32(bytes[at + 3]) << 24;
        float value = 0;
        std::memcpy(&value, &bits, sizeof(value));
        return value;
    };
    const int sets = int16At(4), amounts = int16At(6), xCount = int16At(8), kCount = int16At(10), terms = int16At(12);
    const int per = xCount * kCount * terms;
    const int header = 34;
    if (sets != 2 || amounts <= 0 || terms != 3 || xCount < 2 || kCount < 1)
        return false;
    if (data.size() != header + amounts * 4 + sets * amounts * per * 4)
        return false;

    Tables tables;
    tables.normalFrom = double(floatAt(14));
    tables.xLow = floatAt(18);
    tables.xStep = floatAt(22);
    tables.kLow = floatAt(26);
    tables.kStep = floatAt(30);
    tables.xCount = xCount;
    tables.kCount = kCount;
    tables.amounts.resize(amounts);
    for (int index = 0; index < amounts; ++index)
        tables.amounts[index] = double(floatAt(header + index * 4));
    const int start = header + amounts * 4;
    tables.coefficients.resize(sets);
    for (int set = 0; set < sets; ++set) {
        tables.coefficients[set].resize(amounts);
        for (int amount = 0; amount < amounts; ++amount) {
            tables.coefficients[set][amount].resize(per);
            for (int term = 0; term < per; ++term)
                tables.coefficients[set][amount][term] = floatAt(start + ((set * amounts + amount) * per + term) * 4);
        }
    }
    m_tables = tables;
    return true;
}

void RawShadows::apply(QImage &pixels, double amount, double scale) const
{
    if (!m_tables || amount == 0 || pixels.format() != QImage::Format_RGBA8888_Premultiplied)
        return;
    const Tables &tables = *m_tables;
    const int width = pixels.width(), height = pixels.height();
    if (width <= 0 || height <= 0)
        return;

    double decoded[256];
    for (int level = 0; level < 256; ++level)
        decoded[level] = decodeSrgb(level / 255.0);

    // The reference: textured pixels, those differing from a neighbour; every pixel if none do.
    double textured = 0, texturedCount = 0, all = 0, allCount = 0;
    for (int y = 0; y < height; ++y) {
        const quint8 *row = pixels.constScanLine(y);
        for (int x = 0; x < width; ++x) {
            const quint8 *pixel = row + x * 4;
            if (pixel[3] == 0)
                continue;
            const double alpha = pixel[3];
            const auto channel = [&](int index) {
                return pixel[3] == 255 ? decoded[pixel[index]] : decodeSrgb(std::min(1.0, pixel[index] / alpha));
            };
            const double luminance = luminanceOf(channel(0), channel(1), channel(2));
            all += luminance;
            allCount += 1;
            const quint8 value = pixel[1];
            const bool varied = (x > 0 && pixel[-4 + 1] != value) || (x + 1 < width && pixel[4 + 1] != value)
                || (y > 0 && (pixel - pixels.bytesPerLine())[1] != value)
                || (y + 1 < height && (pixel + pixels.bytesPerLine())[1] != value);
            if (varied) {
                textured += luminance;
                texturedCount += 1;
            }
        }
    }
    const double floorY = 1.0 / 8192;
    const double key = std::log2(std::max(floorY, texturedCount > 0 ? textured / texturedCount
                                                                   : allCount > 0 ? all / allCount : 0.18));

    // The coefficients for this amount, blended between the fitted ones either side of it, zero itself
    // being no change.
    std::vector<std::pair<double, const QVector<float> *>> points;
    const int set = double(std::max(width, height)) / (scale > 0 ? scale : 1) >= tables.normalFrom ? 1 : 0;
    for (int index = 0; index < tables.amounts.size(); ++index)
        points.emplace_back(tables.amounts.at(index), &tables.coefficients[size_t(set)][size_t(index)]);
    points.emplace_back(0.0, nullptr);
    std::sort(points.begin(), points.end(), [](const auto &left, const auto &right) {
        return left.first < right.first;
    });
    const double value = std::clamp(amount, points.front().first, points.back().first);
    size_t index = 0;
    while (index < points.size() - 2 && value > points[index + 1].first)
        ++index;
    const auto &lowPoint = points[index];
    const auto &highPoint = points[index + 1];
    const double span = highPoint.first - lowPoint.first;
    const float t = float(span > 0 ? (value - lowPoint.first) / span : 0.0);
    const size_t count = tables.coefficients.front().front().size();
    std::vector<float> fitted(count);
    for (size_t term = 0; term < count; ++term) {
        const float lower = lowPoint.second ? (*lowPoint.second)[term] : 0.0f;
        const float upper = highPoint.second ? (*highPoint.second)[term] : 0.0f;
        fitted[term] = lower * (1 - t) + upper * t;
    }

    // The smoothing, on a copy small enough to blur affordably.
    const int shortSide = std::min(width, height);
    const int step = shortSide / 384 > 1 ? shortSide / 384 : 1;
    const int lowWidth = (width + step - 1) / step, lowHeight = (height + step - 1) / step;
    const size_t cells = size_t(lowWidth) * size_t(lowHeight);
    std::vector<float> low(cells, 0.0f), weight(cells, 0.0f), mean(cells), square(cells), first(cells), second(cells);
    for (int y = 0; y < height; ++y) {
        const quint8 *row = pixels.constScanLine(y);
        float *lowRow = low.data() + size_t(y / step) * size_t(lowWidth);
        float *weightRow = weight.data() + size_t(y / step) * size_t(lowWidth);
        for (int x = 0; x < width; ++x) {
            const quint8 *pixel = row + x * 4;
            if (pixel[3] == 0)
                continue;
            const double alpha = pixel[3];
            const auto channel = [&](int index) {
                return pixel[3] == 255 ? decoded[pixel[index]] : decodeSrgb(std::min(1.0, pixel[index] / alpha));
            };
            lowRow[x / step] += float(std::log2(std::max(floorY, luminanceOf(channel(0), channel(1), channel(2)))));
            weightRow[x / step] += 1;
        }
    }
    for (size_t cell = 0; cell < cells; ++cell)
        low[cell] = weight[cell] > 0 ? low[cell] / weight[cell] : float(key);
    const int lowShort = std::min(lowWidth, lowHeight);
    int radius = int(std::lround(0.25 * lowShort));
    if (radius < 1)
        radius = 1;
    const float epsilon = 1.5f;
    boxMeanPlane(low, mean, lowWidth, lowHeight, radius);
    for (size_t cell = 0; cell < cells; ++cell)
        first[cell] = low[cell] * low[cell];
    boxMeanPlane(first, square, lowWidth, lowHeight, radius);
    for (size_t cell = 0; cell < cells; ++cell) {
        const float variance = std::max(0.0f, square[cell] - mean[cell] * mean[cell]);
        first[cell] = variance / (variance + epsilon);
        second[cell] = mean[cell] - first[cell] * mean[cell];
    }
    std::vector<float> smoothA(cells), smoothB(cells);
    boxMeanPlane(first, smoothA, lowWidth, lowHeight, radius);
    boxMeanPlane(second, smoothB, lowWidth, lowHeight, radius);

    // The reference picks one pair of brightness rows for the whole picture.
    const double kp = std::clamp((key - tables.kLow) / tables.kStep, 0.0, double(tables.kCount - 1));
    const int k0 = int(kp) < tables.kCount - 1 ? int(kp) : tables.kCount - 1;
    const int k1 = k0 + 1 < tables.kCount ? k0 + 1 : k0;
    const double kt = kp - k0;
    const size_t plane = size_t(tables.xCount) * size_t(tables.kCount);

    for (int y = 0; y < height; ++y) {
        quint8 *row = pixels.scanLine(y);
        const double fy = std::clamp((y + 0.5) / step - 0.5, 0.0, double(lowHeight - 1));
        const size_t y0 = size_t(fy), y1 = y0 + 1 < size_t(lowHeight) ? y0 + 1 : y0;
        const double ty = fy - double(y0);
        for (int x = 0; x < width; ++x) {
            quint8 *pixel = row + x * 4;
            const double alpha = pixel[3];
            if (alpha == 0)
                continue;
            const auto channel = [&](int index) {
                return pixel[3] == 255 ? decoded[pixel[index]] : decodeSrgb(std::min(1.0, pixel[index] / alpha));
            };
            const double red = channel(0), green = channel(1), blue = channel(2);
            const double luminance = luminanceOf(red, green, blue);
            if (luminance <= floorY)
                continue;
            const double fx = std::clamp((x + 0.5) / step - 0.5, 0.0, double(lowWidth - 1));
            const size_t x0 = size_t(fx), x1 = x0 + 1 < size_t(lowWidth) ? x0 + 1 : x0;
            const double tx = fx - double(x0);
            const auto samplePlane = [&](const std::vector<float> &planeValues) {
                const double top = planeValues[y0 * size_t(lowWidth) + x0] * (1 - tx)
                    + planeValues[y0 * size_t(lowWidth) + x1] * tx;
                const double bottom = planeValues[y1 * size_t(lowWidth) + x0] * (1 - tx)
                    + planeValues[y1 * size_t(lowWidth) + x1] * tx;
                return top * (1 - ty) + bottom * ty;
            };
            const double sa = samplePlane(smoothA);
            const double sb = samplePlane(smoothB);
            const double level = std::log2(luminance);
            const double region = sa * level + sb;
            const double detail = level - region;
            const double xp = std::clamp((region - key - tables.xLow) / tables.xStep, 0.0, double(tables.xCount - 1));
            const int x0c = int(xp) < tables.xCount - 1 ? int(xp) : tables.xCount - 2;
            const double xt = xp - x0c;
            double term[3];
            for (int slot = 0; slot < 3; ++slot) {
                const float *coefficients = fitted.data() + size_t(slot) * plane;
                const double row0 = coefficients[size_t(k0) * size_t(tables.xCount) + size_t(x0c)] * (1 - xt)
                    + coefficients[size_t(k0) * size_t(tables.xCount) + size_t(x0c + 1)] * xt;
                const double row1 = coefficients[size_t(k1) * size_t(tables.xCount) + size_t(x0c)] * (1 - xt)
                    + coefficients[size_t(k1) * size_t(tables.xCount) + size_t(x0c + 1)] * xt;
                term[slot] = row0 * (1 - kt) + row1 * kt;
            }
            const double lift = term[0] + term[1] * std::max(detail, 0.0) + term[2] * std::min(detail, 0.0);
            const double gain = std::exp2(lift);
            const auto premultiply = [alpha](double channelValue) {
                return quint8(std::min(alpha, std::max(0.0, std::round(encodeSrgb(channelValue) * alpha))));
            };
            pixel[0] = premultiply(red * gain);
            pixel[1] = premultiply(green * gain);
            pixel[2] = premultiply(blue * gain);
        }
    }
}

} // namespace comp
