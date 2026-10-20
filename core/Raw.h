#pragma once
//
// Camera raw: what the sensor recorded, developed deliberately.
//
// A raw file holds one value per photosite at 12-14 bits, and every choice a JPEG has already baked
// in (exposure, white balance, contrast) is still open. The document's layers are 8-bit, so that
// latitude is spent at import, under the controls below. The original does this with Core Image's
// CIRAWFilter; here the DNG (the open raw format) is decoded directly and developed in Qt + STL,
// so the same code runs on every platform.
//
// Which files: DNG is what is decoded. Vendor raws (CR2, NEF, ARW...) are recognized so the open
// dialog offers them and the reason they cannot be read says what to do instead.

#include "RawEffects.h"
#include "Curve.h"
#include "Geometry.h"
#include "RawDetail.h"
#include "RawOptics.h"
#include "RawTables.h"

#include <QImage>
#include <QPointF>
#include <QVector>
#include <QString>

#include <array>
#include <optional>

namespace comp {

/// The controls a raw develop has, kept the way the original keeps them: a record of choices plus
/// what the camera itself said, so Reset has somewhere to go back to.
struct RawDevelopSettings {
    /// Stops of exposure, either side of what the camera recorded.
    float exposure = 0.0f;
    /// Camera Raw's Light sliders, −100…100, zero meaning "as the camera recorded it".
    float contrast = 0.0f;
    float highlights = 0.0f;
    float shadows = 0.0f;
    float whites = 0.0f;
    float blacks = 0.0f;
    /// White balance the way Camera Raw's sliders read it: a shift either side of the camera's own,
    /// −100…100, not Kelvin.
    float temperature = 0.0f;
    float tint = 0.0f;
    /// Camera Raw's Color sliders, −100…100: Vibrance leaves what is already saturated and skin alone.
    float vibrance = 0.0f;
    float saturation = 0.0f;
    /// Calibration's six primaries, −100…100: hue and saturation for red, green and blue in turn.
    float calibrationRedHue = 0.0f;
    float calibrationRedSaturation = 0.0f;
    float calibrationGreenHue = 0.0f;
    float calibrationGreenSaturation = 0.0f;
    float calibrationBlueHue = 0.0f;
    float calibrationBlueSaturation = 0.0f;
    /// The Color Mixer, −100…100 for each of the eight colors (red, orange, yellow, green, aqua,
    /// blue, purple, magenta) in turn.
    std::array<float, 8> mixerHue{};
    std::array<float, 8> mixerSaturation{};
    std::array<float, 8> mixerLuminance{};
    /// Color Grading: four wheels by index (shadows, midtones, highlights, global), with the balance
    /// between the shadow and highlight wheels and the blending between the measured sets.
    RawTables::Grading grading;
    /// The parametric curve's four tones, −100…100, read at the dividers below.
    float curveShadows = 0.0f;
    float curveDarks = 0.0f;
    float curveLights = 0.0f;
    float curveHighlights = 0.0f;
    /// The curve's dividers, in percent. The tables are measured at Photoshop's own; moved from them
    /// the curve needs a pass of its own, which this build does not have, so it holds the tones as
    /// measured there and says so.
    float curveShadowSplit = 25.0f;
    float curveMidtoneSplit = 50.0f;
    float curveHighlightSplit = 75.0f;
    /// Geometry: the warp that straightens and corrects perspective, applied to the whole picture.
    RawGeometrySettings geometry;
    /// The RGB point curve, as control points in a 0…1 domain. Empty means no curve.
    QVector<QPointF> pointCurve;
    /// Camera Raw's Effects and Grain, applied after the sliders.
    RawEffectSettings effects;
    /// Camera Raw's Optics: defringe and the lens vignetting correction, after the effects.
    RawOpticsSettings optics;
    /// Camera Raw's Detail: the noise reductions and the sharpening, after the optics.
    RawDetailSettings detail;
    /// Apple's tone curve in the original: 1 is a full interpretation, 0 leaves the image flat.
    float boost = 1.0f;
    /// Luminance noise reduction, 0-1.
    float noiseReduction = 0.0f;
    /// The lens's distortion and vignetting taken out, from the profile in the file, where it has one.
    bool lensCorrection = false;
    /// Detail brought back where the camera only partly clipped (one or two channels blown).
    bool highlightRecovery = false;
    /// What the camera itself chose, in Kelvin, which is where the decode starts.
    float asShotTemperature = 5000.0f;
    float asShotTint = 0.0f;
    float asShotNoiseReduction = 0.0f;
    bool asShotLensCorrection = false;
    bool asShotHighlightRecovery = false;
    /// Which of those this file's camera allows; the others stay as they are.
    bool supportsNoiseReduction = false;
    bool supportsLensCorrection = false;
    bool supportsHighlightRecovery = false;

    bool isAsShot() const;
    void reset();
};

/// Applies a develop's sliders to an already developed picture, through the measured tables, composed
/// in Camera Raw's order. Straight RGBA8888 in and out; the same image when nothing is set, and
/// unchanged when the tables are missing.
QImage applyRawDevelop(const QImage &image, const RawDevelopSettings &settings);

/// What a raw file says about itself, before it is developed.
struct RawInfo {
    QSize size;             ///< the visible frame, after the crop the file records
    quint16 bitsPerSample = 0;
    quint16 compression = 0;
    QString model;          ///< the camera, as the file names it
    float asShotTemperature = 5000.0f;
    float asShotTint = 0.0f;
    /// Luminance noise reduction and highlight recovery work on any linear frame, so they are always
    /// offered; lens correction needs the lens profile the file may carry, which is not read yet.
    bool supportsNoiseReduction = true;
    bool supportsLensCorrection = false;
    bool supportsHighlightRecovery = true;
    bool canDecode = false; ///< true when the pixels can actually be read (uncompressed DNG for now)
    QString problem;        ///< why not, in the user's terms, when `canDecode` is false
};

/// True for a file the open dialog should treat as a camera raw.
bool isRawFile(const QString &path);

/// Reads the file's structure without developing it. Nil when it is not a readable raw at all.
std::optional<RawInfo> readRawInfo(const QString &path, QString *error = nullptr);

/// The developed image: 16-bit premultiplied RGBA for `sixteenBit`, otherwise an 8-bit straight
/// image dithered down the way a 16-bit layer's copy is.
std::optional<QImage> developRaw(const QString &path, const RawDevelopSettings &settings,
                                 bool sixteenBit = false, QString *error = nullptr);

} // namespace comp
