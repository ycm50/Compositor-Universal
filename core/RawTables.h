#pragma once
//
// Camera Raw's measured tables.
//
// Photoshop's Camera Raw sliders were recorded, table by table, and the tables live in `assets/rawtables`:
// for each slider stop and each channel, the level change every entry of a 17-step 3D grid makes,
// stored as a running difference. Composing the tables a develop asks for, in Camera Raw's order,
// gives one 33-step grid that is looked up once per pixel — which is how the same numbers come out
// here as in Photoshop rather than an approximation of them.

#include <QImage>
#include <QString>

#include <array>
#include <optional>

namespace comp {

/// One step of a develop: up to eight measured tables blended together, and how much of each.
struct RawStage {
    std::array<const quint8 *, 8> table{};
    std::array<float, 8> weight{};
};

/// What the adaptive sliders read from the picture before any of them: Contrast adapts to the mean
/// brightest channel, Highlights to its log-average, both in sRGB levels.
struct RawBrightness {
    double brightest = 128.0;
    double luminance = 128.0;
    double logBrightest = 128.0;
};

class RawTables {
public:
    /// The tables, loaded from the asset on first use. `valid()` is false when the asset is missing,
    /// and then a develop falls back to its own tone curve rather than failing.
    static const RawTables &shared();

    /// Where the asset is. Set once at start-up; the default looks beside the executable and in the
    /// source tree the build was configured from.
    static void setAssetPath(const QString &path);

    bool valid() const { return !m_tables.isEmpty(); }
    int size() const { return kSize; }
    static constexpr int kSize = 17;
    static constexpr int kGrid = 33;
    /// Where the twenty-one exposure tables begin in the asset, which the optics correction reads too.
    static constexpr int kExposureTableStart = 81;

    /// The table at `index`, 17³ entries of three channels.
    const quint8 *table(int index) const;

    /// Sliders in Camera Raw's units, each -100…100 unless noted.
    RawStage whiteBalance(double temperature, double tint) const;
    /// A slider on a run of tables `step` apart from `low`.
    RawStage stage(int start, double value, double low, double step, int tables) const;
    /// Exposure, −5…5 by half stops.
    RawStage exposure(double stops) const;
    /// A slider whose tables were measured at seven picture brightnesses as well: the four around
    /// both are blended.
    RawStage adaptive(int start, double value, double brightness) const;
    /// A slider measured every 50 in five tables (−100, −50, 0, 50, 100).
    RawStage fifty(int start, double value) const;

    /// The develop's stages in Camera Raw's order, leaving out the sliders at zero.
    /// Color Grading: four wheels (shadows, midtones, highlights, global by index) with their
    /// luminance sliders, a balance between the shadow and highlight wheels and the blending between
    /// the measured sets.
    struct Grading {
        std::array<double, 4> hue{};
        std::array<double, 4> saturation{};
        std::array<double, 4> luminance{};
        double balance = 0;
        double blending = 50;
    };
    QVector<RawStage> gradingStages(const Grading &grading) const;

    /// The develop stages in Camera Raw order. Calibration runs first and the parametric curve last,
    /// both as up to six and four five-table sliders.
    QVector<RawStage> stages(double exposure, double contrast, double highlights, double shadows,
                             double whites, double blacks, double temperature, double tint, double vibrance,
                             double saturation, const RawBrightness &brightness,
                             const std::array<double, 6> &calibration,
                             const std::array<double, 4> &curve,
                             const std::array<double, 24> &mixer,
                             const Grading &grading) const;

    /// How many of the stages run before Shadows, which is a pass of its own: exposure, white
    /// balance, contrast and highlights.
    int stagesBeforeShadows(double exposureStops, double contrast, double highlights, double temperature,
                            double tint) const;

    /// Composes `stages` into one grid table, or nothing when there are none.'
    QVector<float> compose(const QVector<RawStage> &stages) const;

    /// Applies a composed table to premultiplied RGBA8888 pixels, the way `adjust_camera_raw` does.
    /// `clipping` 1 shows what is blown out, 2 what is crushed; 0 is the picture itself.
    static void apply(QImage &pixels, const float *table, int grid = kGrid, int clipping = 0);

    /// The same for 16-bit premultiplied RGBA, so a wide layer keeps its precision through a develop.
    static void applyWide(QImage &pixels, const float *table, int grid = kGrid);

    /// One color through a composed table, for tests and for the neutralizer.
    static void lookup(const float *table, int grid, double *red, double *green, double *blue);

    /// The measurements the adaptive sliders read.
    static RawBrightness brightness(const QImage &pixels);

private:
    RawTables() = default;
    bool load(const QString &path);

    QVector<quint8> m_tables;
    int m_count = 0;
};

} // namespace comp
