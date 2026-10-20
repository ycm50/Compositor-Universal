#pragma once
//
// Develop a camera raw before it becomes a layer.
//
// A raw file holds what the sensor recorded: every choice a JPEG would have baked in is still open.
// This sheet is where those choices are made deliberately, with a preview that follows the sliders.
// The original does the same in SwiftUI over Core Image's RAW filter; here it is a Qt dialog over
// `RawDevelopSettings`, which `developRaw` develops in Qt + STL on every platform.

#include "Raw.h"
#include "RawPreview.h"

#include <QDialog>
#include <QString>
#include <QVector>

class QCheckBox;
class QLabel;
class QVBoxLayout;
class QSlider;
class QTimer;

/// One control: a slider, the value it is showing, and the range it spans.
struct RawSliderRow {
    QSlider *slider = nullptr;
    QLabel *readout = nullptr;
    QString unit;
    int precision = 0;
    double minimum = 0.0;
    double maximum = 1.0;
};

class RawDevelopDialog : public QDialog
{
    Q_OBJECT

public:
    RawDevelopDialog(const QString &path, const comp::RawInfo &info, QWidget *parent = nullptr);
    /// The same sheet for any layer's pixels, which is how Filters > Camera Raw reaches it: nothing
    /// is decoded, and the as-shot values are the untouched picture.
    RawDevelopDialog(const QImage &pixels, const QString &title, QWidget *parent = nullptr);

    /// What the user settled on, including the as-shot readings Reset returns to.
    const comp::RawDevelopSettings &settings() const { return m_settings; }

    /// True when the layer should keep 16-bit pixels rather than only an 8-bit copy.
    bool sixteenBit() const;
    /// Whether a preview has been graded yet, which is what a headless check waits for.
    bool hasPreview() const;

private:
    void addSlider(const QString &title, const QString &unit, int precision, double minimum, double maximum,
                   const QString &key);
    void schedulePreview();
    void refreshPreview();
    /// Grades the settle on the bigger copy, after a draught has been shown on the smaller one.
    void refinePreview();
    void showPreview(const QImage &image);
    /// Draws the waveform of `image` into the scope strip under the picture.
    void showScopes(const QImage &image);
    /// Grades the layer copy this sheet was opened for, reduced to `maxDimension` on its long side.
    QImage gradePreview(int maxDimension);
    /// The copy a draught of slider changes is graded on.
    static constexpr int kQuickPreview = 380;
    /// Puts every control back to what the settings now say, which is what Reset changes.
    void syncControls();
    QString textFor(double value, const QString &unit, int precision) const;
    void setSetting(const QString &key, double value);
    double settingFor(const QString &key) const;

    QString m_path;
    comp::RawDevelopSettings m_settings;
    QLabel *m_preview = nullptr;
    /// The waveform under the picture, drawn from the counts in `core/Scopes`.
    QLabel *m_scopes = nullptr;
    /// Whether the picture is shown with the out-of-range tones marked.
    QCheckBox *m_clipping = nullptr;
    bool m_showClipping = false;
    /// Whether the picture is shown as the sharpening mask instead.
    QCheckBox *m_sharpMask = nullptr;
    bool m_showMask = false;
    QLabel *m_status = nullptr;
    /// Where the slider rows go, inside the scroll area under the picture.
    QVBoxLayout *m_sliderBox = nullptr;
    /// Whether the empty edges a Geometry warp leaves are trimmed away.
    QCheckBox *m_constrainCrop = nullptr;
    /// Whether Upright reads the picture from the straighten angle.
    QCheckBox *m_upright = nullptr;
    /// Whether the chromatic aberration shift runs with the optics.
    QCheckBox *m_removeChromatic = nullptr;
    /// Whether the lens profile own distortion and falloff are used.
    QCheckBox *m_lensProfile = nullptr;
    QTimer *m_timer = nullptr;
    /// The settle after a draught of slider changes, which grades the bigger copy.
    QTimer *m_refineTimer = nullptr;
    /// What the file said about itself, for the status line.
    QString m_model;
    int m_bitsPerSample = 8;
    /// The decoded copy the sliders re-grade, so they do not decode the file again.
    comp::RawPreview m_previewCache;
    /// The pixels this sheet grades when it was opened for a layer rather than a camera file.
    QImage m_sourceImage;
    QCheckBox *m_sixteenBit = nullptr;
    QCheckBox *m_lensCorrection = nullptr;
    QCheckBox *m_highlightRecovery = nullptr;
    QVector<RawSliderRow> m_rows;
    QVector<QString> m_keys;
};
