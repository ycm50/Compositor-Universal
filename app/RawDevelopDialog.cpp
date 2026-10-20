#include "RawDevelopDialog.h"

#include "Sliders.h"
#include "RawPreview.h"
#include "Curve.h"
#include "Scopes.h"

#include <QCheckBox>
#include <QComboBox>
#include <QScrollArea>
#include <QDialogButtonBox>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QLabel>
#include <QPixmap>
#include <QPushButton>
#include <QSlider>
#include <QTimer>
#include <QVBoxLayout>

#include <cmath>
#include <utility>

namespace {

/// Sliders work in whole steps; the settings are continuous, so a value is carried as a fraction of
/// the range and read back with the precision the original shows.
constexpr int kSteps = 1000;

int stepsFor(double value, double minimum, double maximum)
{
    if (maximum <= minimum)
        return 0;
    const double fraction = (value - minimum) / (maximum - minimum);
    return int(std::lround(std::clamp(fraction, 0.0, 1.0) * kSteps));
}

double valueFor(int steps, double minimum, double maximum)
{
    return minimum + (maximum - minimum) * (double(steps) / kSteps);
}

} // namespace

RawDevelopDialog::RawDevelopDialog(const QString &path, const comp::RawInfo &info, QWidget *parent)
    : QDialog(parent)
    , m_path(path)
{
    setWindowTitle(QStringLiteral("Develop “%1”").arg(QFileInfo(path).fileName()));
    setModal(true);
    m_model = info.model;
    m_bitsPerSample = info.bitsPerSample;

    // The camera's own readings are where Reset goes back to, and where the sliders start.
    // Every slider starts at zero, which is what the camera itself recorded; the camera readings stay
    // on the record so Reset knows where zero is.
    m_settings.temperature = 0.0f;
    m_settings.asShotTemperature = info.asShotTemperature;
    m_settings.tint = 0.0f;
    m_settings.asShotTint = info.asShotTint;
    m_settings.supportsNoiseReduction = info.supportsNoiseReduction;
    m_settings.supportsLensCorrection = info.supportsLensCorrection;
    m_settings.supportsHighlightRecovery = info.supportsHighlightRecovery;
    m_settings.asShotNoiseReduction = 0.0f;
    m_settings.asShotLensCorrection = false;
    m_settings.asShotHighlightRecovery = false;

    auto *layout = new QVBoxLayout(this);

    m_preview = new QLabel(this);
    m_preview->setMinimumSize(360, 260);
    m_preview->setAlignment(Qt::AlignCenter);
    m_preview->setFrameShape(QFrame::StyledPanel);
    layout->addWidget(m_preview, 1);

    // The waveform under the picture, so what the sliders do to the levels can be seen as it happens.
    m_scopes = new QLabel(this);
    m_scopes->setMinimumHeight(88);
    m_scopes->setAlignment(Qt::AlignCenter);
    m_scopes->setFrameShape(QFrame::StyledPanel);
    m_scopes->setObjectName(QStringLiteral("scopes"));
    layout->addWidget(m_scopes);

    // What the levels are doing at the ends of the range, on demand.
    m_clipping = new QCheckBox(QStringLiteral("Show Clipping"), this);
    m_clipping->setObjectName(QStringLiteral("showClipping"));
    connect(m_clipping, &QCheckBox::toggled, this, [this](bool on) {
        m_showClipping = on;
        refreshPreview();
    });
    layout->addWidget(m_clipping);

    // And what the sharpening mask keeps, on demand, which is how Masking is understood.
    m_sharpMask = new QCheckBox(QStringLiteral("Show Mask"), this);
    m_sharpMask->setObjectName(QStringLiteral("showMask"));
    connect(m_sharpMask, &QCheckBox::toggled, this, [this](bool on) {
        m_showMask = on;
        refreshPreview();
    });
    layout->addWidget(m_sharpMask);

    m_status = new QLabel(QStringLiteral("%1 · %2 × %3 · %4-bit")
                              .arg(info.model.isEmpty() ? QStringLiteral("Camera raw") : info.model)
                              .arg(info.size.width())
                              .arg(info.size.height())
                              .arg(info.bitsPerSample),
                          this);
    layout->addWidget(m_status);

    // The sliders are more than any screen shows at once, so they scroll under the picture while the
    // picture and the scope stay put.
    auto *body = new QWidget(this);
    m_sliderBox = new QVBoxLayout(body);
    // Room on the right, so the value readouts are not squeezed by the scroll bar.
    m_sliderBox->setContentsMargins(0, 0, 8, 0);
    auto *scroll = new QScrollArea(this);
    scroll->setWidget(body);
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setObjectName(QStringLiteral("sliders"));
    layout->addWidget(scroll, 2);

    // Camera Raw's own order and ranges: Light, then Color, then the rest.
    addSlider(QStringLiteral("Exposure"), QStringLiteral(" EV"), 2, -3.0, 3.0, QStringLiteral("exposure"));
    addSlider(QStringLiteral("Contrast"), QString(), 0, -100.0, 100.0, QStringLiteral("contrast"));
    addSlider(QStringLiteral("Highlights"), QString(), 0, -100.0, 100.0, QStringLiteral("highlights"));
    addSlider(QStringLiteral("Shadows"), QString(), 0, -100.0, 100.0, QStringLiteral("shadows"));
    addSlider(QStringLiteral("Whites"), QString(), 0, -100.0, 100.0, QStringLiteral("whites"));
    addSlider(QStringLiteral("Blacks"), QString(), 0, -100.0, 100.0, QStringLiteral("blacks"));
    addSlider(QStringLiteral("Temperature"), QString(), 0, -100.0, 100.0, QStringLiteral("temperature"));
    addSlider(QStringLiteral("Tint"), QString(), 0, -100.0, 100.0, QStringLiteral("tint"));
    addSlider(QStringLiteral("Vibrance"), QString(), 0, -100.0, 100.0, QStringLiteral("vibrance"));
    addSlider(QStringLiteral("Saturation"), QString(), 0, -100.0, 100.0, QStringLiteral("saturation"));
    // Effects and Grain, as Camera Raw's panel groups them.
    addSlider(QStringLiteral("Texture"), QString(), 0, -100.0, 100.0, QStringLiteral("texture"));
    addSlider(QStringLiteral("Clarity"), QString(), 0, -100.0, 100.0, QStringLiteral("clarity"));
    addSlider(QStringLiteral("Dehaze"), QString(), 0, -100.0, 100.0, QStringLiteral("dehaze"));
    addSlider(QStringLiteral("Glow"), QString(), 0, 0.0, 100.0, QStringLiteral("glow"));
    addSlider(QStringLiteral("Vignette"), QString(), 0, -100.0, 100.0, QStringLiteral("vignette"));
    addSlider(QStringLiteral("Grain"), QString(), 0, 0.0, 100.0, QStringLiteral("grain"));
    // Calibration's primaries and the parametric curve, as Camera Raw groups them.
    addSlider(QStringLiteral("Red Primary Hue"), QString(), 0, -100.0, 100.0, QStringLiteral("calibrationRedHue"));
    addSlider(QStringLiteral("Red Primary Sat"), QString(), 0, -100.0, 100.0,
              QStringLiteral("calibrationRedSaturation"));
    addSlider(QStringLiteral("Green Primary Hue"), QString(), 0, -100.0, 100.0,
              QStringLiteral("calibrationGreenHue"));
    addSlider(QStringLiteral("Green Primary Sat"), QString(), 0, -100.0, 100.0,
              QStringLiteral("calibrationGreenSaturation"));
    addSlider(QStringLiteral("Blue Primary Hue"), QString(), 0, -100.0, 100.0, QStringLiteral("calibrationBlueHue"));
    addSlider(QStringLiteral("Blue Primary Sat"), QString(), 0, -100.0, 100.0,
              QStringLiteral("calibrationBlueSaturation"));
    addSlider(QStringLiteral("Curve Shadows"), QString(), 0, -100.0, 100.0, QStringLiteral("curveShadows"));
    addSlider(QStringLiteral("Curve Darks"), QString(), 0, -100.0, 100.0, QStringLiteral("curveDarks"));
    addSlider(QStringLiteral("Curve Lights"), QString(), 0, -100.0, 100.0, QStringLiteral("curveLights"));
    addSlider(QStringLiteral("Curve Highlights"), QString(), 0, -100.0, 100.0, QStringLiteral("curveHighlights"));
    // Color Grading: the four wheels by hue and saturation, their luminance, and its two controls.
    static const char *gradingWheels[4] = { "Shadow", "Midtone", "Highlight", "Global" };
    for (int index = 0; index < 4; ++index) {
        const QString wheel = QString::fromLatin1(gradingWheels[index]);
        addSlider(wheel + QStringLiteral(" Hue"), QString(), 0, 0.0, 360.0, QStringLiteral("gradHue%1").arg(index));
        addSlider(wheel + QStringLiteral(" Sat"), QString(), 0, 0.0, 100.0,
                  QStringLiteral("gradSat%1").arg(index));
        addSlider(wheel + QStringLiteral(" Lum"), QString(), 0, -100.0, 100.0,
                  QStringLiteral("gradLum%1").arg(index));
    }
    addSlider(QStringLiteral("Grading Balance"), QString(), 0, -100.0, 100.0, QStringLiteral("gradBalance"));
    addSlider(QStringLiteral("Grading Blending"), QString(), 0, 0.0, 100.0, QStringLiteral("gradBlending"));
    // Optics: the defringe amounts and the lens vignetting correction.
    addSlider(QStringLiteral("Purple Defringe"), QString(), 0, 0.0, 100.0, QStringLiteral("purpleDefringe"));
    addSlider(QStringLiteral("Green Defringe"), QString(), 0, 0.0, 100.0, QStringLiteral("greenDefringe"));
    addSlider(QStringLiteral("Lens Vignette"), QString(), 0, -100.0, 100.0, QStringLiteral("lensVignette"));
    addSlider(QStringLiteral("Lens Midpoint"), QString(), 0, 0.0, 100.0, QStringLiteral("lensVignetteMidpoint"));
    addSlider(QStringLiteral("Lens Distortion"), QString(), 0, -100.0, 100.0, QStringLiteral("lensDistortion"));
    m_removeChromatic = new QCheckBox(QStringLiteral("Remove Chromatic Aberration"), this);
    m_removeChromatic->setObjectName(QStringLiteral("removeChromatic"));
    connect(m_removeChromatic, &QCheckBox::toggled, this, [this](bool on) {
        m_settings.optics.removeChromaticAberration = on;
        schedulePreview();
    });
    m_sliderBox->addWidget(m_removeChromatic);

    // The lens profile: its own distortion and falloff, added to the sliders above.
    m_lensProfile = new QCheckBox(QStringLiteral("Lens Profile"), this);
    m_lensProfile->setObjectName(QStringLiteral("lensProfile"));
    connect(m_lensProfile, &QCheckBox::toggled, this, [this](bool on) {
        m_settings.optics.lensProfile = on;
        schedulePreview();
    });
    m_sliderBox->addWidget(m_lensProfile);
    addSlider(QStringLiteral("Profile Distortion"), QString(), 0, 0.0, 100.0, QStringLiteral("profileDistortion"));
    addSlider(QStringLiteral("Profile Vignetting"), QString(), 0, 0.0, 100.0, QStringLiteral("profileVignetting"));
    // Detail: the sharpening and the two noise reductions.
    addSlider(QStringLiteral("Sharpen Amount"), QString(), 0, 0.0, 100.0, QStringLiteral("sharpenAmount"));
    addSlider(QStringLiteral("Sharpen Radius"), QString(), 0, 0.0, 100.0, QStringLiteral("sharpenRadius"));
    addSlider(QStringLiteral("Sharpen Detail"), QString(), 0, 0.0, 100.0, QStringLiteral("sharpenDetail"));
    addSlider(QStringLiteral("Sharpen Masking"), QString(), 0, 0.0, 100.0, QStringLiteral("sharpenMasking"));
    addSlider(QStringLiteral("Noise Luminance"), QString(), 0, 0.0, 100.0, QStringLiteral("noiseLuminance"));
    addSlider(QStringLiteral("Noise L Detail"), QString(), 0, 0.0, 100.0, QStringLiteral("noiseLuminanceDetail"));
    addSlider(QStringLiteral("Noise L Contrast"), QString(), 0, 0.0, 100.0, QStringLiteral("noiseLuminanceContrast"));
    addSlider(QStringLiteral("Noise Color"), QString(), 0, 0.0, 100.0, QStringLiteral("noiseColor"));
    addSlider(QStringLiteral("Noise C Detail"), QString(), 0, 0.0, 100.0, QStringLiteral("noiseColorDetail"));
    addSlider(QStringLiteral("Noise C Smooth"), QString(), 0, 0.0, 100.0, QStringLiteral("noiseColorSmoothness"));
    // The Color Mixer: each of the eight colors, by luminance, saturation and hue.
    static const char *mixerColors[8] = { "Red", "Orange", "Yellow", "Green", "Aqua", "Blue", "Purple", "Magenta" };
    for (int index = 0; index < 8; ++index) {
        const QString color = QString::fromLatin1(mixerColors[index]);
        addSlider(color + QStringLiteral(" Lum"), QString(), 0, -100.0, 100.0,
                  QStringLiteral("mixerLum%1").arg(index));
        addSlider(color + QStringLiteral(" Sat"), QString(), 0, -100.0, 100.0,
                  QStringLiteral("mixerSat%1").arg(index));
        addSlider(color + QStringLiteral(" Hue"), QString(), 0, -100.0, 100.0,
                  QStringLiteral("mixerHue%1").arg(index));
    }
    addSlider(QStringLiteral("Boost"), QString(), 2, 0.0, 1.0, QStringLiteral("boost"));
    if (m_settings.supportsNoiseReduction)
        addSlider(QStringLiteral("Noise Reduction"), QString(), 2, 0.0, 1.0, QStringLiteral("noiseReduction"));

    // Geometry: the warp that straightens and corrects perspective, on the whole picture.
    addSlider(QStringLiteral("Straighten"), QStringLiteral("°"), 1, -45.0, 45.0, QStringLiteral("geometryStraighten"));
    addSlider(QStringLiteral("Vertical"), QString(), 0, -100.0, 100.0, QStringLiteral("geometryVertical"));
    addSlider(QStringLiteral("Horizontal"), QString(), 0, -100.0, 100.0, QStringLiteral("geometryHorizontal"));
    m_constrainCrop = new QCheckBox(QStringLiteral("Constrain Crop"), this);
    m_constrainCrop->setObjectName(QStringLiteral("constrainCrop"));
    connect(m_constrainCrop, &QCheckBox::toggled, this, [this](bool on) {
        m_settings.geometry.constrainCrop = on;
        schedulePreview();
    });
    m_sliderBox->addWidget(m_constrainCrop);

    // Upright: the original reads guide lines the person draws; here the Straighten slider stands in
    // for the first one, so ticking this reads the picture the way Upright's guidance does and keeps
    // the two from being applied twice.
    m_upright = new QCheckBox(QStringLiteral("Upright (read the picture)"), this);
    m_upright->setObjectName(QStringLiteral("upright"));
    connect(m_upright, &QCheckBox::toggled, this, [this](bool on) {
        if (on) {
            const double angle = -double(m_settings.geometry.rotate) * 3.14159265358979323846 / 180.0;
            comp::RawGeometryGuide line;
            line.endX = std::cos(angle);
            line.endY = std::sin(angle);
            m_settings.geometry.guides = { line };
            m_settings.geometry.rotate = 0.0f;
            m_settings.geometry.upright = comp::RawUpright::Guided;
        } else {
            m_settings.geometry.upright = comp::RawUpright::Off;
            m_settings.geometry.guides.clear();
        }
        schedulePreview();
    });
    m_sliderBox->addWidget(m_upright);

    // The RGB point curve, by preset: the panel offers what Camera Raw offers beside a dragged one.
    auto *curveRow = new QHBoxLayout();
    auto *curveLabel = new QLabel(QStringLiteral("Point Curve"), this);
    curveLabel->setMinimumWidth(120);
    curveRow->addWidget(curveLabel);
    auto *curvePreset = new QComboBox(this);
    curvePreset->addItem(QStringLiteral("Linear"));
    curvePreset->addItem(QStringLiteral("Medium Contrast"));
    curvePreset->addItem(QStringLiteral("Strong Contrast"));
    curvePreset->setObjectName(QStringLiteral("pointCurve"));
    connect(curvePreset, &QComboBox::currentIndexChanged, this, [this](int index) {
        const comp::CurvePreset preset = index == 2 ? comp::CurvePreset::StrongContrast
            : index == 1                             ? comp::CurvePreset::MediumContrast
                                                     : comp::CurvePreset::Linear;
        m_settings.pointCurve = index == 0 ? QVector<QPointF>() : comp::curvePresetPoints(preset);
        schedulePreview();
    });
    curveRow->addWidget(curvePreset, 1);
    m_sliderBox->addLayout(curveRow);

    if (m_settings.supportsLensCorrection) {
        m_lensCorrection = new QCheckBox(QStringLiteral("Lens Correction"), this);
        m_lensCorrection->setChecked(m_settings.lensCorrection);
        connect(m_lensCorrection, &QCheckBox::toggled, this, [this](bool on) {
            m_settings.lensCorrection = on;
            schedulePreview();
        });
        m_sliderBox->addWidget(m_lensCorrection);
    }
    if (m_settings.supportsHighlightRecovery) {
        m_highlightRecovery = new QCheckBox(QStringLiteral("Highlight Recovery"), this);
        m_highlightRecovery->setChecked(m_settings.highlightRecovery);
        connect(m_highlightRecovery, &QCheckBox::toggled, this, [this](bool on) {
            m_settings.highlightRecovery = on;
            schedulePreview();
        });
        m_sliderBox->addWidget(m_highlightRecovery);
    }

    m_sixteenBit = new QCheckBox(QStringLiteral("Keep 16-bit pixels"), this);
    m_sixteenBit->setChecked(info.bitsPerSample > 8);
    m_sliderBox->addWidget(m_sixteenBit);

    auto *buttons = new QDialogButtonBox(this);
    auto *reset = buttons->addButton(QStringLiteral("Reset"), QDialogButtonBox::ResetRole);
    buttons->addButton(QStringLiteral("Cancel"), QDialogButtonBox::RejectRole);
    auto *import = buttons->addButton(QStringLiteral("Import"), QDialogButtonBox::AcceptRole);
    import->setDefault(true);
    reset->setEnabled(!m_settings.isAsShot());
    connect(reset, &QPushButton::clicked, this, [this] {
        m_settings.reset();
        // Reset also has to move the sliders: the operations read the settings, and a slider left
        // where it was would immediately write its old value back.
        syncControls();
        schedulePreview();
    });
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    layout->addWidget(buttons);

    m_timer = new QTimer(this);
    m_timer->setSingleShot(true);
    m_timer->setInterval(120);
    connect(m_timer, &QTimer::timeout, this, &RawDevelopDialog::refreshPreview);

    // After a draught of slider changes settles, the bigger copy is graded behind the small one.
    m_refineTimer = new QTimer(this);
    m_refineTimer->setSingleShot(true);
    m_refineTimer->setInterval(260);
    connect(m_refineTimer, &QTimer::timeout, this, &RawDevelopDialog::refinePreview);

    resize(560, 760);
    syncControls();
    schedulePreview();
}

RawDevelopDialog::RawDevelopDialog(const QImage &pixels, const QString &title, QWidget *parent)
    : RawDevelopDialog(QString(), comp::RawInfo(), parent)
{
    // A layer is pixels rather than a camera file: nothing is decoded, and the camera's own rows are
    // left at what they were.
    m_sourceImage = pixels;
    setWindowTitle(title);
    m_model = title;
    m_bitsPerSample = 8;
    schedulePreview();
}
bool RawDevelopDialog::hasPreview() const
{
    return m_preview && m_preview->pixmap(Qt::ReturnByValue).isNull() == false;
}
bool RawDevelopDialog::sixteenBit() const
{
    return m_sixteenBit && m_sixteenBit->isChecked();
}

QString RawDevelopDialog::textFor(double value, const QString &unit, int precision) const
{
    if (unit.isEmpty())
        return QString::number(value, 'f', precision);
    const QString number = QString::number(value, 'f', precision);
    return value > 0 && unit == QStringLiteral(" EV") ? QStringLiteral("+") + number + unit : number + unit;
}

double RawDevelopDialog::settingFor(const QString &key) const
{
    if (key == QStringLiteral("exposure"))
        return m_settings.exposure;
    if (key == QStringLiteral("temperature"))
        return m_settings.temperature;
    if (key == QStringLiteral("tint"))
        return m_settings.tint;
    if (key == QStringLiteral("contrast"))
        return m_settings.contrast;
    if (key == QStringLiteral("highlights"))
        return m_settings.highlights;
    if (key == QStringLiteral("shadows"))
        return m_settings.shadows;
    if (key == QStringLiteral("whites"))
        return m_settings.whites;
    if (key == QStringLiteral("blacks"))
        return m_settings.blacks;
    if (key == QStringLiteral("vibrance"))
        return m_settings.vibrance;
    if (key == QStringLiteral("saturation"))
        return m_settings.saturation;
    if (key == QStringLiteral("texture"))
        return m_settings.effects.texture;
    if (key == QStringLiteral("clarity"))
        return m_settings.effects.clarity;
    if (key == QStringLiteral("dehaze"))
        return m_settings.effects.dehaze;
    if (key == QStringLiteral("glow"))
        return m_settings.effects.glow;
    if (key == QStringLiteral("vignette"))
        return m_settings.effects.vignette;
    if (key == QStringLiteral("grain"))
        return m_settings.effects.grainAmount;
    if (key == QStringLiteral("calibrationRedHue"))
        return m_settings.calibrationRedHue;
    if (key == QStringLiteral("calibrationRedSaturation"))
        return m_settings.calibrationRedSaturation;
    if (key == QStringLiteral("calibrationGreenHue"))
        return m_settings.calibrationGreenHue;
    if (key == QStringLiteral("calibrationGreenSaturation"))
        return m_settings.calibrationGreenSaturation;
    if (key == QStringLiteral("calibrationBlueHue"))
        return m_settings.calibrationBlueHue;
    if (key == QStringLiteral("calibrationBlueSaturation"))
        return m_settings.calibrationBlueSaturation;
    if (key == QStringLiteral("curveShadows"))
        return m_settings.curveShadows;
    if (key == QStringLiteral("curveDarks"))
        return m_settings.curveDarks;
    if (key == QStringLiteral("curveLights"))
        return m_settings.curveLights;
    if (key == QStringLiteral("curveHighlights"))
        return m_settings.curveHighlights;
    if (key.startsWith(QLatin1String("mixerLum")) || key.startsWith(QLatin1String("mixerSat"))
        || key.startsWith(QLatin1String("mixerHue"))) {
        const int index = std::clamp(key.mid(8).toInt(), 0, 7);
        if (key.startsWith(QLatin1String("mixerLum")))
            return m_settings.mixerLuminance[size_t(index)];
        if (key.startsWith(QLatin1String("mixerSat")))
            return m_settings.mixerSaturation[size_t(index)];
        return m_settings.mixerHue[size_t(index)];
    }
    if (key.startsWith(QLatin1String("grad"))) {
        if (key == QStringLiteral("gradBalance"))
            return m_settings.grading.balance;
        if (key == QStringLiteral("gradBlending"))
            return m_settings.grading.blending;
        const int index = std::clamp(key.mid(7).toInt(), 0, 3);
        if (key.startsWith(QLatin1String("gradHue")))
            return m_settings.grading.hue[size_t(index)];
        if (key.startsWith(QLatin1String("gradSat")))
            return m_settings.grading.saturation[size_t(index)];
        return m_settings.grading.luminance[size_t(index)];
    }
    if (key == QStringLiteral("purpleDefringe"))
        return m_settings.optics.purpleAmount;
    if (key == QStringLiteral("greenDefringe"))
        return m_settings.optics.greenAmount;
    if (key == QStringLiteral("lensVignette"))
        return m_settings.optics.vignetteAmount;
    if (key == QStringLiteral("lensVignetteMidpoint"))
        return m_settings.optics.vignetteMidpoint;
    if (key == QStringLiteral("lensDistortion"))
        return m_settings.optics.manualDistortion;
    if (key == QStringLiteral("profileDistortion"))
        return m_settings.optics.profileDistortion;
    if (key == QStringLiteral("profileVignetting"))
        return m_settings.optics.profileVignetting;
    if (key == QStringLiteral("sharpenAmount"))
        return m_settings.detail.sharpenAmount;
    if (key == QStringLiteral("sharpenRadius"))
        return m_settings.detail.sharpenRadius;
    if (key == QStringLiteral("sharpenDetail"))
        return m_settings.detail.sharpenDetail;
    if (key == QStringLiteral("sharpenMasking"))
        return m_settings.detail.sharpenMasking;
    if (key == QStringLiteral("noiseLuminance"))
        return m_settings.detail.noiseLuminance;
    if (key == QStringLiteral("noiseLuminanceDetail"))
        return m_settings.detail.noiseLuminanceDetail;
    if (key == QStringLiteral("noiseLuminanceContrast"))
        return m_settings.detail.noiseLuminanceContrast;
    if (key == QStringLiteral("noiseColor"))
        return m_settings.detail.noiseColor;
    if (key == QStringLiteral("noiseColorDetail"))
        return m_settings.detail.noiseColorDetail;
    if (key == QStringLiteral("noiseColorSmoothness"))
        return m_settings.detail.noiseColorSmoothness;
    if (key == QStringLiteral("geometryStraighten"))
        return m_settings.geometry.rotate;
    if (key == QStringLiteral("geometryVertical"))
        return m_settings.geometry.vertical;
    if (key == QStringLiteral("geometryHorizontal"))
        return m_settings.geometry.horizontal;
    if (key == QStringLiteral("boost"))
        return m_settings.boost;
    if (key == QStringLiteral("noiseReduction"))
        return m_settings.noiseReduction;
    return 0.0;
}

void RawDevelopDialog::setSetting(const QString &key, double value)
{
    if (key == QStringLiteral("exposure"))
        m_settings.exposure = float(value);
    else if (key == QStringLiteral("temperature"))
        m_settings.temperature = float(value);
    else if (key == QStringLiteral("tint"))
        m_settings.tint = float(value);
    else if (key == QStringLiteral("contrast"))
        m_settings.contrast = float(value);
    else if (key == QStringLiteral("highlights"))
        m_settings.highlights = float(value);
    else if (key == QStringLiteral("shadows"))
        m_settings.shadows = float(value);
    else if (key == QStringLiteral("whites"))
        m_settings.whites = float(value);
    else if (key == QStringLiteral("blacks"))
        m_settings.blacks = float(value);
    else if (key == QStringLiteral("vibrance"))
        m_settings.vibrance = float(value);
    else if (key == QStringLiteral("saturation"))
        m_settings.saturation = float(value);
    else if (key == QStringLiteral("texture"))
        m_settings.effects.texture = float(value);
    else if (key == QStringLiteral("clarity"))
        m_settings.effects.clarity = float(value);
    else if (key == QStringLiteral("dehaze"))
        m_settings.effects.dehaze = float(value);
    else if (key == QStringLiteral("glow"))
        m_settings.effects.glow = float(value);
    else if (key == QStringLiteral("vignette"))
        m_settings.effects.vignette = float(value);
    else if (key == QStringLiteral("grain"))
        m_settings.effects.grainAmount = float(value);
    else if (key == QStringLiteral("calibrationRedHue"))
        m_settings.calibrationRedHue = float(value);
    else if (key == QStringLiteral("calibrationRedSaturation"))
        m_settings.calibrationRedSaturation = float(value);
    else if (key == QStringLiteral("calibrationGreenHue"))
        m_settings.calibrationGreenHue = float(value);
    else if (key == QStringLiteral("calibrationGreenSaturation"))
        m_settings.calibrationGreenSaturation = float(value);
    else if (key == QStringLiteral("calibrationBlueHue"))
        m_settings.calibrationBlueHue = float(value);
    else if (key == QStringLiteral("calibrationBlueSaturation"))
        m_settings.calibrationBlueSaturation = float(value);
    else if (key == QStringLiteral("curveShadows"))
        m_settings.curveShadows = float(value);
    else if (key == QStringLiteral("curveDarks"))
        m_settings.curveDarks = float(value);
    else if (key == QStringLiteral("curveLights"))
        m_settings.curveLights = float(value);
    else if (key == QStringLiteral("curveHighlights"))
        m_settings.curveHighlights = float(value);
    else if (key.startsWith(QLatin1String("mixerLum")) || key.startsWith(QLatin1String("mixerSat"))
             || key.startsWith(QLatin1String("mixerHue"))) {
        const int index = std::clamp(key.mid(8).toInt(), 0, 7);
        if (key.startsWith(QLatin1String("mixerLum")))
            m_settings.mixerLuminance[size_t(index)] = float(value);
        else if (key.startsWith(QLatin1String("mixerSat")))
            m_settings.mixerSaturation[size_t(index)] = float(value);
        else
            m_settings.mixerHue[size_t(index)] = float(value);
    } else if (key.startsWith(QLatin1String("grad"))) {
        if (key == QStringLiteral("gradBalance"))
            m_settings.grading.balance = value;
        else if (key == QStringLiteral("gradBlending"))
            m_settings.grading.blending = value;
        else {
            const int index = std::clamp(key.mid(7).toInt(), 0, 3);
            if (key.startsWith(QLatin1String("gradHue")))
                m_settings.grading.hue[size_t(index)] = value;
            else if (key.startsWith(QLatin1String("gradSat")))
                m_settings.grading.saturation[size_t(index)] = value;
            else
                m_settings.grading.luminance[size_t(index)] = value;
        }
    } else if (key == QStringLiteral("purpleDefringe"))
        m_settings.optics.purpleAmount = float(value);
    else if (key == QStringLiteral("greenDefringe"))
        m_settings.optics.greenAmount = float(value);
    else if (key == QStringLiteral("lensVignette"))
        m_settings.optics.vignetteAmount = float(value);
    else if (key == QStringLiteral("lensVignetteMidpoint"))
        m_settings.optics.vignetteMidpoint = float(value);
    else if (key == QStringLiteral("lensDistortion"))
        m_settings.optics.manualDistortion = float(value);
    else if (key == QStringLiteral("profileDistortion"))
        m_settings.optics.profileDistortion = float(value);
    else if (key == QStringLiteral("profileVignetting"))
        m_settings.optics.profileVignetting = float(value);
    else if (key == QStringLiteral("sharpenAmount"))
        m_settings.detail.sharpenAmount = float(value);
    else if (key == QStringLiteral("sharpenRadius"))
        m_settings.detail.sharpenRadius = float(value);
    else if (key == QStringLiteral("sharpenDetail"))
        m_settings.detail.sharpenDetail = float(value);
    else if (key == QStringLiteral("sharpenMasking"))
        m_settings.detail.sharpenMasking = float(value);
    else if (key == QStringLiteral("noiseLuminance"))
        m_settings.detail.noiseLuminance = float(value);
    else if (key == QStringLiteral("noiseLuminanceDetail"))
        m_settings.detail.noiseLuminanceDetail = float(value);
    else if (key == QStringLiteral("noiseLuminanceContrast"))
        m_settings.detail.noiseLuminanceContrast = float(value);
    else if (key == QStringLiteral("noiseColor"))
        m_settings.detail.noiseColor = float(value);
    else if (key == QStringLiteral("noiseColorDetail"))
        m_settings.detail.noiseColorDetail = float(value);
    else if (key == QStringLiteral("noiseColorSmoothness"))
        m_settings.detail.noiseColorSmoothness = float(value);
    else if (key == QStringLiteral("geometryStraighten")) {
        // With Upright on, the angle lives in the guide line rather than in the slider, so the two are
        // never added together.
        if (m_settings.geometry.upright == comp::RawUpright::Guided) {
            const double angle = -value * 3.14159265358979323846 / 180.0;
            comp::RawGeometryGuide line;
            line.endX = std::cos(angle);
            line.endY = std::sin(angle);
            m_settings.geometry.guides = { line };
            m_settings.geometry.rotate = 0.0f;
        } else {
            m_settings.geometry.rotate = float(value);
        }
    }
    else if (key == QStringLiteral("geometryVertical"))
        m_settings.geometry.vertical = float(value);
    else if (key == QStringLiteral("geometryHorizontal"))
        m_settings.geometry.horizontal = float(value);
    else if (key == QStringLiteral("boost"))
        m_settings.boost = float(value);
    else if (key == QStringLiteral("noiseReduction"))
        m_settings.noiseReduction = float(value);
}

void RawDevelopDialog::addSlider(const QString &title, const QString &unit, int precision, double minimum,
                                 double maximum, const QString &key)
{
    auto *row = new QHBoxLayout();
    auto *label = new QLabel(title, this);
    label->setMinimumWidth(120);
    row->addWidget(label);

    auto *slider = new QSlider(Qt::Horizontal, this);
    slider->setRange(0, kSteps);
    // A track that means something shows what it means: temperature runs cool to warm, tint green to
    // mauve, chroma gray to red.
    comp::TrackKind track = comp::TrackKind::Plain;
    if (key == QLatin1String("temperature"))
        track = comp::TrackKind::Temperature;
    else if (key == QLatin1String("tint"))
        track = comp::TrackKind::Tint;
    else if (key == QLatin1String("chroma"))
        track = comp::TrackKind::Chroma;
    else if (key == QLatin1String("hue"))
        track = comp::TrackKind::Luminance;
    const QVector<QColor> colors = comp::trackColors(track, 120);
    if (colors.size() >= 2) {
        slider->setStyleSheet(QStringLiteral("QSlider::groove:horizontal { height: 6px; border-radius: 3px; "
                                             "background: qlineargradient(x1:0, y1:0, x2:1, y2:0, stop:0 %1, "
                                             "stop:1 %2); }")
                                  .arg(colors.first().name(), colors.last().name()));
    }
    row->addWidget(slider, 1);

    auto *readout = new QLabel(this);
    readout->setMinimumWidth(84);
    readout->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    row->addWidget(readout);

    m_rows.push_back(RawSliderRow{ slider, readout, unit, precision, minimum, maximum });
    m_keys.push_back(key);

    connect(slider, &QSlider::valueChanged, this, [this, slider, minimum, maximum, key, unit, precision](int steps) {
        const double value = valueFor(steps, minimum, maximum);
        setSetting(key, value);
        for (qsizetype i = 0; i < m_rows.size(); ++i) {
            if (m_rows[i].slider == slider)
                m_rows[i].readout->setText(textFor(value, unit, precision));
        }
        schedulePreview();
    });
    (m_sliderBox ? m_sliderBox : static_cast<QVBoxLayout *>(layout()))->addLayout(row);
}

void RawDevelopDialog::syncControls()
{
    for (qsizetype i = 0; i < m_rows.size(); ++i) {
        RawSliderRow &row = m_rows[i];
        const double value = settingFor(m_keys[i]);
        row.readout->setText(textFor(value, row.unit, row.precision));
        // Setting the slider would write its value back through the signal, so it is silenced.
        const QSignalBlocker blocker(row.slider);
        row.slider->setValue(stepsFor(value, row.minimum, row.maximum));
    }
    if (m_lensCorrection) {
        const QSignalBlocker blocker(m_lensCorrection);
        m_lensCorrection->setChecked(m_settings.lensCorrection);
    }
    if (m_highlightRecovery) {
        const QSignalBlocker blocker(m_highlightRecovery);
        m_highlightRecovery->setChecked(m_settings.highlightRecovery);
    }
}

void RawDevelopDialog::schedulePreview()
{
    if (m_timer)
        m_timer->start();
}

QImage RawDevelopDialog::gradePreview(int maxDimension)
{
    // A layer's pixels are already decoded: grade a reduced copy of them, telling the effects and the
    // detail the scale so their radii match the full-size result.
    QImage base = m_sourceImage;
    if (base.isNull())
        return base;
    double scale = 1.0;
    const int longSide = std::max(base.width(), base.height());
    if (maxDimension > 0 && longSide > maxDimension) {
        const double factor = double(maxDimension) / double(longSide);
        const QSize wanted(std::max(1, int(std::lround(base.width() * factor))),
                           std::max(1, int(std::lround(base.height() * factor))));
        base = base.scaled(wanted, Qt::KeepAspectRatio, Qt::SmoothTransformation);
        scale = m_sourceImage.width() > 0 ? double(base.width()) / double(m_sourceImage.width()) : 1.0;
    }
    comp::RawDevelopSettings graded = m_settings;
    graded.effects.scale = scale;
    graded.detail.scale = scale;
    return comp::applyRawDevelop(base, graded);
}

void RawDevelopDialog::refreshPreview()
{
    if (!m_preview)
        return;
    QString error;
    // A draught of slider changes is graded on the smaller copy, which is fast; the settle after it
    // is graded on the bigger one. Both come from the one decode the cache keeps, so the file is
    // read once however many times the sliders move, and the full frame is developed on Import.
    const QImage quick = m_sourceImage.isNull()
        ? m_previewCache.render(m_path, m_settings, kQuickPreview, &error)
        : gradePreview(kQuickPreview);
    if (quick.isNull()) {
        m_status->setText(error.isEmpty() ? QStringLiteral("This raw cannot be developed.") : error);
        m_preview->setText(QStringLiteral("No preview"));
        return;
    }
    showPreview(quick);
    if (m_refineTimer)
        m_refineTimer->start();
}

void RawDevelopDialog::refinePreview()
{
    if (!m_preview)
        return;
    QString error;
    const QImage sharp = m_sourceImage.isNull() ? m_previewCache.render(m_path, m_settings, 760, &error)
                                                : gradePreview(760);
    if (!sharp.isNull())
        showPreview(sharp);
}

void RawDevelopDialog::showPreview(const QImage &image)
{
    m_status->setText(QStringLiteral("%1 · %2 × %3 · %4-bit")
                          .arg(m_model.isEmpty() ? QStringLiteral("Camera raw") : m_model)
                          .arg(image.width())
                          .arg(image.height())
                          .arg(m_bitsPerSample));
    // The warning colors replace the picture, as they do in Camera Raw; the scope still reads the
    // picture itself, since the warning is about the tones rather than a new grade of them. The
    // sharpening mask does the same, and takes the picture's place while it is on.
    QImage shown = image;
    if (m_showMask)
        shown = comp::sharpenMaskPreview(image, m_settings.detail);
    else if (m_showClipping)
        shown = comp::clippingWarning(image);
    m_preview->setPixmap(QPixmap::fromImage(shown));
    showScopes(image);
}

void RawDevelopDialog::showScopes(const QImage &image)
{
    if (!m_scopes)
        return;
    if (image.isNull()) {
        m_scopes->setText(QStringLiteral("No scope"));
        return;
    }
    // One slice per pixel column of the strip, so the scope lines up with the picture above it.
    const int columns = std::max(120, m_scopes->width());
    const comp::WaveformScope scope = comp::waveformScope(image, columns);
    const int height = 88;
    QImage picture(columns, height, QImage::Format_RGBA8888);
    picture.fill(QColor(18, 18, 20));
    if (scope.columns > 0) {
        // Each channel in its own color, added together where they meet, which is how a waveform
        // reads: gray shows as three lines on top of each other, a tint separates them.
        for (int channel = 0; channel < 3; ++channel) {
            const QVector<quint32> &counts = channel == 0 ? scope.red : channel == 1 ? scope.green : scope.blue;
            QColor tint(255, 60, 60);
            if (channel == 1)
                tint = QColor(60, 255, 60);
            else if (channel == 2)
                tint = QColor(70, 120, 255);
            for (int column = 0; column < scope.columns; ++column) {
                for (int level = 0; level < 256; ++level) {
                    const quint32 count = scope.at(counts, column, level);
                    if (count == 0)
                        continue;
                    // Level 255 belongs at the top, and how bright the line is follows the count.
                    const int y = std::clamp(height - 1 - (level * (height - 1)) / 255, 0, height - 1);
                    quint8 *pixel = picture.scanLine(y) + column * 4;
                    const int weight = std::min(255, int(40 + std::lround(std::log1p(double(count)) * 46.0)));
                    pixel[0] = quint8(std::min(255, pixel[0] + tint.red() * weight / 255));
                    pixel[1] = quint8(std::min(255, pixel[1] + tint.green() * weight / 255));
                    pixel[2] = quint8(std::min(255, pixel[2] + tint.blue() * weight / 255));
                }
            }
        }
    }
    m_scopes->setPixmap(QPixmap::fromImage(picture));
}
