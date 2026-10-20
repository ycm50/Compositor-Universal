#pragma once
//
// The decoded picture a develop sheet re-grades.
//
// Decoding a large raw is the expensive half of a preview and the grade is the cheap half, so the file
// is decoded once, downsampled to what the preview needs, and every slider change then only re-runs
// the grade over that copy. The effects and the detail are told the scale, so the radii they use are
// the ones the full-size render would use and a downsampled preview matches it.

#include "Raw.h"

#include <QImage>
#include <QString>

namespace comp {

class RawPreview {
public:
    /// The picture `path` graded by `settings`, decoded once at most `maxDimension` on its long side.
    /// Asking for a smaller preview than the copy already decoded scales that copy once and keeps it
    /// too, so a draught of slider changes can run on the small one and the settle on the big one
    /// without decoding again. Points `error` at what went wrong when the file cannot be read.
    QImage render(const QString &path, const RawDevelopSettings &settings, int maxDimension, QString *error = nullptr);

    /// How many times the file has actually been decoded, which is what the tests count.
    int decodes() const { return m_decodes; }
    /// Preview pixels per file pixel, for a caller that wants to match it.
    double scale() const { return m_scale; }
    /// Forgets the decoded copy, so the next render decodes again.
    void clear();

private:
    QString m_path;
    QImage m_base;
    /// The smaller copy a draught of changes grades, when one has been asked for.
    QImage m_small;
    int m_smallDimension = 0;
    int m_baseDimension = 0;
    double m_scale = 1.0;
    int m_decodes = 0;
};

} // namespace comp
