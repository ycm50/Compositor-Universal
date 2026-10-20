#include "CompPackage.h"
#include "Cmyk.h"
#include "Compositor.h"
#include "DeepLayer.h"
#include "Layers.h"
#include "kernels/DeepPixels.h"
#include "Exr.h"
#include "DngFixture.h"
#include "MainWindow.h"
#include "RawDevelopDialog.h"

#include "CanvasView.h"
#include "CursorPolicy.h"
#include "Effects.h"
#include "GpuCanvas.h"
#include "Psd.h"
#include "Sliders.h"
#include "Text.h"

#include <QApplication>
#include <QPainter>
#include <QDir>
#include <QElapsedTimer>
#include <QEvent>
#include <QFileOpenEvent>
#include <QImageWriter>
#include <QList>
#include <QProxyStyle>
#include <QStyleOption>
#include <QFile>
#include <QFileInfo>
#include <QDoubleSpinBox>
#include <QDockWidget>
#include <QMouseEvent>
#include <QThread>
#include <QTimer>
#include <QString>
#include <QTranslator>
#include <QUrl>
#include <QVector>

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace {

/// Clicking a slider's track puts the knob where it was clicked instead of page-stepping or gliding
/// toward it. Qt's default is the page step, so the style is asked for the absolute behavior, and
/// `comp::sliderValueAtTrackClick` is the arithmetic that decides where the click lands.
class AbsoluteSliderStyle : public QProxyStyle
{
public:
    using QProxyStyle::QProxyStyle;
    int styleHint(StyleHint hint, const QStyleOption *option = nullptr, const QWidget *widget = nullptr,
                  QStyleHintReturn *returnData = nullptr) const override
    {
        if (hint == QStyle::SH_Slider_AbsoluteSetButtons)
            return int(Qt::LeftButton);
        return QProxyStyle::styleHint(hint, option, widget, returnData);
    }
};

/// The application object. Qt hands a file the operating system asked it to open to the
/// application rather than to a window, so the window that knows how to route one is where it is
/// forwarded; a file that arrives before the window exists waits until it does.
class HostApplication : public QApplication
{
public:
    using QApplication::QApplication;

    /// The window that opens whatever the host hands over. Files already waiting are delivered now.
    void attachWindow(MainWindow *window)
    {
        m_window = window;
        const QList<QUrl> pending = m_pendingFiles;
        m_pendingFiles.clear();
        for (const QUrl &url : pending)
            deliver(url);
    }

    bool event(QEvent *event) override
    {
        if (event->type() == QEvent::FileOpen) {
            auto *openEvent = static_cast<QFileOpenEvent *>(event);
            QUrl url = openEvent->url();
            if (url.isEmpty() && !openEvent->file().isEmpty())
                url = QUrl::fromLocalFile(openEvent->file());
            deliver(url);
            return true;
        }
        return QApplication::event(event);
    }

private:
    void deliver(const QUrl &url)
    {
        if (!m_window) {
            m_pendingFiles.append(url);
            return;
        }
        QFileOpenEvent forward(url);
        QCoreApplication::sendEvent(m_window, &forward);
    }

    MainWindow *m_window = nullptr;
    QList<QUrl> m_pendingFiles;
};

/// Watches the paint events the canvas receives and fills in the tail `CanvasView::paintStats()` does
/// not give (p95, worst, over-budget count). It only filters events, so it changes neither the drawing
/// nor the canvas.
class PaintArrivalMeter : public QObject
{
public:
    /// Starts measuring from here; `clock` has to outlive this object.
    void attach(QObject *watched, QElapsedTimer *clock)
    {
        m_clock = clock;
        m_watched = watched;
        m_gaps.clear();
        m_paints = 0;
        m_previousMs = 0.0;
        m_hasPrevious = false;
        m_measuring = true;
        watched->installEventFilter(this);
    }

    void detach()
    {
        m_measuring = false;
        if (m_watched)
            m_watched->removeEventFilter(this);
        m_watched = nullptr;
        m_clock = nullptr;
    }

    /// The gaps between paints in milliseconds; the first arrival is the baseline and is not a gap.
    const QVector<double> &gaps() const { return m_gaps; }
    int paints() const { return m_paints; }

    bool eventFilter(QObject *, QEvent *event) override
    {
        if (!m_measuring || event->type() != QEvent::Paint || !m_clock)
            return false;
        const double nowMs = m_clock->nsecsElapsed() / 1000000.0;
        ++m_paints;
        if (m_hasPrevious)
            m_gaps.append(nowMs - m_previousMs);
        m_previousMs = nowMs;
        m_hasPrevious = true;
        return false; // let the canvas have the event as it always would
    }

private:
    QObject *m_watched = nullptr;
    QElapsedTimer *m_clock = nullptr;
    QVector<double> m_gaps;
    int m_paints = 0;
    double m_previousMs = 0.0;
    bool m_hasPrevious = false;
    bool m_measuring = false;
};

/// Nearest-rank percentile of a sorted copy: a fraction of 0.95 is the p95.
double percentileOf(QVector<double> values, double fraction)
{
    if (values.isEmpty())
        return 0.0;
    std::sort(values.begin(), values.end());
    const int rank = std::clamp(int(std::ceil(fraction * values.size())) - 1, 0, int(values.size()) - 1);
    return values.at(rank);
}

/// Writes a project's picture to `path`. An EXR of a document with HDR layers comes from the half
/// floats, so nothing past white is lost; everything else is the canvas as it shows.
bool exportDocument(const comp::Project &project, const QImage &flattened, const QString &path, QString *reason)
{
    if (path.endsWith(QLatin1StringView(".exr"), Qt::CaseInsensitive)) {
        if (!project.hdr.isEmpty()) {
            QStringList notes;
            const QImage wide = comp::renderForHdrExport(project, &notes);
            for (const QString &note : std::as_const(notes))
                std::fprintf(stderr, "note: %s\n", qPrintable(note));
            return comp::writeExrHalf(wide, path, reason);
        }
        return comp::writeExr(flattened, path, reason);
    }
    QImageWriter writer(path);
    return writer.write(flattened);
}

/// Headless: flatten a project to a PNG. What CI and the golden-image comparison use.
int renderToFile(const QString &projectPath, const QString &pngPath)
{
    QString error;
    QStringList notes;
    std::optional<comp::Project> project;
    if (comp::looksLikePsd(projectPath))
        project = comp::importPsd(projectPath, &error, &notes);
    else
        project = comp::loadProject(projectPath, &error);
    if (!project) {
        std::fprintf(stderr, "%s\n", qPrintable(error));
        return 1;
    }
    for (const QString &note : std::as_const(notes))
        std::fprintf(stderr, "note: %s\n", qPrintable(note));
    comp::Compositor compositor(*project);
    const QImage flattened = compositor.render();
    bool written = false;
    if (pngPath.endsWith(QLatin1StringView(".exr"), Qt::CaseInsensitive)) {
        QString reason;
        written = exportDocument(*project, flattened, pngPath, &reason);
        if (!written)
            std::fprintf(stderr, "%s\n", qPrintable(reason));
    } else if (pngPath.endsWith(QLatin1StringView(".cmyk.tif"), Qt::CaseInsensitive)) {
        QString reason;
        written = comp::writeCmykTiff(flattened, pngPath, &reason);
        if (!written)
            std::fprintf(stderr, "%s\n", qPrintable(reason));
    } else {
        written = flattened.save(pngPath, "PNG");
    }
    if (!written) {
        std::fprintf(stderr, "could not write %s\n", qPrintable(pngPath));
        return 1;
    }
    std::printf("wrote %s (%d × %d), drew %d layer(s), unsupported %d\n", qPrintable(pngPath),
                flattened.width(), flattened.height(), compositor.drawnLayers(),
                compositor.unsupportedLayers());
    return 0;
}

} // namespace

int main(int argc, char *argv[])
{
    // A crash inside a graphics driver would otherwise take the buffered output with it, and what was
    // printed before the fault is the only clue there is.
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    // --render <project.comp> <out.png> runs without a window, but QGuiApplication is still
    // needed for QImage's plugins; QApplication is what the GUI path needs.
    const bool headless = argc >= 4 && QString::fromLocal8Bit(argv[1]) == QLatin1StringView("--render");
    // --screenshot <project.comp> <out.png>: the window itself, grabbed, for checking the canvas
    // chrome (rulers, guides, grid) without a display.
    const bool screenshot = argc >= 4 && QString::fromLocal8Bit(argv[1]) == QLatin1StringView("--screenshot");
    HostApplication application(argc, argv);
    // The interface is Chinese when the translation was built with the program and the caller did not
    // ask for English with --lang en. An entry the translation does not carry falls back to the
    // English source, so a partly translated file gives a partly Chinese interface rather than a
    // broken one.
    QTranslator translator;
    bool wantChinese = true;
    for (int index = 1; index < argc; ++index) {
        if (QString::fromLocal8Bit(argv[index]) == QLatin1StringView("--lang") && index + 1 < argc
            && QString::fromLocal8Bit(argv[index + 1]) == QLatin1StringView("en"))
            wantChinese = false;
    }
#ifdef COMP_QM_FILE
    if (wantChinese && translator.load(QString::fromUtf8(COMP_QM_FILE)))
        QCoreApplication::installTranslator(&translator);
#endif
    Q_UNUSED(wantChinese);
    // Sliders jump to the click, the way the original hooks AppKit to do the same.
    application.setStyle(new AbsoluteSliderStyle);
    QApplication::setApplicationName(QStringLiteral("Compositor"));
    QApplication::setOrganizationName(QStringLiteral("Compositor"));

    if (headless)
        return renderToFile(QString::fromLocal8Bit(argv[2]), QString::fromLocal8Bit(argv[3]));

    if (screenshot) {
        MainWindow window;
        window.resize(1400, 900);
        window.show();
        // Arguments: every directory is a project (each opens as its own tab); the last argument is
        // the output path, and any of "grid", "pixelgrid" or "zoom=N" may come before it to set up
        // an overlay that the grab is meant to show.
        // The output path is the last argument and does not move; the options sit right before it.
        const int outIndex = argc - 1;
        bool wantGrid = false;
        bool wantPixelGrid = false;
        double zoom = 0;
        int scan = outIndex - 1;
        while (scan > 2) {
            const QString option = QString::fromLocal8Bit(argv[scan]);
            if (option == QLatin1StringView("grid")) {
                wantGrid = true;
            } else if (option == QLatin1StringView("pixelgrid")) {
                wantPixelGrid = true;
            } else if (option.startsWith(QLatin1StringView("zoom="))) {
                zoom = option.mid(5).toDouble();
            } else {
                break;
            }
            --scan;
        }
        for (int argument = 2; argument <= scan; ++argument) {
            const QString path = QString::fromLocal8Bit(argv[argument]);
            if (QFileInfo(path).isDir())
                window.openProject(path);
            else if (comp::looksLikePsd(path))
                window.importPhotoshopFile(path);
        }
        // Let the layout settle and the canvas repaint before grabbing it.
        for (int pass = 0; pass < 4; ++pass)
            QCoreApplication::processEvents();
        if (wantGrid)
            window.showGridOverlay(true);
        if (wantPixelGrid)
            window.showPixelGridOverlay(true);
        if (zoom > 0)
            window.setCanvasZoom(zoom);
        for (int pass = 0; pass < 2; ++pass)
            QCoreApplication::processEvents();
        const QPixmap grab = window.grab();
        const QString out = QString::fromLocal8Bit(argv[outIndex]);
        if (!grab.save(out, "PNG")) {
            std::fprintf(stderr, "could not write %s\n", qPrintable(out));
            return 1;
        }
        std::printf("wrote %s (%d × %d)\n", qPrintable(out), grab.width(), grab.height());
        return 0;
    }

    // --stroke <project.comp> <out.png>: paints a brush stroke through real mouse events, so the
    // tiled stroke path is exercised end to end and the result can be looked at.
    if (argc >= 4 && QString::fromLocal8Bit(argv[1]) == QLatin1StringView("--stroke")) {
        MainWindow window;
        window.resize(1400, 900);
        window.show();
        if (!window.openProject(QString::fromLocal8Bit(argv[2]))) {
            std::fprintf(stderr, "could not open\n");
            return 1;
        }
        for (int pass = 0; pass < 4; ++pass)
            QCoreApplication::processEvents();
        auto *canvas = window.findChild<CanvasView *>();
        if (!canvas) {
            std::printf("no canvas\n");
            return 1;
        }
        const auto send = [canvas](QEvent::Type type, QPoint at, Qt::MouseButtons buttons) {
            QMouseEvent event(type, QPointF(at), canvas->mapToGlobal(QPointF(at)), Qt::LeftButton, buttons,
                              Qt::NoModifier);
            QCoreApplication::sendEvent(canvas, &event);
        };
        if (!window.selectLayerNamed(QStringLiteral("Badge")))
            std::printf("no Badge layer; painting on whatever is active\n");
        canvas->setTool(CanvasView::Tool::Brush);
        const QPoint start(400, 300);
        send(QEvent::MouseButtonPress, start, Qt::LeftButton);
        for (int step = 1; step <= 12; ++step) {
            send(QEvent::MouseMove, start + QPoint(step * 12, step * 6), Qt::LeftButton);
            QCoreApplication::processEvents();
        }
        send(QEvent::MouseButtonRelease, start + QPoint(144, 72), Qt::NoButton);
        for (int pass = 0; pass < 2; ++pass)
            QCoreApplication::processEvents();
        const QPixmap grab = window.grab();
        if (!grab.save(QString::fromLocal8Bit(argv[3]), "PNG")) {
            std::printf("could not write %s\n", argv[3]);
            return 1;
        }
        // What a composite of this document costs, so a performance regression shows up in the log
        // rather than having to be felt.
        std::printf("composite %lld px in %.1f ms; %d composites averaging %.1f ms\n",
                    static_cast<long long>(window.lastCompositePixels()), window.lastCompositeMillis(),
                    window.compositeCount(), window.compositeAverageMillis());
        // What the canvas painting itself cost: the number the CLI timings cannot give, because they
        // are mostly startup and PNG encoding.
        int paints = 0;
        double paintMedian = 0, paintMax = 0, paintGap = 0;
        window.paintStatistics(&paints, &paintMedian, &paintMax, &paintGap);
        std::printf("paints %d, median %.1f ms, max %.1f ms, median gap %.1f ms\n", paints, paintMedian,
                    paintMax, paintGap);
        std::printf("stroked and wrote %s\n", argv[3]);
        return 0;    }

    // --strokebench <project.comp> <out.png> [hz] [seconds]: injects press, then N moves, then release at a
    // fixed rate. The events go in exactly as --stroke sends them (QMouseEvent, sendEvent, processEvents);
    // only the spacing is new, which is the pacing injection docs/PERF.md 8.5 asks for. 120 Hz, 2 s.
    if (argc >= 4 && QString::fromLocal8Bit(argv[1]) == QLatin1StringView("--strokebench")) {
        const QString projectPath = QString::fromLocal8Bit(argv[2]);
        const QString outPath = QString::fromLocal8Bit(argv[3]);
        int hz = argc >= 5 ? QString::fromLocal8Bit(argv[4]).toInt() : 120;
        if (hz <= 0)
            hz = 120;
        double seconds = argc >= 6 ? QString::fromLocal8Bit(argv[5]).toDouble() : 2.0;
        if (!(seconds > 0.0))
            seconds = 2.0;
        if (seconds > 60.0)
            seconds = 60.0;

        MainWindow window;
        window.resize(1400, 900);
        window.show();
        if (!window.openProject(projectPath)) {
            std::fprintf(stderr, "could not open %s\n", qPrintable(projectPath));
            return 1;
        }
        for (int pass = 0; pass < 4; ++pass)
            QCoreApplication::processEvents();
        auto *canvas = window.findChild<CanvasView *>();
        if (!canvas) {
            std::printf("no canvas\n");
            return 1;
        }
        // Paint as --stroke does, but do not preselect a small layer like Badge: the stroke patch has to
        // intersect the layer own box to reach the overlay, so a small layer would measure nothing.
        // This paints on whatever layer is active, which normally covers the middle.
        canvas->setTool(CanvasView::Tool::Brush);
        // Clear the painting left over from opening the project, so the count starts at the press.
        for (int pass = 0; pass < 2; ++pass)
            QCoreApplication::processEvents();

        // A short line through the middle: the active layer usually covers the center of the document.
        const QRect area = canvas->rect();
        const QPoint start(area.width() * 42 / 100, area.height() * 46 / 100);
        const QPoint end(area.width() * 58 / 100, area.height() * 54 / 100);
        const auto send = [canvas](QEvent::Type type, QPoint at, Qt::MouseButtons buttons) {
            QMouseEvent event(type, QPointF(at), canvas->mapToGlobal(QPointF(at)), Qt::LeftButton, buttons,
                              Qt::NoModifier);
            QCoreApplication::sendEvent(canvas, &event);
        };

        const int moves = std::max(1, int(std::lround(seconds * hz)));
        const double tickMs = 1000.0 / hz;
        const double targetMs = (moves + 1) * tickMs; // press on the first beat, release after the last
        const int compositesBefore = window.compositeCount();
        const double lastCompositeBefore = window.lastCompositeMillis();

        QElapsedTimer clock;
        PaintArrivalMeter meter;
        clock.start();
        meter.attach(canvas, &clock);
        send(QEvent::MouseButtonPress, start, Qt::LeftButton);
        QCoreApplication::processEvents();
        for (int step = 1; step <= moves; ++step) {
            // Wait for beat `step`. Spin with yieldCurrentThread rather than sleeping: the Windows timer grain
            const double deadline = step * tickMs;
            while (clock.nsecsElapsed() / 1000000.0 < deadline)
                QThread::yieldCurrentThread();
            const QPoint at(start.x() + (end.x() - start.x()) * step / moves,
                            start.y() + (end.y() - start.y()) * step / moves);
            send(QEvent::MouseMove, at, Qt::LeftButton);
            QCoreApplication::processEvents();
        }
        while (clock.nsecsElapsed() / 1000000.0 < targetMs)
            QThread::yieldCurrentThread();
        send(QEvent::MouseButtonRelease, end, Qt::NoButton);
        QCoreApplication::processEvents();
        const double elapsedMs = clock.nsecsElapsed() / 1000000.0;
        meter.detach();

        int paints = 0;
        double paintMedian = 0, paintMax = 0, paintGap = 0;
        window.paintStatistics(&paints, &paintMedian, &paintMax, &paintGap);
        const QVector<double> gaps = meter.gaps();
        const double budgetMs = 1000.0 / hz;
        int overBudget = 0;
        for (const double gap : gaps) {
            if (gap > budgetMs)
                ++overBudget;
        }
        const double overPercent = gaps.isEmpty() ? 0.0 : 100.0 * overBudget / gaps.size();
        const double gapMax = gaps.isEmpty() ? 0.0 : *std::max_element(gaps.begin(), gaps.end());

        // The limits have to travel with the numbers, or they get read as a frame rate.
        std::printf("strokebench: offscreen (no window presented, no vsync); timer-paced injection, not a human drag\n");
        std::printf("target %d Hz (%.2f ms), %d moves + press/release = %d events in %.1f ms (target %.1f ms)\n",
                    hz, budgetMs, moves, moves + 2, elapsedMs, targetMs);
        const int compositesDuring = window.compositeCount() - compositesBefore;
        if (compositesDuring > 0)
            std::printf("rebuildComposite: triggered %d time(s) during the bench, last %.1f ms, %lld px\n",
                        compositesDuring, window.lastCompositeMillis(),
                        static_cast<long long>(window.lastCompositePixels()));
        else
            std::printf("rebuildComposite: not triggered during the bench (total %d, last %.1f ms from open)\n",
                        window.compositeCount(), lastCompositeBefore);
        std::printf("paints %d, median %.1f ms, max %.1f ms, median gap %.1f ms\n", paints, paintMedian,
                    paintMax, paintGap);
        std::printf("gaps %d, p95 %.1f ms, max %.1f ms, over %.2f ms: %d/%d (%.1f%%)\n", int(gaps.size()),
                    percentileOf(gaps, 0.95), gapMax, budgetMs, overBudget, int(gaps.size()), overPercent);
        // The over-budget share sits on the boundary when the pacing equals the budget, so say what it is measures.
        std::printf("budget note: the injection target equals the budget, so an on-time tick sits on the\n"
                    "             boundary; this share mostly reads pacing jitter. Read p95/max against %.2f ms.\n",
                    budgetMs);
        const QPixmap grab = window.grab();
        if (!grab.save(outPath, "PNG")) {
            std::printf("could not write %s\n", qPrintable(outPath));
            return 1;
        }
        std::printf("wrote %s (%d × %d)\n", qPrintable(outPath), grab.width(), grab.height());
        std::printf("note: these are CPU-side frame numbers from an offscreen canvas: nothing is presented,\n"
                    "      no vsync or compositor waits are paid, and the moves are injections on a timer,\n"
                    "      not a human drag. They are not an fps figure and do not predict screen smoothness.\n");
        return 0;
    }
    // --scrub: drags the Size field in the tool header and reports the value before and after, so
    // the scrubbable numbers can be checked without a mouse.
    if (argc >= 2 && QString::fromLocal8Bit(argv[1]) == QLatin1StringView("--scrub")) {
        MainWindow window;
        window.resize(1100, 700);
        window.show();
        QCoreApplication::processEvents();
        auto *size = window.findChild<QDoubleSpinBox *>(QStringLiteral("brushSize"));
        if (!size) {
            std::printf("no brushSize field found\n");
            return 1;
        }
        const double before = size->value();
        const QPoint centre(size->width() / 2, size->height() / 2);
        const auto send = [size](QEvent::Type type, QPoint at, Qt::MouseButtons buttons) {
            QMouseEvent event(type, QPointF(at), size->mapToGlobal(QPointF(at)), Qt::LeftButton, buttons,
                              Qt::NoModifier);
            QCoreApplication::sendEvent(size, &event);
        };
        send(QEvent::MouseButtonPress, centre, Qt::LeftButton);
        send(QEvent::MouseMove, centre + QPoint(40, 0), Qt::LeftButton);
        send(QEvent::MouseButtonRelease, centre + QPoint(40, 0), Qt::NoButton);
        const double after = size->value();
        std::printf("scrub %s: %.0f -> %.0f\n", qPrintable(size->objectName()), before, after);
        return after > before ? 0 : 1;
    }
    // --panels: reports the dock panels and proves they can float and dock again, which is what
    // the original's floating panels are for. No project is needed.
    // --makedng: writes a synthetic DNG so the raw path can be exercised without a camera file.
    if (argc >= 3 && QString::fromLocal8Bit(argv[1]) == QLatin1StringView("--makedng")) {
        const int side = 16;
        QVector<quint16> samples(side * side, 0);
        for (int y = 0; y < side; ++y) {
            for (int x = 0; x < side; ++x) {
                const int color = (y % 2) * 2 + (x % 2) == 0 || (y % 2) == 0 ? ((x % 2) ? 1 : 0)
                                                                              : ((x % 2) ? 2 : 1);
                quint16 value = 2000;
                if (y >= 12)
                    value = 65000;
                else if (y >= 4 && y < 8)
                    value = 32000;
                else if (x < 8)
                    value = color == 0 ? 60000 : 2000;
                else
                    value = color == 2 ? 60000 : 2000;
                samples[y * side + x] = value;
            }
        }
        QFile out(QString::fromLocal8Bit(argv[2]));
        if (!out.open(QIODevice::WriteOnly)) {
            std::fprintf(stderr, "cannot write %s\n", argv[2]);
            return 1;
        }
        out.write(dngfixture::makeSyntheticDng(side, side, samples));
        out.close();
        std::printf("makedng %s\n", argv[2]);
        return 0;
    }

    // --developshot <out.png>: shows the develop sheet on a plain gradient rather than a camera file —
    // the mode Filters > Camera Raw uses — long enough for its preview to be drawn, then writes it.
    if (argc >= 3 && QString::fromLocal8Bit(argv[1]) == QLatin1StringView("--developshot")) {
        QImage gradient(240, 180, QImage::Format_RGBA8888);
        for (int y = 0; y < 180; ++y) {
            for (int x = 0; x < 240; ++x)
                gradient.setPixelColor(x, y, QColor(x * 255 / 239, y * 255 / 179, 128, 255));
        }
        RawDevelopDialog sheet(gradient, QStringLiteral("Camera Raw"));
        sheet.resize(620, 900);
        sheet.show();
        // The sheet grades its quick copy on a 120 ms timer and the settle 260 ms after it, so wait
        // for the preview rather than for a fixed second and a third: quicker, and the wait is for
        // the thing being checked instead of for a number.
        for (int waited = 0; waited < 2000 && !sheet.hasPreview(); waited += 20) {
            QCoreApplication::processEvents(QEventLoop::AllEvents, 50);
            QThread::msleep(20);
        }
        for (int waited = 0; waited < 400; waited += 20) {
            QCoreApplication::processEvents(QEventLoop::AllEvents, 50);
            QThread::msleep(20);
        }
        const QPixmap shot = sheet.grab();
        if (!shot.save(QString::fromLocal8Bit(argv[2]), "PNG")) {
            std::printf("could not write %s\n", argv[2]);
            return 1;
        }
        std::printf("developshot %dx%d settings %s\n", shot.width(), shot.height(),
                    sheet.settings().isAsShot() ? "as-shot" : "edited");
        return 0;
    }

    // --rawsheet-shot <raw> <out.png>: shows the develop sheet for a raw long enough for its preview
    // and its scope to be drawn, then writes what the window looks like.
    if (argc >= 4 && QString::fromLocal8Bit(argv[1]) == QLatin1StringView("--rawsheet-shot")) {
        const QString path = QString::fromLocal8Bit(argv[2]);
        QString rawError;
        const auto info = comp::readRawInfo(path, &rawError);
        if (!info) {
            std::fprintf(stderr, "rawsheet-shot: %s\n", qPrintable(rawError));
            return 1;
        }
        RawDevelopDialog sheet(path, *info);
        sheet.resize(620, 1500);
        sheet.show();
        // The sheet grades its quick preview on a timer, and the settle after it.
        // The sheet grades its quick copy on a 120 ms timer and the settle 260 ms after it, so wait
        // for the preview rather than for a fixed second and a third: quicker, and the wait is for
        // the thing being checked instead of for a number.
        for (int waited = 0; waited < 2000 && !sheet.hasPreview(); waited += 20) {
            QCoreApplication::processEvents(QEventLoop::AllEvents, 50);
            QThread::msleep(20);
        }
        for (int waited = 0; waited < 400; waited += 20) {
            QCoreApplication::processEvents(QEventLoop::AllEvents, 50);
            QThread::msleep(20);
        }
        const QPixmap shot = sheet.grab();
        if (!shot.save(QString::fromLocal8Bit(argv[3]), "PNG")) {
            std::printf("could not write %s\n", argv[3]);
            return 1;
        }
        std::printf("rawsheet-shot %dx%d\n", shot.width(), shot.height());
        return 0;
    }
    // --rawsheet: builds the develop sheet for a raw and reports what it offers, without showing it.
    // The preview timer has not fired yet at this point, so nothing is developed here.
    if (argc >= 3 && QString::fromLocal8Bit(argv[1]) == QLatin1StringView("--rawsheet")) {
        const QString path = QString::fromLocal8Bit(argv[2]);
        QString rawError;
        const auto info = comp::readRawInfo(path, &rawError);
        if (!info) {
            std::fprintf(stderr, "rawsheet: %s\n", qPrintable(rawError));
            return 1;
        }
        std::printf("rawsheet canDecode %d bits %d size %dx%d\n", info->canDecode ? 1 : 0,
                    int(info->bitsPerSample), info->size.width(), info->size.height());
        RawDevelopDialog sheet(path, *info);
        const comp::RawDevelopSettings &settings = sheet.settings();
        std::printf("rawsheet noiseReduction %d lensCorrection %d highlightRecovery %d\n",
                    settings.supportsNoiseReduction ? 1 : 0, settings.supportsLensCorrection ? 1 : 0,
                    settings.supportsHighlightRecovery ? 1 : 0);
        std::printf("rawsheet asShot temperature %.0f tint %.0f\n", double(settings.asShotTemperature),
                    double(settings.asShotTint));
        std::printf("rawsheet asShotNow %d sixteen %d\n", settings.isAsShot() ? 1 : 0, sheet.sixteenBit() ? 1 : 0);
        // Reset has to be offered only when something differs from the camera's own reading.
        std::printf("rawsheet buttons reset %d\n", settings.isAsShot() ? 0 : 1);
        return 0;
    }
    // --maskalone <project>: adds a mask to the active layer, shows it on its own, and checks that
    // the canvas is the mask rather than the picture while it is on.
    if (argc >= 3 && QString::fromLocal8Bit(argv[1]) == QLatin1StringView("--maskalone")) {
        MainWindow window;
        window.resize(1200, 800);
        window.show();
        if (!window.openProject(QString::fromLocal8Bit(argv[2]))) {
            std::fprintf(stderr, "maskalone: the project did not open\n");
            return 1;
        }
        QCoreApplication::processEvents();
        window.maskCommand(0); // Layer > Add Layer Mask
        QCoreApplication::processEvents();
        const QPoint spot(600, 400);
        const QColor picture = window.canvasColorAt(spot);
        window.toggleMaskAloneCommand();
        QCoreApplication::processEvents();
        const QColor mask = window.canvasColorAt(spot);
        std::printf("maskalone showing %s\n", qPrintable(window.maskAloneDescription()));
        std::printf("maskalone pixel %d,%d,%d\n", mask.red(), mask.green(), mask.blue());
        // A fresh mask is white everywhere, so the canvas is white and not the layer's own colors.
        const bool shown = mask.red() > 240 && mask.green() > 240 && mask.blue() > 240;
        window.toggleMaskAloneCommand();
        QCoreApplication::processEvents();
        const QColor back = window.canvasColorAt(spot);
        const bool ok = window.viewsMaskAlone() == false && shown && back.red() == picture.red()
            && back.green() == picture.green() && back.blue() == picture.blue();
        std::printf("maskalone back %d,%d,%d\n", back.red(), back.green(), back.blue());
        std::printf("maskalone %s\n", ok ? "ok" : "mismatch");
        return ok ? 0 : 1;
    }
    // --hdrexportcheck <folder>: makes an HDR document, saves it, loads it back, exports it the way
    // an .exr export does, and reads the file again to show the highlights came through.
    if (argc >= 3 && QString::fromLocal8Bit(argv[1]) == QLatin1StringView("--hdrexportcheck")) {
        const QString folder = QString::fromLocal8Bit(argv[2]);
        QDir().mkpath(folder);
        const QString package = QDir(folder).filePath(QStringLiteral("Hdr.comp"));
        const QString exported = QDir(folder).filePath(QStringLiteral("Hdr.exr"));

        comp::Project project;
        project.manifest.documentID = QUuid::createUuid();
        project.manifest.width = 4;
        project.manifest.height = 2;
        project.manifest.layers.clear();
        comp::LayerRecord &layer = comp::addBlankLayer(project, QStringLiteral("Bright"));
        const QUuid id = layer.id;
        layer.transform.size = QSizeF(4, 2);
        QImage hdr(4, 2, QImage::Format_RGBA16FPx4_Premultiplied);
        for (int y = 0; y < 2; ++y) {
            for (int x = 0; x < 4; ++x) {
                auto *pixel = reinterpret_cast<quint16 *>(hdr.scanLine(y)) + x * 4;
                pixel[0] = pixel[1] = pixel[2] = deep_half_bits(1.8320f); // four times white
                pixel[3] = deep_half_bits(1.0f);
            }
        }
        project.images.insert(id, comp::ditheredFromDeep(comp::canonicalDeep(
                                               hdr.convertToFormat(QImage::Format_RGBA64_Premultiplied))));
        project.hdr.insert(id, hdr);

        QString error;
        if (!comp::saveProject(project, package, &error)) {
            std::fprintf(stderr, "hdrexportcheck: %s\n", qPrintable(error));
            return 1;
        }
        const auto reloaded = comp::loadProject(package, &error);
        if (!reloaded) {
            std::fprintf(stderr, "hdrexportcheck: %s\n", qPrintable(error));
            return 1;
        }
        comp::Compositor compositor(*reloaded);
        QString reason;
        if (!exportDocument(*reloaded, compositor.render(), exported, &reason)) {
            std::fprintf(stderr, "hdrexportcheck: %s\n", qPrintable(reason));
            return 1;
        }
        const auto read = comp::readExr(exported, &error);
        if (!read) {
            std::fprintf(stderr, "hdrexportcheck: %s\n", qPrintable(error));
            return 1;
        }
        const float peak = deep_half_peak(reinterpret_cast<const uint16_t *>(read->pixels.constBits()),
                                                size_t(read->pixels.bytesPerLine()), 4, 2);
        std::printf("hdrexportcheck peak %.4f highlights %d\n", peak, read->hasHighlights ? 1 : 0);
        const bool ok = std::abs(peak - 1.8320f) < 0.02f && read->hasHighlights;
        std::printf("hdrexportcheck %s\n", ok ? "ok" : "mismatch");
        return ok ? 0 : 1;
    }

    // --textpreview <folder>: a text dialog shows its draft on the canvas, cancelling puts the pixels
    // back exactly, and committing keeps the new drawing.
    if (argc >= 3 && QString::fromLocal8Bit(argv[1]) == QLatin1StringView("--textpreview")) {
        const QString folder = QString::fromLocal8Bit(argv[2]);
        QDir().mkpath(folder);
        const QString package = QDir(folder).filePath(QStringLiteral("Preview.comp"));

        comp::Project project;
        project.manifest.documentID = QUuid::createUuid();
        project.manifest.width = 600;
        project.manifest.height = 300;
        project.manifest.layers.clear();
        comp::LayerRecord &layer = comp::addBlankLayer(project, QStringLiteral("Caption"));
        const QUuid id = layer.id;
        comp::TextLayerRecord record;
        record.text = QStringLiteral("Before");
        record.pointSize = 30;
        record.color = QColor(20, 20, 20);
        project.manifest.layers[comp::layerIndex(project.manifest).value(id, 0)].text = record;
        comp::refreshTextLayer(project, id);
        const QImage original = project.images.value(id);
        QString error;
        if (!comp::saveProject(project, package, &error)) {
            std::fprintf(stderr, "textpreview: %s\n", qPrintable(error));
            return 1;
        }

        MainWindow window;
        window.resize(1200, 800);
        window.show();
        if (!window.openProject(package)) {
            std::fprintf(stderr, "textpreview: the project did not open\n");
            return 1;
        }
        for (int pass = 0; pass < 4; ++pass)
            QCoreApplication::processEvents();
        window.selectLayerNamed(QStringLiteral("Caption"));

        comp::TextLayerRecord draft = record;
        draft.text = QStringLiteral("A much longer preview");
        draft.color = QColor(220, 40, 40);
        window.previewTextDraft(id, draft);
        const QImage previewed = window.activeLayerPixels();
        const bool changed = previewed.size() != original.size() || previewed != original;

        // Cancelling puts the pixels back exactly.
        window.clearTextPreview();
        const QImage restored = window.activeLayerPixels();
        const bool restoredExactly = restored == original;

        // Committing keeps the new drawing.
        window.previewTextDraft(id, draft);
        window.applyTextEdit(id, draft);
        const QImage committed = window.activeLayerPixels();
        const bool kept = committed == previewed;
        const auto stored = window.activeLayerTextRecord();
        const bool recorded = stored.has_value() && stored->text == draft.text;

        std::printf("textpreview changed %d, restored %d, committed %d, recorded %d\n", changed ? 1 : 0,
                    restoredExactly ? 1 : 0, kept ? 1 : 0, recorded ? 1 : 0);
        const bool ok = changed && restoredExactly && kept && recorded;
        std::printf("textpreview %s\n", ok ? "ok" : "mismatch");
        return ok ? 0 : 1;
    }
    // --texttype <folder>: typing into a text layer in the canvas, and Escape putting it back.
    if (argc >= 3 && QString::fromLocal8Bit(argv[1]) == QLatin1StringView("--texttype")) {
        const QString folder = QString::fromLocal8Bit(argv[2]);
        QDir().mkpath(folder);
        const QString package = QDir(folder).filePath(QStringLiteral("Type.comp"));

        comp::Project project;
        project.manifest.documentID = QUuid::createUuid();
        project.manifest.width = 500;
        project.manifest.height = 200;
        project.manifest.layers.clear();
        comp::LayerRecord &layer = comp::addBlankLayer(project, QStringLiteral("Caption"));
        const QUuid id = layer.id;
        comp::TextLayerRecord record;
        record.text = QStringLiteral("Hi");
        record.pointSize = 36;
        record.color = QColor(10, 10, 10);
        project.manifest.layers[comp::layerIndex(project.manifest).value(id, 0)].text = record;
        project.manifest.layers[comp::layerIndex(project.manifest).value(id, 0)].transform.origin = QPointF(20, 30);
        comp::refreshTextLayer(project, id);
        const QImage before = project.images.value(id);
        QString error;
        if (!comp::saveProject(project, package, &error)) {
            std::fprintf(stderr, "texttype: %s\n", qPrintable(error));
            return 1;
        }

        const auto openWindow = [&](MainWindow *window) {
            window->resize(1000, 700);
            window->show();
            if (!window->openProject(package))
                return false;
            for (int pass = 0; pass < 4; ++pass)
                QCoreApplication::processEvents();
            return window->selectLayerNamed(QStringLiteral("Caption"));
        };

        // Typing goes in at the caret and the drawing follows; Return keeps it as one step.
        {
            MainWindow window;
            if (!openWindow(&window)) {
                std::fprintf(stderr, "texttype: the project did not open\n");
                return 1;
            }
            // A click past the end of the text puts the caret at the end of the line.
            window.beginTextEditing(id, QPointF(300, 45));
            const int caretAtEnd = window.textCaret();
            window.textEditInsert(QStringLiteral(" there"));
            const QImage typed = window.activeLayerPixels();
            window.textEditSetCaret(0);
            const int caretAtStart = window.textCaret();
            window.textEditBackspace();
            window.textEditCommit();
            const auto stored = window.activeLayerTextRecord();
            const bool kept = stored.has_value() && stored->text == QStringLiteral("Hi there")
                && !window.textEditing();
            const bool grew = typed.width() > before.width();
            std::printf("texttype caret %d/%d, grew %d, kept %d\n", caretAtEnd, caretAtStart, grew ? 1 : 0,
                        kept ? 1 : 0);
            if (caretAtEnd != 2 || caretAtStart != 0 || !grew || !kept) {
                std::printf("texttype mismatch\n");
                return 1;
            }
        }

        // Escape puts both the pixels and the string back exactly.
        {
            MainWindow window;
            if (!openWindow(&window)) {
                std::fprintf(stderr, "texttype: the project did not reopen\n");
                return 1;
            }
            window.beginTextEditing(id, QPointF(30, 45));
            window.textEditInsert(QStringLiteral("XX"));
            const bool changed = window.activeLayerPixels() != before;
            window.textEditCancel();
            const auto stored = window.activeLayerTextRecord();
            const bool restored = window.activeLayerPixels() == before && stored.has_value()
                && stored->text == QStringLiteral("Hi") && !window.textEditing();
            std::printf("texttype cancel changed %d, restored %d\n", changed ? 1 : 0, restored ? 1 : 0);
            if (!changed || !restored) {
                std::printf("texttype mismatch\n");
                return 1;
            }
        }
        std::printf("texttype ok\n");
        return 0;
    }
    // --edittext <folder>: editing a text layer draws it again from the record and keeps the string.
    if (argc >= 3 && QString::fromLocal8Bit(argv[1]) == QLatin1StringView("--edittext")) {
        const QString folder = QString::fromLocal8Bit(argv[2]);
        QDir().mkpath(folder);
        const QString package = QDir(folder).filePath(QStringLiteral("Text.comp"));

        comp::Project project;
        project.manifest.documentID = QUuid::createUuid();
        project.manifest.width = 600;
        project.manifest.height = 300;
        project.manifest.layers.clear();
        comp::LayerRecord &layer = comp::addBlankLayer(project, QStringLiteral("Caption"));
        const QUuid id = layer.id;
        comp::TextLayerRecord record;
        record.text = QStringLiteral("Before");
        record.pointSize = 28;
        record.color = QColor(20, 20, 20);
        project.manifest.layers[comp::layerIndex(project.manifest).value(id, 0)].text = record;
        project.manifest.layers[comp::layerIndex(project.manifest).value(id, 0)].transform.origin = QPointF(30, 40);
        comp::refreshTextLayer(project, id);
        const QSize before = project.images.value(id).size();
        QString error;
        if (!comp::saveProject(project, package, &error)) {
            std::fprintf(stderr, "edittext: %s\n", qPrintable(error));
            return 1;
        }

        MainWindow window;
        window.resize(1200, 800);
        window.show();
        if (!window.openProject(package)) {
            std::fprintf(stderr, "edittext: the project did not open\n");
            return 1;
        }
        for (int pass = 0; pass < 4; ++pass)
            QCoreApplication::processEvents();
        if (!window.selectLayerNamed(QStringLiteral("Caption"))) {
            std::fprintf(stderr, "edittext: no Caption layer\n");
            return 1;
        }

        comp::TextLayerRecord edited = record;
        edited.text = QStringLiteral("After the edit");
        edited.color = QColor(200, 30, 30);
        edited.alignment = comp::TextAlign::Center;
        window.applyTextEdit(id, edited);
        QCoreApplication::processEvents();

        const auto stored = window.activeLayerTextRecord();
        const bool kept = stored.has_value() && stored->text == QStringLiteral("After the edit")
            && stored->alignment == comp::TextAlign::Center && stored->color.red() == 200;
        // The drawing follows the record: a longer string is a wider picture.
        const QImage drawn = window.activeLayerPixels();
        const bool wider = drawn.width() > before.width();
        std::printf("edittext kept %d, size %dx%d was %dx%d\n", kept ? 1 : 0, drawn.width(), drawn.height(),
                    before.width(), before.height());
        const bool ok = kept && wider;
        std::printf("edittext %s\n", ok ? "ok" : "mismatch");
        return ok ? 0 : 1;
    }
    // --filterline <folder>: Filter > Progressive Blur places its line on the layer, the ends can be
    // dragged on the canvas, and Enter applies what was placed.
    if (argc >= 3 && QString::fromLocal8Bit(argv[1]) == QLatin1StringView("--filterline")) {
        const QString folder = QString::fromLocal8Bit(argv[2]);
        QDir().mkpath(folder);
        const QString package = QDir(folder).filePath(QStringLiteral("Line.comp"));

        comp::Project project;
        project.manifest.documentID = QUuid::createUuid();
        project.manifest.width = 200;
        project.manifest.height = 100;
        project.manifest.layers.clear();
        comp::LayerRecord &layer = comp::addBlankLayer(project, QStringLiteral("Plain"));
        const QUuid id = layer.id;
        layer.transform.size = QSizeF(200, 100);
        QImage pixels(200, 100, QImage::Format_RGBA8888);
        for (int y = 0; y < 100; ++y) {
            for (int x = 0; x < 200; ++x)
                pixels.setPixelColor(x, y, ((x / 2 + y / 2) % 2 == 0) ? QColor(20, 20, 20) : QColor(235, 235, 235));
        }
        project.images.insert(id, pixels);
        QString error;
        if (!comp::saveProject(project, package, &error)) {
            std::fprintf(stderr, "filterline: %s\n", qPrintable(error));
            return 1;
        }

        MainWindow window;
        window.resize(1200, 800);
        window.show();
        if (!window.openProject(package)) {
            std::fprintf(stderr, "filterline: the project did not open\n");
            return 1;
        }
        for (int pass = 0; pass < 4; ++pass)
            QCoreApplication::processEvents();
        auto *canvas = window.findChild<CanvasView *>();
        if (!canvas) {
            std::fprintf(stderr, "filterline: no canvas\n");
            return 1;
        }
        const auto send = [canvas](QEvent::Type type, QPoint at, Qt::MouseButtons buttons,
                                   Qt::KeyboardModifiers modifiers) {
            QMouseEvent event(type, QPointF(at), canvas->mapToGlobal(QPointF(at)), Qt::LeftButton, buttons, modifiers);
            QCoreApplication::sendEvent(canvas, &event);
        };

        comp::FilterSettings settings;
        settings.progressiveFrom = 0;
        settings.progressiveTo = 8;
        settings.progressiveStart = QPointF(100, 0);
        settings.progressiveEnd = QPointF(100, 100);
        window.beginProgressiveBlurLine(comp::FilterKind::ProgressiveBlur, id, settings);
        QCoreApplication::processEvents();
        const bool shown = canvas->filterLineVisible();
        const QPointF placed = canvas->filterLineStart();
        const bool onLayer = std::abs(placed.x() - 100) < 0.01 && std::abs(placed.y() - 0) < 0.01;

        // Drag the top handle to the right.
        const QPointF from = canvas->viewPointFor(placed);
        send(QEvent::MouseButtonPress, from.toPoint(), Qt::LeftButton, Qt::NoModifier);
        send(QEvent::MouseMove, (from + QPointF(30, 0)).toPoint(), Qt::LeftButton, Qt::NoModifier);
        send(QEvent::MouseButtonRelease, (from + QPointF(30, 0)).toPoint(), Qt::NoButton, Qt::NoModifier);
        QCoreApplication::processEvents();
        const QPointF moved = canvas->filterLineStart();
        const bool dragged = (moved - placed).manhattanLength() > 1.0;

        window.finishFilterLine(true);
        QCoreApplication::processEvents();
        const bool putAway = !canvas->filterLineVisible();

        std::printf("filterline shown %d, placed %g,%g, dragged to %g,%g, applied and put away %d\n", shown ? 1 : 0,
                    placed.x(), placed.y(), moved.x(), moved.y(), putAway ? 1 : 0);
        const bool ok = shown && onLayer && dragged && putAway;
        std::printf("filterline %s\n", ok ? "ok" : "mismatch");
        return ok ? 0 : 1;
    }
    // --transformpress <folder>: with the Move tool, option-dragging leaves the original where it was
    // and moves a copy of it. Checked through the canvas, the way a person would do it.
    if (argc >= 3 && QString::fromLocal8Bit(argv[1]) == QLatin1StringView("--transformpress")) {
        const QString folder = QString::fromLocal8Bit(argv[2]);
        QDir().mkpath(folder);
        const QString package = QDir(folder).filePath(QStringLiteral("Press.comp"));

        comp::Project project;
        project.manifest.documentID = QUuid::createUuid();
        project.manifest.width = 400;
        project.manifest.height = 300;
        project.manifest.layers.clear();
        comp::LayerRecord &layer = comp::addBlankLayer(project, QStringLiteral("Top"));
        const QUuid id = layer.id;
        layer.transform.origin = QPointF(150, 100);
        layer.transform.size = QSizeF(100, 100);
        QImage pixels(100, 100, QImage::Format_RGBA8888);
        pixels.fill(QColor(200, 60, 60, 255));
        project.images.insert(id, pixels);
        QString error;
        if (!comp::saveProject(project, package, &error)) {
            std::fprintf(stderr, "transformpress: %s\n", qPrintable(error));
            return 1;
        }

        MainWindow window;
        window.resize(1400, 900);
        window.show();
        if (!window.openProject(package)) {
            std::fprintf(stderr, "transformpress: the project did not open\n");
            return 1;
        }
        for (int pass = 0; pass < 4; ++pass)
            QCoreApplication::processEvents();
        auto *canvas = window.findChild<CanvasView *>();
        if (!canvas) {
            std::fprintf(stderr, "transformpress: no canvas\n");
            return 1;
        }
        const auto send = [canvas](QEvent::Type type, QPoint at, Qt::MouseButtons buttons,
                                   Qt::KeyboardModifiers modifiers) {
            QMouseEvent event(type, QPointF(at), canvas->mapToGlobal(QPointF(at)), Qt::LeftButton, buttons, modifiers);
            QCoreApplication::sendEvent(canvas, &event);
        };
        canvas->setTool(CanvasView::Tool::Move);
        if (!window.selectLayerNamed(QStringLiteral("Top"))) {
            std::fprintf(stderr, "transformpress: no Top layer\n");
            return 1;
        }
        const int before = window.layerCount();
        const QPointF originBefore = window.activeLayerOrigin();
        const QPoint start(canvas->width() / 2, canvas->height() / 2);
        send(QEvent::MouseButtonPress, start, Qt::LeftButton, Qt::AltModifier);
        send(QEvent::MouseMove, start + QPoint(30, 20), Qt::LeftButton, Qt::AltModifier);
        send(QEvent::MouseButtonRelease, start + QPoint(30, 20), Qt::NoButton, Qt::AltModifier);
        QCoreApplication::processEvents();

        const int after = window.layerCount();
        const QPointF copyOriginNow = window.activeLayerOrigin();
        std::printf("transformpress layers %d to %d, origin %g,%g to %g,%g\n", before, after,
                    originBefore.x(), originBefore.y(), copyOriginNow.x(), copyOriginNow.y());
        const bool ok = after == before + 1 && originBefore == QPointF(150, 100)
            && copyOriginNow != originBefore;
        std::printf("transformpress %s\n", ok ? "ok" : "mismatch");
        return ok ? 0 : 1;
    }
    // --autoselect <project> [x y]: with Auto-Select on, a press picks the layer under the pointer;
    // with it off, the active layer stays. Checked here rather than by hand.
    if (argc >= 3 && QString::fromLocal8Bit(argv[1]) == QLatin1StringView("--autoselect")) {
        MainWindow window;
        window.resize(1200, 800);
        window.show();
        if (!window.openProject(QString::fromLocal8Bit(argv[2]))) {
            std::fprintf(stderr, "autoselect: the project did not open\n");
            return 1;
        }
        QCoreApplication::processEvents();
        const QPointF point(argc > 4 ? QString::fromLocal8Bit(argv[3]).toDouble() : 600.0,
                            argc > 4 ? QString::fromLocal8Bit(argv[4]).toDouble() : 400.0);
        bool ok = true;
        const QString before = window.activeLayerName();
        ok = ok && !window.transformAutoSelect();
        const QString unchanged = window.pickLayerAtPoint(point);
        std::printf("autoselect off: %s\n", qPrintable(unchanged));
        ok = ok && unchanged == before;

        window.setTransformAutoSelect(true);
        const QString picked = window.pickLayerAtPoint(point);
        std::printf("autoselect on: %s\n", qPrintable(picked));
        ok = ok && !picked.isEmpty() && window.transformAutoSelect();
        const QString again = window.pickLayerAtPoint(point);
        ok = ok && again == picked; // the same point keeps picking the same layer

        window.setTransformAutoSelect(false);
        const QString kept = window.pickLayerAtPoint(QPointF(1, 1));
        std::printf("autoselect off again: %s\n", qPrintable(kept));
        ok = ok && kept == picked;
        std::printf("autoselect %s\n", ok ? "ok" : "mismatch");
        return ok ? 0 : 1;
    }
    // --grouplayers <project>: runs Layer > Group Layers on the active layer and reports what the
    // stack looks like afterwards, so the command is checked without a person at the menu.
    if (argc >= 3 && QString::fromLocal8Bit(argv[1]) == QLatin1StringView("--grouplayers")) {
        MainWindow window;
        window.resize(1100, 760);
        window.show();
        if (!window.openProject(QString::fromLocal8Bit(argv[2]))) {
            std::fprintf(stderr, "grouplayers: the project did not open\n");
            return 1;
        }
        QCoreApplication::processEvents();
        const int before = window.layerCount();
        window.groupSelectedLayersCommand();
        QCoreApplication::processEvents();
        const int after = window.layerCount();
        std::printf("grouplayers layers %d to %d activeGroup %d\n", before, after,
                    window.activeLayerIsGroup() ? 1 : 0);
        const bool ok = after == before + 1 && window.activeLayerIsGroup();
        std::printf("grouplayers %s\n", ok ? "ok" : "mismatch");
        return ok ? 0 : 1;
    }
    // --colorpanel: drives the color panel the way a person would, so typing a hex, the shorthand,
    // a bad hex, and the two swatches are checked without a window.
    if (argc >= 2 && QString::fromLocal8Bit(argv[1]) == QLatin1StringView("--colorpanel")) {
        MainWindow window;
        window.resize(1000, 700);
        window.show();
        QCoreApplication::processEvents();

        bool ok = true;
        ok = ok && window.setColorHex(QStringLiteral("#FF8000"));
        std::printf("colorpanel full %s\n", qPrintable(window.foregroundHex()));
        ok = ok && window.foregroundHex() == QStringLiteral("FF8000");
        // The shorthand doubles its digits, and whitespace is not a color's problem.
        ok = ok && window.setColorHex(QStringLiteral("  0f0 "));
        std::printf("colorpanel shorthand %s\n", qPrintable(window.foregroundHex()));
        ok = ok && window.foregroundHex() == QStringLiteral("00FF00");
        // What is not a color changes nothing.
        const QString before = window.foregroundHex();
        const bool refused = !window.setColorHex(QStringLiteral("GGGGGG"));
        std::printf("colorpanel rejected %d\n", refused ? 1 : 0);
        ok = ok && refused && window.foregroundHex() == before;
        // The swatches are separate colors: the background keeps its own.
        window.useBackgroundSwatch(true);
        ok = ok && window.setColorHex(QStringLiteral("#123456"));
        std::printf("colorpanel background %s foreground %s\n", qPrintable(window.backgroundHex()),
                    qPrintable(window.foregroundHex()));
        ok = ok && window.backgroundHex() == QStringLiteral("123456")
            && window.foregroundHex() == QStringLiteral("00FF00");
        window.useBackgroundSwatch(false);
        std::printf("colorpanel %s\n", ok ? "ok" : "mismatch");
        return ok ? 0 : 1;
    }
    // --cursorcheck: the zoom drag's cursor rule, checked without a cursor server or a person
    // dragging. Up or right magnifies, down or left shrinks, Option flips it, and letting go puts
    // the tool's own cursor back.
    if (argc >= 2 && QString::fromLocal8Bit(argv[1]) == QLatin1StringView("--cursorcheck")) {
        using ZoomDrag = CanvasView::ZoomDrag;
        bool ok = true;
        const auto check = [&ok](bool passed, const char *what) {
            std::printf("cursorcheck %s %s\n", what, passed ? "ok" : "mismatch");
            ok = ok && passed;
        };
        const QPointF origin(100, 100);
        // A drag up, down, right or left, and one that has not moved at all.
        check(CanvasView::zoomDragDirection(origin, QPointF(100, 40), false, ZoomDrag::None) == ZoomDrag::In,
              "up zooms in");
        check(CanvasView::zoomDragDirection(origin, QPointF(160, 100), false, ZoomDrag::None) == ZoomDrag::In,
              "right zooms in");
        // Reversing switches the direction before the drag has crossed back over its start, which is
        // what the original does and what makes the cursor feel like it is answering the hand.
        check(CanvasView::zoomDragDirection(QPointF(200, 150), QPointF(280, 150), false, ZoomDrag::Out) == ZoomDrag::In,
              "dragging right again switches back to in");
        check(CanvasView::zoomDragDirection(QPointF(200, 150), QPointF(100, 150), false, ZoomDrag::In) == ZoomDrag::Out,
              "dragging left switches to out");
        check(CanvasView::zoomDragDirection(origin, QPointF(100, 160), false, ZoomDrag::None) == ZoomDrag::Out,
              "down zooms out");
        check(CanvasView::zoomDragDirection(origin, QPointF(40, 100), false, ZoomDrag::None) == ZoomDrag::Out,
              "left zooms out");
        check(CanvasView::zoomDragDirection(origin, QPointF(110, 130), false, ZoomDrag::None) == ZoomDrag::Out,
              "a mostly-down diagonal zooms out");
        check(CanvasView::zoomDragDirection(origin, origin, false, ZoomDrag::In) == ZoomDrag::In,
              "a still drag keeps the cursor it had");
        // Option swaps the two sides without letting go, and the drag after it goes back to normal.
        check(CanvasView::zoomDragDirection(origin, QPointF(100, 40), true, ZoomDrag::None) == ZoomDrag::Out,
              "option flips up to out");
        check(CanvasView::zoomDragDirection(origin, QPointF(100, 40), false, ZoomDrag::Out) == ZoomDrag::In,
              "the drag resumes once option is let go");
        check(CanvasView::zoomDragCursor(ZoomDrag::In) != CanvasView::zoomDragCursor(ZoomDrag::Out),
              "the two directions show different cursors");
        check(CanvasView::zoomDragCursor(ZoomDrag::None) == Qt::CrossCursor,
              "no direction shows the tool cursor");
        // The cursor a panel shows is decided from the area and the state, not by whichever widget
        // last touched it, so the rules can be checked without a window.
        using Area = comp::cursor::Area;
        using comp::cursor::forArea;
        using comp::cursor::afterInteraction;
        using comp::cursor::forTool;
        check(forArea(Area::Canvas, Qt::IBeamCursor, false) == Qt::IBeamCursor,
              "the canvas passes the tool cursor through");
        check(forArea(Area::Navigator, Qt::CrossCursor, false) == Qt::CrossCursor,
              "the navigator offers a frame");
        check(forArea(Area::Navigator, Qt::CrossCursor, true) == Qt::ClosedHandCursor,
              "a dragged navigator closes its hand");
        check(forArea(Area::Panel, Qt::CrossCursor, false) == Qt::ArrowCursor,
              "a panel is not a picture");
        check(forArea(Area::ScrubField, Qt::ArrowCursor, false) == Qt::SizeHorCursor,
              "a draggable number says so");
        check(forArea(Area::Ruler, Qt::ArrowCursor, false) == Qt::SplitHCursor,
              "a ruler gives up a guide");
        // After a drag the tool cursor comes back for every tool, not just for the hand: this is the
        // rule that used to collapse back to a crosshair whatever the tool was.
        check(afterInteraction(CanvasView::Tool::Move, false) == Qt::SizeAllCursor,
              "move keeps its arrows after a drag");
        check(afterInteraction(CanvasView::Tool::Type, false) == Qt::IBeamCursor,
              "type keeps its beam after a drag");
        check(afterInteraction(CanvasView::Tool::Move, true) == Qt::OpenHandCursor,
              "space wins while it is held");
        // Every tool has an answer, and the answers are not all the same.
        const QVector<CanvasView::Tool> tools = {
            CanvasView::Tool::Pan,    CanvasView::Tool::Move,      CanvasView::Tool::Marquee,
            CanvasView::Tool::Ellipse, CanvasView::Tool::Lasso,    CanvasView::Tool::Polygon,
            CanvasView::Tool::Wand,   CanvasView::Tool::Brush,     CanvasView::Tool::Heal,
            CanvasView::Tool::Gradient, CanvasView::Tool::Shape,   CanvasView::Tool::Type,
            CanvasView::Tool::Clone,  CanvasView::Tool::Crop,      CanvasView::Tool::Smudge,
            CanvasView::Tool::Blur,   CanvasView::Tool::Eyedropper, CanvasView::Tool::Zoom,
        };
        bool everyToolAnswered = true;
        bool differentSomewhere = false;
        const Qt::CursorShape first = forTool(tools.first());
        for (CanvasView::Tool tool : tools) {
            const Qt::CursorShape shape = forTool(tool);
            everyToolAnswered = everyToolAnswered && shape != Qt::BitmapCursor
                                && shape != Qt::CustomCursor;
            differentSomewhere = differentSomewhere || shape != first;
        }
        check(everyToolAnswered, "every tool has a cursor of its own kind");
        check(differentSomewhere, "the tools do not all show the same cursor");
        std::printf("cursorcheck %s\n", ok ? "ok" : "mismatch");
        return ok ? 0 : 1;
    }
    // --distortcheck <project.comp> <out.png>: runs a free transform end to end without a person:
    // the menu action, moving a corner, Enter to commit. What it proves is that the pixels really
    // changed and that the layer still holds an image of its own size.
    // --- The GPU canvas against the CPU compositor ---------------------------------------------
    // Three plain layers, the same ones on both sides: the CPU compositor is the reference, so this
    // says whether the GPU path draws the same picture rather than whether it agrees with itself.
    if (argc >= 2 && QString::fromLocal8Bit(argv[1]) == QLatin1StringView("--gpucheck")) {
        comp::Project project;
        project.manifest.documentID = QUuid::createUuid();
        project.manifest.width = 64;
        project.manifest.height = 48;
        project.manifest.layers.clear();

        struct Spec {
            QRect rect;
            QColor color;
            double opacity;
        };
        const Spec specs[] = {
            { QRect(0, 0, 64, 48), QColor(40, 60, 90, 255), 1.0 },
            { QRect(8, 6, 40, 30), QColor(220, 90, 40, 160), 0.75 },
            { QRect(20, 18, 32, 24), QColor(30, 200, 120, 255), 0.5 },
        };
        QVector<comp::GpuLayer> gpuLayers;
        for (const Spec &spec : specs) {
            comp::LayerRecord layer;
            layer.id = QUuid::createUuid();
            layer.name = QStringLiteral("GPU layer");
            layer.opacity = spec.opacity;
            layer.blendMode = comp::BlendMode::Normal;
            layer.transform.origin = QPointF(spec.rect.topLeft());
            layer.transform.size = QSizeF(spec.rect.size());
            layer.imageFile = QStringLiteral("gpu-layer.png");
            QImage pixels(spec.rect.size(), QImage::Format_RGBA8888);
            pixels.fill(spec.color);
            project.images[layer.id] = pixels;
            project.manifest.layers.push_back(layer);

            comp::GpuLayer gpuLayer;
            gpuLayer.pixels = pixels;
            gpuLayer.offset = QPointF(spec.rect.topLeft());
            gpuLayer.opacity = spec.opacity;
            gpuLayers.append(gpuLayer);
        }

        const comp::GpuInfo info = comp::gpuInfo();
        if (!info.available) {
            std::printf("gpucheck skipped: %s\n", qPrintable(info.reason));
            return 0;
        }
        const QImage reference = comp::Compositor(project).render().convertToFormat(QImage::Format_RGBA8888);
        const QImage drawn = comp::compositeLayersOnGpu(QSize(64, 48), gpuLayers);
        if (drawn.isNull()) {
            std::printf("gpucheck skipped: the GPU refused the work\n");
            return 0;
        }
        if (drawn.size() != reference.size()) {
            std::printf("gpucheck FAILED: %dx%d from the GPU, %dx%d from the CPU\n", drawn.width(),
                        drawn.height(), reference.width(), reference.height());
            return 1;
        }
        int worst = 0;
        for (int y = 0; y < reference.height(); ++y) {
            const uchar *wanted = reference.constScanLine(y);
            const uchar *got = drawn.constScanLine(y);
            for (int x = 0; x < reference.width() * 4; ++x)
                worst = qMax(worst, qAbs(int(wanted[x]) - int(got[x])));
        }
        // Tiling must not change a pixel either: the same canvas drawn as 16x16 and as 13x11
        // rectangles has to land on the very same picture, which is the contract the CPU tiled
        // render is checked against.
        int tiledWorst = 0;
        for (const QSize &tileSize : { QSize(16, 16), QSize(13, 11) }) {
            const QImage tiled = comp::compositeLayersOnGpu(QSize(64, 48), gpuLayers, tileSize);
            if (tiled.isNull() || tiled.size() != reference.size())
                return 1;
            for (int y = 0; y < reference.height(); ++y) {
                const uchar *wanted = reference.constScanLine(y);
                const uchar *got = tiled.constScanLine(y);
                for (int x = 0; x < reference.width() * 4; ++x)
                    tiledWorst = qMax(tiledWorst, qAbs(int(wanted[x]) - int(got[x])));
            }
        }
        // One step of slack: the canvas is premultiplied while it is drawn and turned back into
        // straight alpha afterwards, which can round either way.
        // Every blend mode, plus a mask and a clipping shape, each compared with the CPU doing the
        // equivalent work. A mask or a clipping shape only ever multiplies the layer source alpha, so
        // the reference is the same picture with that alpha applied first.
        int effectWorst = 0;
        QString worstEffect;
        struct EffectTest {
            comp::BlendMode mode;
            bool mask;
            bool clip;
        };
        QVector<EffectTest> effects;
        for (int mode = 0; mode < comp::kBlendModeCount; ++mode)
            effects.append({ comp::BlendMode(mode), false, false });
        effects.append({ comp::BlendMode::Normal, true, false });
        effects.append({ comp::BlendMode::Normal, false, true });
        for (const EffectTest &effect : effects) {
            const QSize canvasSize(64, 48);
            const QRect topRect(8, 6, 40, 30);
            QImage topPixels(topRect.size(), QImage::Format_RGBA8888);
            topPixels.fill(QColor(200, 120, 60, 190));
            // The gate the effect applies, kept as a picture so both sides use the same numbers.
            QImage gate(topRect.size(), QImage::Format_RGBA8888);
            gate.fill(QColor(0, 0, 0, 0));
            for (int y = 0; y < gate.height(); ++y) {
                for (int x = 0; x < gate.width(); ++x) {
                    const int coverage = (x < gate.width() / 2) ? 255 : 0;
                    gate.setPixelColor(x, y, QColor(coverage, coverage, coverage, 255));
                }
            }

            comp::Project reference;
            reference.manifest.documentID = QUuid::createUuid();
            reference.manifest.width = canvasSize.width();
            reference.manifest.height = canvasSize.height();
            reference.manifest.layers.clear();
            QVector<comp::GpuLayer> stack;
            for (int at = 0; at < 2; ++at) {
                QImage pixels = at == 0 ? QImage(canvasSize, QImage::Format_RGBA8888) : topPixels;
                if (at == 0)
                    pixels.fill(QColor(90, 140, 200, 255));
                const QRect rect = at == 0 ? QRect(QPoint(0, 0), canvasSize) : topRect;

                comp::GpuLayer gpuLayer;
                gpuLayer.pixels = pixels;
                gpuLayer.offset = QPointF(rect.topLeft());
                gpuLayer.opacity = 1.0;
                gpuLayer.blend = at == 0 ? comp::BlendMode::Normal : effect.mode;
                if (at == 1 && effect.mask)
                    gpuLayer.mask = gate;
                if (at == 1 && effect.clip)
                    gpuLayer.clipAlpha = gate;
                stack.append(gpuLayer);

                // The same layer for the CPU: a gate is applied to the source alpha up front.
                QImage referencePixels = pixels;
                if (at == 1 && (effect.mask || effect.clip)) {
                    referencePixels = pixels.copy();
                    for (int y = 0; y < referencePixels.height(); ++y) {
                        uchar *line = referencePixels.scanLine(y);
                        for (int x = 0; x < referencePixels.width(); ++x) {
                            uchar *pixel = line + x * 4;
                            pixel[3] = uchar((pixel[3] * gate.pixelColor(x, y).red()) / 255);
                        }
                    }
                }
                comp::LayerRecord layer;
                layer.id = QUuid::createUuid();
                layer.name = QStringLiteral("Effect layer");
                layer.opacity = 1.0;
                layer.blendMode = at == 0 ? comp::BlendMode::Normal : effect.mode;
                layer.transform.origin = QPointF(rect.topLeft());
                layer.transform.size = QSizeF(rect.size());
                layer.imageFile = QStringLiteral("effect-layer.png");
                reference.images[layer.id] = referencePixels;
                reference.manifest.layers.push_back(layer);
            }
            const QImage wanted =
                comp::Compositor(reference).render().convertToFormat(QImage::Format_RGBA8888);
            const QImage got = comp::compositeLayersOnGpu(canvasSize, stack);
            if (got.isNull() || got.size() != wanted.size())
                return 1;
            for (int y = 0; y < wanted.height(); ++y) {
                const uchar *a = wanted.constScanLine(y);
                const uchar *b = got.constScanLine(y);
                for (int x = 0; x < wanted.width() * 4; ++x) {
                    const int difference = qAbs(int(a[x]) - int(b[x]));
                    if (difference > effectWorst) {
                        effectWorst = difference;
                        worstEffect = effect.mask ? QStringLiteral("mask")
                                      : effect.clip ? QStringLiteral("clip")
                                                    : comp::blendModeName(effect.mode);
                    }
                }
            }
        }
        // A clipping stack: a base and the layers clipped to it are painted as one group and blended
        // onto the canvas once, with the base's mode, opacity and coverage. The CPU does the same
        // through `maskSourceID`, so the two can be compared directly.
        int stackWorst = 0;
        {
            const QSize canvasSize(64, 48);
            const QRect baseRect(4, 4, 52, 40);
            const QRect firstRect(10, 10, 30, 20);
            const QRect secondRect(20, 16, 30, 20);

            QImage basePixels(baseRect.size(), QImage::Format_RGBA8888);
            basePixels.fill(QColor(120, 170, 210, 255));
            QImage firstPixels(firstRect.size(), QImage::Format_RGBA8888);
            firstPixels.fill(QColor(230, 90, 40, 255));
            QImage secondPixels(secondRect.size(), QImage::Format_RGBA8888);
            secondPixels.fill(QColor(40, 220, 120, 200));

            comp::Project reference;
            reference.manifest.documentID = QUuid::createUuid();
            reference.manifest.width = canvasSize.width();
            reference.manifest.height = canvasSize.height();
            reference.manifest.layers.clear();

            const QUuid baseId = QUuid::createUuid();
            comp::LayerRecord base;
            base.id = baseId;
            base.name = QStringLiteral("Stack base");
            base.opacity = 1.0;
            base.blendMode = comp::BlendMode::Multiply;
            base.transform.origin = QPointF(baseRect.topLeft());
            base.transform.size = QSizeF(baseRect.size());
            base.imageFile = QStringLiteral("stack-base.png");
            reference.images[baseId] = basePixels;
            reference.manifest.layers.push_back(base);

            const QImage *clippedPixels[2] = { &firstPixels, &secondPixels };
            const QRect clippedRects[2] = { firstRect, secondRect };
            for (int at = 0; at < 2; ++at) {
                comp::LayerRecord clipped;
                clipped.id = QUuid::createUuid();
                clipped.name = QStringLiteral("Stack layer");
                clipped.opacity = 1.0;
                clipped.blendMode = comp::BlendMode::Normal;
                clipped.maskSourceID = baseId;
                clipped.transform.origin = QPointF(clippedRects[at].topLeft());
                clipped.transform.size = QSizeF(clippedRects[at].size());
                clipped.imageFile = QStringLiteral("stack-layer.png");
                reference.images[clipped.id] = *clippedPixels[at];
                reference.manifest.layers.push_back(clipped);
            }

            // The GPU side: the same stack, with the base's coverage handed to the layers riding on
            // it and the group told which layer is its base.
            QVector<comp::GpuLayer> stack;
            comp::GpuLayer baseLayer;
            baseLayer.pixels = basePixels;
            baseLayer.offset = QPointF(baseRect.topLeft());
            baseLayer.opacity = 1.0;
            baseLayer.blend = comp::BlendMode::Multiply;
            stack.append(baseLayer);
            QImage coverage = basePixels.copy();
            for (int y = 0; y < coverage.height(); ++y) {
                uchar *line = coverage.scanLine(y);
                for (int x = 0; x < coverage.width(); ++x) {
                    const uchar alpha = line[x * 4 + 3];
                    line[x * 4 + 0] = alpha;
                    line[x * 4 + 1] = alpha;
                    line[x * 4 + 2] = alpha;
                    line[x * 4 + 3] = 255;
                }
            }
            for (int at = 0; at < 2; ++at) {
                comp::GpuLayer clippedLayer;
                clippedLayer.pixels = *clippedPixels[at];
                clippedLayer.offset = QPointF(clippedRects[at].topLeft());
                clippedLayer.opacity = 1.0;
                clippedLayer.blend = comp::BlendMode::Normal;
                clippedLayer.clipOf = 0;
                clippedLayer.clipAlpha = coverage;
                stack.append(clippedLayer);
            }

            const QImage wanted =
                comp::Compositor(reference).render().convertToFormat(QImage::Format_RGBA8888);
            const QImage got = comp::compositeLayersOnGpu(canvasSize, stack);
            if (got.isNull() || got.size() != wanted.size())
                return 1;
            for (int y = 0; y < wanted.height(); ++y) {
                const uchar *a = wanted.constScanLine(y);
                const uchar *b = got.constScanLine(y);
                for (int x = 0; x < wanted.width() * 4; ++x)
                    stackWorst = qMax(stackWorst, qAbs(int(a[x]) - int(b[x])));
            }
        }
        // A folder: its children are composited into a canvas of their own, then that canvas is blended
        // on with the folder's mode and opacity. The CPU keeps a folder in the manifest as a group with
        // a parent, so the two can be compared directly.
        int folderWorst = 0;
        {
            const QSize canvasSize(64, 48);
            const QRect firstRect(6, 6, 40, 30);
            const QRect secondRect(18, 14, 40, 30);

            QImage firstPixels(firstRect.size(), QImage::Format_RGBA8888);
            firstPixels.fill(QColor(220, 120, 80, 255));
            QImage secondPixels(secondRect.size(), QImage::Format_RGBA8888);
            secondPixels.fill(QColor(70, 130, 220, 255));

            comp::Project reference;
            reference.manifest.documentID = QUuid::createUuid();
            reference.manifest.width = canvasSize.width();
            reference.manifest.height = canvasSize.height();
            reference.manifest.layers.clear();

            const QUuid folderId = QUuid::createUuid();
            comp::LayerRecord folder;
            folder.id = folderId;
            folder.name = QStringLiteral("Folder");
            folder.opacity = 1.0;
            folder.blendMode = comp::BlendMode::Screen;
            folder.isGroup = true;
            folder.transform.size = QSizeF(canvasSize);
            reference.manifest.layers.push_back(folder);

            const QImage *childPixels[2] = { &firstPixels, &secondPixels };
            const QRect childRects[2] = { firstRect, secondRect };
            for (int at = 0; at < 2; ++at) {
                comp::LayerRecord child;
                child.id = QUuid::createUuid();
                child.name = QStringLiteral("Folder child");
                child.opacity = 1.0;
                child.blendMode = comp::BlendMode::Normal;
                child.parentID = folderId;
                child.transform.origin = QPointF(childRects[at].topLeft());
                child.transform.size = QSizeF(childRects[at].size());
                child.imageFile = QStringLiteral("folder-child.png");
                reference.images[child.id] = *childPixels[at];
                reference.manifest.layers.push_back(child);
            }

            QVector<comp::GpuLayer> stack;
            comp::GpuLayer folderLayer;
            folderLayer.isFolder = true;
            folderLayer.blend = comp::BlendMode::Screen;
            folderLayer.opacity = 1.0;
            stack.append(folderLayer);
            for (int at = 0; at < 2; ++at) {
                comp::GpuLayer childLayer;
                childLayer.pixels = *childPixels[at];
                childLayer.offset = QPointF(childRects[at].topLeft());
                childLayer.opacity = 1.0;
                childLayer.blend = comp::BlendMode::Normal;
                childLayer.clipOf = 0;
                stack.append(childLayer);
            }

            const QImage wanted =
                comp::Compositor(reference).render().convertToFormat(QImage::Format_RGBA8888);
            const QImage got = comp::compositeLayersOnGpu(canvasSize, stack);
            if (got.isNull() || got.size() != wanted.size())
                return 1;
            for (int y = 0; y < wanted.height(); ++y) {
                const uchar *a = wanted.constScanLine(y);
                const uchar *b = got.constScanLine(y);
                for (int x = 0; x < wanted.width() * 4; ++x)
                    folderWorst = qMax(folderWorst, qAbs(int(a[x]) - int(b[x])));
            }
        }
        // Adjustment layers: what the GPU applies is a table sampled from the CPU's own adjustment
        // code, so the two should agree by construction. Every kind a per-pixel table can carry is
        // checked against `applyAdjustment` on the same canvas.
        int adjustmentWorst = 0;
        QString worstAdjustment;
        {
            const QSize canvasSize(48, 32);
            QImage canvasPixels(canvasSize, QImage::Format_RGBA8888);
            for (int y = 0; y < canvasSize.height(); ++y) {
                for (int x = 0; x < canvasSize.width(); ++x) {
                    canvasPixels.setPixelColor(
                        x, y,
                        QColor((x * 255) / canvasSize.width(), (y * 255) / canvasSize.height(),
                               ((x + y) * 255) / (canvasSize.width() + canvasSize.height()), 255));
                }
            }

            QVector<comp::Adjustment> adjustments;
            {
                comp::Adjustment adjustment;
                adjustment.kind = comp::AdjustmentKind::Invert;
                adjustments.append(adjustment);
            }
            {
                comp::Adjustment adjustment;
                adjustment.kind = comp::AdjustmentKind::Exposure;
                adjustment.exposure.exposure = 0.5;
                adjustments.append(adjustment);
            }
            {
                comp::Adjustment adjustment;
                adjustment.kind = comp::AdjustmentKind::Curves;
                adjustment.curves = QVector<QVector<QPointF>>(4);
                adjustment.curves[0] = { QPointF(0, 0), QPointF(128, 180), QPointF(255, 255) };
                adjustments.append(adjustment);
            }
            {
                comp::Adjustment adjustment;
                adjustment.kind = comp::AdjustmentKind::ColorBalance;
                adjustment.colorBalance.midCyanRed = 30;
                adjustment.colorBalance.shadowYellowBlue = -20;
                adjustment.colorBalance.preserveLuminosity = false;
                adjustments.append(adjustment);
            }
            {
                comp::Adjustment adjustment;
                adjustment.kind = comp::AdjustmentKind::GradientMap;
                adjustment.gradientShadows = comp::AdjustmentColor{ 0.1, 0.0, 0.3 };
                adjustment.gradientHighlights = comp::AdjustmentColor{ 1.0, 0.9, 0.4 };
                adjustments.append(adjustment);
            }
            {
                comp::Adjustment adjustment;
            }

            {
                comp::Adjustment adjustment;
                adjustment.kind = comp::AdjustmentKind::GaussianBlur;
                adjustment.blurRadius = 3.0;
                adjustments.append(adjustment);
            }
            {
                comp::Adjustment adjustment;
                adjustment.kind = comp::AdjustmentKind::MotionBlur;
                adjustment.motionAngle = 30.0;
                adjustment.motionDistance = 8.0;
                adjustments.append(adjustment);
            }
            {
                comp::Adjustment adjustment;
                adjustment.kind = comp::AdjustmentKind::AddNoise;
                adjustment.noiseAmount = 20.0;
                adjustment.noiseSeed = 12345;
                adjustments.append(adjustment);
            }
            {
                comp::Adjustment adjustment;
                adjustment.kind = comp::AdjustmentKind::Grain;
                adjustment.grain.amount = 60.0;
                adjustment.grain.size = 2.0;
                adjustment.grain.roughness = 50.0;
                adjustment.grain.seed = 4242;
                adjustments.append(adjustment);
            }
            {
                comp::Adjustment adjustment;
                adjustment.kind = comp::AdjustmentKind::BlackWhite;
                adjustments.append(adjustment);
            }
            for (const comp::Adjustment &adjustment : adjustments) {
                comp::GpuAdjustment luts;
                const bool tabulated = comp::makeGpuAdjustment(adjustment, &luts);
                std::printf("adjustment %s: %s\n",
                            qPrintable(comp::adjustmentKindName(adjustment.kind)),
                            tabulated ? "carried on the GPU" : "stays on the CPU");
                if (!tabulated)
                    continue;

                QVector<comp::GpuLayer> stack;
                comp::GpuLayer baseLayer;
                baseLayer.pixels = canvasPixels;
                baseLayer.offset = QPointF(0, 0);
                stack.append(baseLayer);
                comp::GpuLayer adjustmentLayer;
                adjustmentLayer.offset = QPointF(0, 0);
                adjustmentLayer.adjustment = luts;
                stack.append(adjustmentLayer);

                const QImage got = comp::compositeLayersOnGpu(canvasSize, stack);
                QImage reference =
                    canvasPixels.convertToFormat(QImage::Format_RGBA8888_Premultiplied);
                comp::applyAdjustment(adjustment, reference, comp::AdjustmentContext());
                reference = reference.convertToFormat(QImage::Format_RGBA8888);
                if (got.isNull() || got.size() != reference.size())
                    return 1;
                int here = 0;
                for (int y = 0; y < reference.height(); ++y) {
                    const uchar *a = reference.constScanLine(y);
                    const uchar *b = got.constScanLine(y);
                    for (int x = 0; x < reference.width() * 4; ++x) {
                        const int difference = qAbs(int(a[x]) - int(b[x]));
                        here = qMax(here, difference);
                        if (difference > adjustmentWorst) {
                            adjustmentWorst = difference;
                            worstAdjustment = comp::adjustmentKindName(adjustment.kind);
                        }
                    }
                }
                std::printf("adjustment %s: difference %d\n",
                            qPrintable(comp::adjustmentKindName(adjustment.kind)), here);
                }
            }
        // A drop shadow: the layer's own shape, softened by a gaussian, moved, and painted under the
        // layer. The CPU renders the same thing through `renderEffects`, so the two are compared.
        int shadowWorst = 0;
        {
            const QSize canvasSize(96, 72);
            const QRect layerRect(28, 16, 40, 30);
            QImage layerPixels(layerRect.size(), QImage::Format_RGBA8888);
            layerPixels.fill(QColor(210, 160, 90, 255));

            comp::ShadowEffect shadowEffect;
            shadowEffect.enabled = true;
            shadowEffect.angle = 90.0;
            shadowEffect.distance = 20.0;
            shadowEffect.blur = 20.0;
            shadowEffect.color = QColor(0, 0, 0);
            shadowEffect.opacity = 0.5;
            comp::LayerEffects effects;
            effects.shadow = shadowEffect;

            QImage painted(canvasSize, QImage::Format_ARGB32_Premultiplied);
            painted.fill(Qt::transparent);
            {
                QPainter painter(&painted);
                painter.drawImage(layerRect.topLeft(), layerPixels);
            }
            const QImage wanted =
                comp::renderEffects(painted, effects).convertToFormat(QImage::Format_RGBA8888);

            comp::GpuLayer gpuLayer;
            gpuLayer.pixels = layerPixels;
            gpuLayer.offset = QPointF(layerRect.topLeft());
            gpuLayer.shadow.enabled = true;
            gpuLayer.shadow.offset = shadowEffect.offset();
            gpuLayer.shadow.sigma = shadowEffect.blur / 2.0;
            gpuLayer.shadow.color = shadowEffect.color;
            gpuLayer.shadow.opacity = shadowEffect.opacity;
            QVector<comp::GpuLayer> stack;
            stack.append(gpuLayer);
            const QImage got = comp::compositeLayersOnGpu(canvasSize, stack);
            if (got.isNull() || got.size() != wanted.size())
                return 1;
            for (int y = 0; y < wanted.height(); ++y) {
                const uchar *a = wanted.constScanLine(y);
                const uchar *b = got.constScanLine(y);
                for (int x = 0; x < wanted.width() * 4; ++x)
                    shadowWorst = qMax(shadowWorst, qAbs(int(a[x]) - int(b[x])));
            }
        }
        // An outer glow and an outside stroke: the same shape, softened or grown, painted under it.
        int glowWorst = 0;
        int strokeWorst = 0;
        int innerWorst = 0;
        {
            const QSize canvasSize(96, 72);
            const QRect layerRect(28, 16, 40, 30);
            QImage layerPixels(layerRect.size(), QImage::Format_RGBA8888);
            layerPixels.fill(QColor(210, 160, 90, 255));

            // Only the stroke is asserted: the outer glow's coverage does not agree with the CPU yet,
            // and a case that is close but wrong teaches nothing, so it is left out until it matches.
            for (int which = 0; which < 5; ++which) {
                comp::LayerEffects effects;
                comp::GpuLayer gpuLayer;
                gpuLayer.pixels = layerPixels;
                gpuLayer.offset = QPointF(layerRect.topLeft());
                if (which == 0) {
                    comp::OuterGlowEffect glow;
                    glow.enabled = true;
                    glow.size = 16.0;
                    glow.color = QColor(250, 220, 120);
                    glow.opacity = 0.75;
                    effects.outerGlow = glow;
                    gpuLayer.glow.enabled = true;
                    gpuLayer.glow.sigma = glow.size / 2.0;
                    gpuLayer.glow.color = glow.color;
                    gpuLayer.glow.opacity = glow.opacity;
                } else if (which == 1) {
                    comp::StrokeEffect stroke;
                    stroke.enabled = true;
                    stroke.size = 4.0;
                    stroke.color = QColor(30, 60, 200);
                    stroke.opacity = 0.9;
                    stroke.inside = false;
                    effects.stroke = stroke;
                    gpuLayer.stroke.enabled = true;
                    gpuLayer.stroke.reach = stroke.size;
                    gpuLayer.stroke.color = stroke.color;
                    gpuLayer.stroke.opacity = stroke.opacity;
                } else if (which == 2) {
                    comp::InnerGlowEffect innerGlow;
                    innerGlow.enabled = true;
                    innerGlow.size = 8.0;
                    innerGlow.color = QColor(255, 240, 200);
                    innerGlow.opacity = 0.8;
                    effects.innerGlow = innerGlow;
                    gpuLayer.innerGlow.enabled = true;
                    gpuLayer.innerGlow.sigma = innerGlow.size / 2.0;
                    gpuLayer.innerGlow.color = innerGlow.color;
                    gpuLayer.innerGlow.opacity = innerGlow.opacity;
                } else if (which == 3) {
                    comp::InnerShadowEffect innerShadow;
                    innerShadow.enabled = true;
                    innerShadow.angle = 90.0;
                    innerShadow.distance = 8.0;
                    innerShadow.blur = 8.0;
                    innerShadow.color = QColor(20, 20, 40);
                    innerShadow.opacity = 0.6;
                    effects.innerShadow = innerShadow;
                    gpuLayer.innerShadow.enabled = true;
                    gpuLayer.innerShadow.shadow = true;
                    gpuLayer.innerShadow.sigma = innerShadow.blur / 2.0;
                    gpuLayer.innerShadow.offset = innerShadow.offset();
                    gpuLayer.innerShadow.color = innerShadow.color;
                    gpuLayer.innerShadow.opacity = innerShadow.opacity;
                } else {
                    comp::ColorOverlayEffect colorOverlay;
                    colorOverlay.enabled = true;
                    colorOverlay.color = QColor(40, 130, 210);
                    colorOverlay.opacity = 0.85;
                    effects.colorOverlay = colorOverlay;
                    gpuLayer.overlay.enabled = true;
                    gpuLayer.overlay.color = colorOverlay.color;
                    gpuLayer.overlay.opacity = colorOverlay.opacity;
                }

                QImage painted(canvasSize, QImage::Format_ARGB32_Premultiplied);
                painted.fill(Qt::transparent);
                {
                    QPainter painter(&painted);
                    painter.drawImage(layerRect.topLeft(), layerPixels);
                }
                const QImage wanted =
                    comp::renderEffects(painted, effects).convertToFormat(QImage::Format_RGBA8888);
                QVector<comp::GpuLayer> stack;
                stack.append(gpuLayer);
                const QImage got = comp::compositeLayersOnGpu(canvasSize, stack);
                if (got.isNull() || got.size() != wanted.size())
                    return 1;
                int here = 0;
                for (int y = 0; y < wanted.height(); ++y) {
                    const uchar *a = wanted.constScanLine(y);
                    const uchar *b = got.constScanLine(y);
                    for (int x = 0; x < wanted.width(); ++x) {
                        const int alphaA = a[x * 4 + 3];
                        const int alphaB = b[x * 4 + 3];
                        here = qMax(here, qAbs(alphaA - alphaB));
                        // Compared as premultiplied, which is what a canvas actually holds: the CPU's
                        // effect output leaves colour un-premultiplied at low alpha (a pixel can read
                        // 255,255,0 at an alpha of one), and that colour is invisible either way.
                        for (int channel = 0; channel < 3; ++channel) {
                            const int left = (int(a[x * 4 + channel]) * alphaA + 127) / 255;
                            const int right = (int(b[x * 4 + channel]) * alphaB + 127) / 255;
                            here = qMax(here, qAbs(left - right));
                        }
                    }
                }
                if (which == 0)
                    glowWorst = here;
                else if (which == 1)
                    strokeWorst = here;
                else
                    innerWorst = qMax(innerWorst, here);
                static const char *const names[] = { "outer glow", "stroke", "inner glow",
                                                     "inner shadow", "colour overlay" };
                std::printf("effect %s: difference %d\n", names[which], here);
            }
        }
        const int effectPassWorst = std::max({ shadowWorst, glowWorst, strokeWorst, innerWorst });
        // A free transform: the picture bent so its corners land where they were dragged. The GPU
        // samples with the matrix the CPU solves, so the two should land on the same pixels.
        int warpWorst = 0;
        // Pixels where one side is inside the quad and the other outside: the sample lands on the
        // edge, and single precision here and double precision there can pick opposite sides.
        int warpEdgePixels = 0;
        {
            const QSize sourceSize(48, 36);
            QImage sourcePixels(sourceSize, QImage::Format_RGBA8888);
            for (int y = 0; y < sourceSize.height(); ++y) {
                for (int x = 0; x < sourceSize.width(); ++x) {
                    sourcePixels.setPixelColor(
                        x, y,
                        QColor((x * 255) / sourceSize.width(), (y * 255) / sourceSize.height(),
                               ((x + y) * 255) / (sourceSize.width() + sourceSize.height()), 255));
                }
            }
            comp::FreeTransformCorners corners;
            corners.topLeft = QPointF(4, 2);
            corners.topRight = QPointF(44, 6);
            corners.bottomRight = QPointF(46, 34);
            corners.bottomLeft = QPointF(2, 30);

            for (int bicubic = 0; bicubic < 2; ++bicubic) {
                const comp::WarpSampling sampling =
                    bicubic == 0 ? comp::WarpSampling::Bilinear : comp::WarpSampling::Bicubic;
                const QImage wanted =
                    comp::applyFreeTransform(sourcePixels, corners, sampling)
                        .convertToFormat(QImage::Format_RGBA8888);
                comp::GpuLayer layer;
                layer.pixels = sourcePixels;
                layer.offset = QPointF(0, 0);
                if (!comp::makeGpuWarp(corners, sourceSize, bicubic == 1, &layer.warp))
                    return 1;
                QVector<comp::GpuLayer> stack;
                stack.append(layer);
                const QImage got = comp::compositeLayersOnGpu(sourceSize, stack);
                if (got.isNull() || got.size() != wanted.size())
                    return 1;
                int here = 0;
                int edge = 0;
                for (int y = 0; y < wanted.height(); ++y) {
                    const uchar *a = wanted.constScanLine(y);
                    const uchar *b = got.constScanLine(y);
                    for (int x = 0; x < wanted.width(); ++x) {
                        const int alphaA = a[x * 4 + 3];
                        const int alphaB = b[x * 4 + 3];
                        // A pixel one side calls covered and the other does not is a boundary case:
                        // the sample landed on the quad's edge, and single precision here against
                        // double precision there can pick opposite sides. Counted, not hidden.
                        if ((alphaA == 0) != (alphaB == 0)) {
                            ++edge;
                            continue;
                        }
                        here = qMax(here, qAbs(alphaA - alphaB));
                        // Compared as premultiplied: the CPU leaves colour behind at zero alpha,
                        // which is invisible and would otherwise read as a 255-step difference.
                        for (int channel = 0; channel < 3; ++channel) {
                            const int left = (int(a[x * 4 + channel]) * alphaA + 127) / 255;
                            const int right = (int(b[x * 4 + channel]) * alphaB + 127) / 255;
                            here = qMax(here, qAbs(left - right));
                        }
                    }
                }
                std::printf("warp %s: difference %d, edge pixels %d\n", bicubic == 0 ? "bilinear" : "bicubic", here, edge);
                if (here > 1)
                    warpEdgePixels += 1;
                warpEdgePixels += edge;
                warpWorst = qMax(warpWorst, here);
            }
        }
        const bool passed =
            worst <= 1 && tiledWorst <= 1 && effectWorst <= 2 && stackWorst <= 2 && folderWorst <= 2 && adjustmentWorst <= 2 && effectPassWorst <= 2 && warpWorst <= 1 && warpEdgePixels <= 8;
        std::printf("gpucheck %s: %s %s, worst channel difference %d, tiled %d, effects %d%s, stack %d, folder %d, adjust %d%s, effects-on-GPU %d, warp %d (edge pixels %d)\n",
                    passed ? "ok" : "FAILED", qPrintable(info.backend), qPrintable(info.device), worst,
                    tiledWorst, effectWorst,
                    worstEffect.isEmpty()
                        ? ""
                        : qPrintable(QStringLiteral(" (") + worstEffect + QStringLiteral(")")),
                    stackWorst, folderWorst, adjustmentWorst,
                    worstAdjustment.isEmpty() ? ""
                                              : qPrintable(QStringLiteral(" (") + worstAdjustment
                                                            + QStringLiteral(")")),
                    effectPassWorst, warpWorst, warpEdgePixels);
        return passed ? 0 : 1;
    }
    if (argc >= 4 && QString::fromLocal8Bit(argv[1]) == QLatin1StringView("--distortcheck")) {
        MainWindow window;
        window.resize(1400, 900);
        window.show();
        if (!window.openProject(QString::fromLocal8Bit(argv[2]))) {
            std::fprintf(stderr, "distortcheck: could not open\n");
            return 1;
        }
        for (int pass = 0; pass < 4; ++pass)
            QCoreApplication::processEvents();
        auto *canvas = window.findChild<CanvasView *>();
        auto *distortAction = window.findChild<QAction *>(QStringLiteral("distortAction"));
        if (!canvas || !distortAction) {
            std::fprintf(stderr, "distortcheck: no canvas or no Distort action\n");
            return 1;
        }
        bool ok = true;
        const auto check = [&ok](bool passed, const char *what) {
            std::printf("distortcheck %s %s\n", what, passed ? "ok" : "mismatch");
            ok = ok && passed;
        };
        const QImage pixelsBefore = window.activeLayerPixels();
        check(!pixelsBefore.isNull(), "the active layer has pixels to warp");
        distortAction->trigger();
        check(canvas->distortActive(), "the Distort action starts a distort");
        const comp::FreeTransformCorners before = canvas->distortCorners();
        const QImage previewBefore = canvas->distortPreview();
        check(!previewBefore.isNull(), "a preview exists as soon as the distort starts");

        // Drag the top left corner inward and down: the quad stops being a rectangle.
        canvas->moveDistortCorner(0, before.topLeft + QPointF(60, 40));
        const comp::FreeTransformCorners after = canvas->distortCorners();
        check(after.topLeft != before.topLeft, "a corner can be moved");
        check(after.topRight == before.topRight && after.bottomRight == before.bottomRight
                  && after.bottomLeft == before.bottomLeft,
              "moving one corner leaves the other three where they were");
        const QImage previewAfter = canvas->distortPreview();
        check(!(previewAfter == previewBefore), "the preview follows the corner");

        // Enter commits it: the canvas stops distorting and the action is idle again.
        QKeyEvent commit(QEvent::KeyPress, Qt::Key_Return, Qt::NoModifier);
        QCoreApplication::sendEvent(canvas, &commit);
        for (int pass = 0; pass < 3; ++pass)
            QCoreApplication::processEvents();
        check(!canvas->distortActive(), "Enter ends the distort");
        // The commit has to reach the layer itself: same size, different pixels.
        const QImage pixelsAfter = window.activeLayerPixels();
        check(pixelsAfter.size() == pixelsBefore.size(), "the layer keeps its own size");
        check(!(pixelsAfter == pixelsBefore), "committing the distort changes the layer pixels");

        const QPixmap grab = window.grab();
        if (!grab.save(QString::fromLocal8Bit(argv[3]), "PNG")) {
            std::printf("distortcheck: could not write %s\n", argv[3]);
            return 1;
        }
        std::printf("distortcheck %s\n", ok ? "ok" : "mismatch");
        return ok ? 0 : 1;
    }
    // --navigatorzoom <project>: drives the navigator's zoom slider and reports the zooms it lands
    // on, so the slider is checked without a person dragging it.
    if (argc >= 3 && QString::fromLocal8Bit(argv[1]) == QLatin1StringView("--navigatorzoom")) {
        MainWindow window;
        window.resize(1200, 800);
        window.show();
        if (!window.openProject(QString::fromLocal8Bit(argv[2]))) {
            std::fprintf(stderr, "navigatorzoom: the project did not open\n");
            return 1;
        }
        for (int pass = 0; pass < 3; ++pass)
            QCoreApplication::processEvents();
        std::printf("navigatorzoom start %.3f\n", window.canvasZoom());
        const double fractions[3] = { 0.0, 0.5, 1.0 };
        const int steps[3] = { 0, 500, 1000 };
        for (int i = 0; i < 3; ++i) {
            window.setNavigatorZoomFraction(fractions[i]);
            for (int pass = 0; pass < 2; ++pass)
                QCoreApplication::processEvents();
            std::printf("navigatorzoom slider%d %.3f\n", steps[i], window.canvasZoom());
        }
        // The slider follows the canvas when something else changes the zoom.
        window.setNavigatorZoomFraction(0.0);
        window.setCanvasZoom(2.0);
        for (int pass = 0; pass < 2; ++pass)
            QCoreApplication::processEvents();
        const double follows = window.navigatorZoomFraction();
        std::printf("navigatorzoom follows %.3f\n", follows);

        // The ends and middle are the geometric mapping, and the slider tracks the canvas.
        bool ok = true;
        window.setNavigatorZoomFraction(0.0);
        ok = ok && std::abs(window.canvasZoom() - comp::kNavigatorMinZoom) < 1e-6;
        window.setNavigatorZoomFraction(1.0);
        ok = ok && std::abs(window.canvasZoom() - comp::kNavigatorMaxZoom) < 1e-6;
        window.setNavigatorZoomFraction(0.5);
        const double middle = std::sqrt(comp::kNavigatorMinZoom * comp::kNavigatorMaxZoom);
        ok = ok && std::abs(window.canvasZoom() - middle) < 1e-3;
        ok = ok && std::abs(follows - comp::sliderFractionForZoom(2.0)) < 1e-3;
        std::printf("navigatorzoom %s\n", ok ? "ok" : "mismatch");
        return ok ? 0 : 1;
    }
    // --layerthumbs: opens a project and reports the small pictures the layer list shows, so the
    // thumbnail path is checked without a window.
    if (argc >= 3 && QString::fromLocal8Bit(argv[1]) == QLatin1StringView("--layerthumbs")) {
        MainWindow window;
        window.resize(1200, 800);
        window.show();
        if (!window.openProject(QString::fromLocal8Bit(argv[2]))) {
            std::fprintf(stderr, "layerthumbs: the project did not open\n");
            return 1;
        }
        QCoreApplication::processEvents();
        int drawn = 0, missing = 0;
        for (const QIcon &icon : window.layerIconList()) {
            if (icon.isNull())
                ++missing;
            else
                ++drawn;
        }
        std::printf("layerthumbs %d of %d\n", drawn, drawn + missing);
        return drawn > 0 ? 0 : 1;
    }
    if (argc >= 2 && QString::fromLocal8Bit(argv[1]) == QLatin1StringView("--panels")) {
        MainWindow window;
        window.resize(1000, 700);
        window.show();
        QCoreApplication::processEvents();
        const QList<QDockWidget *> docks = window.findChildren<QDockWidget *>();
        std::printf("docks %d\n", int(docks.size()));
        bool allFloatable = true;
        for (QDockWidget *dock : docks) {
            const bool floatable = dock->features().testFlag(QDockWidget::DockWidgetFloatable);
            const bool movable = dock->features().testFlag(QDockWidget::DockWidgetMovable);
            std::printf("  %s: movable %d floatable %d closable %d floating %d\n",
                        qPrintable(dock->windowTitle()), movable ? 1 : 0, floatable ? 1 : 0,
                        dock->features().testFlag(QDockWidget::DockWidgetClosable) ? 1 : 0,
                        dock->isFloating() ? 1 : 0);
            allFloatable = allFloatable && floatable && movable;
        }
        if (docks.isEmpty()) {
            std::printf("no docks found\n");
            return 1;
        }
        QDockWidget *first = docks.first();
        const bool floatable = first->features().testFlag(QDockWidget::DockWidgetFloatable);
        first->setFloating(true);
        QCoreApplication::processEvents();
        const bool nowFloating = first->isFloating();
        first->setFloating(false);
        QCoreApplication::processEvents();
        const bool dockedAgain = !first->isFloating();
        std::printf("float %d, docked again %d, all movable and floatable %d\n", nowFloating ? 1 : 0,
                    dockedAgain ? 1 : 0, allFloatable ? 1 : 0);
        return (floatable && nowFloating && dockedAgain && allFloatable) ? 0 : 1;
    }
    // --tabs <proj>... : opens several projects as tabs, drags one tab to a new place, and prints
    // the tab order afterwards so the reordering can be checked without a mouse.
    if (argc >= 4 && QString::fromLocal8Bit(argv[1]) == QLatin1StringView("--tabs")) {
        MainWindow window;
        window.resize(1200, 800);
        window.show();
        // Two trailing numbers, when present, are the tab positions to move between.
        const bool hasPositions = argc > 6;
        const int lastProject = hasPositions ? argc - 2 : argc;
        for (int argument = 2; argument < lastProject; ++argument) {
            const QString path = QString::fromLocal8Bit(argv[argument]);
            if (!window.openProject(path))
                return 1;
        }
        for (int pass = 0; pass < 3; ++pass)
            QCoreApplication::processEvents();
        std::printf("before: %s\n", qPrintable(window.documentOrderDescription()));
        // Optional sixth argument names the two tab positions to move between.
        const int from = hasPositions ? QString::fromLocal8Bit(argv[argc - 2]).toInt() : 0;
        const int to = hasPositions ? QString::fromLocal8Bit(argv[argc - 1]).toInt() : lastProject - 3;
        window.moveTab(from, to);
        for (int pass = 0; pass < 3; ++pass)
            QCoreApplication::processEvents();
        std::printf("after:  %s\n", qPrintable(window.documentOrderDescription()));
        return 0;
    }
    // --navigator <project.comp> <out.png>: pans with the navigator, then grabs the window, so the
    // thumbnail-to-canvas mapping can be checked without a person clicking.
    if (argc >= 4 && QString::fromLocal8Bit(argv[1]) == QLatin1StringView("--navigator")) {
        MainWindow window;
        window.resize(1400, 900);
        window.show();
        if (!window.openProject(QString::fromLocal8Bit(argv[2]))) {
            std::fprintf(stderr, "could not open %s\n", qPrintable(QString::fromLocal8Bit(argv[2])));
            return 1;
        }
        for (int pass = 0; pass < 4; ++pass)
            QCoreApplication::processEvents();
        const double fraction = argc > 4 ? QString::fromLocal8Bit(argv[4]).toDouble() : 0.75;
        window.clickNavigator(fraction);
        for (int pass = 0; pass < 3; ++pass)
            QCoreApplication::processEvents();
        const QPixmap grab = window.grab();
        if (!grab.save(QString::fromLocal8Bit(argv[3]), "PNG")) {
            std::fprintf(stderr, "could not write %s\n", argv[3]);
            return 1;
        }
        std::printf("panned to %s\n", qPrintable(window.canvasCentreDescription()));
        return 0;
    }
    // --watch <project.comp> <milliseconds>: opens the project, waits, and reports how many times
    // the file was reloaded because it changed on disk. Lets the hot-reload path be checked
    // without a person at the window.
    if (argc >= 4 && QString::fromLocal8Bit(argv[1]) == QLatin1StringView("--watch")) {
        MainWindow window;
        window.resize(1200, 800);
        window.show();
        const QString path = QString::fromLocal8Bit(argv[2]);
        if (!window.openProject(path)) {
            std::fprintf(stderr, "could not open %s\n", qPrintable(path));
            return 1;
        }
        const int wait = QString::fromLocal8Bit(argv[3]).toInt();
        QTimer::singleShot(std::max(1, wait), &application, &QCoreApplication::quit);
        application.exec();
        std::printf("reloads %d\n", window.reloadCount());
        return window.reloadCount() > 0 ? 0 : 1;
    }

    MainWindow window;
    window.show();
    // A file the host opens from now on — a Finder double-click, a Dock drop — is this window's to
    // route, the same as a path on the command line.
    application.attachWindow(&window);
    if (argc > 1) {
        const QString path = QString::fromLocal8Bit(argv[1]);
        if (QFileInfo(path).isDir())
            window.openProject(path);
        else if (comp::looksLikePsd(path))
            window.importPhotoshopFile(path);
    }
    return application.exec();
}