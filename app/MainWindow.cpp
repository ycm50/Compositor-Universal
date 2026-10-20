#include "MainWindow.h"

#include "CanvasView.h"
#include "CursorPolicy.h"
#include "TitleBar.h"
#include "CommandPalette.h"
#include "DeepLayer.h"
#include "Clone.h"
#include "Cmyk.h"
#include "CompPackage.h"
#include "Compositor.h"
#include "Edits.h"
#include "Exr.h"
#include "Geometry.h"
#include "Gradient.h"
#include "Handles.h"
#include "Heal.h"
#include "Layers.h"
#include "Masks.h"
#include "Pixels.h"
#include "Project.h"
#include "Raw.h"
#include "RawDevelopDialog.h"
#include "ScrubSpinBox.h"
#include "Psd.h"
#include "ShortcutDialog.h"
#include "Shapes.h"
#include "TabLayout.h"
#include "Sliders.h"
#include "Snap.h"
#include "BlurBrush.h"
#include "Smudge.h"
#include "Text.h"
#include "Thumbnail.h"
#include "Shortcuts.h"
#include "Surface.h"
#include "Wand.h"

#include <QAction>
#include <QApplication>
#include <QCloseEvent>
#include <QCheckBox>
#include <QColorDialog>
#include <QComboBox>
#include <QDesktopServices>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QDockWidget>
#include <QDoubleSpinBox>
#include <QFileDialog>
#include <QFileOpenEvent>
#include <QFontDialog>
#include <QFileInfo>
#include <QFileSystemWatcher>
#include <QFormLayout>
#include <QHash>
#include <QIcon>
#include <QImageWriter>
#include <QInputDialog>
#include <QJsonDocument>
#include <QJsonObject>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMenuBar>
#include <QMessageBox>
#include <QPageSize>
#include <QPainter>
#include <QPdfWriter>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QRandomGenerator>
#include <QHBoxLayout>
#include <QListWidget>
#include <QSettings>
#include <QStatusBar>
#include <QTabBar>
#include <QElapsedTimer>
#include <QTimer>
#include <QToolBar>
#include <QSet>
#include <QSlider>
#include <QTreeWidget>
#include <QTreeWidgetItemIterator>
#include <QUrl>
#include <QVBoxLayout>

#include <algorithm>
#include <functional>
#include <cmath>

namespace {

/// One color in each dialect: the panel's palette color and Qt's.
comp::PaletteColor paletteFromColor(const QColor &color)
{
    comp::PaletteColor out;
    out.red = color.redF();
    out.green = color.greenF();
    out.blue = color.blueF();
    out.alpha = color.alphaF();
    return out;
}

QColor colorFromPalette(const comp::PaletteColor &color)
{
    return QColor::fromRgbF(std::clamp(color.red, 0.0, 1.0), std::clamp(color.green, 0.0, 1.0),
                            std::clamp(color.blue, 0.0, 1.0), std::clamp(color.alpha, 0.0, 1.0));
}

/// How many paths File > Open Recent remembers, as the original's recent menu does.
constexpr int kRecentFileLimit = 10;

/// A path as the recent list stores it: absolute, forward slashes, no "." or ".." left in it.
QString normalizedFilePath(const QString &path)
{
    return QDir::cleanPath(QFileInfo(path).absoluteFilePath());
}

/// Whether two normalized paths name the same file. Comparing the canonical forms asks the file
/// system rather than guessing from the platform: on a case-insensitive volume two spellings of one
/// path canonicalize the same way, and on a case-sensitive one they do not.
bool sameRecentFile(const QString &a, const QString &b)
{
    return QFileInfo(a).canonicalFilePath() == QFileInfo(b).canonicalFilePath();
}

/// The layer stack as Photoshop lists it: the topmost layer first.
void addLayerItems(QTreeWidget *tree, QTreeWidgetItem *parentItem, const comp::Manifest &manifest,
                   const QUuid &parentID, const QHash<QUuid, int> &index, const QSet<QUuid> &deep,
                   const QHash<QUuid, QImage> &images)
{
    QVector<QUuid> siblings;
    for (const comp::LayerRecord &layer : manifest.layers) {
        if (layer.parentID == parentID)
            siblings.push_back(layer.id);
    }
    for (auto it = siblings.crbegin(); it != siblings.crend(); ++it) {
        const comp::LayerRecord &layer = manifest.layers[index.value(*it)];
        auto *item = parentItem ? new QTreeWidgetItem(parentItem) : new QTreeWidgetItem(tree);
        item->setText(0, layer.name);
        // A 16-bit layer says so, the way the original names its depth beside the layer.
        if (deep.contains(layer.id)) {
            item->setToolTip(0, QStringLiteral("16-Bit"));
            item->setData(0, Qt::UserRole + 2, QStringLiteral("16-Bit"));
        } else {
            item->setData(0, Qt::UserRole + 2, QStringLiteral("8-Bit"));
        }
        // The layer list shows each layer as it sits on the canvas, against a checkerboard: a layer
        // with no pixels (an adjustment layer, say) is the checkerboard alone, which reads as empty.
        if (!layer.isGroup) {
            const QImage thumbnail = comp::layerThumbnail(images.value(layer.id), layer.transform,
                                                         QSize(manifest.width, manifest.height), 36);
            if (!thumbnail.isNull())
                item->setIcon(0, QIcon(QPixmap::fromImage(thumbnail)));
        }
        item->setFlags(item->flags() | Qt::ItemIsUserCheckable);
        item->setCheckState(0, layer.visible ? Qt::Checked : Qt::Unchecked);
        item->setData(0, Qt::UserRole, layer.id.toString(QUuid::WithoutBraces));
        item->setData(0, Qt::UserRole + 3, layer.isGroup);
        if (layer.isGroup) {
            QFont bold = item->font(0);
            bold.setBold(true);
            item->setFont(0, bold);
            addLayerItems(tree, item, manifest, layer.id, index, deep, images);
        }
    }
}

/// A crop rectangle with the given aspect ratio (width / height), centered on `rect`'s center.
/// The side that is free grows, so the area the person dragged stays covered; if that no longer fits
/// the canvas the rectangle is scaled down evenly and then slid back inside. Both steps keep the
/// ratio exact instead of clipping one side, which would quietly change the shape that was picked.
QRect centeredRectWithRatio(const QRect &rect, double ratio, const QSize &canvas)
{
    if (ratio <= 0.0 || rect.width() < 1 || rect.height() < 1 || canvas.width() < 1
        || canvas.height() < 1) {
        return rect;
    }
    double width = rect.width();
    double height = rect.height();
    if (width / height > ratio)
        height = width / ratio;
    else
        width = height * ratio;
    // A ratio can ask for more than the canvas holds: one uniform scale keeps width / height intact.
    const double scale = std::min({1.0, canvas.width() / width, canvas.height() / height});
    width *= scale;
    height *= scale;
    const int w = std::max(1, qRound(width));
    const int h = std::max(1, qRound(height));
    const QPointF center = QRectF(rect).center();
    // Rounding can push an edge out by a pixel, and a center near a canvas edge is normal: clamp the
    // position rather than the rectangle, which is what would break the ratio.
    const int x = std::clamp(qRound(center.x() - w / 2.0), 0, std::max(0, canvas.width() - w));
    const int y = std::clamp(qRound(center.y() - h / 2.0), 0, std::max(0, canvas.height() - h));
    return QRect(x, y, w, h);
}

} // namespace

MainWindow::MainWindow(QWidget *parent)
    : QMainWindow(parent)
{
    // The window draws its own title bar, so it asks for no system frame. That is what makes the
    // strip below the only place the window is named, and what the drag and double-click gestures
    // stand in for.
    setWindowFlag(Qt::FramelessWindowHint, true);
    // A project can be edited from outside (another tool, a script). Watching the file means the
    // window notices instead of quietly holding a stale copy.
    m_watcher = new QFileSystemWatcher(this);
    // One save can raise several events, and the file may be read half-written in between, so the
    // reload waits for the writing to settle.
    m_reloadTimer = new QTimer(this);
    m_reloadTimer->setSingleShot(true);
    m_reloadTimer->setInterval(200);
    connect(m_reloadTimer, &QTimer::timeout, this, [this] {
        if (!m_pendingReload.isEmpty())
            handleExternalChange(m_pendingReload);
        m_pendingReload.clear();
    });
    connect(m_watcher, &QFileSystemWatcher::fileChanged, this, [this](const QString &path) {
        m_pendingReload = path;
        m_reloadTimer->start();
    });
    loadShortcuts();
    // The recent menu is built with the menus, so the list it shows has to be read first.
    loadRecentFiles();
    buildLayout();
    buildTitleBar();
    buildMenus();
    applyShortcuts();
    updateTitle();
    updateStatus();
    // The window opens on no document, so the commands that need one start out disabled.
    updateActions();
    resize(1280, 820);
}

MainWindow::DocumentState &MainWindow::doc()
{
    static DocumentState empty;
    if (m_current < 0 || m_current >= int(m_documents.size()))
        return empty;
    return *m_documents[size_t(m_current)];
}

const MainWindow::DocumentState &MainWindow::doc() const
{
    static const DocumentState empty;
    if (m_current < 0 || m_current >= int(m_documents.size()))
        return empty;
    return *m_documents[size_t(m_current)];
}
void MainWindow::loadShortcuts()
{
    QSettings settings;
    const QJsonDocument saved = QJsonDocument::fromJson(settings.value(QStringLiteral("shortcuts")).toByteArray());
    if (saved.isObject())
        m_shortcuts.fromJson(saved.object());
}

void MainWindow::saveShortcuts()
{
    QSettings settings;
    settings.setValue(QStringLiteral("shortcuts"),
                      QJsonDocument(m_shortcuts.toJson()).toJson(QJsonDocument::Compact));
}

void MainWindow::registerAction(const QString &id, QAction *action)
{
    if (!action)
        return;
    m_actionById.insert(id, action);
    action->setShortcut(m_shortcuts.key(id));
}

void MainWindow::applyShortcuts()
{
    for (auto it = m_actionById.constBegin(); it != m_actionById.constEnd(); ++it)
        it.value()->setShortcut(m_shortcuts.key(it.key()));
}

void MainWindow::showShortcutDialog()
{
    ShortcutDialog dialog(m_shortcuts, this);
    if (dialog.exec() != QDialog::Accepted)
        return;
    m_shortcuts = dialog.result();
    applyShortcuts();
    saveShortcuts();
}

void MainWindow::buildLayout()
{
    m_canvas = new CanvasView(this);
    // The canvas is filtered so a Free Transform can keep Return and Escape for itself; every other
    // event goes on to the canvas untouched.
    m_canvas->installEventFilter(this);

    // The tab bar only appears once a second document is open.
    m_tabs = new QTabBar(this);
    m_tabs->setExpanding(false);
    m_tabs->setDrawBase(false);
    m_tabs->setVisible(false);
    // Tabs can be dragged into a new order; the document list follows.
    m_tabs->setMovable(true);
    connect(m_tabs, &QTabBar::tabMoved, this, [this](int from, int to) { moveDocument(from, to); });
    connect(m_tabs, &QTabBar::currentChanged, this, [this](int index) { switchToDocument(index); });
    connect(m_tabs, &QTabBar::tabCloseRequested, this, [this](int index) {
        if (index == m_current)
            closeCurrentDocument();
    });

    auto *central = new QWidget(this);
    auto *centralLayout = new QVBoxLayout(central);
    centralLayout->setContentsMargins(0, 0, 0, 0);
    centralLayout->setSpacing(0);
    centralLayout->addWidget(m_tabs);
    // Says how many tabs the bar could not fit, using the same layout the tab strip would.
    m_tabPill = new QLabel(this);
    m_tabPill->setObjectName(QStringLiteral("tabPill"));
    m_tabPill->setVisible(false);
    centralLayout->addWidget(m_tabPill);
    centralLayout->addWidget(m_canvas, 1);
    setCentralWidget(central);
    connect(m_canvas, &CanvasView::zoomChanged, this, [this](double) { updateStatus(); });

    auto *dock = new QDockWidget(QStringLiteral("Layers"), this);
    dock->setObjectName(QStringLiteral("layersDock"));
    m_layers = new QTreeWidget(dock);
    m_layers->setHeaderHidden(true);
    m_layers->setUniformRowHeights(true);
    m_layers->setIndentation(14);
    m_layers->setContextMenuPolicy(Qt::CustomContextMenu);
    m_layers->setDragDropMode(QAbstractItemView::InternalMove);
    m_layers->setDefaultDropAction(Qt::MoveAction);
    m_layers->setDragEnabled(true);
    m_layers->setAcceptDrops(true);
    m_layers->viewport()->installEventFilter(this);
    connect(m_layers, &QTreeWidget::customContextMenuRequested, this,
            [this](const QPoint &position) { showLayerMenu(m_layers->viewport()->mapToGlobal(position)); });
    dock->setWidget(m_layers);
    addDockWidget(Qt::RightDockWidgetArea, dock);

    // The navigator: what the whole document looks like, and where the view is looking. Clicking
    // or dragging the thumbnail scrolls the canvas.
    auto *navigatorDock = new QDockWidget(QStringLiteral("Navigator"), this);
    navigatorDock->setObjectName(QStringLiteral("navigatorDock"));
    auto *navigatorBody = new QWidget(navigatorDock);
    auto *navigatorLayout = new QVBoxLayout(navigatorBody);
    navigatorLayout->setContentsMargins(6, 6, 6, 6);
    navigatorLayout->setSpacing(4);
    m_navigator = new QLabel(navigatorBody);
    m_navigator->setAlignment(Qt::AlignCenter);
    m_navigator->setMinimumSize(180, 120);
    // The navigator is a frame to drag, so it shows the cursor that says so; the pointer keeps the
    // same shape while it moves between the panels because each one holds its own.
    m_navigator->setCursor(comp::cursor::forArea(comp::cursor::Area::Navigator, Qt::CrossCursor, false));
    m_navigator->installEventFilter(this);
    m_navigatorInfo = new QLabel(QStringLiteral("No document"), navigatorBody);
    m_navigatorInfo->setAlignment(Qt::AlignCenter);
    // The zoom slider spans one percent to eight hundred, spaced geometrically so the middle of the
    // travel is a useful magnification rather than four hundred percent.
    m_navigatorZoom = new QSlider(Qt::Horizontal, navigatorBody);
    m_navigatorZoom->setObjectName(QStringLiteral("navigatorZoom"));
    m_navigatorZoom->setRange(0, 1000);
    m_navigatorZoom->setToolTip(QStringLiteral("Zoom"));
    connect(m_navigatorZoom, &QSlider::valueChanged, this, [this](int value) {
        setCanvasZoom(comp::zoomForSliderFraction(double(value) / 1000.0));
    });
    navigatorLayout->addWidget(m_navigator);
    navigatorLayout->addWidget(m_navigatorInfo);
    navigatorLayout->addWidget(m_navigatorZoom);
    navigatorDock->setWidget(navigatorBody);
    addDockWidget(Qt::RightDockWidgetArea, navigatorDock);
    tabifyDockWidget(dock, navigatorDock);

    // The color panel: two swatches, the hex a person types, and HSB sliders. HSB is what keeps a
    // grey from losing the hue it was steered with.
    auto *colorDock = new QDockWidget(QStringLiteral("Color"), this);
    colorDock->setObjectName(QStringLiteral("colorDock"));
    m_colorDock = colorDock;
    auto *colorBody = new QWidget(colorDock);
    auto *colorLayout = new QVBoxLayout(colorBody);
    colorLayout->setContentsMargins(6, 6, 6, 6);
    colorLayout->setSpacing(4);

    auto *swatchRow = new QHBoxLayout();
    m_foregroundSwatch = new QPushButton(colorBody);
    m_foregroundSwatch->setObjectName(QStringLiteral("foregroundSwatch"));
    m_foregroundSwatch->setFixedSize(48, 32);
    m_foregroundSwatch->setToolTip(QStringLiteral("Foreground color"));
    connect(m_foregroundSwatch, &QPushButton::clicked, this, [this] { useBackgroundSwatch(false); });
    m_backgroundSwatch = new QPushButton(colorBody);
    m_backgroundSwatch->setObjectName(QStringLiteral("backgroundSwatch"));
    m_backgroundSwatch->setFixedSize(48, 32);
    m_backgroundSwatch->setToolTip(QStringLiteral("Background color"));
    connect(m_backgroundSwatch, &QPushButton::clicked, this, [this] { useBackgroundSwatch(true); });
    swatchRow->addWidget(m_foregroundSwatch);
    swatchRow->addWidget(m_backgroundSwatch);
    swatchRow->addStretch(1);
    colorLayout->addLayout(swatchRow);

    m_colorHex = new QLineEdit(colorBody);
    m_colorHex->setObjectName(QStringLiteral("colorHex"));
    m_colorHex->setMaxLength(7);
    m_colorHex->setPlaceholderText(QStringLiteral("#RRGGBB"));
    connect(m_colorHex, &QLineEdit::editingFinished, this, [this] {
        if (!setColorHex(m_colorHex->text()))
            syncColorDock(); // put back what was there, rather than leaving text that is not a color
    });
    colorLayout->addWidget(m_colorHex);

    // The sliders start at zero and `syncColorDock` below puts them where the color is, so they do
    // not need a value here (and must not be handed a null one).
    const auto addChannel = [&](const QString &name, int low, int high) {
        auto *row = new QHBoxLayout();
        auto *label = new QLabel(name, colorBody);
        label->setMinimumWidth(24);
        row->addWidget(label);
        auto *slider = new QSlider(Qt::Horizontal, colorBody);
        slider->setRange(low, high);
        connect(slider, &QSlider::valueChanged, this, [this, name](int channelValue) {
            if (name == QStringLiteral("H"))
                m_pickerHsb.hue = channelValue / 360.0;
            else if (name == QStringLiteral("S"))
                m_pickerHsb.saturation = channelValue / 100.0;
            else
                m_pickerHsb.brightness = channelValue / 100.0;
            applyPickerColor();
        });
        row->addWidget(slider, 1);
        colorLayout->addLayout(row);
        return slider;
    };
    m_hueSlider = addChannel(QStringLiteral("H"), 0, 360);
    m_saturationSlider = addChannel(QStringLiteral("S"), 0, 100);
    m_brightnessSlider = addChannel(QStringLiteral("B"), 0, 100);
    colorDock->setWidget(colorBody);
    addDockWidget(Qt::RightDockWidgetArea, colorDock);
    tabifyDockWidget(navigatorDock, colorDock);
    syncColorDock();

    connect(m_layers, &QTreeWidget::itemChanged, this, [this](QTreeWidgetItem *item, int column) {
        if (!doc().hasProject || column != 0)
            return;
        const QUuid id(item->data(0, Qt::UserRole).toString());
        for (comp::LayerRecord &layer : doc().project.manifest.layers) {
            if (layer.id != id)
                continue;
            const bool visible = item->checkState(0) == Qt::Checked;
            if (layer.visible == visible)
                return;
            layer.visible = visible;
            doc().dirty = true;
            rebuildComposite();
            updateTitle();
            return;
        }
    });

    connect(m_layers, &QTreeWidget::itemSelectionChanged, this, [this] {
        const QList<QTreeWidgetItem *> selected = m_layers->selectedItems();
        doc().activeLayerID = selected.isEmpty() ? QUuid() : QUuid(selected.first()->data(0, Qt::UserRole).toString());
        // Choosing a layer means looking at its pixels again, which ends Show Mask Alone; so does
        // deleting the mask, and a selected pixel area ends it too.
        if (m_maskAlone && m_maskAloneLayer != doc().activeLayerID) {
            m_maskAlone = false;
            m_maskAloneLayer = QUuid();
            rebuildComposite();
        }
        updateActions();
        updateStatus();
    });

    connect(m_canvas, &CanvasView::marqueeSelected, this,
            [this](const QRectF &rect, Qt::KeyboardModifiers modifiers) {
                // Selecting pixels is working on pixels, so the mask view ends here as well.
                if (m_maskAlone) {
                    m_maskAlone = false;
                    m_maskAloneLayer = QUuid();
                    rebuildComposite();
                }
                if (!doc().hasProject)
                    return;
                const QSize document(doc().project.manifest.width, doc().project.manifest.height);
                const comp::Selection next = comp::Selection::rectangle(document, rect.normalized());
                doc().selection = comp::combinedSelection(
                    doc().selection, next,
                    comp::selectionModeFor(modifiers & Qt::ShiftModifier, modifiers & Qt::AltModifier));
                m_canvas->setSelectionOutline(doc().selection.isActive() ? doc().selection.bounds() : QRectF());
                updateStatus();
            });
    connect(m_canvas, &CanvasView::ellipseSelected, this,
            [this](const QRectF &rect, Qt::KeyboardModifiers modifiers) {
                if (!doc().hasProject)
                    return;
                const QSize document(doc().project.manifest.width, doc().project.manifest.height);
                const comp::Selection next = comp::Selection::ellipse(document, rect.normalized());
                doc().selection = comp::combinedSelection(
                    doc().selection, next,
                    comp::selectionModeFor(modifiers & Qt::ShiftModifier, modifiers & Qt::AltModifier));
                m_canvas->setSelectionOutline(doc().selection.isActive() ? doc().selection.bounds() : QRectF());
                updateStatus();
            });
    connect(m_canvas, &CanvasView::lassoSelected, this,
            [this](const QPolygonF &points, Qt::KeyboardModifiers modifiers) {
                if (!doc().hasProject)
                    return;
                const QSize document(doc().project.manifest.width, doc().project.manifest.height);
                const comp::Selection next = comp::Selection::polygon(document, points);
                doc().selection = comp::combinedSelection(
                    doc().selection, next,
                    comp::selectionModeFor(modifiers & Qt::ShiftModifier, modifiers & Qt::AltModifier));
                m_canvas->setSelectionOutline(doc().selection.isActive() ? doc().selection.bounds() : QRectF());
                updateStatus();
            });
    connect(m_canvas, &CanvasView::filterLineDragged, this,
            [this](const QPointF &start, const QPointF &end) {
                if (!m_filterLineActive)
                    return;
                // The line the ramp follows is where it was dragged.
                m_filterLineSettings.progressiveHasLine = true;
                m_filterLineSettings.progressiveStart = start;
                m_filterLineSettings.progressiveEnd = end;
            });
    connect(m_canvas, &CanvasView::movePressed, this, [this](const QPointF &point, Qt::KeyboardModifiers modifiers) {
        // Auto-Select decides whether the press picks the layer under the pointer, and the command key
        // flips that for as long as it is held, as Photoshop does.
        if (comp::autoSelectForPress(m_transformAutoSelect, modifiers.testFlag(Qt::ControlModifier)))
            pickLayerAtPoint(point);
        // Option-dragging moves a copy and leaves the original where it was.
        if (modifiers.testFlag(Qt::AltModifier)) {
            const int index = activeLayerIndex();
            if (index >= 0) {
                const QUuid copy = comp::duplicateLayer(doc().project, doc().project.manifest.layers[index].id);
                if (!copy.isNull()) {
                    doc().activeLayerID = copy;
                    doc().project.manifest.activeLayerID = copy;
                    populateLayers();
                }
            }
        }
        const int index = activeLayerIndex();
        if (index < 0)
            return;
        // A layer with nothing to move has no transform: a blank layer is not draggable.
        if (!comp::canTransform(doc().project, doc().project.manifest.layers[index].id)) {
            statusBar()->showMessage(QStringLiteral("That layer has no pixels to move yet."), 3000);
            return;
        }
        m_moveLayerID = doc().project.manifest.layers[index].id;
        m_moveStart = point;
        m_moveOrigin = doc().project.manifest.layers[index].transform.origin;
        m_moving = true;
    });
    connect(m_canvas, &CanvasView::guideDragged, this, [this](int index, const QPointF &point, bool isNew) {
        if (!doc().hasProject)
            return;
        if (isNew) {
            m_guideAxis = m_canvas->newGuideAxis();
            comp::Guide guide;
            guide.id = QUuid::createUuid();
            guide.axis = m_guideAxis == Qt::Vertical ? QStringLiteral("vertical") : QStringLiteral("horizontal");
            guide.position = guide.axis == QLatin1String("vertical") ? point.x() : point.y();
            doc().project.manifest.guides.push_back(guide);
            m_guideDragIndex = int(doc().project.manifest.guides.size()) - 1;
        } else {
            m_guideDragIndex = index;
        }
        populateLayers();
    });
    connect(m_canvas, &CanvasView::guideMoved, this, [this](const QPointF &point) {
        if (!doc().hasProject || m_guideDragIndex < 0 || m_guideDragIndex >= doc().project.manifest.guides.size())
            return;
        comp::Guide &guide = doc().project.manifest.guides[m_guideDragIndex];
        guide.position = guide.axis == QLatin1String("vertical") ? point.x() : point.y();
        populateLayers();
    });
    connect(m_canvas, &CanvasView::guideReleased, this, [this](int, const QPointF &, bool droppedOnRuler) {
        if (!doc().hasProject || m_guideDragIndex < 0)
            return;
        if (droppedOnRuler && m_guideDragIndex < doc().project.manifest.guides.size())
            doc().project.manifest.guides.removeAt(m_guideDragIndex);
        m_guideDragIndex = -1;
        doc().history->push(doc().project, QStringLiteral("Guide"));
        doc().dirty = true;
        populateLayers();
        updateTitle();
        updateActions();
    });    connect(m_canvas, &CanvasView::transformPressed, this, [this](int handle, const QPointF &point) {
        const int index = activeLayerIndex();
        if (index < 0)
            return;
        const comp::LayerRecord &layer = doc().project.manifest.layers[index];
        m_transformLayerID = layer.id;
        m_transformHandle = handle;
        m_transformStartBounds = layer.transform.documentBounds();
        m_transformStartPoint = point;
        m_transformStartTransform = layer.transform;
    });
    connect(m_canvas, &CanvasView::transformDragged, this, [this](const QPointF &point) {
        const int index = comp::layerIndex(doc().project.manifest).value(m_transformLayerID, -1);
        if (index < 0)
            return;
        comp::LayerRecord &layer = doc().project.manifest.layers[index];
        const comp::TransformHandle handle = comp::TransformHandle(m_transformHandle);

        if (handle == comp::TransformHandle::Rotate) {
            const QPointF centre = m_transformStartTransform.center();
            const QPointF documentCentre = m_transformStartTransform.localToDocument().map(
                QPointF(m_transformStartTransform.size.width() / 2.0,
                        m_transformStartTransform.size.height() / 2.0));
            Q_UNUSED(centre);
            const double turned = comp::rotationFor(documentCentre, m_transformStartPoint, point);
            layer.transform.rotation = m_transformStartTransform.rotation + turned;
            rebuildComposite();
            return;
        }

        // A resize works in document space, then converts back to the layer's own placement.
        const QPointF delta = point - m_transformStartPoint;
        const QRectF resized = comp::resizeBounds(m_transformStartBounds, handle, delta, 1.0);
        const double scaleX = m_transformStartBounds.width() > 0
            ? resized.width() / m_transformStartBounds.width()
            : 1.0;
        const double scaleY = m_transformStartBounds.height() > 0
            ? resized.height() / m_transformStartBounds.height()
            : 1.0;
        // Anchored at the opposite corner, so the dragged one follows the pointer.
        const double anchorX = resized.left() != m_transformStartBounds.left() ? resized.right()
                                                                               : resized.left();
        const double anchorY = resized.top() != m_transformStartBounds.top() ? resized.bottom()
                                                                            : resized.top();
        Q_UNUSED(anchorX);
        Q_UNUSED(anchorY);
        layer.transform.origin = QPointF(resized.left(), resized.top());
        layer.transform.size = QSizeF(m_transformStartTransform.size.width() * scaleX,
                                      m_transformStartTransform.size.height() * scaleY);
        rebuildComposite();
    });
    connect(m_canvas, &CanvasView::transformReleased, this, [this] {
        const int index = comp::layerIndex(doc().project.manifest).value(m_transformLayerID, -1);
        if (index < 0)
            return;
        // A shape layer scaled to a new size draws its shape again at that size, so a rounded corner
        // keeps its radius instead of stretching. Part of the same edit.
        const QUuid shaped = doc().project.manifest.layers[index].id;
        if (comp::shapeIsLive(doc().project, shaped))
            comp::refreshShapeLayer(doc().project, shaped);
        doc().history->push(doc().project, QStringLiteral("Transform Layer"));
        doc().dirty = true;
        m_canvas->setTransformBox(doc().project.manifest.layers[index].transform.documentBounds(), true);
        updateTitle();
        updateActions();
    });
    connect(m_canvas, &CanvasView::moveDragged, this, [this](const QPointF &point) {
        if (!m_moving)
            return;
        const auto index = comp::layerIndex(doc().project.manifest).value(m_moveLayerID, -1);
        if (index < 0)
            return;
        const comp::LayerRecord &layer = doc().project.manifest.layers[index];
        QPointF origin = m_moveOrigin + (point - m_moveStart);

        // Snap the layer edges and middle onto guides and the canvas lines, within six screen
        // pixels of them whatever the zoom.
        if (m_snapEnabled) {
            QVector<double> vertical;
            QVector<double> horizontal;
            for (const comp::Guide &guide : std::as_const(doc().project.manifest.guides)) {
                if (guide.axis == QLatin1StringView("vertical"))
                    vertical.push_back(guide.position);
                else
                    horizontal.push_back(guide.position);
            }
            const comp::SnapLines lines =
                comp::snapLinesFor(vertical, horizontal, QSize(doc().project.manifest.width, doc().project.manifest.height));
            const double tolerance = 6.0 / std::max(0.05, m_canvas->zoom());
            const double width = layer.transform.size.width();
            const double height = layer.transform.size.height();

            double bestX = 0;
            bool foundX = false;
            for (const double offset : {0.0, width / 2.0, width}) {
                bool snapped = false;
                const double target = comp::snapValue(origin.x() + offset, lines.vertical, tolerance, &snapped);
                if (!snapped)
                    continue;
                const double delta = target - (origin.x() + offset);
                if (!foundX || std::abs(delta) < std::abs(bestX)) {
                    bestX = delta;
                    foundX = true;
                }
            }
            if (foundX)
                origin.setX(origin.x() + bestX);

            double bestY = 0;
            bool foundY = false;
            for (const double offset : {0.0, height / 2.0, height}) {
                bool snapped = false;
                const double target = comp::snapValue(origin.y() + offset, lines.horizontal, tolerance, &snapped);
                if (!snapped)
                    continue;
                const double delta = target - (origin.y() + offset);
                if (!foundY || std::abs(delta) < std::abs(bestY)) {
                    bestY = delta;
                    foundY = true;
                }
            }
            if (foundY)
                origin.setY(origin.y() + bestY);
        }

        doc().project.manifest.layers[index].transform.origin = origin;
        rebuildComposite();
    });
    connect(m_canvas, &CanvasView::moveReleased, this, [this] {
        if (!m_moving)
            return;
        m_moving = false;
        doc().history->push(doc().project, QStringLiteral("Move Layer"));
        doc().dirty = true;
        updateTitle();
        updateActions();
    });
    connect(m_canvas, &CanvasView::wandClicked, this, [this](const QPointF &point) {
        if (!doc().hasProject || m_flattened.isNull())
            return;
        const QPoint seed(int(std::floor(point.x())), int(std::floor(point.y())));
        if (!m_flattened.rect().contains(seed))
            return;
        // The click that reaches here carries no modifiers, so the wand replaces the selection for
        // now. Adding and subtracting with it needs the click to report them, which the marquee,
        // ellipse and lasso already do.
        doc().selection = comp::Selection::floodWithRadius(m_flattened, seed, int(m_wandTolerance), int(m_wandRadius),
                                                      !m_wandGlobal);
        refreshSelectionOutline();
        updateStatus();
    });
    connect(m_canvas, &CanvasView::gradientDrawn, this, [this](const QPointF &from, const QPointF &to) {
        applyGradient(from, to);
    });
    connect(m_canvas, &CanvasView::shapeDrawn, this, [this](const QRectF &rect) { applyShape(rect); });
    connect(m_canvas, &CanvasView::textClicked, this, [this](const QPointF &point) { placeText(point); });
    // A double click while typing picks out the word under the pointer, then leaves the caret at
    // the end of it so typing replaces what was picked out.
    connect(m_canvas, &CanvasView::textDoubleClicked, this, [this](const QPointF &point) {
        if (!m_textEditing)
            return;
        const int at = comp::layerIndex(doc().project.manifest).value(m_textEditLayer, -1);
        if (at < 0)
            return;
        const comp::LayerRecord &layer = doc().project.manifest.layers.at(at);
        bool invertible = false;
        const QTransform inverse = layer.transform.localToDocument().inverted(&invertible);
        const QPointF local = invertible ? inverse.map(point) : point;
        textEditSetCaret(comp::textCaretIndexFor(m_textDraft, local));
        textEditSelectWord();
    });
    connect(m_canvas, &CanvasView::cropSelected, this, [this](const QRectF &rect) { applyCrop(rect); });
    connect(m_canvas, &CanvasView::cloneSampled, this, [this](const QPointF &point) {
        m_cloneSource = point;
        m_hasCloneSource = true;
        updateCloneSourceLabel();
        statusBar()->showMessage(QStringLiteral("Clone source set."), 2000);
    });
    connect(m_canvas, &CanvasView::selectionCleared, this, [this] { clearSelection(); });

    m_status = new QLabel(this);
    statusBar()->addPermanentWidget(m_status);
}

void MainWindow::ensureCloneSourceDock()
{
    if (m_cloneDock)
        return;
    // The Clone Stamp's side panel. It is built when it is first asked for rather than at startup,
    // because `--panels` counts every dock child the window has, hidden or not: a dock that existed
    // from the start would change that number. Seen for the first time through View > Clone Source,
    // it joins the right-hand area and the same tab group as Layers, Navigator and Color.
    auto *cloneDock = new QDockWidget(QStringLiteral("Clone Source"), this);
    cloneDock->setObjectName(QStringLiteral("cloneSourceDock"));
    auto *body = new QWidget(cloneDock);
    auto *bodyLayout = new QVBoxLayout(body);
    bodyLayout->setContentsMargins(6, 6, 6, 6);
    bodyLayout->setSpacing(4);

    m_cloneSourceLabel = new QLabel(body);
    m_cloneSourceLabel->setObjectName(QStringLiteral("cloneSourcePoint"));
    bodyLayout->addWidget(m_cloneSourceLabel);

    // The stamp samples the way the box shows: the offset from the source stays fixed, so a stroke
    // starts sampling at the source point. The canvas has no switch for the other way, so the box
    // reports the only mode rather than pretending to change it.
    m_cloneAligned = new QCheckBox(QStringLiteral("Aligned"), body);
    m_cloneAligned->setObjectName(QStringLiteral("cloneAligned"));
    m_cloneAligned->setChecked(true);
    m_cloneAligned->setEnabled(false);
    m_cloneAligned->setToolTip(QStringLiteral(
        "Aligned sampling is the only mode the Clone Stamp has: the offset from the source point "
        "stays fixed, and every stroke starts sampling at that same source. There is no unaligned "
        "mode to switch to yet."));
    bodyLayout->addWidget(m_cloneAligned);
    auto *alignedNote = new QLabel(QStringLiteral("Aligned sampling is the only mode."), body);
    alignedNote->setWordWrap(true);
    alignedNote->setEnabled(false);
    bodyLayout->addWidget(alignedNote);

    auto *reset = new QPushButton(QStringLiteral("Reset"), body);
    reset->setObjectName(QStringLiteral("cloneSourceReset"));
    reset->setToolTip(QStringLiteral("Clears the source point; Alt-click the canvas to set a new one."));
    connect(reset, &QPushButton::clicked, this, [this] {
        m_cloneSource = QPointF();
        m_hasCloneSource = false;
        updateCloneSourceLabel();
        statusBar()->showMessage(QStringLiteral("Clone source cleared."), 2000);
    });
    bodyLayout->addWidget(reset);
    bodyLayout->addStretch(1);

    cloneDock->setWidget(body);
    addDockWidget(Qt::RightDockWidgetArea, cloneDock);
    if (m_colorDock)
        tabifyDockWidget(m_colorDock, cloneDock);
    m_cloneDock = cloneDock;
    // Closing the panel unchecks the View item, and picking that item again brings its tab up.
    connect(cloneDock, &QDockWidget::visibilityChanged, this, [this](bool visible) {
        if (m_cloneDockAction && m_cloneDockAction->isChecked() != visible)
            m_cloneDockAction->setChecked(visible);
    });
    updateCloneSourceLabel();
}

void MainWindow::showCloneSourceDock(bool visible)
{
    if (!visible) {
        if (m_cloneDock)
            m_cloneDock->hide();
        return;
    }
    ensureCloneSourceDock();
    m_cloneDock->show();
    m_cloneDock->raise();
}

void MainWindow::updateCloneSourceLabel()
{
    if (!m_cloneSourceLabel)
        return;
    if (!m_hasCloneSource) {
        m_cloneSourceLabel->setText(QStringLiteral("Source: ") + QChar(0x2014));
        return;
    }
    m_cloneSourceLabel->setText(QStringLiteral("Source: %1, %2")
                                    .arg(int(std::lround(m_cloneSource.x())))
                                    .arg(int(std::lround(m_cloneSource.y()))));
}

void MainWindow::buildTitleBar()
{
    m_titleBar = new TitleBar(this);
    m_menuBar = new QMenuBar(this);
    // The menu widget is the whole strip: the title bar above, the menus under it, the way the
    // original's own title bar sat above the window's content.
    auto *strip = new QWidget(this);
    auto *stripLayout = new QVBoxLayout(strip);
    stripLayout->setContentsMargins(0, 0, 0, 0);
    stripLayout->setSpacing(0);
    stripLayout->addWidget(m_titleBar);
    stripLayout->addWidget(m_menuBar);
    setMenuWidget(strip);

    connect(m_titleBar, &TitleBar::minimizeRequested, this, &QWidget::showMinimized);
    connect(m_titleBar, &TitleBar::maximizeRequested, this, [this] {
        if (isMaximized())
            showNormal();
        else
            showMaximized();
    });
    connect(m_titleBar, &TitleBar::closeRequested, this, &QWidget::close);
}

void MainWindow::buildMenus()
{
    QMenu *file = m_menuBar->addMenu(QStringLiteral("&File"));
    QAction *open = file->addAction(QStringLiteral("Open Project…"));
    open->setShortcut(QKeySequence::Open);
    connect(open, &QAction::triggered, this, [this] {
        if (!maybeSave())
            return;
        const QString path = QFileDialog::getExistingDirectory(this, QStringLiteral("Open Compositor Project"));
        if (!path.isEmpty() && openProject(path))
            addRecentFile(path);
    });
    registerAction(QStringLiteral("file.open"), open);

    // Open Recent: what was opened from here or handed to the app from outside, newest first. The
    // submenu is rebuilt from the list, so it never shows a path that has been cleared.
    m_recentMenu = file->addMenu(QStringLiteral("Open Recent"));
    refreshRecentMenu();

    QAction *importPsd = file->addAction(QStringLiteral("Import Photoshop File…"));
    connect(importPsd, &QAction::triggered, this, [this] {
        if (!maybeSave())
            return;
        const QString path = QFileDialog::getOpenFileName(this, QStringLiteral("Import Photoshop File"), QString(),
                                                          QStringLiteral("Photoshop (*.psd *.psb)"));
        if (!path.isEmpty())
            importPhotoshopFile(path);
    });

    QAction *importImages = file->addAction(QStringLiteral("Import Images…"));
    connect(importImages, &QAction::triggered, this, [this] { importImagesCommand(); });
    file->addSeparator();
    QAction *save = file->addAction(QStringLiteral("Save"));    save->setShortcut(QKeySequence::Save);
    connect(save, &QAction::triggered, this, [this] { saveProject(false); });
    registerAction(QStringLiteral("file.save"), save);

    QAction *saveAs = file->addAction(QStringLiteral("Save As…"));
    saveAs->setShortcut(QKeySequence::SaveAs);
    connect(saveAs, &QAction::triggered, this, [this] { saveProject(true); });
    registerAction(QStringLiteral("file.saveAs"), saveAs);

    file->addSeparator();
    QAction *exportAction = file->addAction(QStringLiteral("Export PNG…"));
    exportAction->setShortcut(QKeySequence(QStringLiteral("Ctrl+Shift+E")));
    connect(exportAction, &QAction::triggered, this, [this] { exportPNG(); });
    registerAction(QStringLiteral("file.exportPng"), exportAction);
    QAction *exportWideAction = file->addAction(QStringLiteral("Export 16-bit PNG…"));
    connect(exportWideAction, &QAction::triggered, this, [this] { exportWidePNG(); });
    QAction *exportTIFFAction = file->addAction(QStringLiteral("Export TIFF…"));
    connect(exportTIFFAction, &QAction::triggered, this, [this] { exportTIFF(); });
    QAction *exportCmykAction = file->addAction(QStringLiteral("Export CMYK TIFF…"));
    connect(exportCmykAction, &QAction::triggered, this, [this] { exportCmyk(); });
    QAction *exportExrAction = file->addAction(QStringLiteral("Export EXR…"));
    connect(exportExrAction, &QAction::triggered, this, [this] { exportEXR(); });
    QAction *exportPDFAction = file->addAction(QStringLiteral("Export PDF…"));
    connect(exportPDFAction, &QAction::triggered, this, [this] { exportPDF(); });
    QAction *exportJPEGAction = file->addAction(QStringLiteral("Export JPEG…"));
    exportJPEGAction->setShortcut(QKeySequence(QStringLiteral("Ctrl+Shift+Alt+S")));
    connect(exportJPEGAction, &QAction::triggered, this, [this] { exportJPEG(); });
    registerAction(QStringLiteral("file.exportJpeg"), exportJPEGAction);

    file->addSeparator();
    // Where the open project lives, in the system's file manager: the portable counterpart of the
    // original's Reveal in Finder.
    QAction *showInFinder = file->addAction(QStringLiteral("Show in File Manager"));
    m_showInFileManagerAction = showInFinder;
    connect(showInFinder, &QAction::triggered, this, [this] { showInFileManager(); });
    QAction *close = file->addAction(QStringLiteral("Close Document"));
    connect(close, &QAction::triggered, this, [this] { closeProject(); });
    QAction *quit = file->addAction(QStringLiteral("Quit"));
    quit->setShortcut(QKeySequence::Quit);
    connect(quit, &QAction::triggered, this, &QWidget::close);

    QMenu *view = m_menuBar->addMenu(QStringLiteral("&View"));
    QAction *zoomIn = view->addAction(QStringLiteral("Zoom In"));
    zoomIn->setShortcut(QKeySequence::ZoomIn);
    connect(zoomIn, &QAction::triggered, this, [this] { m_canvas->setZoom(m_canvas->zoom() * 1.25); });
    registerAction(QStringLiteral("view.zoomIn"), zoomIn);
    QAction *zoomOut = view->addAction(QStringLiteral("Zoom Out"));
    zoomOut->setShortcut(QKeySequence::ZoomOut);
    connect(zoomOut, &QAction::triggered, this, [this] { m_canvas->setZoom(m_canvas->zoom() / 1.25); });
    registerAction(QStringLiteral("view.zoomOut"), zoomOut);
    QAction *fit = view->addAction(QStringLiteral("Fit Canvas"));
    fit->setShortcut(QKeySequence(QStringLiteral("Ctrl+0")));
    connect(fit, &QAction::triggered, this, [this] { m_canvas->fitToView(); });
    registerAction(QStringLiteral("view.fit"), fit);
    view->addSeparator();
    QAction *rulersAction = view->addAction(QStringLiteral("Rulers"));
    rulersAction->setCheckable(true);
    rulersAction->setChecked(true);
    QAction *gridAction = view->addAction(QStringLiteral("Grid"));
    gridAction->setCheckable(true);
    QAction *guidesAction = view->addAction(QStringLiteral("Guides"));
    guidesAction->setCheckable(true);
    guidesAction->setChecked(true);
    QAction *pixelGridAction = view->addAction(QStringLiteral("Pixel Grid"));
    pixelGridAction->setCheckable(true);
    connect(pixelGridAction, &QAction::toggled, this, [this](bool on) { m_canvas->setPixelGrid(on); });
    const auto syncOverlays = [this, rulersAction, gridAction, guidesAction] {
        m_canvas->setOverlays(rulersAction->isChecked(), gridAction->isChecked(), guidesAction->isChecked());
    };
    connect(rulersAction, &QAction::toggled, this, [syncOverlays](bool) { syncOverlays(); });
    connect(gridAction, &QAction::toggled, this, [syncOverlays](bool) { syncOverlays(); });
    connect(guidesAction, &QAction::toggled, this, [syncOverlays](bool) { syncOverlays(); });
    QAction *snapAction = view->addAction(QStringLiteral("Snap to Guides"));
    snapAction->setCheckable(true);
    snapAction->setChecked(true);
    connect(snapAction, &QAction::toggled, this, [this](bool on) { m_snapEnabled = on; });
    QAction *actual = view->addAction(QStringLiteral("Actual Pixels"));
    actual->setShortcut(QKeySequence(QStringLiteral("Ctrl+1")));
    connect(actual, &QAction::triggered, this, [this] { m_canvas->actualSize(); });
    registerAction(QStringLiteral("view.actual"), actual);
    view->addSeparator();
    QAction *newGuide = view->addAction(QStringLiteral("New Guide…"));
    connect(newGuide, &QAction::triggered, this, [this] { newGuideCommand(); });
    QAction *clearGuides = view->addAction(QStringLiteral("Clear Guides"));
    connect(clearGuides, &QAction::triggered, this, [this] { clearGuidesCommand(); });
    QAction *fullScreen = view->addAction(QStringLiteral("Full Screen"));
    fullScreen->setCheckable(true);
    fullScreen->setShortcut(QKeySequence(QStringLiteral("F")));
    connect(fullScreen, &QAction::toggled, this, [this](bool on) {
        if (on)
            showFullScreen();
        else
            showNormal();
    });
    view->addSeparator();
    // The Clone Stamp's panel: shown from here the first time, which is also when it is built, so
    // it is not one of the docks the window starts with.
    m_cloneDockAction = view->addAction(QStringLiteral("Clone Source"));
    m_cloneDockAction->setCheckable(true);
    m_cloneDockAction->setToolTip(QStringLiteral("The Clone Stamp's source point and sampling mode."));
    connect(m_cloneDockAction, &QAction::toggled, this, [this](bool on) { showCloneSourceDock(on); });

    QMenu *edit = m_menuBar->addMenu(QStringLiteral("&Edit"));
    QAction *shortcutAction = edit->addAction(QStringLiteral("Keyboard Shortcuts…"));
    connect(shortcutAction, &QAction::triggered, this, [this] { showShortcutDialog(); });
    QAction *search = edit->addAction(QStringLiteral("Search Commands…"));
    search->setShortcut(QKeySequence(QStringLiteral("Ctrl+F")));
    connect(search, &QAction::triggered, this, [this] { showCommandPalette(); });
    registerAction(QStringLiteral("edit.searchCommands"), search);
    edit->addSeparator();
    m_undoAction = edit->addAction(QStringLiteral("Undo"));
    m_undoAction->setShortcut(QKeySequence::Undo);
    connect(m_undoAction, &QAction::triggered, this, [this] { undo(); });
    registerAction(QStringLiteral("edit.undo"), m_undoAction);
    m_redoAction = edit->addAction(QStringLiteral("Redo"));
    m_redoAction->setShortcut(QKeySequence::Redo);
    connect(m_redoAction, &QAction::triggered, this, [this] { redo(); });
    registerAction(QStringLiteral("edit.redo"), m_redoAction);
    edit->addSeparator();
    QAction *copyLayers = edit->addAction(QStringLiteral("Copy Layers"));
    copyLayers->setShortcut(QKeySequence::Copy);
    connect(copyLayers, &QAction::triggered, this, [this] { copyLayerCommand(); });
    QAction *pasteLayers = edit->addAction(QStringLiteral("Paste Layers"));
    pasteLayers->setShortcut(QKeySequence::Paste);
    connect(pasteLayers, &QAction::triggered, this, [this] { pasteLayerCommand(); });
    QAction *pasteIntoNew = edit->addAction(QStringLiteral("Paste Layers into New Document"));
    connect(pasteIntoNew, &QAction::triggered, this, [this] { pasteLayersIntoNewDocumentCommand(); });
    registerAction(QStringLiteral("edit.pasteIntoNewDocument"), pasteIntoNew);
    // Editing the string a text layer was drawn from, which is what the Type tool is for.
    QAction *editTextAction = edit->addAction(QStringLiteral("Edit Text…"));
    connect(editTextAction, &QAction::triggered, this, [this] { editTextCommand(); });
    registerAction(QStringLiteral("edit.text"), editTextAction);
    // The warps that are dragged on the canvas rather than typed into a dialog.
    QMenu *transformMenu = edit->addMenu(QStringLiteral("Transform"));
    transformMenu->setObjectName(QStringLiteral("transformMenu"));
    m_distortAction = transformMenu->addAction(QStringLiteral("Distort"));
    m_distortAction->setObjectName(QStringLiteral("distortAction"));
    m_distortAction->setShortcut(QKeySequence(QStringLiteral("Ctrl+T")));
    connect(m_distortAction, &QAction::triggered, this, [this] { distortLayerCommand(); });
    edit->addSeparator();
    QAction *cutPixels = edit->addAction(QStringLiteral("Cut"));
    cutPixels->setShortcut(QKeySequence::Cut);
    connect(cutPixels, &QAction::triggered, this, [this] { copyPixels(true); });
    QAction *copyPixelsAction = edit->addAction(QStringLiteral("Copy Pixels"));
    copyPixelsAction->setShortcut(QKeySequence(QStringLiteral("Ctrl+Shift+C")));
    connect(copyPixelsAction, &QAction::triggered, this, [this] { copyPixels(false); });
    QAction *pastePixelsAction = edit->addAction(QStringLiteral("Paste Pixels"));
    pastePixelsAction->setShortcut(QKeySequence(QStringLiteral("Ctrl+Shift+V")));
    connect(pastePixelsAction, &QAction::triggered, this, [this] { pastePixelsCommand(); });
    edit->addSeparator();
    QAction *colorRange = edit->addAction(QStringLiteral("Color Range…"));
    connect(colorRange, &QAction::triggered, this, [this] { colorRangeCommand(); });
    QAction *applyEditAction = edit->addAction(QStringLiteral("Apply Edit"));
    applyEditAction->setShortcut(QKeySequence(Qt::Key_Return));
    connect(applyEditAction, &QAction::triggered, this, [this] { applyPendingEdit(); });    QAction *cancelStrokeAction = edit->addAction(QStringLiteral("Cancel Stroke"));
    cancelStrokeAction->setShortcut(QKeySequence(Qt::Key_Escape));
    connect(cancelStrokeAction, &QAction::triggered, this, [this] { cancelStroke(); });    QAction *deselect = edit->addAction(QStringLiteral("Deselect"));
    deselect->setShortcut(QKeySequence(QStringLiteral("Ctrl+D")));
    connect(deselect, &QAction::triggered, this, [this] {
        doc().selection = comp::Selection::none();
        m_canvas->clearSelectionOutline();
        updateStatus();
    });

    QMenu *image = m_menuBar->addMenu(QStringLiteral("&Image"));
    QAction *canvasSize = image->addAction(QStringLiteral("Canvas Size…"));
    connect(canvasSize, &QAction::triggered, this, [this] { canvasSizeCommand(); });
    QAction *imageSize = image->addAction(QStringLiteral("Image Size…"));
    connect(imageSize, &QAction::triggered, this, [this] { imageSizeCommand(); });
    QAction *cropAction = image->addAction(QStringLiteral("Crop to Selection"));
    connect(cropAction, &QAction::triggered, this, [this] { cropToSelection(); });
    QAction *trimAction = image->addAction(QStringLiteral("Trim"));
    connect(trimAction, &QAction::triggered, this, [this] { trimToContentCommand(); });
    image->addSeparator();
    QAction *flipCanvasH = image->addAction(QStringLiteral("Flip Canvas Horizontal"));
    connect(flipCanvasH, &QAction::triggered, this, [this] { flipCanvasCommand(true); });
    QAction *flipCanvasV = image->addAction(QStringLiteral("Flip Canvas Vertical"));
    connect(flipCanvasV, &QAction::triggered, this, [this] { flipCanvasCommand(false); });
    image->addSeparator();
    QAction *rotateCW = image->addAction(QStringLiteral("Rotate 90° Clockwise"));
    connect(rotateCW, &QAction::triggered, this, [this] { rotateCanvasCommand(90); });
    QAction *rotateCCW = image->addAction(QStringLiteral("Rotate 90° Counterclockwise"));
    connect(rotateCCW, &QAction::triggered, this, [this] { rotateCanvasCommand(270); });
    QAction *rotateHalf = image->addAction(QStringLiteral("Rotate 180°"));
    connect(rotateHalf, &QAction::triggered, this, [this] { rotateCanvasCommand(180); });

    QMenu *layerMenu = m_menuBar->addMenu(QStringLiteral("&Layer"));
    QAction *autoSelectAction = layerMenu->addAction(QStringLiteral("Auto-Select Layer"));
    autoSelectAction->setCheckable(true);
    autoSelectAction->setChecked(m_transformAutoSelect);
    connect(autoSelectAction, &QAction::toggled, this, [this](bool on) { setTransformAutoSelect(on); });
    registerAction(QStringLiteral("layer.autoSelect"), autoSelectAction);
    QAction *transformAction = layerMenu->addAction(QStringLiteral("Transform…"));
    connect(transformAction, &QAction::triggered, this, [this] { transformLayerCommand(); });
    QAction *flipLayerH = layerMenu->addAction(QStringLiteral("Flip Layer Horizontal"));
    connect(flipLayerH, &QAction::triggered, this, [this] { flipLayerCommand(true); });
    QAction *flipLayerV = layerMenu->addAction(QStringLiteral("Flip Layer Vertical"));
    connect(flipLayerV, &QAction::triggered, this, [this] { flipLayerCommand(false); });
    layerMenu->addSeparator();
    QAction *newLayer = layerMenu->addAction(QStringLiteral("New Layer"));
    newLayer->setShortcut(QKeySequence(QStringLiteral("Ctrl+Shift+N")));
    connect(newLayer, &QAction::triggered, this, [this] { newLayerCommand(); });
    registerAction(QStringLiteral("layer.new"), newLayer);
    QAction *duplicateLayerAction = layerMenu->addAction(QStringLiteral("Duplicate Layer"));
    duplicateLayerAction->setShortcut(QKeySequence(QStringLiteral("Ctrl+J")));
    connect(duplicateLayerAction, &QAction::triggered, this, [this] { duplicateLayerCommand(); });
    registerAction(QStringLiteral("layer.duplicate"), duplicateLayerAction);
    QAction *deleteLayerAction = layerMenu->addAction(QStringLiteral("Delete Layer"));
    connect(deleteLayerAction, &QAction::triggered, this, [this] { deleteLayerCommand(); });
    QAction *renameLayerAction = layerMenu->addAction(QStringLiteral("Rename Layer…"));
    connect(renameLayerAction, &QAction::triggered, this, [this] { renameLayerCommand(); });
    layerMenu->addSeparator();
    QAction *mergeDownAction = layerMenu->addAction(QStringLiteral("Merge Down"));
    mergeDownAction->setShortcut(QKeySequence(QStringLiteral("Ctrl+E")));
    connect(mergeDownAction, &QAction::triggered, this, [this] { mergeDownCommand(); });
    registerAction(QStringLiteral("layer.mergeDown"), mergeDownAction);
    QAction *mergeGroupAction = layerMenu->addAction(QStringLiteral("Merge Group"));
    mergeGroupAction->setShortcut(QKeySequence(QStringLiteral("Ctrl+Shift+E")));
    connect(mergeGroupAction, &QAction::triggered, this, [this] { mergeGroupCommand(); });
    registerAction(QStringLiteral("layer.mergeGroup"), mergeGroupAction);
    QAction *groupLayersAction = layerMenu->addAction(QStringLiteral("Group Layers"));
    groupLayersAction->setShortcut(QKeySequence(QStringLiteral("Ctrl+G")));
    connect(groupLayersAction, &QAction::triggered, this, [this] { groupSelectedLayersCommand(); });
    registerAction(QStringLiteral("layer.groupLayers"), groupLayersAction);
    QAction *flattenAction = layerMenu->addAction(QStringLiteral("Flatten Image"));
    connect(flattenAction, &QAction::triggered, this, [this] { flattenCommand(); });
    layerMenu->addSeparator();
    QAction *addMaskAction = layerMenu->addAction(QStringLiteral("Add Layer Mask"));
    connect(addMaskAction, &QAction::triggered, this, [this] { maskCommand(0); });
    QAction *maskFromSelection = layerMenu->addAction(QStringLiteral("Add Mask from Selection"));
    connect(maskFromSelection, &QAction::triggered, this, [this] { maskCommand(1); });
    QAction *deleteMaskAction = layerMenu->addAction(QStringLiteral("Delete Layer Mask"));
    connect(deleteMaskAction, &QAction::triggered, this, [this] { maskCommand(2); });
    QAction *invertMaskAction = layerMenu->addAction(QStringLiteral("Invert Mask"));
    connect(invertMaskAction, &QAction::triggered, this, [this] { maskCommand(3); });
    QAction *applyMaskAction = layerMenu->addAction(QStringLiteral("Apply Mask"));
    connect(applyMaskAction, &QAction::triggered, this, [this] { maskCommand(4); });
    QAction *blurMaskAction = layerMenu->addAction(QStringLiteral("Blur Mask…"));
    connect(blurMaskAction, &QAction::triggered, this, [this] { blurMaskCommand(); });
    QAction *maskSelectionAction = layerMenu->addAction(QStringLiteral("Select Mask"));
    connect(maskSelectionAction, &QAction::triggered, this, [this] { selectMaskCommand(); });
    // Option-clicking a mask thumbnail does this in the original; here it is a checkable command.
    QAction *maskAloneAction = layerMenu->addAction(QStringLiteral("Show Mask Alone"));
    maskAloneAction->setCheckable(true);
    maskAloneAction->setShortcut(QKeySequence(QStringLiteral("Ctrl+Alt+M")));
    connect(maskAloneAction, &QAction::triggered, this, [this] { toggleMaskAloneCommand(); });
    registerAction(QStringLiteral("layer.maskAlone"), maskAloneAction);
    // The chain between the layer and mask thumbnails, as a command.
    QAction *maskLinkAction = layerMenu->addAction(QStringLiteral("Link Mask"));
    maskLinkAction->setCheckable(true);
    connect(maskLinkAction, &QAction::triggered, this, [this] { maskLinkCommand(); });
    registerAction(QStringLiteral("layer.maskLink"), maskLinkAction);
    layerMenu->addSeparator();
    QAction *paintMaskAction = layerMenu->addAction(QStringLiteral("Paint on Mask"));
    paintMaskAction->setCheckable(true);
    connect(paintMaskAction, &QAction::toggled, this, [this](bool on) { m_paintOnMask = on; });

    // Select > Modify, wired to the kernels that already live in comp::Selection.
    QMenu *selectMenu = m_menuBar->addMenu(QStringLiteral("Se&lect"));
    m_subjectAction = selectMenu->addAction(QStringLiteral("Subject"));
    m_subjectAction->setToolTip(
        QStringLiteral("A rough subject selection from the subject estimate, not a segmentation model."));
    connect(m_subjectAction, &QAction::triggered, this, [this] { selectSubjectCommand(); });
    selectMenu->addSeparator();
    m_featherAction = selectMenu->addAction(QStringLiteral("Feather…"));
    connect(m_featherAction, &QAction::triggered, this, [this] { featherSelectionCommand(); });
    m_expandAction = selectMenu->addAction(QStringLiteral("Expand…"));
    connect(m_expandAction, &QAction::triggered, this, [this] { expandSelectionCommand(); });
    m_contractAction = selectMenu->addAction(QStringLiteral("Contract…"));
    connect(m_contractAction, &QAction::triggered, this, [this] { contractSelectionCommand(); });

    QMenu *tools = m_menuBar->addMenu(QStringLiteral("&Tools"));    const auto addTool = [this, tools](const QString &label, CanvasView::Tool tool, const QKeySequence &key) {
        QAction *action = tools->addAction(label);
        action->setCheckable(true);
        action->setShortcut(key);
        connect(action, &QAction::triggered, this, [this, tool, label] {
            // Switching tools keeps what was typed, the way leaving the Type tool does.
            if (m_textEditing)
                textEditCommit();
            m_canvas->setTool(tool);
            if (m_toolHeader)
                m_toolHeader->setText(label);
            // One tool at a time, as Photoshop's toolbar behaves.
            for (QAction *other : m_menuBar->findChildren<QAction *>()) {
                if (other->isCheckable() && other->text() != label)
                    other->setChecked(false);
            }
        });
        return action;
    };
    addTool(QStringLiteral("Rectangular Marquee"), CanvasView::Tool::Marquee, QKeySequence(QStringLiteral("M")));
    addTool(QStringLiteral("Elliptical Marquee"), CanvasView::Tool::Ellipse, QKeySequence(QStringLiteral("Shift+M")));
    addTool(QStringLiteral("Lasso"), CanvasView::Tool::Lasso, QKeySequence(QStringLiteral("L")));
    addTool(QStringLiteral("Polygonal Lasso"), CanvasView::Tool::Polygon, QKeySequence(QStringLiteral("Shift+L")));
    addTool(QStringLiteral("Move"), CanvasView::Tool::Move, QKeySequence(QStringLiteral("V")));
    addTool(QStringLiteral("Magic Wand"), CanvasView::Tool::Wand, QKeySequence(QStringLiteral("W")));
    addTool(QStringLiteral("Brush"), CanvasView::Tool::Brush, QKeySequence(QStringLiteral("B")));
    addTool(QStringLiteral("Spot Healing"), CanvasView::Tool::Heal, QKeySequence(QStringLiteral("J")));
    addTool(QStringLiteral("Gradient"), CanvasView::Tool::Gradient, QKeySequence(QStringLiteral("G")));
    addTool(QStringLiteral("Shape"), CanvasView::Tool::Shape, QKeySequence(QStringLiteral("U")));
    addTool(QStringLiteral("Type"), CanvasView::Tool::Type, QKeySequence(QStringLiteral("T")));
    addTool(QStringLiteral("Clone Stamp"), CanvasView::Tool::Clone, QKeySequence(QStringLiteral("S")));
    addTool(QStringLiteral("Crop"), CanvasView::Tool::Crop, QKeySequence(QStringLiteral("C")));
    addTool(QStringLiteral("Smudge"), CanvasView::Tool::Smudge, QKeySequence(QStringLiteral("R")));
    addTool(QStringLiteral("Blur"), CanvasView::Tool::Blur, QKeySequence(QStringLiteral("B")));
    addTool(QStringLiteral("Eyedropper"), CanvasView::Tool::Eyedropper, QKeySequence(QStringLiteral("I")));
    addTool(QStringLiteral("Zoom"), CanvasView::Tool::Zoom, QKeySequence(QStringLiteral("Z")));
    addTool(QStringLiteral("Hand"), CanvasView::Tool::Pan, QKeySequence(QStringLiteral("H")));

    // The brush's own controls, in a bar under the menus.
    auto *brushBar = addToolBar(QStringLiteral("Brush"));
    brushBar->setObjectName(QStringLiteral("brushBar"));
    const auto addSpin = [brushBar](const QString &label, double value, double low, double high, double step) {
        brushBar->addWidget(new QLabel(label + QLatin1Char(' ')));
        auto *box = new ScrubSpinBox(brushBar);
        box->setRange(low, high);
        box->setDecimals(0);
        box->setSingleStep(step);
        box->setValue(value);
        box->setFixedWidth(70);
        brushBar->addWidget(box);
        return box;
    };
    // The tool header: which tool is active, then its numbers, draggable like the original.
    m_toolHeader = new QLabel(QStringLiteral("Brush"), brushBar);
    QFont headerFont = m_toolHeader->font();
    headerFont.setBold(true);
    m_toolHeader->setFont(headerFont);
    m_toolHeader->setMinimumWidth(80);
    brushBar->addWidget(m_toolHeader);
    m_brushSize = addSpin(QStringLiteral("Size"), m_brush.diameter, 1, 2000, 5);
    m_brushHardness = addSpin(QStringLiteral("Hardness"), m_brush.hardness * 100, 0, 100, 5);
    m_brushOpacity = addSpin(QStringLiteral("Opacity"), m_brush.opacity * 100, 1, 100, 5);
    // The Smudge tool's strength, as a percentage: how much of the dragged color each dab carries.
    brushBar->addWidget(new QLabel(QStringLiteral("Strength ")));
    m_smudgeStrengthSlider = new QSlider(Qt::Horizontal, brushBar);
    m_smudgeStrengthSlider->setObjectName(QStringLiteral("smudgeStrength"));
    m_smudgeStrengthSlider->setRange(0, 100);
    m_smudgeStrengthSlider->setValue(int(m_smudgeStrength * 100 + 0.5));
    m_smudgeStrengthSlider->setFixedWidth(80);
    m_smudgeStrengthSlider->setToolTip(QStringLiteral("Smudge strength"));
    brushBar->addWidget(m_smudgeStrengthSlider);
    auto *smudgeStrengthValue = new QLabel(brushBar);
    smudgeStrengthValue->setMinimumWidth(30);
    smudgeStrengthValue->setText(QString::number(m_smudgeStrengthSlider->value()));
    brushBar->addWidget(smudgeStrengthValue);
    connect(m_smudgeStrengthSlider, &QSlider::valueChanged, this, [this, smudgeStrengthValue](int value) {
        m_smudgeStrength = value / 100.0;
        smudgeStrengthValue->setText(QString::number(value));
    });
    // The Spot Healing brush's mode. Both entries are the heal kernel's own: Content-Aware rebuilds
    // the spot from the texture around it, Proximity Match copies the nearest patch whose
    // surroundings match. The choice goes to the next stroke.
    brushBar->addSeparator();
    brushBar->addWidget(new QLabel(QStringLiteral("Heal ")));
    m_healModeCombo = new QComboBox(brushBar);
    m_healModeCombo->setObjectName(QStringLiteral("healMode"));
    m_healModeCombo->addItem(QStringLiteral("Content-Aware"));
    m_healModeCombo->addItem(QStringLiteral("Proximity Match"));
    m_healModeCombo->setToolTip(QStringLiteral(
        "Create (Content-Aware): rebuilds the healed spot from the texture around it.\n"
        "Proximity: copies texture from the nearest patch whose surroundings match.\n"
        "Both modes are implemented; the choice applies to the next Spot Healing stroke."));
    connect(m_healModeCombo, &QComboBox::currentIndexChanged, this, [this](int index) {
        m_healMode = index == 1 ? comp::HealMode::ProximityMatch : comp::HealMode::ContentAware;
    });
    brushBar->addWidget(m_healModeCombo);
    // The Shape tool's own controls: a corner radius (0 draws a plain rectangle, more rounds the
    // corners until it is a pill) and whether it draws an ellipse instead.
    m_blurRadiusSpin = addSpin(QStringLiteral("Blur Radius"), 8, 1, 200, 10);
    m_shapeRadius = addSpin(QStringLiteral("Radius"), m_shapeCornerRadius, 0, 4000, 5);
    m_blurRadiusSpin->setObjectName(QStringLiteral("blurRadius"));
    connect(m_blurRadiusSpin, &QDoubleSpinBox::valueChanged, this, [this](double value) { m_blurRadius = value; });
    m_shapeRadius->setObjectName(QStringLiteral("shapeRadius"));
    connect(m_shapeRadius, &QDoubleSpinBox::valueChanged, this, [this](double value) { m_shapeCornerRadius = value; });
    // A line is the Shape tool drawing a stroke along the drag rather than a box.
    auto *shapeLine = new QCheckBox(QStringLiteral("Line"), brushBar);
    shapeLine->setObjectName(QStringLiteral("shapeLine"));
    connect(shapeLine, &QCheckBox::toggled, this, [this](bool on) { m_shapeLine = on; });
    brushBar->addWidget(shapeLine);
    auto *shapeEllipse = new QCheckBox(QStringLiteral("Ellipse"), brushBar);
    shapeEllipse->setObjectName(QStringLiteral("shapeEllipse"));
    connect(shapeEllipse, &QCheckBox::toggled, this, [this](bool on) { m_shapeEllipse = on; });
    brushBar->addWidget(shapeEllipse);
    // Continuous corners: the rectangle rounds into its edges instead of meeting round corners, as
    // the original's Smoothing does.
    auto *shapeSmoothing = new QCheckBox(QStringLiteral("Smoothing"), brushBar);
    shapeSmoothing->setObjectName(QStringLiteral("shapeSmoothing"));
    connect(shapeSmoothing, &QCheckBox::toggled, this, [this](bool on) { m_shapeSmoothing = on; });
    brushBar->addWidget(shapeSmoothing);
    // How the shape is painted: filled (what the tool always did), an outline only, or both. The
    // stroke straddles the outline, so half of it lands outside the dragged box, as the original
    // does. It is a setting of the tool, not of the layer: the pixels are the shape.
    m_shapeStyleCombo = new QComboBox(brushBar);
    m_shapeStyleCombo->setObjectName(QStringLiteral("shapeStyle"));
    m_shapeStyleCombo->addItems({ QStringLiteral("Fill"), QStringLiteral("Stroke"),
                                  QStringLiteral("Fill + Stroke") });
    m_shapeStyleCombo->setToolTip(QStringLiteral("Fill the shape, outline it, or both."));
    connect(m_shapeStyleCombo, &QComboBox::currentIndexChanged, this, [this](int index) {
        if (!m_canvas)
            return;
        m_canvas->setShapeStyle(index == 1 ? CanvasView::ShapeStyle::Stroke
                                : index == 2 ? CanvasView::ShapeStyle::FillAndStroke
                                             : CanvasView::ShapeStyle::Fill);
    });
    brushBar->addWidget(m_shapeStyleCombo);
    m_shapeStrokeSpin = addSpin(QStringLiteral("Stroke"), 2, 1, 100, 5);
    m_shapeStrokeSpin->setObjectName(QStringLiteral("shapeStrokeWidth"));
    m_shapeStrokeSpin->setToolTip(QStringLiteral("Outline width in document pixels."));
    connect(m_shapeStrokeSpin, &QDoubleSpinBox::valueChanged, this, [this](double value) {
        if (m_canvas)
            m_canvas->setShapeStrokeWidth(value);
    });
    m_brushSize->setObjectName(QStringLiteral("brushSize"));
    m_brushHardness->setObjectName(QStringLiteral("brushHardness"));
    m_brushOpacity->setObjectName(QStringLiteral("brushOpacity"));
    auto *eraseBox = new QCheckBox(QStringLiteral("Erase"), brushBar);
    brushBar->addWidget(eraseBox);
    connect(eraseBox, &QCheckBox::toggled, this, [this](bool on) { m_brush.erase = on; });
    m_brushColorButton = new QPushButton(brushBar);
    m_brushColorButton->setFixedWidth(60);
    m_brushColorButton->setToolTip(QStringLiteral("Brush color"));
    // The wand's own controls, beside the brush's.
    brushBar->addSeparator();
    brushBar->addWidget(new QLabel(QStringLiteral("Wand ")));
    auto *tolerance = new ScrubSpinBox(brushBar);
    tolerance->setRange(0, 255);
    tolerance->setDecimals(0);
    tolerance->setValue(m_wandTolerance);
    tolerance->setFixedWidth(70);
    brushBar->addWidget(tolerance);
    brushBar->addWidget(new QLabel(QStringLiteral("Radius ")));
    auto *wandRadius = new ScrubSpinBox(brushBar);
    wandRadius->setRange(0, 100);
    wandRadius->setDecimals(0);
    wandRadius->setValue(m_wandRadius);
    wandRadius->setFixedWidth(60);
    brushBar->addWidget(wandRadius);
    connect(wandRadius, &QDoubleSpinBox::valueChanged, this, [this](double value) { m_wandRadius = int(value); });
    auto *globalWand = new QCheckBox(QStringLiteral("Global"), brushBar);
    brushBar->addWidget(globalWand);
    connect(tolerance, &QDoubleSpinBox::valueChanged, this, [this](double value) { m_wandTolerance = int(value); });
    connect(globalWand, &QCheckBox::toggled, this, [this](bool on) { m_wandGlobal = on; });
    brushBar->addWidget(m_brushColorButton);
    const auto updateColorButton = [this] {
        m_brushColorButton->setStyleSheet(QStringLiteral("background: %1").arg(m_brush.color.name()));
    };
    updateColorButton();
    connect(m_brushColorButton, &QPushButton::clicked, this, [this, updateColorButton] {
        const QColor picked = QColorDialog::getColor(m_brush.color, this, QStringLiteral("Brush Color"));
        if (picked.isValid()) {
            m_brush.color = picked;
            updateColorButton();
        }
    });
    connect(m_brushSize, &QDoubleSpinBox::valueChanged, this, [this](double value) { m_brush.diameter = value; });
    connect(m_brushHardness, &QDoubleSpinBox::valueChanged, this, [this](double value) { m_brush.hardness = value / 100.0; });
    connect(m_brushOpacity, &QDoubleSpinBox::valueChanged, this, [this](double value) { m_brush.opacity = value / 100.0; });

    connect(m_canvas, &CanvasView::brushPressed, this, [this](const QPointF &point) { beginStroke(point); });
    connect(m_canvas, &CanvasView::brushDragged, this, [this](const QPointF &point) { continueStroke(point); });
    connect(m_canvas, &CanvasView::brushReleased, this, [this] { endStroke(); });
    // The brush keys from the canvas: brackets size it, Shift brackets step its hardness by quarters.
    connect(m_canvas, &CanvasView::brushSizeStep, this, [this](bool increase) {
        m_brush.diameter = comp::steppedDiameter(m_brush.diameter, increase);
        if (m_brushSize)
            m_brushSize->setValue(m_brush.diameter);
    });
    connect(m_canvas, &CanvasView::brushHardnessStep, this, [this](bool increase) {
        m_brush.hardness = comp::steppedHardness(m_brush.hardness, increase);
        if (m_brushHardness)
            m_brushHardness->setValue(m_brush.hardness * 100);
    });
    connect(m_canvas, &CanvasView::opacityDigit, this, [this](int digit) {
        // The digits pair up when they are typed within half a second, and they set the tool in hand:
        // the brush's opacity, or the gradient's.
        const double now = QDateTime::currentMSecsSinceEpoch() / 1000.0;
        const bool paired = m_lastOpacityDigit >= 0 && now - m_lastOpacityTime <= 0.5;
        const double value = paired ? comp::opacityFromDigits(m_lastOpacityDigit, digit)
                                    : comp::opacityFromDigits(digit);
        m_lastOpacityDigit = paired ? -1 : digit;
        m_lastOpacityTime = now;
        if (m_canvas->tool() == CanvasView::Tool::Gradient) {
            m_gradientOpacity = value;
            statusBar()->showMessage(QStringLiteral("Gradient opacity %1%").arg(int(value * 100 + 0.5)), 2000);
        } else if (m_canvas->tool() == CanvasView::Tool::Brush) {
            m_brush.opacity = value;
            if (m_brushOpacity)
                m_brushOpacity->setValue(value * 100);
        }
    });
    connect(m_canvas, &CanvasView::colorPicked, this, [this](const QColor &color) {
        // Sampling fills the panel's active swatch, which painting then follows.
        if (m_editingBackground)
            m_background = color;
        else
            m_foreground = color;
        m_pickerHsb = comp::PickerHSB(paletteFromColor(color));
        syncColorDock();
    });

    QMenu *filterMenu = m_menuBar->addMenu(QStringLiteral("Fi&lter"));
    QAction *contentAwareAction = filterMenu->addAction(QStringLiteral("Content-Aware Fill"));
    contentAwareAction->setShortcut(QKeySequence(QStringLiteral("Ctrl+Shift+F")));
    connect(contentAwareAction, &QAction::triggered, this, [this] { contentAwareFillCommand(); });
    registerAction(QStringLiteral("filter.contentAware"), contentAwareAction);
    // Remove Background has no Vision here, so it runs the subject estimate on the CPU. The menu
    // text says it is an approximation rather than letting the entry pretend to be a model.
    QAction *removeBackgroundAction =
        filterMenu->addAction(QStringLiteral("Remove Background (Subject Estimate)"));
    removeBackgroundAction->setToolTip(
        QStringLiteral("Approximate: clears the pixels the subject estimate does not pick, instead of "
                       "using a segmentation model."));
    connect(removeBackgroundAction, &QAction::triggered, this,
            [this] { applyFilterCommand(comp::FilterKind::RemoveBackground); });
    const comp::FilterKind kinds[] = {
        comp::FilterKind::GaussianBlur,    comp::FilterKind::MotionBlur, comp::FilterKind::ProgressiveBlur,
        comp::FilterKind::AddNoise,        comp::FilterKind::Vignette,   comp::FilterKind::BloomGlow,
        comp::FilterKind::Dither,          comp::FilterKind::Scanlines,  comp::FilterKind::TonalContrast,
        comp::FilterKind::LensCorrection,  comp::FilterKind::Exposure,   comp::FilterKind::BlackWhite,
        comp::FilterKind::ColorBalance,
    };
    for (comp::FilterKind kind : kinds) {
        QAction *action = filterMenu->addAction(comp::filterKindName(kind) + QStringLiteral("…"));
        connect(action, &QAction::triggered, this, [this, kind] { applyFilterCommand(kind); });
    }
}

bool MainWindow::openProject(const QString &path)
{
    QString error;
    auto project = comp::loadProject(path, &error);
    if (!project) {
        showError(QStringLiteral("Open Project"), error);
        return false;
    }
    // Each opened project gets its own tab; the window keeps showing whichever is chosen.
    auto document = std::make_unique<DocumentState>();
    document->project = *project;
    document->path = path;
    document->hasProject = true;
    document->dirty = false;
    document->history = std::make_unique<comp::History>(document->project);
    document->selection = comp::Selection::none();
    document->activeLayerID = document->project.manifest.activeLayerID;
    m_documents.push_back(std::move(document));
    m_current = int(m_documents.size()) - 1;
    refreshTabs();
    m_canvas->clearSelectionOutline();
    rebuildComposite();
    populateLayers();
    // A line on stderr so a headless run can be told apart from one that failed to open.
    fprintf(stderr, "opened %s: %dx%d, %d layer(s)\n", qPrintable(doc().path),
            doc().project.manifest.width, doc().project.manifest.height,
            int(doc().project.manifest.layers.size()));
    updateTitle();
    updateStatus();
    updateActions();
    m_canvas->setFocus();
    watchOpenFiles();
    return true;
}

/// The file that changes when a project changes: a package is a folder, so what matters is the
/// manifest inside it. A loose manifest is watched directly.
static QString watchedFileFor(const QString &projectPath)
{
    QString candidate = projectPath;
    if (QFileInfo(projectPath).isDir()) {
        const QString manifest = QDir(projectPath).filePath(QStringLiteral("manifest.json"));
        if (QFileInfo::exists(manifest))
            candidate = manifest;
    }
    // The watcher reports forward slashes on Windows, so both sides are normalized before they are
    // compared; otherwise the comparison silently never matches.
    return QDir::cleanPath(QDir::fromNativeSeparators(candidate));
}

void MainWindow::watchOpenFiles()
{
    if (!m_watcher)
        return;
    QStringList wanted;
    for (const std::unique_ptr<DocumentState> &document : m_documents) {
        if (!document->path.isEmpty())
            wanted.append(watchedFileFor(document->path));
    }
    const QStringList current = m_watcher->files();
    for (const QString &path : current) {
        if (!wanted.contains(path))
            m_watcher->removePath(path);
    }
    for (const QString &path : std::as_const(wanted)) {
        if (!current.contains(path))
            m_watcher->addPath(path);
    }
}

void MainWindow::handleExternalChange(const QString &path)
{
    // A save in place replaces the file, which drops the watch: put it back either way.
    const auto rewatch = [this, path] {
        if (m_watcher && QFileInfo::exists(path) && !m_watcher->files().contains(path))
            m_watcher->addPath(path);
    };

    int index = -1;
    for (int at = 0; at < int(m_documents.size()); ++at) {
        if (watchedFileFor(m_documents[size_t(at)]->path) == path)
            index = at;
    }
    if (index < 0) {
        rewatch();
        return;
    }

    DocumentState &document = *m_documents[size_t(index)];
    if (document.dirty) {
        // Their unsaved work outranks what is on disk; say so rather than throw it away.
        statusBar()->showMessage(
            QStringLiteral("%1 changed on disk, but this copy has unsaved edits. Save or reopen it.")
                .arg(QFileInfo(path).fileName()),
            8000);
        rewatch();
        return;
    }

    QString error;
    // `path` is the file that changed (the manifest inside a package); the document is the folder.
    const auto loaded = comp::loadProject(document.path, &error);
    if (!loaded) {
        fprintf(stderr, "reload failed: %s\n", qPrintable(error));
        statusBar()->showMessage(QStringLiteral("%1 could not be reloaded: %2")
                                     .arg(QFileInfo(path).fileName(), error),
                                 8000);
        rewatch();
        return;
    }
    document.project = *loaded;
    document.history = std::make_unique<comp::History>(document.project);
    document.selection = comp::Selection::none();
    document.activeLayerID = document.project.manifest.activeLayerID;
    document.dirty = false;
    ++m_reloads;
    if (m_current == index) {
        m_canvas->clearSelectionOutline();
        rebuildComposite();
        populateLayers();
        updateTitle();
        updateStatus();
        updateActions();
    }
    refreshTabs();
    fprintf(stderr, "reloaded %s: %dx%d, %d layer(s)\n", qPrintable(document.path), document.project.manifest.width,
            document.project.manifest.height, int(document.project.manifest.layers.size()));
    rewatch();
}

void MainWindow::moveDocument(int from, int to)
{
    const int count = int(m_documents.size());
    if (from == to || from < 0 || to < 0 || from >= count || to >= count)
        return;
    std::unique_ptr<DocumentState> moved = std::move(m_documents[size_t(from)]);
    m_documents.erase(m_documents.begin() + from);
    m_documents.insert(m_documents.begin() + to, std::move(moved));

    // The document on screen has to stay the same one, so its index shifts with the move.
    if (m_current == from)
        m_current = to;
    else if (from < m_current && to >= m_current)
        --m_current;
    else if (from > m_current && to <= m_current)
        ++m_current;

    // The tab strip has already reordered itself; only the selection is put back in step.
    const QSignalBlocker blocker(m_tabs);
    m_tabs->setCurrentIndex(m_current);
    updateTitle();
    updateStatus();
}

QString MainWindow::documentOrderDescription() const
{
    QStringList names;
    for (int index = 0; index < int(m_documents.size()); ++index) {
        const DocumentState &document = *m_documents[size_t(index)];
        QString name = document.path.isEmpty() ? QStringLiteral("Untitled") : QFileInfo(document.path).fileName();
        if (index == m_current)
            name += QStringLiteral(" *");
        names.append(name);
    }
    return names.join(QStringLiteral(", "));
}

void MainWindow::refreshTabs(){
    if (!m_tabs)
        return;
    const QSignalBlocker blocker(m_tabs);
    while (m_tabs->count() > 0)
        m_tabs->removeTab(0);
    for (int index = 0; index < int(m_documents.size()); ++index) {
        const DocumentState &document = *m_documents[size_t(index)];
        QString label = document.path.isEmpty()
            ? QStringLiteral("Untitled")
            : QFileInfo(document.path).fileName();
        if (document.dirty)
            label += QStringLiteral(" •");
        m_tabs->addTab(label);
    }
    if (m_current >= 0 && m_current < m_tabs->count())
        m_tabs->setCurrentIndex(m_current);
    m_tabs->setVisible(m_documents.size() > 1);

    // How many tabs the bar cannot show, laid out the way the original's strip is: the same geometry
    // decides which tabs the pill stands for, and the hidden ones are named in its tooltip.
    if (m_tabPill) {
        QVector<QUuid> order;
        QHash<QUuid, double> widths;
        for (int index = 0; index < int(m_documents.size()); ++index) {
            const QUuid key = m_documents[size_t(index)]->project.manifest.documentID;
            order.push_back(key);
            widths.insert(key, double(m_tabs->tabRect(index).width()));
        }
        const double available = double(std::max(0, m_tabs->width()));
        const std::function<double(int)> pillWidth = [this](int) {
            return m_tabPill ? double(m_tabPill->sizeHint().width()) : 80.0;
        };
        const QUuid selected = (m_current >= 0 && m_current < int(m_documents.size()))
            ? m_documents[size_t(m_current)]->project.manifest.documentID
            : QUuid();
        const comp::TabLayout layout = comp::projectTabOverflow(order, widths, selected, available, pillWidth);
        QStringList names;
        for (const QUuid &id : layout.hidden) {
            for (int index = 0; index < int(m_documents.size()); ++index) {
                if (m_documents[size_t(index)]->project.manifest.documentID == id)
                    names.push_back(m_tabs->tabText(index));
            }
        }
        m_tabPill->setText(comp::tabOverflowLabel(layout.hidden.size()));
        m_tabPill->setToolTip(names.join(QStringLiteral(", ")));
        m_tabPill->setVisible(!layout.hidden.isEmpty());
    }
}

void MainWindow::switchToDocument(int index)
{
    if (index < 0 || index >= int(m_documents.size()) || index == m_current)
        return;
    m_current = index;
    const QSignalBlocker blocker(m_tabs);
    m_tabs->setCurrentIndex(m_current);
    m_canvas->clearSelectionOutline();
    rebuildComposite();
    populateLayers();
    updateTitle();
    updateStatus();
    updateActions();
}

void MainWindow::closeCurrentDocument()
{
    if (m_current < 0)
        return;
    if (doc().dirty && doc().hasProject) {
        const QString name = doc().path.isEmpty() ? QStringLiteral("Untitled")
                                                  : QFileInfo(doc().path).fileName();
        const auto answer = QMessageBox::question(
            this, QStringLiteral("Close Document"),
            QStringLiteral("Save the changes to “%1” first?").arg(name),
            QMessageBox::Save | QMessageBox::Discard | QMessageBox::Cancel);
        if (answer == QMessageBox::Cancel)
            return;
        if (answer == QMessageBox::Save && !saveProject(false))
            return;
    }
    m_documents.erase(m_documents.begin() + m_current);
    if (m_documents.empty()) {
        m_current = -1;
    } else if (m_current >= int(m_documents.size())) {
        m_current = int(m_documents.size()) - 1;
    }
    refreshTabs();
    m_canvas->clearSelectionOutline();
    if (m_current < 0) {
        m_canvas->clearDocument();
        m_layers->clear();
        doc().hasProject = false;
    }
    rebuildComposite();
    populateLayers();
    updateTitle();
    updateStatus();
    updateActions();
}
void MainWindow::importPhotoshopFile(const QString &path)
{
    QString error;
    QStringList notes;
    auto project = comp::importPsd(path, &error, &notes);
    if (!project) {
        showError(QStringLiteral("Import Photoshop File"), error);
        return;
    }
    if (!doc().hasProject || doc().project.manifest.layers.isEmpty()) {
        doc().project = *project;
        doc().path.clear(); // unsaved: it is a project now, not the PSD
        doc().hasProject = true;
        doc().dirty = true;
        doc().history = std::make_unique<comp::History>(doc().project);
        doc().selection = comp::Selection::none();
        doc().activeLayerID = doc().project.manifest.activeLayerID;
    } else {
        // The imported layers join the canvas that is open, inside a folder, rather than replacing
        // work that may not have been saved.
        const QString name = QFileInfo(path).completeBaseName();
        if (!comp::appendProjectAsGroup(doc().project, *project, name)) {
            showError(QStringLiteral("Import Photoshop File"),
                      QStringLiteral("There was nothing in that file to add."));
            return;
        }
        doc().history->push(doc().project, QStringLiteral("Import Photoshop File"));
        doc().dirty = true;
    }
    m_canvas->clearSelectionOutline();
    rebuildComposite();
    populateLayers();
    updateTitle();
    updateStatus();
    updateActions();
    if (!notes.isEmpty())
        QMessageBox::information(this, QStringLiteral("Imported Photoshop File"), notes.join(QLatin1Char('\n')));
}

void MainWindow::clickNavigator(double fraction)
{
    if (!m_navigator || !doc().hasProject)
        return;
    updateNavigator();
    const QPixmap shown = m_navigator->pixmap(Qt::ReturnByValue);
    if (shown.isNull())
        return;
    const QRect area = m_navigator->rect();
    const QPoint origin((area.width() - shown.width()) / 2, (area.height() - shown.height()) / 2);
    const QPoint at(origin.x() + int(shown.width() * fraction), origin.y() + int(shown.height() * fraction));
    panFromNavigator(at);
}

QString MainWindow::canvasCentreDescription() const
{
    if (!doc().hasProject)
        return QStringLiteral("no document");
    const QRectF visible = m_canvas->visibleDocumentRect();
    return QStringLiteral("centre (%1, %2) of %3 × %4, view %5 × %6 at %7%")
        .arg(visible.center().x(), 0, 'f', 1)
        .arg(visible.center().y(), 0, 'f', 1)
        .arg(doc().project.manifest.width)
        .arg(doc().project.manifest.height)
        .arg(visible.width(), 0, 'f', 1)
        .arg(visible.height(), 0, 'f', 1)
        .arg(int(std::lround(m_canvas->zoom() * 100)));
}

bool MainWindow::selectLayerNamed(const QString &name)
{
    for (const comp::LayerRecord &layer : doc().project.manifest.layers) {
        if (layer.name != name || layer.isGroup)
            continue;
        doc().activeLayerID = layer.id;
        doc().project.manifest.activeLayerID = layer.id;
        populateLayers();
        rebuildComposite();
        updateActions();
        return true;
    }
    return false;
}

void MainWindow::setNavigatorZoomFraction(double fraction)
{
    if (!m_navigatorZoom)
        return;
    // Setting the slider runs the same path a click on it would, so the canvas follows.
    m_navigatorZoom->setValue(int(std::lround(std::clamp(fraction, 0.0, 1.0) * 1000.0)));
}

double MainWindow::canvasZoom() const
{
    return m_canvas ? m_canvas->zoom() : 1.0;
}

double MainWindow::navigatorZoomFraction() const
{
    return m_navigatorZoom ? double(m_navigatorZoom->value()) / 1000.0 : 0.0;
}

bool MainWindow::setColorHex(const QString &hex)
{
    const auto parsed = comp::PaletteColor::fromHex(hex);
    if (!parsed)
        return false;
    // A typed hex is a whole color, so the picker adopts it: the hue comes from the text.
    const QColor color = colorFromPalette(*parsed);
    if (m_editingBackground)
        m_background = color;
    else
        m_foreground = color;
    m_pickerHsb = comp::PickerHSB(*parsed);
    syncColorDock();
    return true;
}

void MainWindow::useBackgroundSwatch(bool background)
{
    m_editingBackground = background;
    syncColorDock();
}

QString MainWindow::foregroundHex() const
{
    return paletteFromColor(m_foreground).hex();
}

QString MainWindow::backgroundHex() const
{
    return paletteFromColor(m_background).hex();
}

void MainWindow::applyPickerColor()
{
    // The picker is the source here, so its hue is not re-read from the resulting color: that is
    // what lets a grey keep the hue it was steered with.
    const comp::PaletteColor color = m_pickerHsb.rgb();
    const QColor rgb = colorFromPalette(color);
    if (m_editingBackground)
        m_background = rgb;
    else
        m_foreground = rgb;
    if (m_colorHex) {
        const QSignalBlocker blocker(m_colorHex);
        m_colorHex->setText(color.hex());
    }
    const QString border = QStringLiteral("1px solid palette(mid)");
    const QString active = QStringLiteral("2px solid palette(highlight)");
    if (m_foregroundSwatch) {
        m_foregroundSwatch->setStyleSheet(
            QStringLiteral("background: %1; border: %2").arg(m_foreground.name(), m_editingBackground ? border : active));
        m_foregroundSwatch->setToolTip(QStringLiteral("Foreground color %1").arg(foregroundHex()));
    }
    if (m_backgroundSwatch) {
        m_backgroundSwatch->setStyleSheet(
            QStringLiteral("background: %1; border: %2").arg(m_background.name(), m_editingBackground ? active : border));
        m_backgroundSwatch->setToolTip(QStringLiteral("Background color %1").arg(backgroundHex()));
    }
    // Painting follows the foreground swatch, and so does the tool bar's color button.
    if (!m_editingBackground) {
        m_brush.color = m_foreground;
        if (m_brushColorButton)
            m_brushColorButton->setStyleSheet(QStringLiteral("background: %1").arg(m_foreground.name()));
    }
}

void MainWindow::syncColorDock()
{
    const QColor &active = m_editingBackground ? m_background : m_foreground;
    // An external change (a typed hex, a sample) is a whole color, so the picker adopts it.
    m_pickerHsb = comp::PickerHSB(paletteFromColor(active));
    if (m_hueSlider) {
        const QSignalBlocker blocker(m_hueSlider);
        m_hueSlider->setValue(int(std::lround(m_pickerHsb.hue * 360.0)));
    }
    if (m_saturationSlider) {
        const QSignalBlocker blocker(m_saturationSlider);
        m_saturationSlider->setValue(int(std::lround(m_pickerHsb.saturation * 100.0)));
    }
    if (m_brightnessSlider) {
        const QSignalBlocker blocker(m_brightnessSlider);
        m_brightnessSlider->setValue(int(std::lround(m_pickerHsb.brightness * 100.0)));
    }
    if (m_colorHex) {
        const QSignalBlocker blocker(m_colorHex);
        m_colorHex->setText(paletteFromColor(active).hex());
    }
    const QString border = QStringLiteral("1px solid palette(mid)");
    const QString activeBorder = QStringLiteral("2px solid palette(highlight)");
    if (m_foregroundSwatch) {
        m_foregroundSwatch->setStyleSheet(
            QStringLiteral("background: %1; border: %2").arg(m_foreground.name(), m_editingBackground ? border : activeBorder));
        m_foregroundSwatch->setToolTip(QStringLiteral("Foreground color %1").arg(foregroundHex()));
    }
    if (m_backgroundSwatch) {
        m_backgroundSwatch->setStyleSheet(
            QStringLiteral("background: %1; border: %2").arg(m_background.name(), m_editingBackground ? activeBorder : border));
        m_backgroundSwatch->setToolTip(QStringLiteral("Background color %1").arg(backgroundHex()));
    }
    if (!m_editingBackground) {
        m_brush.color = m_foreground;
        if (m_brushColorButton)
            m_brushColorButton->setStyleSheet(QStringLiteral("background: %1").arg(m_foreground.name()));
    }
}

void MainWindow::paintStatistics(int *paints, double *medianMs, double *maxMs, double *medianIntervalMs,
                                  double *p95IntervalMs, double *maxIntervalMs) const
{
    const CanvasView::PaintStats stats = m_canvas ? m_canvas->paintStats() : CanvasView::PaintStats();
    if (paints)
        *paints = stats.paints;
    if (medianMs)
        *medianMs = stats.medianMs;
    if (maxMs)
        *maxMs = stats.maxMs;
    if (medianIntervalMs)
        *medianIntervalMs = stats.medianIntervalMs;
    if (p95IntervalMs)
        *p95IntervalMs = stats.p95IntervalMs;
    if (maxIntervalMs)
        *maxIntervalMs = stats.maxIntervalMs;
}
void MainWindow::updateNavigator()
{
    // A stroke redraws many times a second and the navigator is a small picture: keeping it 80 ms
    // behind is invisible, and the refresh after the stroke catches it up.
    if (m_stroking && m_navigatorClock.isValid() && m_navigatorClock.elapsed() < 80)
        return;
    m_navigatorClock.restart();
    if (!m_navigator || !m_navigatorInfo)
        return;
    if (!doc().hasProject) {
        m_navigator->setPixmap(QPixmap());
        m_navigator->setText(QStringLiteral("No document"));
        m_navigatorInfo->setText(QStringLiteral("No document"));
        return;
    }
    const QImage &composite = m_flattened;
    if (composite.isNull()) {
        m_navigator->setPixmap(QPixmap());
        return;
    }
    // Scaled to the label, keeping the aspect, with the viewport box drawn on top. The reduction is
    // the cheap two-step one, so a large picture does not cost a full smooth scale every frame.
    const int limit = std::max(120, m_navigator->width());
    QImage thumb = comp::downsampleForDisplay(composite, QSize(limit, limit));
    const QRectF visible = m_canvas->visibleDocumentRect();
    if (!visible.isEmpty() && composite.width() > 0 && composite.height() > 0) {
        const double sx = double(thumb.width()) / composite.width();
        const double sy = double(thumb.height()) / composite.height();
        const QRectF box(visible.left() * sx, visible.top() * sy, visible.width() * sx, visible.height() * sy);
        QPainter painter(&thumb);
        painter.setPen(QPen(QColor(255, 120, 40), 1.5));
        painter.setBrush(Qt::NoBrush);
        painter.drawRect(box);
        painter.end();
    }
    m_navigator->setPixmap(QPixmap::fromImage(thumb));
    if (m_navigatorZoom) {
        const QSignalBlocker blocker(m_navigatorZoom);
        m_navigatorZoom->setValue(int(std::lround(comp::sliderFractionForZoom(m_canvas->zoom()) * 1000.0)));
    }
    m_navigatorInfo->setText(QStringLiteral("%1 × %2  ·  %3%")
                                 .arg(doc().project.manifest.width)
                                 .arg(doc().project.manifest.height)
                                 .arg(int(std::lround(m_canvas->zoom() * 100))));
}

void MainWindow::panFromNavigator(const QPoint &labelPoint)
{
    if (!doc().hasProject || !m_navigator)
        return;
    const QPixmap shown = m_navigator->pixmap(Qt::ReturnByValue);
    if (shown.isNull())
        return;
    // The pixmap is centred in the label, so the click is measured from its own top-left.
    const QRect area = m_navigator->rect();
    const QPoint origin((area.width() - shown.width()) / 2, (area.height() - shown.height()) / 2);
    const QPointF inside(labelPoint - origin);
    const double fx = std::clamp(inside.x() / std::max(1, shown.width()), 0.0, 1.0);
    const double fy = std::clamp(inside.y() / std::max(1, shown.height()), 0.0, 1.0);
    m_canvas->centerOnDocument(QPointF(fx * doc().project.manifest.width, fy * doc().project.manifest.height));
    updateNavigator();
}

void MainWindow::rebuildComposite(){
    if (!doc().hasProject) {
        m_canvas->clearDocument();
        updateNavigator();
        return;
    }
    // The cache lives across renders: a stroke changes one layer and reuses the other surfaces, and
    // while it runs the compositor can snapshot just below the layer being painted.
    m_compositeCache.pinnedBelow = m_stroking && !m_strokeLayerID.isNull()
        ? comp::layerIndex(doc().project.manifest).value(m_strokeLayerID, -1)
        : -1;
    comp::Compositor compositor(doc().project, &m_compositeCache);
    QElapsedTimer compositeClock;
    compositeClock.start();
    QImage flattened = compositor.render();
    // What this composite cost, in layer pixels and in milliseconds: the two numbers a stroke pays
    // over and over, kept so a regression can be seen instead of felt.
    m_lastCompositePixels = compositor.paintedPixels();
    m_lastCompositeMillis = compositeClock.nsecsElapsed() / 1000000.0;
    ++m_compositeCount;
    m_compositeMillisTotal += m_lastCompositeMillis;
    doc().unsupportedLayers = compositor.unsupportedLayers();
    // Showing a mask on its own replaces the picture on the canvas, not the document: the mask is
    // what the view shows until the person looks at the pixels again.
    if (m_maskAlone) {
        if (const auto alone = comp::maskAloneImage(doc().project, m_maskAloneLayer))
            flattened = *alone;
        else
            m_maskAlone = false; // the mask went away, so there is nothing to show
    }
    m_flattened = flattened;
    m_canvas->setDocument(flattened, QSize(doc().project.manifest.width, doc().project.manifest.height));
    updateStatus();
    updateNavigator();
}

void MainWindow::rebuildLayerOrder()
{
    if (!doc().hasProject)
        return;
    // The tree lists the topmost layer first; the manifest lists the bottom one first, and a
    // folder comes before its contents. Walking the display in reverse gives exactly that.
    QVector<QUuid> order;
    QHash<QUuid, QUuid> parents;
    std::function<void(QTreeWidgetItem *, QUuid)> collect = [&](QTreeWidgetItem *item, QUuid parent) {
        const QUuid id(item->data(0, Qt::UserRole).toString());
        order.push_back(id);
        parents.insert(id, parent);
        for (int index = item->childCount() - 1; index >= 0; --index)
            collect(item->child(index), id);
    };
    for (int index = m_layers->topLevelItemCount() - 1; index >= 0; --index)
        collect(m_layers->topLevelItem(index), QUuid());

    const comp::Project before = doc().project;
    QString reason;
    if (!comp::applyLayerOrder(doc().project, order, parents, &reason)) {
        doc().project = before;
        populateLayers();
        if (!reason.isEmpty())
            showError(QStringLiteral("Layer Order"), reason);
        return;
    }
    doc().history->push(doc().project, QStringLiteral("Reorder Layers"));
    doc().dirty = true;
    rebuildComposite();
    populateLayers();
    updateTitle();
    updateActions();
}

bool MainWindow::eventFilter(QObject *watched, QEvent *event)
{
    // A Free Transform running on the canvas keeps two keys: Return commits the warp and Escape drops
    // it. Both are shortcuts of other commands, so the override is claimed first, which is what lets
    // the press itself arrive; every other key and event passes through as it always did.
    if (m_distortActive && m_canvas && watched == m_canvas
        && (event->type() == QEvent::KeyPress || event->type() == QEvent::ShortcutOverride)) {
        auto *key = static_cast<QKeyEvent *>(event);
        const bool commits = key->key() == Qt::Key_Return || key->key() == Qt::Key_Enter;
        const bool drops = key->key() == Qt::Key_Escape;
        if (event->type() == QEvent::ShortcutOverride) {
            if (commits || drops) {
                event->accept();
                return true;
            }
        } else if (commits) {
            commitDistort();
            return true;
        } else if (drops) {
            cancelDistort();
            return true;
        }
    }
    // A layer dropped somewhere new: let the tree finish the move, then take the new order.
    if (m_layers && watched == m_layers->viewport() && event->type() == QEvent::Drop)
        QTimer::singleShot(0, this, [this] { rebuildLayerOrder(); });
    // The navigator pans while the pointer is down, so a drag scrolls continuously.
    if (m_navigator && watched == m_navigator) {
        if (event->type() == QEvent::MouseButtonPress) {
            const auto *mouse = static_cast<QMouseEvent *>(event);
            if (mouse->button() == Qt::LeftButton) {
                m_navigator->setCursor(
                    comp::cursor::forArea(comp::cursor::Area::Navigator, Qt::CrossCursor, true));
                panFromNavigator(mouse->position().toPoint());
                return true;
            }
        } else if (event->type() == QEvent::MouseButtonRelease) {
            m_navigator->setCursor(
                comp::cursor::forArea(comp::cursor::Area::Navigator, Qt::CrossCursor, false));
        } else if (event->type() == QEvent::MouseMove) {
            const auto *mouse = static_cast<QMouseEvent *>(event);
            if (mouse->buttons() & Qt::LeftButton) {
                panFromNavigator(mouse->position().toPoint());
                return true;
            }
        } else if (event->type() == QEvent::Resize) {
            updateNavigator();
        }
    }
    return QMainWindow::eventFilter(watched, event);
}

QList<QIcon> MainWindow::layerIconList() const
{
    QList<QIcon> icons;
    if (!m_layers)
        return icons;
    QTreeWidgetItemIterator it(m_layers);
    while (*it) {
        // A folder row is a heading rather than a picture, so it is not part of the list.
        if (!(*it)->data(0, Qt::UserRole + 3).toBool())
            icons.append((*it)->icon(0));
        ++it;
    }
    return icons;
}
void MainWindow::populateLayers()
{
    const QSignalBlocker blocker(m_layers);
    m_layers->clear();
    if (!doc().hasProject)
        return;
    addLayerItems(m_layers, nullptr, doc().project.manifest, QUuid(), comp::layerIndex(doc().project.manifest),
                   QSet<QUuid>(doc().project.deep.keyBegin(), doc().project.deep.keyEnd()), doc().project.images);
    m_layers->expandAll();

    // The document's own guides, drawn over the picture.
    QVector<CanvasView::GuideMark> marks;
    marks.reserve(int(doc().project.manifest.guides.size()));
    for (const comp::Guide &guide : std::as_const(doc().project.manifest.guides)) {
        CanvasView::GuideMark mark;
        mark.horizontal = guide.axis != QLatin1StringView("vertical");
        mark.position = guide.position;
        marks.push_back(mark);
    }
    m_canvas->setGuideMarks(marks);

    // The active layer's box, so its handles are there to drag.
    const int active = activeLayerIndex();
    if (active >= 0 && !doc().project.manifest.layers[active].isGroup) {
        m_canvas->setTransformBox(doc().project.manifest.layers[active].transform.documentBounds(), true);
    } else {
        m_canvas->setTransformBox(QRectF(), false);
    }
}

void MainWindow::updateStatus()
{
    // Every path that changes the selection ends here, so this is where Select > Modify follows it.
    const bool hasSelection = doc().hasProject && doc().selection.isActive();
    // Select > Subject needs a document to flatten, but no selection of any kind.
    if (m_subjectAction)
        m_subjectAction->setEnabled(doc().hasProject);
    if (m_featherAction)
        m_featherAction->setEnabled(hasSelection);
    if (m_expandAction)
        m_expandAction->setEnabled(hasSelection);
    if (m_contractAction)
        m_contractAction->setEnabled(hasSelection);
    if (!doc().hasProject) {
        m_status->setText(QStringLiteral("No project open"));
        return;
    }
    QString text = QStringLiteral("%1 × %2 · %3%")
                       .arg(doc().project.manifest.width)
                       .arg(doc().project.manifest.height)
                       .arg(QString::number(m_canvas->zoom() * 100, 'f', m_canvas->zoom() < 0.1 ? 1 : 0));
    if (doc().selection.isActive())
        text += QStringLiteral(" · selection %1×%2").arg(doc().selection.bounds().width()).arg(doc().selection.bounds().height());
    if (doc().unsupportedLayers > 0) {
        text += QStringLiteral(" · %1 layer(s) not drawn yet").arg(doc().unsupportedLayers);
    }
    m_status->setText(text);
}

void MainWindow::updateTitle()
{
    QString name = QStringLiteral("Compositor");
    QString documentName;
    if (doc().hasProject) {
        documentName = doc().path.isEmpty() ? QStringLiteral("Untitled") : QFileInfo(doc().path).fileName();
        if (doc().dirty)
            documentName += QStringLiteral(" — Edited");
        name = documentName;
    }
    setWindowTitle(name);
    if (m_titleBar)
        m_titleBar->setDocumentName(documentName);
}

bool MainWindow::event(QEvent *event)
{
    // The host hands a file to the app when it is double-clicked in the Finder, dropped on the Dock
    // icon or sent by the shell. What opens it follows from what it is: a project package opens as a
    // document, a picture joins the canvas on screen or becomes a document of its own.
    if (event->type() == QEvent::FileOpen) {
        auto *openEvent = static_cast<QFileOpenEvent *>(event);
        QString path = openEvent->file();
        if (path.isEmpty() && openEvent->url().isLocalFile())
            path = openEvent->url().toLocalFile();
        if (!path.isEmpty())
            openFromHost(path);
        return true;
    }
    return QMainWindow::event(event);
}

void MainWindow::changeEvent(QEvent *event)
{
    QMainWindow::changeEvent(event);
    if (event->type() == QEvent::WindowStateChange && m_titleBar)
        m_titleBar->setMaximized(isMaximized());
}

bool MainWindow::saveProject(bool saveAs)
{
    if (!doc().hasProject)
        return false;
    QString path = doc().path;
    if (saveAs || path.isEmpty() || !QFileInfo::exists(path + QStringLiteral("/manifest.json"))) {
        // A package is a folder: ask for where it goes, not for a file name.
        path = QFileDialog::getExistingDirectory(this, QStringLiteral("Save Compositor Project"));
        if (path.isEmpty())
            return false;
    }
    QString error;
    if (!comp::saveProject(doc().project, path, &error)) {
        showError(QStringLiteral("Save"), error);
        return false;
    }
    doc().path = path;
    doc().dirty = false;
    watchOpenFiles(); // the file was just rewritten, so the watch has to be re-pointed
    updateTitle();
    statusBar()->showMessage(QStringLiteral("Saved"), 2000);
    return true;
}

void MainWindow::exportPNG()
{
    if (!doc().hasProject)
        return;
    const QString path = QFileDialog::getSaveFileName(this, QStringLiteral("Export PNG"),
                                                      QStringLiteral("Untitled.png"),
                                                      QStringLiteral("PNG images (*.png)"));
    if (path.isEmpty())
        return;
    comp::Compositor compositor(doc().project);
    const QImage flattened = compositor.render();
    if (!flattened.save(path, "PNG")) {
        showError(QStringLiteral("Export"), QStringLiteral("The image could not be written."));
        return;
    }
    statusBar()->showMessage(QStringLiteral("Exported %1").arg(QFileInfo(path).fileName()), 3000);
}

void MainWindow::closeProject()
{
    // Closing the current tab, not the whole window: other documents stay open.
    closeCurrentDocument();
}

bool MainWindow::maybeSave()
{
    if (!doc().hasProject || !doc().dirty)
        return true;
    const auto answer = QMessageBox::warning(this, QStringLiteral("Save changes?"),
                                             QStringLiteral("This project has unsaved changes. Save them first?"),
                                             QMessageBox::Save | QMessageBox::Discard | QMessageBox::Cancel);
    if (answer == QMessageBox::Cancel)
        return false;
    if (answer == QMessageBox::Save)
        return saveProject(false);
    return true;
}

void MainWindow::closeEvent(QCloseEvent *event)
{
    if (maybeSave())
        event->accept();
    else
        event->ignore();
}

void MainWindow::showError(const QString &title, const QString &message)
{
    QMessageBox::critical(this, title, message);
}

int MainWindow::activeLayerIndex() const
{
    if (doc().activeLayerID.isNull())
        return -1;
    const auto index = comp::layerIndex(doc().project.manifest);
    return index.value(doc().activeLayerID, -1);
}

void MainWindow::updateActions()
{
    if (m_undoAction)
        m_undoAction->setEnabled(doc().history && doc().history->canUndo());
    if (m_redoAction)
        m_redoAction->setEnabled(doc().history && doc().history->canRedo());
    // A warp needs pixels to move: a folder or a blank layer has nothing to drag, and a warp already
    // running takes its keys from the one the menu would start.
    if (m_distortAction) {
        const int index = activeLayerIndex();
        const bool warps = index >= 0 && !m_distortActive
            && comp::canTransform(doc().project, doc().project.manifest.layers[index].id);
        m_distortAction->setEnabled(warps);
    }
    // Show in File Manager needs somewhere on disk to point at: an untitled document has none.
    if (m_showInFileManagerAction)
        m_showInFileManagerAction->setEnabled(doc().hasProject && !doc().path.isEmpty());
}

void MainWindow::showInFileManager()
{
    if (!doc().hasProject || doc().path.isEmpty())
        return;
    // A project is a package folder; the folder that holds it is what gets shown, which for a loose
    // manifest is the folder the manifest sits in either way.
    const QString folder = QFileInfo(doc().path).absolutePath();
    if (!QDesktopServices::openUrl(QUrl::fromLocalFile(folder)))
        statusBar()->showMessage(QStringLiteral("Could not open %1").arg(folder), 4000);
}

void MainWindow::loadRecentFiles()
{
    QSettings settings;
    m_recentFiles = settings.value(QStringLiteral("recentFiles")).toStringList();
    // Spelling is normalized on the way in and out, so an old list written with another spelling
    // still matches the path it names.
    for (QString &path : m_recentFiles)
        path = normalizedFilePath(path);
    while (m_recentFiles.size() > kRecentFileLimit)
        m_recentFiles.removeLast();
}

void MainWindow::saveRecentFiles() const
{
    QSettings settings;
    settings.setValue(QStringLiteral("recentFiles"), m_recentFiles);
}

void MainWindow::addRecentFile(const QString &path)
{
    if (path.isEmpty())
        return;
    const QString clean = normalizedFilePath(path);
    // Newest first and no duplicates: an entry opened again moves to the top of the list.
    for (int at = m_recentFiles.size() - 1; at >= 0; --at) {
        if (sameRecentFile(m_recentFiles.at(at), clean))
            m_recentFiles.removeAt(at);
    }
    m_recentFiles.prepend(clean);
    while (m_recentFiles.size() > kRecentFileLimit)
        m_recentFiles.removeLast();
    saveRecentFiles();
    refreshRecentMenu();
}

void MainWindow::removeRecentFile(const QString &path)
{
    const QString clean = normalizedFilePath(path);
    bool removed = false;
    for (int at = m_recentFiles.size() - 1; at >= 0; --at) {
        if (sameRecentFile(m_recentFiles.at(at), clean)) {
            m_recentFiles.removeAt(at);
            removed = true;
        }
    }
    if (!removed)
        return;
    saveRecentFiles();
    refreshRecentMenu();
}

void MainWindow::clearRecentFiles()
{
    if (m_recentFiles.isEmpty())
        return;
    m_recentFiles.clear();
    saveRecentFiles();
    refreshRecentMenu();
}

void MainWindow::refreshRecentMenu()
{
    if (!m_recentMenu)
        return;
    m_recentMenu->clear();
    // Each entry opens by the same route a file handed to the app takes; a path that has gone away
    // since it was remembered is dropped instead of being opened.
    for (const QString &path : std::as_const(m_recentFiles)) {
        QAction *action = m_recentMenu->addAction(QFileInfo(path).fileName());
        action->setToolTip(path);
        action->setStatusTip(path);
        connect(action, &QAction::triggered, this, [this, path] {
            if (!QFileInfo::exists(path)) {
                removeRecentFile(path);
                statusBar()->showMessage(QStringLiteral("%1 is no longer there.").arg(path), 4000);
                return;
            }
            if (!openFromHost(path))
                removeRecentFile(path);
        });
    }
    if (m_recentFiles.isEmpty()) {
        QAction *empty = m_recentMenu->addAction(QStringLiteral("No Recent Files"));
        empty->setEnabled(false);
    }
    m_recentMenu->addSeparator();
    QAction *clear = m_recentMenu->addAction(QStringLiteral("Clear Menu"));
    clear->setEnabled(!m_recentFiles.isEmpty());
    connect(clear, &QAction::triggered, this, [this] { clearRecentFiles(); });
}

bool MainWindow::openFromHost(const QString &path)
{
    const QFileInfo info(path);
    if (!info.exists()) {
        showError(QStringLiteral("Open File"), QStringLiteral("%1 is no longer there.").arg(path));
        return false;
    }
    // A project is a folder package; some hosts hand over the folder that holds a loose manifest,
    // and a folder is a project either way.
    const QString suffix = info.suffix().toLower();
    if (info.isDir() || suffix == QLatin1String("comp")) {
        if (!openProject(QDir::cleanPath(info.absoluteFilePath())))
            return false;
        addRecentFile(path);
        return true;
    }
    if (suffix == QLatin1String("psd") || suffix == QLatin1String("psb")) {
        const bool hadDocument = doc().hasProject;
        const int layersBefore = hadDocument ? int(doc().project.manifest.layers.size()) : -1;
        importPhotoshopFile(path);
        // The import reports its own failure; what is checked here is whether the file is in a
        // document now, either as a new one or as layers added to the one on screen.
        const bool opened = doc().hasProject
            && (!hadDocument || int(doc().project.manifest.layers.size()) > layersBefore);
        if (opened)
            addRecentFile(path);
        return opened;
    }
    // Everything else is a picture (or a camera raw, which is developed on import).
    if (!openImageFromHost(path))
        return false;
    addRecentFile(path);
    return true;
}

bool MainWindow::openImageFromHost(const QString &path)
{
    if (!doc().hasProject) {
        // Nothing is open, so the picture becomes a document of its own: the canvas is the
        // picture's size and the single layer fills it. Like an imported PSD, it has no path yet
        // because it is not a project until it is saved.
        comp::Project project;
        project.manifest.documentID = QUuid::createUuid();
        QString reason;
        comp::LayerRecord *layer = comp::addImageLayer(project, path, &reason);
        if (!layer) {
            showError(QStringLiteral("Open Image"), reason);
            return false;
        }
        project.manifest.width = std::max(1, int(std::lround(layer->transform.size.width())));
        project.manifest.height = std::max(1, int(std::lround(layer->transform.size.height())));
        project.manifest.activeLayerID = layer->id;

        auto document = std::make_unique<DocumentState>();
        document->project = std::move(project);
        document->hasProject = true;
        document->dirty = true;
        document->history = std::make_unique<comp::History>(document->project);
        document->selection = comp::Selection::none();
        document->activeLayerID = document->project.manifest.activeLayerID;
        m_documents.push_back(std::move(document));
        m_current = int(m_documents.size()) - 1;
        refreshTabs();
        m_canvas->clearSelectionOutline();
        rebuildComposite();
        populateLayers();
        updateTitle();
        updateStatus();
        updateActions();
        m_canvas->setFocus();
        return true;
    }
    // A document is open: the picture joins it as a new layer, as File > Import Images does.
    const comp::Project before = doc().project;
    QString reason;
    comp::LayerRecord *layer = comp::addImageLayer(doc().project, path, &reason);
    if (!layer) {
        doc().project = before;
        showError(QStringLiteral("Open Image"), reason);
        return false;
    }
    doc().activeLayerID = layer->id;
    doc().project.manifest.activeLayerID = doc().activeLayerID;
    doc().history->push(doc().project, QStringLiteral("Import Image"));
    doc().dirty = true;
    rebuildComposite();
    populateLayers();
    updateTitle();
    updateStatus();
    updateActions();
    return true;
}

void MainWindow::undo()
{
    if (!doc().hasProject || !doc().history || !doc().history->undo(doc().project))
        return;
    doc().dirty = true;
    rebuildComposite();
    populateLayers();
    updateTitle();
    updateActions();
}

void MainWindow::redo()
{
    if (!doc().hasProject || !doc().history || !doc().history->redo(doc().project))
        return;
    doc().dirty = true;
    rebuildComposite();
    populateLayers();
    updateTitle();
    updateActions();
}

double MainWindow::layerScale() const
{
    const int index = activeLayerIndex();
    if (index < 0)
        return 1.0;
    const comp::LayerRecord &layer = doc().project.manifest.layers[index];
    const QImage image = doc().project.images.value(layer.id);
    if (image.isNull() || image.width() <= 0)
        return 1.0;
    return layer.transform.size.width() / image.width();
}

QPointF MainWindow::toLayerPixels(const QPointF &documentPoint) const
{
    const int index = activeLayerIndex();
    if (index < 0)
        return documentPoint;
    const comp::LayerRecord &layer = doc().project.manifest.layers[index];
    bool invertible = false;
    const QTransform inverse = layer.transform.localToDocument().inverted(&invertible);
    if (!invertible)
        return documentPoint;
    return inverse.map(documentPoint);
}

void MainWindow::beginStroke(const QPointF &documentPoint)
{
    if (!doc().hasProject)
        return;
    const int index = activeLayerIndex();
    if (index < 0) {
        statusBar()->showMessage(QStringLiteral("Select a layer to paint on."), 3000);
        return;
    }
    const comp::LayerRecord &layer = doc().project.manifest.layers[index];
    if (layer.isGroup || !doc().project.images.contains(layer.id)) {
        statusBar()->showMessage(QStringLiteral("That layer has no pixels to paint on."), 3000);
        return;
    }
    // A hidden layer or a disabled mask refuses the brush rather than taking paint nobody can see,
    // which is what the original's session does.
    if (!comp::canPaintOn(doc().project, layer.id, m_paintOnMask)) {
        statusBar()->showMessage(m_paintOnMask ? QStringLiteral("This layer's mask is disabled.")
                                               : QStringLiteral("Show the layer before painting on it."),
                                 3000);
        return;
    }

    QImage &pixels = doc().project.images[layer.id];
    if (pixels.format() != QImage::Format_RGBA8888)
        pixels = pixels.convertToFormat(QImage::Format_RGBA8888);
    // What the layer looked like before this stroke: the deep and HDR pixels are folded from it at
    // the end, so the paint lands in them and the rest of the layer keeps its precision.
    m_strokeBase = pixels;

    // The Blur tool softens by its own radius, reading the picture the stroke started from so dabs
    // along one stroke soften it once rather than softening what the last dab already softened.
    if (m_canvas->tool() == CanvasView::Tool::Blur) {
        m_strokeLayerID = layer.id;
        m_stroking = true;
        m_blurStroke = true;
        m_blurSource = pixels;
        m_strokeLastPoint = toLayerPixels(documentPoint);
        comp::blurDab(pixels, m_blurSource, m_strokeLastPoint, m_brush, m_blurRadius, 1.0, layerScale());
        rebuildComposite();
        return;
    }

    // The Smudge tool drags the colors along the stroke.
    if (m_canvas->tool() == CanvasView::Tool::Smudge) {
        m_strokeLayerID = layer.id;
        m_stroking = true;
        m_smudgeStroke = true;
        m_strokeLastPoint = toLayerPixels(documentPoint);
        comp::smudgeDab(pixels, m_strokeLastPoint, m_brush, m_smudgeStrength, layerScale());
        rebuildComposite();
        return;
    }

    // The Clone Stamp reads from a snapshot of the layer, so a stroke cannot sample the pixels it
    // has just painted.
    if (m_canvas->tool() == CanvasView::Tool::Clone) {
        if (!m_hasCloneSource) {
            statusBar()->showMessage(QStringLiteral("Alt-click to set the clone source first."), 3000);
            return;
        }
        m_cloneSnapshot = pixels;
        m_strokeLayerID = layer.id;
        m_stroking = true;
        m_cloneStroke = true;
        m_strokeLastPoint = toLayerPixels(documentPoint);
        // Aligned sampling: the offset from source to brush stays fixed for the whole stroke.
        m_cloneOffset = toLayerPixels(m_cloneSource) - m_strokeLastPoint;
        comp::cloneDab(pixels, m_cloneSnapshot, m_strokeLastPoint, m_strokeLastPoint + m_cloneOffset, m_brush,
                       layerScale());
        rebuildComposite();
        return;
    }

    // The Spot Healing brush collects what it touches first and repairs it when the stroke ends,
    // so the whole dab is healed against the picture as it was.
    const bool healing = m_canvas->tool() == CanvasView::Tool::Heal;
    if (healing) {
        m_healCoverage = QImage(pixels.size(), QImage::Format_RGBA8888);
        m_healCoverage.fill(Qt::transparent);
        m_strokeLayerID = layer.id;
        m_stroking = true;
        m_healStroke = true;
        m_strokeLastPoint = toLayerPixels(documentPoint);
        comp::paintDab(m_healCoverage, m_strokeLastPoint, m_brush, layerScale());
        updateHealPreview();
        return;
    }

    // The selection travels into the layer''s own grid once per stroke.
    m_strokeLimit = QImage();
    if (doc().selection.isActive()) {
        m_strokeLimit = QImage(pixels.size(), QImage::Format_Grayscale8);
        m_strokeLimit.fill(0);
        QPainter painter(&m_strokeLimit);
        bool invertible = false;
        const QTransform inverse = layer.transform.localToDocument().inverted(&invertible);
        if (invertible) {
            painter.setTransform(inverse);
            painter.drawImage(0, 0, doc().selection.coverage());
        }
        painter.end();
    }

    m_strokeLayerID = layer.id;
    m_stroking = true;
    m_tiledStroke = false;
    m_strokeLastPoint = toLayerPixels(documentPoint);
    m_strokePrevPoint = m_strokeLastPoint;

    // Painting on the mask instead: the mask's coverage is carried in an alpha channel while
    // the brush works, which is exactly what the brush already knows how to change.
    m_maskStrokeImage = QImage();
    const QImage *mask = m_paintOnMask ? comp::maskFor(doc().project, layer.id) : nullptr;
    if (mask) {
        m_maskStrokeImage = QImage(mask->size(), QImage::Format_RGBA8888);
        for (int y = 0; y < mask->height(); ++y) {
            const uchar *line = mask->constScanLine(y);
            uchar *out = m_maskStrokeImage.scanLine(y);
            for (int x = 0; x < mask->width(); ++x) {
                out[x * 4 + 0] = 255;
                out[x * 4 + 1] = 255;
                out[x * 4 + 2] = 255;
                out[x * 4 + 3] = line[x];
            }
        }
        comp::paintDab(m_maskStrokeImage, m_strokeLastPoint, m_brush, layerScale(),
                       m_strokeLimit.isNull() ? nullptr : &m_strokeLimit);
    } else {
        // The stroke is kept as patches until it is committed: each dab copies only its own
        // rectangle, and cancelling throws the patches away instead of undoing a live edit.
        m_strokeTiles = comp::TiledImage(pixels);
        m_tiledStroke = true;
        m_canvas->clearStrokeOverlay();
        paintTiledSegment(m_strokeLastPoint, m_strokeLastPoint, true);
    }
    if (!m_tiledStroke)
        rebuildComposite();
}

void MainWindow::contentAwareFillCommand()
{
    const int index = activeLayerIndex();
    if (index < 0)
        return;
    const comp::LayerRecord &layer = doc().project.manifest.layers[index];
    if (!doc().project.images.contains(layer.id)) {
        statusBar()->showMessage(QStringLiteral("That layer has no pixels to fill."), 3000);
        return;
    }
    if (!doc().selection.isActive()) {
        statusBar()->showMessage(QStringLiteral("Select the area to fill first."), 3000);
        return;
    }
    comp::SmartEdit edit;
    QString reason;
    if (!edit.begin(doc().project.images[layer.id], comp::FilterKind::ContentAwareFill,
                    comp::FilterSettings(), doc().selection, layer.transform, &reason)) {
        showError(QStringLiteral("Content-Aware Fill"), reason);
        return;
    }
    // The preview goes on screen; nothing is committed until Return, so Escape costs nothing.
    m_pendingEdit = std::move(edit);
    m_pendingEditLayerID = layer.id;
    doc().project.images[layer.id] = m_pendingEdit.preview().convertToFormat(QImage::Format_RGBA8888);
    rebuildComposite();
    statusBar()->showMessage(QStringLiteral("Fill previewed: Return applies it, Escape drops it."), 6000);
}

void MainWindow::finishFilterLine(bool apply)
{
    if (!m_filterLineActive)
        return;
    m_filterLineActive = false;
    if (m_canvas)
        m_canvas->setFilterLine(false, m_filterLineSettings.progressiveStart, m_filterLineSettings.progressiveEnd);
    if (!apply) {
        statusBar()->showMessage(QStringLiteral("Progressive blur put away."), 3000);
        return;
    }
    applyFilterToLayer(m_filterLineKind, m_filterLineLayerID, m_filterLineSettings);
}

void MainWindow::applyPendingEdit()
{
    // A progressive blur waiting on its line is what Enter applies.
    if (m_filterLineActive) {
        finishFilterLine(true);
        return;
    }
    if (!m_pendingEdit.isActive())
        return;
    if (!doc().project.images.contains(m_pendingEditLayerID)) {
        m_pendingEdit.cancel();
        return;
    }
    QImage &pixels = doc().project.images[m_pendingEditLayerID];
    if (!m_pendingEdit.commit(pixels))
        return;
    m_pendingEditLayerID = QUuid();
    doc().history->push(doc().project, QStringLiteral("Content-Aware Fill"));
    doc().dirty = true;
    rebuildComposite();
    populateLayers();
    updateTitle();
    updateActions();
    statusBar()->showMessage(QStringLiteral("Fill applied."), 2000);
}

void MainWindow::paintTiledSegment(const QPointF &from, const QPointF &to, bool singleDab)
{
    if (!doc().project.images.contains(m_strokeLayerID))
        return;
    const QImage &layerImage = doc().project.images[m_strokeLayerID];
    const double reach = m_brush.diameter * layerScale() / 2.0 + 3.0;
    // A curve through the samples stays inside their hull, so that is the box a curve span needs.
    const QPointF before = m_strokePrevPoint;
    const double left = std::min({ before.x(), from.x(), to.x() });
    const double right = std::max({ before.x(), from.x(), to.x() });
    const double top = std::min({ before.y(), from.y(), to.y() });
    const double bottom = std::max({ before.y(), from.y(), to.y() });
    const QRectF span = QRectF(QPointF(left, top), QPointF(right, bottom))
                            .adjusted(-reach, -reach, reach, reach);
    const QRect dirty = span.toAlignedRect().intersected(layerImage.rect());
    if (dirty.isEmpty())
        return;

    // The patch carries the finished content of its rectangle, so it starts as that rectangle. It is
    // kept in the layer's own (straight) format, which is what the brush blends into.
    QImage patch = layerImage.copy(dirty);
    if (patch.format() != QImage::Format_RGBA8888)
        patch = patch.convertToFormat(QImage::Format_RGBA8888);
    const QPointF shift(dirty.topLeft());
    QImage limitSlice;
    const QImage *limit = nullptr;
    if (!m_strokeLimit.isNull()) {
        limitSlice = m_strokeLimit.copy(dirty);
        limit = &limitSlice;
    }
    if (singleDab)
        comp::paintDab(patch, from - shift, m_brush, layerScale(), limit);
    else
        comp::paintStrokeSpan(patch, before - shift, from - shift, to - shift, to - shift, m_brush, layerScale(),
                              limit);

    m_strokeTiles.addPatch(dirty, patch);
    m_canvas->setStrokeOverlay(patch, dirty);
}

void MainWindow::cancelStroke()
{
    if (m_filterLineActive) {
        finishFilterLine(false);
        return;
    }
    if (m_pendingEdit.isActive()) {
        // Put the layer back the way it was before the preview was shown.
        if (doc().project.images.contains(m_pendingEditLayerID))
            doc().project.images[m_pendingEditLayerID] = m_pendingEdit.original().convertToFormat(QImage::Format_RGBA8888);
        m_pendingEdit.cancel();
        m_pendingEditLayerID = QUuid();
        rebuildComposite();
        statusBar()->showMessage(QStringLiteral("Fill dropped."), 2000);
        return;
    }
    if (!m_stroking)
        return;
    // Dropping the patches leaves the layer exactly as it was: nothing to undo.
    m_stroking = false;
    m_tiledStroke = false;
    m_smudgeStroke = false;
    m_blurStroke = false;
    m_cloneStroke = false;
    m_healStroke = false;
    m_maskStrokeImage = QImage();
    m_strokeTiles.clear();
    m_canvas->clearStrokeOverlay();
    rebuildComposite();
    statusBar()->showMessage(QStringLiteral("Stroke cancelled."), 2000);
}

void MainWindow::continueStroke(const QPointF &documentPoint)
{
    if (!m_stroking || !doc().project.images.contains(m_strokeLayerID))
        return;
    if (m_blurStroke) {
        const QPointF blurPoint = toLayerPixels(documentPoint);
        comp::blurStroke(doc().project.images[m_strokeLayerID], m_blurSource, m_strokeLastPoint, blurPoint, m_brush,
                         m_blurRadius, 1.0, layerScale());
        m_strokeLastPoint = blurPoint;
        rebuildComposite();
        return;
    }
    if (m_smudgeStroke) {
        const QPointF smudgePoint = toLayerPixels(documentPoint);
        if (doc().project.images.contains(m_strokeLayerID)) {
            comp::smudgeStroke(doc().project.images[m_strokeLayerID], m_strokeLastPoint, smudgePoint, m_brush,
                               m_smudgeStrength, layerScale());
        }
        m_strokeLastPoint = smudgePoint;
        rebuildComposite();
        return;
    }
    if (m_cloneStroke) {
        const QPointF clonePoint = toLayerPixels(documentPoint);
        if (doc().project.images.contains(m_strokeLayerID)) {
            comp::cloneStroke(doc().project.images[m_strokeLayerID], m_cloneSnapshot, m_strokeLastPoint, clonePoint,
                              m_cloneOffset, m_brush, layerScale());
        }
        m_strokeLastPoint = clonePoint;
        rebuildComposite();
        return;
    }
    if (m_healStroke) {
        const QPointF healPoint = toLayerPixels(documentPoint);
        comp::paintStroke(m_healCoverage, m_strokeLastPoint, healPoint, m_brush, layerScale());
        m_strokeLastPoint = healPoint;
        updateHealPreview();
        return;
    }
    const QPointF point = toLayerPixels(documentPoint);
    const QImage *limit = m_strokeLimit.isNull() ? nullptr : &m_strokeLimit;
    // The newly completed span of the curve, not the straight chord to the newest sample.
    if (!m_maskStrokeImage.isNull()) {
        comp::paintStrokeSpan(m_maskStrokeImage, m_strokePrevPoint, m_strokeLastPoint, point, point, m_brush,
                              layerScale(), limit);
    } else if (m_tiledStroke) {
        paintTiledSegment(m_strokeLastPoint, point, false);
    } else {
        QImage &pixels = doc().project.images[m_strokeLayerID];
        comp::paintStrokeSpan(pixels, m_strokePrevPoint, m_strokeLastPoint, point, point, m_brush, layerScale(), limit);
    }
    m_strokePrevPoint = m_strokeLastPoint;
    m_strokeLastPoint = point;
    if (!m_tiledStroke)
        rebuildComposite();
}

void MainWindow::endStroke()
{
    if (!m_stroking)
        return;
    if (m_tiledStroke) {
        // One write of the whole stroke, then the patches are gone.
        if (doc().project.images.contains(m_strokeLayerID)) {
            QImage &pixels = doc().project.images[m_strokeLayerID];
            pixels = m_strokeTiles.composite().convertToFormat(QImage::Format_RGBA8888);
        }
        m_tiledStroke = false;
        m_strokeTiles.clear();
    }
    m_canvas->clearStrokeOverlay();
    if (m_smudgeStroke) {
        m_smudgeStroke = false;
    m_blurStroke = false;
        doc().history->push(doc().project, QStringLiteral("Smudge"));
        m_stroking = false;
        doc().dirty = true;
        updateTitle();
        updateActions();
        return;
    }
    if (m_cloneStroke) {
        m_cloneStroke = false;
        m_cloneSnapshot = QImage();
        doc().history->push(doc().project, QStringLiteral("Clone Stamp"));
        m_stroking = false;
        doc().dirty = true;
        updateTitle();
        updateActions();
        return;
    }
    if (m_healStroke) {
        // Repair what the stroke touched, through the original PatchMatch kernels.
        m_healStroke = false;
        const comp::Project before = doc().project;
        QImage coverage(m_healCoverage.size(), QImage::Format_Grayscale8);
        for (int y = 0; y < coverage.height(); ++y) {
            const uchar *line = m_healCoverage.constScanLine(y);
            uchar *out = coverage.scanLine(y);
            for (int x = 0; x < coverage.width(); ++x)
                out[x] = line[x * 4 + 3];
        }
        m_healCoverage = QImage();
        QImage *pixels = doc().project.images.contains(m_strokeLayerID) ? &doc().project.images[m_strokeLayerID] : nullptr;
        QImage premultiplied = pixels ? comp::toPremultiplied(*pixels) : QImage();
        QString reason;
        const bool healed = !premultiplied.isNull()
            && comp::spotHeal(premultiplied, coverage, m_brush.opacity, m_healMode, 1, &reason);
        if (!healed) {
            doc().project = before;
            showError(QStringLiteral("Spot Healing"), reason.isEmpty()
                                                           ? QStringLiteral("Nothing was healed.")
                                                           : reason);
            m_stroking = false;
            rebuildComposite();
            return;
        }
        *pixels = comp::toStraight(premultiplied);
        doc().history->push(doc().project, QStringLiteral("Spot Healing"));
        m_stroking = false;
        doc().dirty = true;
        rebuildComposite();
        updateTitle();
        updateActions();
        return;
    }
    m_stroking = false;
    m_strokeLimit = QImage();
    // A mask stroke is written back as coverage once, at the end.
    if (!m_maskStrokeImage.isNull()) {
        QImage mask(m_maskStrokeImage.size(), QImage::Format_Grayscale8);
        for (int y = 0; y < mask.height(); ++y) {
            const uchar *line = m_maskStrokeImage.constScanLine(y);
            uchar *out = mask.scanLine(y);
            for (int x = 0; x < mask.width(); ++x)
                out[x] = line[x * 4 + 3];
        }
        if (QImage *target = comp::maskFor(doc().project, m_strokeLayerID))
            *target = mask;
        m_maskStrokeImage = QImage();
    }
    // The state before the stroke is already history's newest entry, so pushing now makes the
    // stroke one undoable edit.
    if (!m_strokeBase.isNull()) {
        const QImage painted = doc().project.images.value(m_strokeLayerID);
        if (const auto wide = doc().project.deep.find(m_strokeLayerID);
            wide != doc().project.deep.end() && !painted.isNull())
            *wide = comp::flattenedDeep(*wide, painted, m_strokeBase);
        if (const auto hdr = doc().project.hdr.find(m_strokeLayerID);
            hdr != doc().project.hdr.end() && !painted.isNull())
            *hdr = comp::flattenedHdr(*hdr, painted, m_strokeBase);
        m_strokeBase = QImage();
    }
    doc().history->push(doc().project, m_brush.erase ? QStringLiteral("Erase") : QStringLiteral("Brush Stroke"));
    doc().dirty = true;
    updateTitle();
    updateActions();
}

void MainWindow::applyGradient(const QPointF &from, const QPointF &to)
{
    const int index = activeLayerIndex();
    if (index < 0) {
        statusBar()->showMessage(QStringLiteral("Select a layer to paint the gradient on."), 3000);
        return;
    }
    const comp::LayerRecord &layer = doc().project.manifest.layers[index];
    auto found = doc().project.images.find(layer.id);
    if (found == doc().project.images.end()) {
        statusBar()->showMessage(QStringLiteral("That layer has no pixels to paint on."), 3000);
        return;
    }
    QImage &pixels = *found;
    if (pixels.format() != QImage::Format_RGBA8888)
        pixels = pixels.convertToFormat(QImage::Format_RGBA8888);

    // The drag is in document pixels; the layer works in its own grid.
    bool invertible = false;
    const QTransform inverse = layer.transform.localToDocument().inverted(&invertible);
    const QPointF start = invertible ? inverse.map(from) : from;
    const QPointF end = invertible ? inverse.map(to) : to;

    // The selection travels into the layer grid, as it does for the brush.
    QImage limit;
    if (doc().selection.isActive()) {
        limit = QImage(pixels.size(), QImage::Format_Grayscale8);
        limit.fill(0);
        QPainter painter(&limit);
        if (invertible) {
            painter.setTransform(inverse);
            painter.drawImage(0, 0, doc().selection.coverage());
        }
        painter.end();
    }

    comp::GradientSettings settings;
    settings.kind = m_gradientRadial ? comp::GradientKind::Radial : comp::GradientKind::Linear;
    // The brush color fades out, which is what the tool's foreground-to-transparent default does.
    settings.stops = {{0.0, m_brush.color}, {1.0, QColor(255, 255, 255, 0)}};
    settings.opacity = m_gradientOpacity;
    comp::fillGradient(pixels, start, end, settings, limit.isNull() ? nullptr : &limit);

    doc().history->push(doc().project, QStringLiteral("Gradient"));
    doc().dirty = true;
    rebuildComposite();
    updateTitle();
    updateActions();
}

void MainWindow::newGuideCommand()
{
    if (!doc().hasProject)
        return;
    QDialog dialog(this);
    dialog.setWindowTitle(QStringLiteral("New Guide"));
    auto *form = new QFormLayout(&dialog);
    auto *orientation = new QComboBox(&dialog);
    orientation->addItem(QStringLiteral("Horizontal (a row)"));
    orientation->addItem(QStringLiteral("Vertical (a column)"));
    form->addRow(QStringLiteral("Orientation"), orientation);
    auto *position = new QDoubleSpinBox(&dialog);
    position->setRange(0, 30000);
    position->setDecimals(1);
    position->setValue(doc().project.manifest.height / 2.0);
    form->addRow(QStringLiteral("Position"), position);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
    form->addRow(buttons);
    connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    // The position range follows the orientation: rows are as tall as the canvas, columns as wide.
    connect(orientation, &QComboBox::currentIndexChanged, &dialog, [this, position](int index) {
        const bool horizontal = index == 0;
        position->setMaximum(horizontal ? doc().project.manifest.height : doc().project.manifest.width);
        position->setValue(horizontal ? doc().project.manifest.height / 2.0 : doc().project.manifest.width / 2.0);
    });
    if (dialog.exec() != QDialog::Accepted)
        return;

    comp::Guide guide;
    guide.id = QUuid::createUuid();
    guide.axis = orientation->currentIndex() == 0 ? QStringLiteral("horizontal") : QStringLiteral("vertical");
    guide.position = position->value();
    doc().project.manifest.guides.push_back(guide);
    doc().history->push(doc().project, QStringLiteral("New Guide"));
    doc().dirty = true;
    populateLayers(); // draws the guides again
    updateTitle();
    updateActions();
}

void MainWindow::clearGuidesCommand()
{
    if (!doc().hasProject || doc().project.manifest.guides.isEmpty())
        return;
    doc().project.manifest.guides.clear();
    doc().history->push(doc().project, QStringLiteral("Clear Guides"));
    doc().dirty = true;
    populateLayers();
    updateTitle();
    updateActions();
}

void MainWindow::showPixelGridOverlay(bool on)
{
    m_canvas->setPixelGrid(on);
}

void MainWindow::setCanvasZoom(double zoom)
{
    m_canvas->setZoom(zoom);
    updateStatus();
    updateNavigator();
}

void MainWindow::showGridOverlay(bool on)
{
    if (!m_canvas)
        return;
    m_canvas->setOverlays(m_canvas->showRulers(), on, m_canvas->showGuides());
}

void MainWindow::copyLayerCommand()
{
    const int index = activeLayerIndex();
    if (index < 0) {
        statusBar()->showMessage(QStringLiteral("Select a layer to copy."), 3000);
        return;
    }
    // The clipboard outlives the document, so it can be pasted into another project.
    m_layerClipboard = comp::copyLayers(doc().project, {doc().project.manifest.layers[index].id});
    // Remembering where it came from is what lets a paste into another document centre itself.
    m_layerClipboardDocument = doc().project.manifest.documentID;
    statusBar()->showMessage(QStringLiteral("Copied %1 layer(s).")
                                 .arg(m_layerClipboard.layers.size()),
                             3000);
}

void MainWindow::pasteLayerCommand()
{
    if (!doc().hasProject) {
        statusBar()->showMessage(QStringLiteral("Open a project first."), 3000);
        return;
    }
    if (m_layerClipboard.isEmpty()) {
        statusBar()->showMessage(QStringLiteral("Nothing has been copied."), 3000);
        return;
    }
    const comp::Project before = doc().project;
    // A clipboard that came from another document is centred on this canvas; one from this document
    // keeps the layers where they were copied from.
    const bool fromAnotherDocument = !m_layerClipboardDocument.isNull()
        && m_layerClipboardDocument != doc().project.manifest.documentID;
    const QVector<QUuid> pasted = comp::pasteLayers(doc().project, m_layerClipboard, QUuid(), fromAnotherDocument);
    if (pasted.isEmpty()) {
        doc().project = before;
        statusBar()->showMessage(QStringLiteral("Nothing to paste."), 3000);
        return;
    }
    doc().activeLayerID = pasted.last();
    doc().history->push(doc().project, QStringLiteral("Paste Layers"));
    doc().dirty = true;
    rebuildComposite();
    populateLayers();
    updateTitle();
    updateActions();
}


void MainWindow::pasteLayersIntoNewDocumentCommand()
{
    if (m_layerClipboard.isEmpty()) {
        statusBar()->showMessage(QStringLiteral("Nothing has been copied."), 3000);
        return;
    }
    const auto created = comp::newProjectFromLayers(m_layerClipboard);
    if (!created) {
        statusBar()->showMessage(QStringLiteral("Nothing to paste."), 3000);
        return;
    }
    // A new tab holding it, sized to what the layers cover.
    auto document = std::make_unique<DocumentState>();
    document->project = *created;
    document->history = std::make_unique<comp::History>(document->project);
    document->activeLayerID = document->project.manifest.activeLayerID;
    document->hasProject = true;
    m_documents.push_back(std::move(document));
    m_current = int(m_documents.size()) - 1;
    rebuildComposite();
    populateLayers();
    refreshTabs();
    updateTitle();
    updateActions();
}
void MainWindow::copyPixels(bool cut)
{
    const int index = activeLayerIndex();
    if (index < 0 || !doc().selection.isActive()) {
        statusBar()->showMessage(QStringLiteral("Select a layer and a selection first."), 3000);
        return;
    }
    m_pixelClipboard = comp::copySelection(doc().project, doc().project.manifest.layers[index].id, doc().selection, cut);
    if (m_pixelClipboard.isEmpty()) {
        statusBar()->showMessage(QStringLiteral("Nothing in the selection to copy."), 3000);
        return;
    }
    if (cut) {
        doc().history->push(doc().project, QStringLiteral("Cut"));
        doc().dirty = true;
        rebuildComposite();
        updateTitle();
        updateActions();
    }
    statusBar()->showMessage(QStringLiteral("%1 %2 × %3 pixels.")
                                 .arg(cut ? QStringLiteral("Cut") : QStringLiteral("Copied"))
                                 .arg(m_pixelClipboard.pixels.width())
                                 .arg(m_pixelClipboard.pixels.height()),
                             3000);
}

void MainWindow::pastePixelsCommand()
{
    if (!doc().hasProject || m_pixelClipboard.isEmpty()) {
        statusBar()->showMessage(QStringLiteral("Nothing has been copied."), 3000);
        return;
    }
    const comp::Project before = doc().project;
    const QUuid pasted = comp::pastePixels(doc().project, m_pixelClipboard);
    if (pasted.isNull()) {
        doc().project = before;
        return;
    }
    doc().activeLayerID = pasted;
    doc().project.manifest.activeLayerID = pasted;
    doc().history->push(doc().project, QStringLiteral("Paste Pixels"));
    doc().dirty = true;
    rebuildComposite();
    populateLayers();
    updateTitle();
    updateActions();
}

void MainWindow::rotateCanvasCommand(int degrees){
    if (!doc().hasProject)
        return;
    const comp::Project before = doc().project;
    QString reason;
    if (!comp::rotateCanvas(doc().project, degrees, &reason)) {
        doc().project = before;
        showError(QStringLiteral("Rotate Canvas"), reason);
        return;
    }
    doc().history->push(doc().project, QStringLiteral("Rotate Canvas %1°").arg(degrees));
    // The selection turns with the canvas rather than being dropped: an edit being set up should
    // stay where it was put.
    doc().selection = comp::rotateSelection(doc().selection, degrees,
                                           QSize(doc().project.manifest.width, doc().project.manifest.height));
    refreshSelectionOutline();
    doc().dirty = true;
    rebuildComposite();
    populateLayers();
    updateTitle();
    updateActions();
}

void MainWindow::trimToContentCommand(){
    if (!doc().hasProject)
        return;
    const comp::Project before = doc().project;
    QString reason;
    if (!comp::trimToContent(doc().project, &reason)) {
        doc().project = before;
        statusBar()->showMessage(reason, 4000);
        return;
    }
    doc().history->push(doc().project, QStringLiteral("Trim"));
    doc().selection = comp::Selection::none();
    m_canvas->clearSelectionOutline();
    doc().dirty = true;
    rebuildComposite();
    populateLayers();
    updateTitle();
    updateActions();
}

void MainWindow::applyCrop(const QRectF &rect){
    if (!doc().hasProject)
        return;
    const QRect canvasRect(0, 0, doc().project.manifest.width, doc().project.manifest.height);
    const QRect bounds = rect.normalized().toAlignedRect().intersected(canvasRect);
    // A sliver or an empty drag has nothing to confirm and nothing to crop, so it gets no dialog.
    if (bounds.width() < 1 || bounds.height() < 1)
        return;

    // The dialog edits its own copy: the document is untouched until the Crop button is pressed.
    QRect chosen = bounds;
    QDialog dialog(this);
    dialog.setWindowTitle(QStringLiteral("Crop"));
    auto *form = new QFormLayout(&dialog);
    auto *sizeLabel = new QLabel(&dialog);
    sizeLabel->setTextInteractionFlags(Qt::TextSelectableByMouse);
    form->addRow(QStringLiteral("Selection"), sizeLabel);
    auto *ratioBox = new QComboBox(&dialog);
    // Free keeps the dragged rectangle; a fixed ratio refits it about its center.
    ratioBox->addItem(QStringLiteral("Free"), 0.0);
    ratioBox->addItem(QStringLiteral("1:1"), 1.0);
    ratioBox->addItem(QStringLiteral("4:3"), 4.0 / 3.0);
    ratioBox->addItem(QStringLiteral("3:2"), 3.0 / 2.0);
    ratioBox->addItem(QStringLiteral("16:9"), 16.0 / 9.0);
    if (canvasRect.height() > 0)
        ratioBox->addItem(QStringLiteral("Original"), double(canvasRect.width()) / canvasRect.height());
    form->addRow(QStringLiteral("Ratio"), ratioBox);
    const auto showSize = [&] {
        sizeLabel->setText(QStringLiteral("%1 × %2 px").arg(chosen.width()).arg(chosen.height()));
    };
    connect(ratioBox, &QComboBox::currentIndexChanged, &dialog, [&](int) {
        const double ratio = ratioBox->currentData().toDouble();
        // Back to Free restores the rectangle that was dragged, not the one the last ratio made.
        chosen = ratio > 0.0 ? centeredRectWithRatio(bounds, ratio, canvasRect.size()) : bounds;
        showSize();
    });
    // Straightening: the picture turns first and the rectangle is then taken from the turned frame,
    // which is what makes a crooked scan come out square. Zero leaves the drag alone.
    auto *angleSpin = new QDoubleSpinBox(&dialog);
    angleSpin->setObjectName(QStringLiteral("cropAngle"));
    angleSpin->setRange(-45.0, 45.0);
    angleSpin->setDecimals(1);
    angleSpin->setSuffix(QStringLiteral("°"));
    angleSpin->setValue(0.0);
    angleSpin->setToolTip(QStringLiteral("Turns the picture first; the crop is then taken from the "
                                         "turned frame."));
    form->addRow(QStringLiteral("Angle"), angleSpin);
    auto *buttons = new QDialogButtonBox(&dialog);
    auto *cropButton = buttons->addButton(QStringLiteral("Crop"), QDialogButtonBox::AcceptRole);
    cropButton->setDefault(true);
    buttons->addButton(QStringLiteral("Cancel"), QDialogButtonBox::RejectRole);
    form->addRow(buttons);
    connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    showSize();
    // Cancel, Escape and the window's close button all leave the document, its history and the
    // selection exactly as they were.
    if (dialog.exec() != QDialog::Accepted)
        return;

    chosen = chosen.intersected(canvasRect);
    if (chosen.width() < 1 || chosen.height() < 1)
        return;
    const comp::Project before = doc().project;
    QString reason;
    // The turn happens before the cut, so the rectangle is read in the turned frame. Layers keep
    // their pixels through the turn, so this is not a resampled straighten.
    const double angle = angleSpin->value();
    if (std::abs(angle) > 1e-9 && !comp::rotateCanvasBy(doc().project, angle, &reason)) {
        doc().project = before;
        showError(QStringLiteral("Crop"), reason);
        return;
    }
    if (!comp::cropCanvas(doc().project, chosen, &reason)) {
        doc().project = before;
        showError(QStringLiteral("Crop"), reason);
        return;
    }
    doc().history->push(doc().project, QStringLiteral("Crop"));
    doc().selection = comp::Selection::none();
    m_canvas->clearSelectionOutline();
    doc().dirty = true;
    rebuildComposite();
    updateTitle();
    updateActions();
}

void MainWindow::previewTextDraft(const QUuid &layerID, const comp::TextLayerRecord &draft)
{
    if (!doc().hasProject || !doc().project.images.contains(layerID))
        return;
    // Remember the pixels the first time this layer is previewed, so putting the preview back leaves
    // the document exactly as it was.
    if (!m_textPreviewOriginals.contains(layerID))
        m_textPreviewOriginals.insert(layerID, doc().project.images.value(layerID));
    const QImage drawn = comp::renderTextLayer(draft);
    if (drawn.isNull())
        return;
    doc().project.images[layerID] = drawn;
    rebuildComposite();
}

void MainWindow::clearTextPreview()
{
    if (m_textPreviewOriginals.isEmpty())
        return;
    for (auto it = m_textPreviewOriginals.constBegin(); it != m_textPreviewOriginals.constEnd(); ++it) {
        if (doc().hasProject && doc().project.images.contains(it.key()))
            doc().project.images[it.key()] = it.value();
    }
    m_textPreviewOriginals.clear();
    rebuildComposite();
}

bool MainWindow::askTextRecord(comp::TextLayerRecord *record, const QUuid &previewLayer)
{
    QDialog dialog(this);
    dialog.setWindowTitle(record->text.isEmpty() ? QStringLiteral("Type") : QStringLiteral("Edit Text"));
    auto *form = new QFormLayout(&dialog);
    auto *text = new QPlainTextEdit(&dialog);
    text->setPlainText(record->text.isEmpty() ? QStringLiteral("Text") : record->text);
    text->setMinimumHeight(90);
    form->addRow(QStringLiteral("Text"), text);
    auto *size = new QDoubleSpinBox(&dialog);
    size->setRange(4, 400);
    size->setDecimals(0);
    size->setValue(record->pointSize > 0 ? record->pointSize : m_textSize);
    form->addRow(QStringLiteral("Size"), size);
    auto *colorButton = new QPushButton(QStringLiteral("Color…"), &dialog);
    QColor chosen = record->color.isValid() ? record->color : m_brush.color;
    colorButton->setStyleSheet(QStringLiteral("background: %1").arg(chosen.name()));
    form->addRow(QStringLiteral("Color"), colorButton);
    // Styling just the selected letters: the range comes from the text box, and the runs it makes
    // travel with the record.
    QVector<comp::TextRun> runs = record->runs;
    // What the dialog would write if it were accepted now, which is what is previewed.
    const auto draft = [&]() {
        comp::TextLayerRecord current = *record;
        current.text = text->toPlainText();
        current.pointSize = size->value();
        current.color = chosen;
        current.runs = runs;
        return current;
    };
    const auto preview = [&]() {
        if (!previewLayer.isNull())
            previewTextDraft(previewLayer, draft());
    };
    auto *colorSelection = new QPushButton(QStringLiteral("Color selection"), &dialog);
    form->addRow(QString(), colorSelection);
    connect(colorSelection, &QPushButton::clicked, &dialog, [&] {
        const QTextCursor cursor = text->textCursor();
        if (!cursor.hasSelection())
            return;
        comp::TextRun run;
        run.start = cursor.selectionStart();
        run.length = cursor.selectionEnd() - cursor.selectionStart();
        run.color = chosen;
        runs.push_back(run);
    });
    // The font the whole layer is drawn in, and the same for a selection of letters.
    QFont chosenFont = comp::textSettingsFor(*record).font;
    auto *fontButton = new QPushButton(chosenFont.family(), &dialog);
    form->addRow(QStringLiteral("Font"), fontButton);
    connect(fontButton, &QPushButton::clicked, &dialog, [&] {
        bool accepted = false;
        const QFont picked = QFontDialog::getFont(&accepted, chosenFont, &dialog, QStringLiteral("Text Font"));
        if (!accepted)
            return;
        chosenFont = picked;
        fontButton->setText(picked.family());
        if (picked.pointSizeF() > 0)
            size->setValue(picked.pointSizeF());
    });
    auto *fontSelection = new QPushButton(QStringLiteral("Font selection"), &dialog);
    form->addRow(QString(), fontSelection);
    connect(fontSelection, &QPushButton::clicked, &dialog, [&] {
        const QTextCursor cursor = text->textCursor();
        if (!cursor.hasSelection())
            return;
        comp::TextRun run;
        run.start = cursor.selectionStart();
        run.length = cursor.selectionEnd() - cursor.selectionStart();
        run.fontFamily = chosenFont.family();
        if (chosenFont.pointSizeF() >= 1.0)
            run.pointSize = chosenFont.pointSizeF();
        runs.push_back(run);
    });
    auto *alignBox = new QComboBox(&dialog);
    alignBox->addItems({ QStringLiteral("Left"), QStringLiteral("Center"), QStringLiteral("Right") });
    alignBox->setCurrentIndex(int(record->alignment));
    form->addRow(QStringLiteral("Align"), alignBox);
    auto *boxed = new QCheckBox(QStringLiteral("Paragraph box"), &dialog);
    boxed->setChecked(record->frame.has_value());
    form->addRow(QString(), boxed);
    auto *boxWidth = new QDoubleSpinBox(&dialog);
    boxWidth->setRange(4, 30000);
    boxWidth->setDecimals(0);
    boxWidth->setValue(record->frame ? record->frame->width() : 400);
    boxWidth->setEnabled(record->frame.has_value());
    form->addRow(QStringLiteral("Box width"), boxWidth);
    connect(boxed, &QCheckBox::toggled, boxWidth, &QWidget::setEnabled);
    // The picker previews as it is moved, and cancelling it puts the draft back the way it was.
    connect(colorButton, &QPushButton::clicked, &dialog, [&] {
        const QColor before = chosen;
        QColorDialog picker(chosen, &dialog);
        picker.setWindowTitle(QStringLiteral("Text Color"));
        connect(&picker, &QColorDialog::currentColorChanged, &dialog, [&](const QColor &picked) {
            if (!picked.isValid())
                return;
            chosen = picked;
            colorButton->setStyleSheet(QStringLiteral("background: %1").arg(chosen.name()));
            preview();
        });
        if (picker.exec() != QDialog::Accepted) {
            chosen = before;
            colorButton->setStyleSheet(QStringLiteral("background: %1").arg(chosen.name()));
            preview();
            return;
        }
        chosen = picker.currentColor();
        colorButton->setStyleSheet(QStringLiteral("background: %1").arg(chosen.name()));
        preview();
    });
    connect(text, &QPlainTextEdit::textChanged, &dialog, [&] { preview(); });
    connect(size, &QDoubleSpinBox::valueChanged, &dialog, [&](double) { preview(); });
    connect(alignBox, &QComboBox::currentIndexChanged, &dialog, [&](int) { preview(); });
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
    form->addRow(buttons);
    connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    if (dialog.exec() != QDialog::Accepted) {
        // A preview was showing the draft on the canvas: put the pixels back.
        clearTextPreview();
        return false;
    }

    const QString content = text->toPlainText();
    if (content.trimmed().isEmpty()) {
        clearTextPreview();
        return false;
    }
    m_textSize = size->value();
    record->text = content;
    record->pointSize = size->value();
    record->fontFamily = chosenFont.family();
    record->color = chosen;
    record->alignment = comp::TextAlign(alignBox->currentIndex());
    // The selections that were styled are applied to the string as it stands now; a string edited
    // after a selection was made can shift them, which the layer's own style does not.
    record->runs = runs;
    for (const comp::TextRun &run : record->runs)
        comp::applyTextRun(*record, run.start, run.length, run);
    if (boxed->isChecked())
        record->frame = QSizeF(boxWidth->value(), std::max(record->frame ? record->frame->height() : 0.0, 0.0));
    else
        record->frame.reset();
    return true;
}

void MainWindow::placeText(const QPointF &documentPoint)
{
    if (!doc().hasProject)
        return;

    // Clicking a text layer with the Type tool edits it rather than stacking another one on top.
    const std::optional<QUuid> under = comp::layerAtPoint(doc().project, documentPoint);
    if (under) {
        const int at = comp::layerIndex(doc().project.manifest).value(*under, -1);
        if (at >= 0 && doc().project.manifest.layers[at].text) {
            // Clicking a text layer with the Type tool types into it in the canvas.
            beginTextEditing(*under, documentPoint);
            return;
        }
    }

    comp::TextLayerRecord record;
    record.color = m_brush.color;
    record.pointSize = m_textSize;
    record.text = QStringLiteral("Text");
    if (!askTextRecord(&record))
        return;
    if (record.frame) {
        // The box needs a height too: two lines of the text at its own size.
        QFontMetricsF metrics(comp::textSettingsFor(record).font);
        record.frame = QSizeF(record.frame->width(), std::max(8.0, metrics.height() * 2));
    }

    const QImage drawn = comp::renderTextLayer(record);
    if (drawn.isNull())
        return;

    comp::LayerRecord &layer = comp::addRasterLayer(doc().project, record.text.left(24), drawn, documentPoint);
    const QUuid id = layer.id;
    doc().project.manifest.layers[comp::layerIndex(doc().project.manifest).value(id, 0)].text = record;
    doc().activeLayerID = id;
    doc().project.manifest.activeLayerID = id;
    doc().history->push(doc().project, QStringLiteral("Type"));
    doc().dirty = true;
    rebuildComposite();
    populateLayers();
    updateTitle();
    updateActions();
}

void MainWindow::beginTextEditing(const QUuid &layerID, const QPointF &documentPoint)
{
    const int at = comp::layerIndex(doc().project.manifest).value(layerID, -1);
    if (at < 0 || !doc().project.manifest.layers.at(at).text)
        return;
    const comp::LayerRecord &layer = doc().project.manifest.layers.at(at);
    m_textEditing = true;
    m_textEditLayer = layerID;
    m_textDraft = *layer.text;
    m_textEditRecord = *layer.text;
    m_textEditOriginal = doc().project.images.value(layerID);
    // The click lands in the layer's own grid, which is where the text is laid out.
    QPointF local = documentPoint;
    bool invertible = false;
    const QTransform inverse = layer.transform.localToDocument().inverted(&invertible);
    if (invertible)
        local = inverse.map(documentPoint);
    m_textCaret = comp::textCaretIndexFor(m_textDraft, local);
    showTextCaret();
    statusBar()->showMessage(QStringLiteral("Typing: Return keeps it, Escape puts it back."), 4000);
}

void MainWindow::showTextCaret()
{
    const int at = comp::layerIndex(doc().project.manifest).value(m_textEditLayer, -1);
    if (at < 0)
        return;
    m_canvas->setTextCaret(doc().project.manifest.layers.at(at).transform.localToDocument().map(
                               comp::textCaretPointFor(m_textDraft, m_textCaret)),
                           true);
}

void MainWindow::refreshTextEdit()
{
    const int at = comp::layerIndex(doc().project.manifest).value(m_textEditLayer, -1);
    if (at < 0)
        return;
    comp::LayerRecord &layer = doc().project.manifest.layers[at];
    layer.text = m_textDraft;
    const QImage drawn = comp::renderTextLayer(m_textDraft);
    if (drawn.isNull())
        return;
    // The drawing follows the string, and the layer stays where it sits.
    layer.transform.size = QSizeF(std::max(1, drawn.width()), std::max(1, drawn.height()));
    doc().project.images[m_textEditLayer] = drawn;
    // Editing the pixels ends any shape the layer was.
    doc().project.shapeHashes.remove(m_textEditLayer);
    showTextCaret();
    rebuildComposite();
}

void MainWindow::textEditInsert(const QString &text)
{
    if (!m_textEditing || text.isEmpty())
        return;
    // Typing over words a double click picked out replaces them, as it does in the original.
    if (m_textSelectEnd > m_textSelectStart) {
        for (int at = m_textSelectEnd; at > m_textSelectStart; --at)
            comp::deleteCharacterBeforeCaret(m_textDraft, at);
        m_textCaret = m_textSelectStart;
        m_textSelectStart = m_textSelectEnd = -1;
    }
    m_textCaret = comp::insertTextAt(m_textDraft, m_textCaret, text);
    refreshTextEdit();
}

void MainWindow::textEditBackspace()
{
    if (!m_textEditing)
        return;
    // Picked out words go in one press rather than one character at a time.
    if (m_textSelectEnd > m_textSelectStart) {
        for (int at = m_textSelectEnd; at > m_textSelectStart; --at)
            m_textCaret = comp::deleteCharacterBeforeCaret(m_textDraft, at);
        m_textCaret = m_textSelectStart;
        m_textSelectStart = m_textSelectEnd = -1;
        refreshTextEdit();
        return;
    }
    m_textCaret = comp::deleteCharacterBeforeCaret(m_textDraft, m_textCaret);
    refreshTextEdit();
}

void MainWindow::textEditSelectWord()
{
    if (!m_textEditing)
        return;
    const QString &text = m_textDraft.text;
    const auto isWordCharacter = [](QChar character) {
        return !character.isSpace() && QStringLiteral(".,;:!?()[]{}\"'，。；：！？、").indexOf(character) < 0;
    };
    int start = std::clamp(m_textCaret, 0, int(text.size()));
    int end = start;
    while (start > 0 && isWordCharacter(text.at(start - 1)))
        --start;
    while (end < text.size() && isWordCharacter(text.at(end)))
        ++end;
    // A click in the middle of a word keeps the whole word; a click on a gap has nothing to pick.
    m_textSelectStart = start;
    m_textSelectEnd = end > start ? end : -1;
    if (m_textSelectEnd < 0)
        m_textSelectStart = -1;
    updateTextSelection();
}

void MainWindow::updateTextSelection()
{
    if (!m_textEditing || m_textSelectEnd <= m_textSelectStart) {
        m_canvas->setTextSelection(QRectF());
        return;
    }
    const int at = comp::layerIndex(doc().project.manifest).value(m_textEditLayer, -1);
    if (at < 0) {
        m_canvas->setTextSelection(QRectF());
        return;
    }
    const comp::LayerRecord &layer = doc().project.manifest.layers.at(at);
    const QTransform toDocument = layer.transform.localToDocument();
    const QPointF left = toDocument.map(comp::textCaretPointFor(m_textDraft, m_textSelectStart));
    const QPointF right = toDocument.map(comp::textCaretPointFor(m_textDraft, m_textSelectEnd));
    // The highlight covers the glyphs, so it reaches up from the baseline by a little more than the
    // text's size; the caret sits on the same baseline.
    const double size = std::max(1.0, m_textDraft.pointSize);
    m_canvas->setTextSelection(QRectF(QPointF(std::min(left.x(), right.x()), left.y() - size),
                                      QPointF(std::max(left.x(), right.x()), left.y() + size * 0.25))
                                   .normalized());
}

void MainWindow::textEditSetCaret(int index)
{
    if (!m_textEditing)
        return;
    m_textCaret = std::clamp(index, 0, int(m_textDraft.text.size()));
    // A new caret drops whatever a double click had picked out.
    m_textSelectStart = m_textSelectEnd = -1;
    showTextCaret();
    updateTextSelection();
}

void MainWindow::textEditCommit()
{
    if (!m_textEditing)
        return;
    m_textEditing = false;
    m_canvas->setTextCaret(QPointF(), false);
    // The draft is already the layer's, so the edit is one step of history.
    doc().history->push(doc().project, QStringLiteral("Edit Text"));
    doc().dirty = true;
    populateLayers();
    updateTitle();
    updateActions();
    statusBar()->showMessage(QStringLiteral("Text edited."), 3000);
}

void MainWindow::textEditCancel()
{
    if (!m_textEditing)
        return;
    const int at = comp::layerIndex(doc().project.manifest).value(m_textEditLayer, -1);
    if (at >= 0) {
        comp::LayerRecord &layer = doc().project.manifest.layers[at];
        layer.text = m_textEditRecord;
        if (!m_textEditOriginal.isNull())
            doc().project.images[m_textEditLayer] = m_textEditOriginal;
    }
    m_textEditing = false;
    m_canvas->setTextCaret(QPointF(), false);
    rebuildComposite();
    populateLayers();
    statusBar()->showMessage(QStringLiteral("Text edit put back."), 3000);
}

void MainWindow::keyPressEvent(QKeyEvent *event)
{
    // While a text layer is being edited in the canvas, the keys are the text's.
    if (m_textEditing) {
        const int key = event->key();
        // Shift+Return starts a new paragraph; Return on its own keeps the edit, which is how the
        // original's typing on the canvas behaves.
        if ((key == Qt::Key_Return || key == Qt::Key_Enter)
            && (event->modifiers() & Qt::ShiftModifier) != 0) {
            textEditInsert(QStringLiteral("\n"));
            event->accept();
            return;
        }
        if (key == Qt::Key_Return || key == Qt::Key_Enter) {
            textEditCommit();
            event->accept();
            return;
        }
        if (key == Qt::Key_Escape) {
            textEditCancel();
            event->accept();
            return;
        }
        if (key == Qt::Key_Backspace) {
            textEditBackspace();
            event->accept();
            return;
        }
        if (!(event->modifiers() & (Qt::ControlModifier | Qt::AltModifier | Qt::MetaModifier))
            && !event->text().isEmpty() && event->text().at(0).isPrint()) {
            textEditInsert(event->text());
            event->accept();
            return;
        }
    }
    QMainWindow::keyPressEvent(event);
}

void MainWindow::editTextCommand(const QUuid &layerID)
{
    if (!doc().hasProject)
        return;
    QUuid id = layerID;
    if (id.isNull()) {
        const int index = activeLayerIndex();
        if (index < 0)
            return;
        id = doc().project.manifest.layers[index].id;
    }
    const int at = comp::layerIndex(doc().project.manifest).value(id, -1);
    if (at < 0)
        return;
    comp::TextLayerRecord record = doc().project.manifest.layers[at].text.value_or(comp::TextLayerRecord());
    if (!doc().project.manifest.layers[at].text) {
        statusBar()->showMessage(QStringLiteral("That layer is not text."), 3000);
        return;
    }
    if (!askTextRecord(&record, id))
        return;
    applyTextEdit(id, record);
}

void MainWindow::applyTextEdit(const QUuid &layerID, const comp::TextLayerRecord &record)
{
    const int at = comp::layerIndex(doc().project.manifest).value(layerID, -1);
    if (at < 0 || !doc().project.manifest.layers[at].text)
        return;
    // The draft is being committed, so whatever the previews had put aside is no longer wanted.
    m_textPreviewOriginals.clear();
    doc().project.manifest.layers[at].text = record;
    if (!comp::refreshTextLayer(doc().project, layerID))
        return;
    doc().history->push(doc().project, QStringLiteral("Edit Text"));
    doc().dirty = true;
    rebuildComposite();
    populateLayers();
    updateTitle();
    updateActions();
    statusBar()->showMessage(QStringLiteral("Text updated."), 3000);
}

void MainWindow::refreshSelectionOutline()
{
    if (!doc().hasProject || !doc().selection.isActive()) {
        m_canvas->clearSelectionOutline();
        return;
    }
    // The real outline when the trace can follow it, the bounding box when it is too detailed.
    bool tooDetailed = false;
    const QVector<QPolygonF> loops = comp::outlineLoops(doc().selection.coverage(), &tooDetailed);
    if (!loops.isEmpty())
        m_canvas->setSelectionLoops(loops);
    else
        m_canvas->setSelectionOutline(doc().selection.bounds());
}

void MainWindow::applyShape(const QRectF &rect)
{
    const int index = activeLayerIndex();
    if (index < 0) {
        statusBar()->showMessage(QStringLiteral("Select a layer to draw on."), 3000);
        return;
    }
    const comp::LayerRecord &layer = doc().project.manifest.layers[index];
    auto found = doc().project.images.find(layer.id);
    if (found == doc().project.images.end()) {
        statusBar()->showMessage(QStringLiteral("That layer has no pixels to draw on."), 3000);
        return;
    }
    QImage &pixels = *found;
    if (pixels.format() != QImage::Format_RGBA8888)
        pixels = pixels.convertToFormat(QImage::Format_RGBA8888);

    bool invertible = false;
    const QTransform inverse = layer.transform.localToDocument().inverted(&invertible);
    QRectF local = rect;
    if (invertible) {
        // The drag is in document pixels; the layer works in its own grid.
        local = inverse.mapRect(rect);
    }

    QImage limit;
    if (doc().selection.isActive()) {
        limit = QImage(pixels.size(), QImage::Format_Grayscale8);
        limit.fill(0);
        QPainter painter(&limit);
        if (invertible) {
            painter.setTransform(inverse);
            painter.drawImage(0, 0, doc().selection.coverage());
        }
        painter.end();
    }

    // A radius turns the rectangle into a rounded one; an ellipse takes no radius at all.
    comp::ShapeKind kind = m_shapeLine ? comp::ShapeKind::Line
        : (m_shapeEllipse ? comp::ShapeKind::Ellipse
                          : (m_shapeCornerRadius > 0 ? comp::ShapeKind::RoundedRectangle
                                                     : comp::ShapeKind::Rectangle));
    // The canvas decides how to paint it: a Fill comes out as the very same pixels fillShape gave
    // before the choice existed, while a Stroke or both add the outline the tool bar asks for.
    m_canvas->drawShape(pixels, local, kind, m_brush.color, limit.isNull() ? nullptr : &limit,
                        m_shapeCornerRadius, m_shapeSmoothing);
    // The layer stays the shape it was drawn as, so scaling it draws the shape again with its corner
    // radius kept rather than stretching it. Editing the pixels some other way ends that.
    {
        const int at = activeLayerIndex();
        if (at >= 0) {
            comp::LayerRecord &record = doc().project.manifest.layers[at];
            comp::ShapeStyle style;
            style.kind = kind;
            style.color = m_brush.color;
            style.cornerRadius = m_shapeCornerRadius;
            style.smoothing = m_shapeSmoothing;
            record.shape = style;
            doc().project.shapeHashes.insert(record.id, comp::shapeImageHash(pixels));
        }
    }
    doc().history->push(doc().project, QStringLiteral("Shape"));
    doc().dirty = true;
    rebuildComposite();
    updateTitle();
    updateActions();
}

void MainWindow::updateHealPreview()
{
    // Show where the brush has been, without touching the layer itself yet.
    if (m_flattened.isNull())
        return;
    QImage preview = m_flattened.copy();
    QPainter painter(&preview);
    painter.setCompositionMode(QPainter::CompositionMode_SourceOver);
    QImage tinted(m_healCoverage.size(), QImage::Format_ARGB32_Premultiplied);
    tinted.fill(Qt::transparent);
    QPainter tintPainter(&tinted);
    tintPainter.drawImage(0, 0, m_healCoverage);
    tintPainter.end();
    painter.setOpacity(0.35);
    painter.drawImage(0, 0, tinted);
    painter.end();
    m_canvas->setDocument(preview, QSize(doc().project.manifest.width, doc().project.manifest.height));
}

void MainWindow::canvasSizeCommand()
{
    if (!doc().hasProject)
        return;
    bool ok = false;
    const int width = QInputDialog::getInt(this, QStringLiteral("Canvas Size"), QStringLiteral("Width"),
                                           doc().project.manifest.width, 1, 30'000, 1, &ok);
    if (!ok)
        return;
    const int height = QInputDialog::getInt(this, QStringLiteral("Canvas Size"), QStringLiteral("Height"),
                                            doc().project.manifest.height, 1, 30'000, 1, &ok);
    if (!ok)
        return;
    // The content stays anchored top-left, as Photoshop does when nothing else is chosen.
    QString reason;
    const comp::Project before = doc().project;
    if (!comp::resizeCanvas(doc().project, QSize(width, height), QPoint(0, 0), &reason)) {
        doc().project = before;
        showError(QStringLiteral("Canvas Size"), reason);
        return;
    }
    doc().history->push(doc().project, QStringLiteral("Canvas Size"));
    doc().dirty = true;
    rebuildComposite();
    updateTitle();
    updateActions();
}

void MainWindow::imageSizeCommand()
{
    if (!doc().hasProject)
        return;
    bool ok = false;
    const int width = QInputDialog::getInt(this, QStringLiteral("Image Size"), QStringLiteral("Width"),
                                           doc().project.manifest.width, 1, 30'000, 1, &ok);
    if (!ok)
        return;
    const int height = QInputDialog::getInt(this, QStringLiteral("Image Size"), QStringLiteral("Height"),
                                            doc().project.manifest.height, 1, 30'000, 1, &ok);
    if (!ok)
        return;
    QString reason;
    const comp::Project before = doc().project;
    if (!comp::resizeImage(doc().project, QSize(width, height), &reason)) {
        doc().project = before;
        showError(QStringLiteral("Image Size"), reason);
        return;
    }
    doc().history->push(doc().project, QStringLiteral("Image Size"));
    doc().dirty = true;
    m_canvas->clearSelectionOutline();
    rebuildComposite();
    updateTitle();
    updateActions();
}

void MainWindow::cropToSelection()
{
    if (!doc().hasProject || !doc().selection.isActive()) {
        statusBar()->showMessage(QStringLiteral("Make a selection to crop to."), 3000);
        return;
    }
    const QRect bounds = doc().selection.bounds();
    QString reason;
    const comp::Project before = doc().project;
    if (!comp::cropCanvas(doc().project, bounds, &reason)) {
        doc().project = before;
        showError(QStringLiteral("Crop"), reason);
        return;
    }
    doc().history->push(doc().project, QStringLiteral("Crop"));
    doc().selection = comp::Selection::none();
    m_canvas->clearSelectionOutline();
    doc().dirty = true;
    rebuildComposite();
    updateTitle();
    updateActions();
}

void MainWindow::flipCanvasCommand(bool horizontal)
{
    if (!doc().hasProject)
        return;
    comp::flipCanvas(doc().project, horizontal);
    doc().history->push(doc().project, horizontal ? QStringLiteral("Flip Canvas Horizontal")
                                          : QStringLiteral("Flip Canvas Vertical"));
    doc().selection = comp::Selection::none();
    m_canvas->clearSelectionOutline();
    doc().dirty = true;
    rebuildComposite();
    updateTitle();
    updateActions();
}

void MainWindow::flipLayerCommand(bool horizontal)
{
    const int index = activeLayerIndex();
    if (index < 0) {
        statusBar()->showMessage(QStringLiteral("Select a layer first."), 3000);
        return;
    }
    comp::LayerRecord &layer = doc().project.manifest.layers[index];
    auto found = doc().project.images.find(layer.id);
    if (found == doc().project.images.end()) {
        statusBar()->showMessage(QStringLiteral("That layer has no pixels to flip."), 3000);
        return;
    }
    // Both depths turn with the layer: a 16-bit layer is one picture, not two.
    comp::flipLayerPixels(doc().project, layer.id, horizontal);
    doc().history->push(doc().project, horizontal ? QStringLiteral("Flip Layer Horizontal")
                                          : QStringLiteral("Flip Layer Vertical"));
    doc().dirty = true;
    rebuildComposite();
    updateTitle();
    updateActions();
}

void MainWindow::transformLayerCommand()
{
    const int index = activeLayerIndex();
    if (index < 0) {
        statusBar()->showMessage(QStringLiteral("Select a layer first."), 3000);
        return;
    }
    comp::LayerRecord &layer = doc().project.manifest.layers[index];

    QDialog dialog(this);
    dialog.setWindowTitle(QStringLiteral("Transform Layer"));
    auto *form = new QFormLayout(&dialog);
    const auto addSpin = [&](const QString &label, double value, double low, double high, int decimals) {
        auto *box = new QDoubleSpinBox(&dialog);
        box->setRange(low, high);
        box->setDecimals(decimals);
        box->setValue(value);
        form->addRow(label, box);
        return box;
    };
    auto *x = addSpin(QStringLiteral("X"), layer.transform.origin.x(), -1'000'000, 1'000'000, 1);
    auto *y = addSpin(QStringLiteral("Y"), layer.transform.origin.y(), -1'000'000, 1'000'000, 1);
    auto *w = addSpin(QStringLiteral("Width"), layer.transform.size.width(), 1, 300'000, 1);
    auto *h = addSpin(QStringLiteral("Height"), layer.transform.size.height(), 1, 300'000, 1);
    auto *angle = addSpin(QStringLiteral("Angle"), layer.transform.rotation, -360, 360, 1);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
    form->addRow(buttons);
    connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    if (dialog.exec() != QDialog::Accepted)
        return;

    layer.transform.origin = QPointF(x->value(), y->value());
    layer.transform.size = QSizeF(w->value(), h->value());
    layer.transform.rotation = angle->value();
    doc().history->push(doc().project, QStringLiteral("Transform Layer"));
    doc().dirty = true;
    rebuildComposite();
    updateTitle();
    updateActions();
}

void MainWindow::distortLayerCommand()
{
    if (!doc().hasProject)
        return;
    // The canvas owns one set of corners, so a warp already running is kept before a new one starts.
    if (m_distortActive)
        commitDistort();
    const int index = activeLayerIndex();
    if (index < 0) {
        statusBar()->showMessage(QStringLiteral("Select a layer to distort."), 3000);
        return;
    }
    const comp::LayerRecord &layer = doc().project.manifest.layers[index];
    const QImage pixels = doc().project.images.value(layer.id);
    if (layer.isGroup || pixels.isNull()) {
        statusBar()->showMessage(QStringLiteral("That layer has no pixels to distort."), 3000);
        return;
    }
    // The quad has to live in the picture's own frame: `applyFreeTransform` reads corners with the
    // untouched picture covering (0, 0) to its own size, and the canvas draws the warp anchored at
    // the document's origin. A document-space box — where the layer sits in the document — would put
    // the quad outside that frame and the warp would sample nothing.
    m_distortLayerID = layer.id;
    m_distortSource = pixels;
    m_distortActive = true;
    m_canvas->beginDistort(pixels, QRectF(QPointF(0, 0), QSizeF(pixels.size())));
    m_canvas->setFocus();
    updateActions();
    statusBar()->showMessage(QStringLiteral("Drag the corners, then press Return to keep the warp or "
                                            "Escape to drop it."),
                             5000);
}

void MainWindow::commitDistort()
{
    if (!m_distortActive)
        return;
    // The warp is computed from the pixels as they were when the drag started, so the corners are
    // read once and nothing compounds.
    const QImage warped = comp::applyFreeTransform(m_distortSource, m_canvas->distortCorners());
    const QUuid layerID = m_distortLayerID;
    m_distortActive = false;
    m_distortLayerID = QUuid();
    m_distortSource = QImage();
    m_canvas->endDistort();
    auto found = doc().project.images.find(layerID);
    if (warped.isNull() || found == doc().project.images.end()) {
        // A quad with no area describes no warp, so nothing is written and nothing is recorded.
        updateActions();
        statusBar()->showMessage(QStringLiteral("That warp has no area to keep."), 3000);
        return;
    }
    *found = warped.convertToFormat(QImage::Format_RGBA8888);
    doc().history->push(doc().project, QStringLiteral("Distort"));
    doc().dirty = true;
    rebuildComposite();
    populateLayers();
    updateTitle();
    updateActions();
    statusBar()->showMessage(QStringLiteral("The layer is distorted."), 3000);
}

void MainWindow::cancelDistort()
{
    if (!m_distortActive)
        return;
    // Dropping a warp touches no pixels and records no step: the canvas simply stops drawing it.
    m_distortActive = false;
    m_distortLayerID = QUuid();
    m_distortSource = QImage();
    m_canvas->endDistort();
    updateActions();
    statusBar()->showMessage(QStringLiteral("The warp was dropped."), 3000);
}

void MainWindow::importImagesCommand()
{
    if (!doc().hasProject) {
        statusBar()->showMessage(QStringLiteral("Open a project first."), 3000);
        return;
    }
    const QStringList paths = QFileDialog::getOpenFileNames(
        this, QStringLiteral("Import Images"), QString(),
        QStringLiteral("Images (*.png *.jpg *.jpeg *.bmp *.tif *.tiff *.webp *.gif "
                             "*.dng *.cr2 *.cr3 *.nef *.arw *.raf *.orf *.rw2 *.pef *.srw *.raw *.iiq)"));
    if (paths.isEmpty())
        return;
    const comp::Project before = doc().project;
    QStringList failures;
    int added = 0;
    for (const QString &path : paths) {
        if (comp::isRawFile(path)) {
            // A raw is developed before it becomes a layer: the file holds what the sensor saw, and
            // the sheet below is where that latitude is spent.
            QString rawError;
            const auto info = comp::readRawInfo(path, &rawError);
            if (!info || !info->canDecode) {
                failures.append(QStringLiteral("%1: %2").arg(QFileInfo(path).fileName(),
                                                            info ? info->problem : rawError));
                continue;
            }
            RawDevelopDialog sheet(path, *info, this);
            if (sheet.exec() != QDialog::Accepted)
                continue;
            const bool wide = sheet.sixteenBit();
            QString developError;
            const auto developed = comp::developRaw(path, sheet.settings(), wide, &developError);
            if (!developed) {
                failures.append(QStringLiteral("%1: %2").arg(QFileInfo(path).fileName(), developError));
                continue;
            }
            comp::LayerRecord &layer = comp::addRasterLayer(
                doc().project, QFileInfo(path).completeBaseName(),
                wide ? comp::ditheredFromDeep(*developed) : *developed, QPointF(0, 0));
            if (wide)
                doc().project.deep.insert(layer.id, comp::canonicalDeep(*developed));
            ++added;
            continue;
        }
        QString reason;
        if (comp::addImageLayer(doc().project, path, &reason)) {
            ++added;
        } else {
            failures.append(QStringLiteral("%1: %2").arg(QFileInfo(path).fileName(), reason));
        }
    }
    if (added == 0) {
        doc().project = before;
        // Nothing added and nothing wrong means every sheet was cancelled, which needs no message.
        if (!failures.isEmpty())
            showError(QStringLiteral("Import Images"), failures.join(QStringLiteral("\n")));
        return;
    }
    doc().activeLayerID = doc().project.manifest.layers.last().id;
    doc().project.manifest.activeLayerID = doc().activeLayerID;
    doc().history->push(doc().project, added > 1 ? QStringLiteral("Import Images") : QStringLiteral("Import Image"));
    doc().dirty = true;
    rebuildComposite();
    populateLayers();
    updateTitle();
    updateActions();
    if (!failures.isEmpty())
        QMessageBox::information(this, QStringLiteral("Import Images"),
                                 failures.join(QStringLiteral("\n")));
}

void MainWindow::blurMaskCommand()
{
    const int index = activeLayerIndex();
    if (index < 0)
        return;
    bool accepted = false;
    const double radius = QInputDialog::getDouble(this, QStringLiteral("Blur Mask"),
                                                  QStringLiteral("Radius (pixels):"), 4.0, 0.1, 100.0, 1,
                                                  &accepted);
    if (!accepted)
        return;
    const comp::Project before = doc().project;
    QString reason;
    if (!comp::blurMask(doc().project, doc().project.manifest.layers[index].id, radius, &reason)) {
        doc().project = before;
        showError(QStringLiteral("Blur Mask"), reason);
        return;
    }
    doc().history->push(doc().project, QStringLiteral("Blur Mask"));
    doc().dirty = true;
    rebuildComposite();
    updateTitle();
    updateActions();
}

void MainWindow::selectMaskCommand()
{
    const int index = activeLayerIndex();
    if (index < 0)
        return;
    const std::optional<comp::Selection> selection =
        comp::selectionFromMask(doc().project, doc().project.manifest.layers[index].id);
    if (!selection) {
        statusBar()->showMessage(QStringLiteral("That layer has no mask to select."), 3000);
        return;
    }
    doc().selection = *selection;
    refreshSelectionOutline();
    updateStatus();
    updateActions();
}

void MainWindow::toggleMaskAloneCommand()
{
    if (!doc().hasProject)
        return;
    const int index = activeLayerIndex();
    if (index < 0)
        return;
    const QUuid id = doc().project.manifest.layers[index].id;
    if (m_maskAlone && m_maskAloneLayer == id) {
        m_maskAlone = false;
        m_maskAloneLayer = QUuid();
    } else if (comp::hasMask(doc().project, id)) {
        m_maskAlone = true;
        m_maskAloneLayer = id;
    } else {
        statusBar()->showMessage(QStringLiteral("That layer has no mask to show."), 3000);
        return;
    }
    rebuildComposite();
    updateActions();
}

QColor MainWindow::canvasColorAt(const QPoint &documentPoint) const
{
    if (m_flattened.isNull() || documentPoint.x() < 0 || documentPoint.y() < 0
        || documentPoint.x() >= m_flattened.width() || documentPoint.y() >= m_flattened.height())
        return QColor();
    return m_flattened.pixelColor(documentPoint);
}
bool MainWindow::viewsMaskAlone() const
{
    return m_maskAlone;
}

QString MainWindow::maskAloneDescription() const
{
    if (!m_maskAlone)
        return QStringLiteral("off");
    const auto index = comp::layerIndex(doc().project.manifest);
    const int at = index.value(m_maskAloneLayer, -1);
    return at >= 0 ? doc().project.manifest.layers[at].name : QStringLiteral("off");
}
void MainWindow::maskLinkCommand()
{
    const int index = activeLayerIndex();
    if (index < 0)
        return;
    comp::LayerRecord &layer = doc().project.manifest.layers[index];
    if (layer.maskFile.isEmpty()) {
        statusBar()->showMessage(QStringLiteral("That layer has no mask to link."), 3000);
        return;
    }
    const comp::Project before = doc().project;
    if (!comp::setMaskLinked(doc().project, layer.id, !layer.maskLinked)) {
        doc().project = before;
        return;
    }
    doc().history->push(doc().project, layer.maskLinked ? QStringLiteral("Link Mask")
                                                        : QStringLiteral("Unlink Mask"));
    doc().dirty = true;
    rebuildComposite();
    populateLayers();
    updateTitle();
    updateActions();
}
void MainWindow::maskCommand(int which){
    const int index = activeLayerIndex();
    if (index < 0) {
        statusBar()->showMessage(QStringLiteral("Select a layer first."), 3000);
        return;
    }
    const QUuid id = doc().project.manifest.layers[index].id;
    const comp::Project before = doc().project;
    QString reason;
    bool ok = false;
    const QString name = which == 0 ? QStringLiteral("Add Layer Mask")
        : which == 1                ? QStringLiteral("Add Mask from Selection")
        : which == 2                ? QStringLiteral("Delete Layer Mask")
        : which == 3                ? QStringLiteral("Invert Mask")
                                    : QStringLiteral("Apply Mask");
    switch (which) {
    case 0: ok = comp::addMask(doc().project, id, false, nullptr, &reason); break;
    case 1: ok = comp::addMask(doc().project, id, true, &doc().selection, &reason); break;
    case 2: ok = comp::deleteMask(doc().project, id); break;
    case 3: ok = comp::invertMask(doc().project, id); break;
    default: ok = comp::applyMask(doc().project, id); break;
    }
    if (!ok) {
        doc().project = before;
        showError(name, reason.isEmpty() ? QStringLiteral("That layer has no mask to work on.") : reason);
        return;
    }
    // Deleting the mask takes the mask view with it: there is nothing left to show.
    if (which == 2 && m_maskAlone && m_maskAloneLayer == id) {
        m_maskAlone = false;
        m_maskAloneLayer = QUuid();
    }
    doc().history->push(doc().project, name);
    doc().dirty = true;
    rebuildComposite();
    populateLayers();
    updateTitle();
    updateActions();
}

void MainWindow::showLayerMenu(const QPoint &position)
{
    if (!doc().hasProject)
        return;
    QMenu menu(this);
    menu.addAction(QStringLiteral("New Layer"), this, [this] { newLayerCommand(); });
    menu.addAction(QStringLiteral("Duplicate Layer"), this, [this] { duplicateLayerCommand(); });
    menu.addAction(QStringLiteral("Rename Layer…"), this, [this] { renameLayerCommand(); });
    menu.addAction(QStringLiteral("Delete Layer"), this, [this] { deleteLayerCommand(); });
    menu.addSeparator();
    menu.addAction(QStringLiteral("Merge Down"), this, [this] { mergeDownCommand(); });
    menu.exec(position);
}

void MainWindow::newLayerCommand()
{
    if (!doc().hasProject)
        return;
    const QUuid parent = activeLayerIndex() >= 0 && doc().project.manifest.layers[activeLayerIndex()].isGroup
        ? doc().project.manifest.layers[activeLayerIndex()].id
        : QUuid();
    // The id, not a reference: the layer list can move when the vector grows.
    const QUuid created = comp::addBlankLayer(doc().project, QStringLiteral("Layer"), parent).id;
    doc().activeLayerID = created;
    doc().project.manifest.activeLayerID = created;
    doc().history->push(doc().project, QStringLiteral("New Layer"));
    doc().dirty = true;
    rebuildComposite();
    populateLayers();
    updateTitle();
    updateActions();
}

void MainWindow::duplicateLayerCommand()
{
    const int index = activeLayerIndex();
    if (index < 0) {
        statusBar()->showMessage(QStringLiteral("Select a layer first."), 3000);
        return;
    }
    const QUuid copy = comp::duplicateLayer(doc().project, doc().project.manifest.layers[index].id);
    if (!copy.isNull()) {
        doc().activeLayerID = copy;
        doc().project.manifest.activeLayerID = copy;
    }
    doc().history->push(doc().project, QStringLiteral("Duplicate Layer"));
    doc().dirty = true;
    rebuildComposite();
    populateLayers();
    updateTitle();
    updateActions();
}

void MainWindow::deleteLayerCommand()
{
    const int index = activeLayerIndex();
    if (index < 0) {
        statusBar()->showMessage(QStringLiteral("Select a layer first."), 3000);
        return;
    }
    if (doc().project.manifest.layers.size() <= 1) {
        statusBar()->showMessage(QStringLiteral("A document needs at least one layer."), 3000);
        return;
    }
    comp::deleteLayer(doc().project, doc().project.manifest.layers[index].id);
    doc().activeLayerID = doc().project.manifest.activeLayerID;
    doc().history->push(doc().project, QStringLiteral("Delete Layer"));
    doc().dirty = true;
    rebuildComposite();
    populateLayers();
    updateTitle();
    updateActions();
}

void MainWindow::renameLayerCommand()
{
    const int index = activeLayerIndex();
    if (index < 0)
        return;
    bool ok = false;
    const QString name = QInputDialog::getText(this, QStringLiteral("Rename Layer"), QStringLiteral("Name"),
                                               QLineEdit::Normal, doc().project.manifest.layers[index].name, &ok);
    if (!ok || name.trimmed().isEmpty())
        return;
    comp::renameLayer(doc().project, doc().project.manifest.layers[index].id, name);
    doc().history->push(doc().project, QStringLiteral("Rename Layer"));
    doc().dirty = true;
    populateLayers();
    updateTitle();
    updateActions();
}

void MainWindow::setTransformAutoSelect(bool on)
{
    m_transformAutoSelect = on;
}

bool MainWindow::transformAutoSelect() const
{
    return m_transformAutoSelect;
}

QImage MainWindow::activeLayerPixels() const
{
    if (m_documents.empty() || !doc().hasProject)
        return QImage();
    const int index = activeLayerIndex();
    if (index < 0)
        return QImage();
    return doc().project.images.value(doc().project.manifest.layers[index].id);
}
std::optional<comp::TextLayerRecord> MainWindow::activeLayerTextRecord() const
{
    if (m_documents.empty() || !doc().hasProject)
        return std::nullopt;
    const int index = activeLayerIndex();
    if (index < 0)
        return std::nullopt;
    return doc().project.manifest.layers[index].text;
}
QPointF MainWindow::activeLayerOrigin() const
{
    if (m_documents.empty() || !doc().hasProject)
        return QPointF();
    const int index = activeLayerIndex();
    return index >= 0 ? doc().project.manifest.layers[index].transform.origin : QPointF();
}
QString MainWindow::activeLayerName() const
{
    if (m_documents.empty() || !doc().hasProject)
        return QString();
    const int index = activeLayerIndex();
    return index >= 0 ? doc().project.manifest.layers[index].name : QString();
}

QString MainWindow::pickLayerAtPoint(const QPointF &point)
{
    if (m_documents.empty() || !doc().hasProject)
        return QString();
    if (!m_transformAutoSelect)
        return activeLayerName();
    const auto picked = comp::layerAtPoint(doc().project, point);
    if (!picked)
        return activeLayerName();
    doc().activeLayerID = *picked;
    doc().project.manifest.activeLayerID = *picked;
    populateLayers();
    return activeLayerName();
}

int MainWindow::layerCount() const
{
    return m_documents.empty() ? 0 : int(doc().project.manifest.layers.size());
}

bool MainWindow::activeLayerIsGroup() const
{
    if (m_documents.empty() || !doc().hasProject)
        return false;
    const int index = activeLayerIndex();
    return index >= 0 && doc().project.manifest.layers[index].isGroup;
}

void MainWindow::groupSelectedLayersCommand()
{
    if (!doc().hasProject)
        return;
    // Everything the list has selected is grouped, so a folder and its child come in together.
    QVector<QUuid> ids;
    if (m_layers) {
        QTreeWidgetItemIterator it(m_layers);
        while (*it) {
            if ((*it)->isSelected()) {
                const QString stored = (*it)->data(0, Qt::UserRole).toString();
                if (!stored.isEmpty()) {
                    const QUuid id = QUuid::fromString(QStringLiteral("{%1}").arg(stored));
                    if (!id.isNull())
                        ids.push_back(id);
                }
            }
            ++it;
        }
    }
    if (ids.isEmpty()) {
        const int index = activeLayerIndex();
        if (index < 0)
            return;
        ids.push_back(doc().project.manifest.layers[index].id);
    }

    const comp::Project before = doc().project;
    const QUuid wrapperId = comp::groupLayers(doc().project, ids).id;
    doc().activeLayerID = wrapperId;
    doc().project.manifest.activeLayerID = wrapperId;
    doc().history->push(doc().project, QStringLiteral("Group Layers"));
    doc().dirty = true;
    rebuildComposite();
    populateLayers();
    updateTitle();
    updateActions();
}
void MainWindow::mergeGroupCommand()
{
    const int index = activeLayerIndex();
    if (index < 0)
        return;
    if (!doc().project.manifest.layers[index].isGroup) {
        statusBar()->showMessage(QStringLiteral("Select a folder to merge as a group."), 3000);
        return;
    }
    const comp::Project before = doc().project;
    QString reason;
    if (!comp::mergeGroup(doc().project, doc().project.manifest.layers[index].id, &reason)) {
        doc().project = before;
        showError(QStringLiteral("Merge Group"), reason);
        return;
    }
    doc().history->push(doc().project, QStringLiteral("Merge Group"));
    doc().dirty = true;
    rebuildComposite();
    populateLayers();
    updateTitle();
    updateActions();
}

void MainWindow::mergeDownCommand(){
    const int index = activeLayerIndex();
    if (index < 0) {
        statusBar()->showMessage(QStringLiteral("Select a layer first."), 3000);
        return;
    }
    QString reason;
    const comp::Project before = doc().project;
    if (!comp::mergeDown(doc().project, doc().project.manifest.layers[index].id, &reason)) {
        doc().project = before;
        showError(QStringLiteral("Merge Down"), reason);
        return;
    }
    doc().history->push(doc().project, QStringLiteral("Merge Down"));
    doc().activeLayerID = doc().project.manifest.activeLayerID;
    doc().dirty = true;
    rebuildComposite();
    populateLayers();
    updateTitle();
    updateActions();
}

void MainWindow::flattenCommand()
{
    if (!doc().hasProject)
        return;
    QString reason;
    const comp::Project before = doc().project;
    if (!comp::flatten(doc().project, &reason)) {
        doc().project = before;
        showError(QStringLiteral("Flatten Image"), reason);
        return;
    }
    doc().history->push(doc().project, QStringLiteral("Flatten Image"));
    doc().activeLayerID = doc().project.manifest.activeLayerID;
    doc().dirty = true;
    rebuildComposite();
    populateLayers();
    updateTitle();
    updateActions();
}

void MainWindow::exportJPEG()
{
    if (!doc().hasProject)
        return;
    const QString path = QFileDialog::getSaveFileName(this, QStringLiteral("Export JPEG"),
                                                      QStringLiteral("Untitled.jpg"),
                                                      QStringLiteral("JPEG images (*.jpg *.jpeg)"));
    if (path.isEmpty())
        return;
    comp::Compositor compositor(doc().project);
    const QImage flattened = compositor.render();
    // JPEG has no transparency: the flattened image goes over white, as Photoshop's does.
    QImage opaque(flattened.size(), QImage::Format_RGB32);
    opaque.fill(Qt::white);
    {
        QPainter painter(&opaque);
        painter.drawImage(0, 0, flattened);
    }
    QImageWriter writer(path, "jpeg");
    writer.setQuality(90);
    if (!writer.write(opaque)) {
        showError(QStringLiteral("Export"), QStringLiteral("The image could not be written."));
        return;
    }
    statusBar()->showMessage(QStringLiteral("Exported %1").arg(QFileInfo(path).fileName()), 3000);
}

void MainWindow::exportWidePNG()
{
    if (!doc().hasProject)
        return;
    const QString path = QFileDialog::getSaveFileName(this, QStringLiteral("Export 16-bit PNG"),
                                                      QStringLiteral("Untitled 16-bit.png"),
                                                      QStringLiteral("PNG images (*.png)"));
    if (path.isEmpty())
        return;
    comp::Compositor compositor(doc().project);
    const QImage flattened = compositor.render();
    // Widened rather than invented: the 16-bit file holds exactly these values.
    const QImage wide = comp::to16BitStraight(flattened);
    if (!wide.save(path, "PNG")) {
        showError(QStringLiteral("Export"), QStringLiteral("The image could not be written."));
        return;
    }
    statusBar()->showMessage(QStringLiteral("Exported %1").arg(QFileInfo(path).fileName()), 3000);
}

void MainWindow::exportTIFF()
{
    if (!doc().hasProject)
        return;
    if (!QImageWriter::supportedImageFormats().contains("tiff")) {
        showError(QStringLiteral("Export TIFF"),
                  QStringLiteral("This build has no TIFF writer; the Qt image plugins are missing."));
        return;
    }
    const QString path = QFileDialog::getSaveFileName(this, QStringLiteral("Export TIFF"),
                                                      QStringLiteral("Untitled.tif"),
                                                      QStringLiteral("TIFF images (*.tif *.tiff)"));
    if (path.isEmpty())
        return;
    comp::Compositor compositor(doc().project);
    const QImage flattened = compositor.render();
    QImageWriter writer(path, "tiff");
    // TIFF keeps transparency, so the straight pixels go in as they are.
    if (!writer.write(flattened)) {
        showError(QStringLiteral("Export"), writer.errorString());
        return;
    }
    statusBar()->showMessage(QStringLiteral("Exported %1").arg(QFileInfo(path).fileName()), 3000);
}

void MainWindow::exportCmyk()
{
    if (!doc().hasProject)
        return;
    const QString path = QFileDialog::getSaveFileName(this, QStringLiteral("Export CMYK TIFF"),
                                                      QStringLiteral("Untitled-cmyk.tif"),
                                                      QStringLiteral("TIFF images (*.tif *.tiff)"));
    if (path.isEmpty())
        return;
    comp::Compositor compositor(doc().project);
    const QImage flattened = compositor.render();
    QString reason;
    // A device CMYK file, converted without an ICC profile: said plainly, not hidden.
    if (!comp::writeCmykTiff(flattened, path, &reason)) {
        showError(QStringLiteral("Export CMYK TIFF"), reason);
        return;
    }
    statusBar()->showMessage(QStringLiteral("Exported %1 (device CMYK, no ICC profile)")
                                 .arg(QFileInfo(path).fileName()),
                             4000);
}

void MainWindow::exportEXR(){
    if (!doc().hasProject)
        return;
    const QString path = QFileDialog::getSaveFileName(this, QStringLiteral("Export EXR"),
                                                      QStringLiteral("Untitled.exr"),
                                                      QStringLiteral("OpenEXR images (*.exr)"));
    if (path.isEmpty())
        return;
    comp::Compositor compositor(doc().project);
    const QImage flattened = compositor.render();
    QString reason;
    if (!comp::writeExr(flattened, path, &reason)) {
        showError(QStringLiteral("Export EXR"), reason);
        return;
    }
    statusBar()->showMessage(QStringLiteral("Exported %1").arg(QFileInfo(path).fileName()), 3000);
}

void MainWindow::exportPDF(){
    if (!doc().hasProject)
        return;
    const QString path = QFileDialog::getSaveFileName(this, QStringLiteral("Export PDF"),
                                                      QStringLiteral("Untitled.pdf"),
                                                      QStringLiteral("PDF documents (*.pdf)"));
    if (path.isEmpty())
        return;
    comp::Compositor compositor(doc().project);
    const QImage flattened = compositor.render();
    QPdfWriter writer(path);
    const double inches = 72.0;
    writer.setResolution(int(inches));
    // One document pixel per point, so the page is the canvas at 72 dpi.
    writer.setPageSize(QPageSize(QSizeF(flattened.width(), flattened.height()), QPageSize::Point));
    writer.setPageMargins(QMarginsF(0, 0, 0, 0));
    QPainter painter(&writer);
    painter.drawImage(QRectF(0, 0, flattened.width(), flattened.height()), flattened);
    painter.end();
    statusBar()->showMessage(QStringLiteral("Exported %1").arg(QFileInfo(path).fileName()), 3000);
}

void MainWindow::colorRangeCommand()
{
    if (!doc().hasProject)
        return;
    // The color is sampled from the canvas as it stands: the selection then matches what the
    // person is looking at, not the active layer alone.
    const QImage composite = m_flattened.isNull() ? QImage() : m_flattened;
    if (composite.isNull()) {
        statusBar()->showMessage(QStringLiteral("Nothing to sample."), 3000);
        return;
    }

    QDialog dialog(this);
    dialog.setWindowTitle(QStringLiteral("Color Range"));
    auto *form = new QFormLayout(&dialog);
    auto *colorButton = new QPushButton(QStringLiteral("Pick Color…"), &dialog);
    QColor chosen = m_colorRangeInclude.isEmpty() ? QColor(255, 255, 255) : m_colorRangeInclude.first();
    colorButton->setStyleSheet(QStringLiteral("background: %1").arg(chosen.name()));
    form->addRow(QStringLiteral("Color"), colorButton);
    auto *fuzziness = new QDoubleSpinBox(&dialog);
    fuzziness->setRange(0, 255);
    fuzziness->setDecimals(0);
    fuzziness->setValue(m_colorRangeFuzziness);
    form->addRow(QStringLiteral("Fuzziness"), fuzziness);
    auto *invertBox = new QCheckBox(QStringLiteral("Invert"), &dialog);
    form->addRow(QString(), invertBox);
    // Colors to leave out. The kernel rule is the original's: a pixel in range of the sampled color
    // and in range of no excluded one, so an excluded color near the sampled one takes its overlap
    // with it.
    auto *excludeList = new QListWidget(&dialog);
    excludeList->setObjectName(QStringLiteral("colorRangeExclude"));
    excludeList->setMaximumHeight(110);
    for (const QColor &color : std::as_const(m_colorRangeExclude)) {
        auto *item = new QListWidgetItem(QStringLiteral("#%1").arg(color.name().mid(1)), excludeList);
        item->setData(Qt::UserRole, color);
        QPixmap swatch(14, 14);
        swatch.fill(color);
        item->setIcon(QIcon(swatch));
    }
    auto *excludeButtons = new QWidget(&dialog);
    auto *excludeLayout = new QHBoxLayout(excludeButtons);
    excludeLayout->setContentsMargins(0, 0, 0, 0);
    auto *addExcluded = new QPushButton(QStringLiteral("Add…"), excludeButtons);
    auto *removeExcluded = new QPushButton(QStringLiteral("Remove"), excludeButtons);
    excludeLayout->addWidget(addExcluded);
    excludeLayout->addWidget(removeExcluded);
    excludeLayout->addStretch(1);
    form->addRow(QStringLiteral("Exclude"), excludeList);
    form->addRow(QString(), excludeButtons);
    connect(addExcluded, &QPushButton::clicked, &dialog, [&] {
        const QColor picked = QColorDialog::getColor(QColor(), &dialog, QStringLiteral("Exclude Color"));
        if (!picked.isValid())
            return;
        auto *item = new QListWidgetItem(QStringLiteral("#%1").arg(picked.name().mid(1)), excludeList);
        item->setData(Qt::UserRole, picked);
        QPixmap swatch(14, 14);
        swatch.fill(picked);
        item->setIcon(QIcon(swatch));
    });
    connect(removeExcluded, &QPushButton::clicked, &dialog, [&] {
        delete excludeList->currentItem();
    });
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
    form->addRow(buttons);
    connect(colorButton, &QPushButton::clicked, &dialog, [&] {
        const QColor picked = QColorDialog::getColor(chosen, &dialog, QStringLiteral("Color Range"));
        if (picked.isValid()) {
            chosen = picked;
            colorButton->setStyleSheet(QStringLiteral("background: %1").arg(chosen.name()));
        }
    });
    connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    if (dialog.exec() != QDialog::Accepted)
        return;

    m_colorRangeInclude = {chosen};
    m_colorRangeFuzziness = int(fuzziness->value());
    m_colorRangeExclude.clear();
    for (int row = 0; row < excludeList->count(); ++row)
        m_colorRangeExclude.append(excludeList->item(row)->data(Qt::UserRole).value<QColor>());
    const QImage mask = comp::colorRangeMask(composite, m_colorRangeInclude, m_colorRangeExclude,
                                             m_colorRangeFuzziness, invertBox->isChecked());
    doc().selection = comp::Selection::fromCoverage(mask);
    refreshSelectionOutline();
    updateStatus();
}

void MainWindow::showCommandPalette(){
    // Every enabled command from the menus and toolbars, so a new one is searchable the moment
    // it exists rather than only after being listed here too.
    QVector<QAction *> actions;
    for (QAction *action : findChildren<QAction *>()) {
        if (action->isEnabled() && !action->text().isEmpty() && action->menu() == nullptr)
            actions.push_back(action);
    }
    CommandPalette palette(actions, this);
    palette.exec();
}

void MainWindow::clearSelection(){
    doc().selection = comp::Selection::none();
    if (m_canvas)
        m_canvas->clearSelectionOutline();
    updateStatus();
}

// The Select > Modify commands, each one a thin call into comp::Selection and one history step.
bool MainWindow::modifySelection(const comp::Selection &next, const QString &name)
{
    doc().selection = next;
    doc().history->push(doc().project, name);
    doc().dirty = true;
    refreshSelectionOutline();
    updateActions();
    updateStatus();
    return true;
}

void MainWindow::selectSubjectCommand()
{
    if (!doc().hasProject)
        return;
    // The canvas as the person sees it: the last composite, or a fresh render when there is none.
    // The estimate wants document pixels, which is exactly what the flattened canvas is.
    const QSize documentSize(doc().project.manifest.width, doc().project.manifest.height);
    QImage pixels = m_flattened;
    if (pixels.isNull() || pixels.size() != documentSize)
        pixels = comp::Compositor(doc().project).render();
    const comp::Selection subject = comp::Selection::subjectEstimate(pixels);
    // Nothing selected: an empty mask stays out of the way instead of replacing the selection with
    // nothing, which would quietly widen the next edit to the whole document.
    if (!subject.isActive() || subject.bounds().isEmpty()) {
        statusBar()->showMessage(QStringLiteral("No subject stood out from the background."), 5000);
        return;
    }
    modifySelection(subject, QStringLiteral("Select Subject"));
}

void MainWindow::featherSelectionCommand()
{
    if (!doc().hasProject || !doc().selection.isActive())
        return;
    QDialog dialog(this);
    dialog.setWindowTitle(QStringLiteral("Feather Selection"));
    auto *form = new QFormLayout(&dialog);
    auto *radius = new ScrubSpinBox(&dialog);
    radius->setRange(0.1, 250);
    radius->setDecimals(1);
    radius->setSingleStep(1);
    radius->setValue(m_featherRadius);
    form->addRow(QStringLiteral("Feather Radius"), radius);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
    form->addRow(buttons);
    connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    if (dialog.exec() != QDialog::Accepted)
        return;
    m_featherRadius = radius->value();
    modifySelection(doc().selection.feathered(m_featherRadius),
                    QStringLiteral("Feather Selection"));
}

void MainWindow::expandSelectionCommand()
{
    if (!doc().hasProject || !doc().selection.isActive())
        return;
    bool ok = false;
    const int pixels = QInputDialog::getInt(this, QStringLiteral("Expand Selection"),
                                            QStringLiteral("Expand By (pixels)"), m_expandPixels,
                                            1, 500, 1, &ok);
    if (!ok)
        return;
    m_expandPixels = pixels;
    modifySelection(doc().selection.expanded(pixels), QStringLiteral("Expand Selection"));
}

void MainWindow::contractSelectionCommand()
{
    if (!doc().hasProject || !doc().selection.isActive())
        return;
    bool ok = false;
    const int pixels = QInputDialog::getInt(this, QStringLiteral("Contract Selection"),
                                            QStringLiteral("Contract By (pixels)"), m_contractPixels,
                                            1, 500, 1, &ok);
    if (!ok)
        return;
    m_contractPixels = pixels;
    modifySelection(doc().selection.contracted(pixels), QStringLiteral("Contract Selection"));
}

bool MainWindow::askFilterSettings(comp::FilterKind kind, comp::FilterSettings *settings)
{
    QDialog dialog(this);
    dialog.setWindowTitle(comp::filterKindName(kind));
    auto *form = new QFormLayout(&dialog);
    QVector<QDoubleSpinBox *> boxes;
    const auto addBox = [&](const QString &label, double value, double low, double high, double step) {
        auto *box = new QDoubleSpinBox(&dialog);
        box->setRange(low, high);
        box->setDecimals(1);
        box->setSingleStep(step);
        box->setValue(value);
        form->addRow(label, box);
        boxes.push_back(box);
        return box;
    };

    QDoubleSpinBox *first = nullptr, *second = nullptr, *third = nullptr;
    QCheckBox *radial = nullptr;
    switch (kind) {
    case comp::FilterKind::GaussianBlur:
        first = addBox(QStringLiteral("Radius"), settings->radius, 0.1, 250, 0.5);
        break;
    case comp::FilterKind::ProgressiveBlur: {
        first = addBox(QStringLiteral("From"), settings->progressiveFrom, 0, 250, 0.5);
        second = addBox(QStringLiteral("To"), settings->progressiveTo, 0, 250, 0.5);
        radial = new QCheckBox(QStringLiteral("Radial"), &dialog);
        radial->setChecked(settings->progressiveRadial);
        form->addRow(QString(), radial);
        break;
    }
    case comp::FilterKind::Dither:
        first = addBox(QStringLiteral("Levels"), settings->ditherLevels, 2, 8, 1);
        second = addBox(QStringLiteral("Cell"), settings->ditherCell, 2, 64, 1);
        third = addBox(QStringLiteral("Diffusion"), settings->ditherDiffusion, 0, 100, 5);
        break;
    case comp::FilterKind::Scanlines:
        first = addBox(QStringLiteral("Spacing"), settings->scanSpacing, 1, 64, 1);
        second = addBox(QStringLiteral("Thickness"), settings->scanThickness, 5, 100, 5);
        third = addBox(QStringLiteral("Glow"), settings->scanGlow, 0, 100, 5);
        break;
    case comp::FilterKind::TonalContrast:
        first = addBox(QStringLiteral("Amount"), settings->tonalAmount, -100, 100, 5);
        second = addBox(QStringLiteral("Midtones"), settings->tonalMidtones, -100, 100, 5);
        third = addBox(QStringLiteral("Radius"), settings->tonalRadius, 1, 100, 1);
        break;
    case comp::FilterKind::MotionBlur:
        first = addBox(QStringLiteral("Angle"), settings->angle, -90, 90, 1);
        second = addBox(QStringLiteral("Distance"), settings->distance, 1, 2000, 1);
        break;
    case comp::FilterKind::AddNoise:
        first = addBox(QStringLiteral("Amount"), settings->amount, 0.1, 400, 1);
        break;
    case comp::FilterKind::BloomGlow:
        first = addBox(QStringLiteral("Amount"), settings->bloomAmount, 0, 100, 1);
        second = addBox(QStringLiteral("Radius"), settings->bloomRadius, 1, 150, 1);
        break;
    case comp::FilterKind::Vignette:
        first = addBox(QStringLiteral("Amount"), settings->vignetteAmount, -100, 100, 1);
        break;
    case comp::FilterKind::LensCorrection:
        first = addBox(QStringLiteral("Distortion"), settings->distortion, -100, 100, 1);
        break;
    case comp::FilterKind::Exposure:
        first = addBox(QStringLiteral("Exposure"), settings->exposure.exposure, -20, 20, 0.05);
        second = addBox(QStringLiteral("Offset"), settings->exposure.offset, -0.5, 0.5, 0.01);
        third = addBox(QStringLiteral("Gamma"), settings->exposure.gamma, 0.01, 9.99, 0.05);
        break;
    case comp::FilterKind::BlackWhite:
    case comp::FilterKind::ColorBalance:
        // Photoshop's own defaults are useful on their own; no sliders for now.
        break;
    default:
        break;
    }

    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
    form->addRow(buttons);
    connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);

    if (dialog.exec() != QDialog::Accepted)
        return false;
    switch (kind) {
    case comp::FilterKind::GaussianBlur:
        settings->radius = first->value();
        break;
    case comp::FilterKind::MotionBlur:
        settings->angle = first->value();
        settings->distance = second->value();
        break;
    case comp::FilterKind::AddNoise:
        settings->amount = first->value();
        settings->seed = quint32(QRandomGenerator::global()->generate());
        break;
    case comp::FilterKind::BloomGlow:
        settings->bloomAmount = first->value();
        settings->bloomRadius = second->value();
        break;
    case comp::FilterKind::Vignette:
        settings->vignetteAmount = first->value();
        break;
    case comp::FilterKind::LensCorrection:
        settings->distortion = first->value();
        break;
    case comp::FilterKind::Exposure:
        settings->exposure.exposure = first->value();
        settings->exposure.offset = second->value();
        settings->exposure.gamma = third->value();
        break;
    case comp::FilterKind::ProgressiveBlur: {
        settings->progressiveFrom = first->value();
        settings->progressiveTo = second->value();
        settings->progressiveRadial = radial && radial->isChecked();
        // The line starts on the layer: down the middle of what it covers.
        QRectF covered(0, 0, doc().project.manifest.width, doc().project.manifest.height);
        const int index = activeLayerIndex();
        if (index >= 0 && index < int(doc().project.manifest.layers.size()))
            covered = doc().project.manifest.layers[index].transform.documentBounds();
        settings->progressiveHasLine = true;
        settings->progressiveStart = QPointF(covered.center().x(), covered.top());
        settings->progressiveEnd = QPointF(covered.center().x(), covered.bottom());
        break;
    }
    case comp::FilterKind::Dither:
        settings->ditherLevels = int(first->value());
        settings->ditherCell = int(second->value());
        settings->ditherDiffusion = third->value();
        break;
    case comp::FilterKind::Scanlines:
        settings->scanSpacing = int(first->value());
        settings->scanThickness = second->value();
        settings->scanGlow = third->value();
        break;
    case comp::FilterKind::TonalContrast:
        settings->tonalAmount = first->value();
        settings->tonalMidtones = second->value();
        settings->tonalRadius = third->value();
        break;
    default:
        break;
    }
    return true;
}

void MainWindow::applyFilterCommand(comp::FilterKind kind)
{
    if (!doc().hasProject) {
        statusBar()->showMessage(QStringLiteral("Open a project first."), 3000);
        return;
    }
    const int index = activeLayerIndex();
    if (index < 0) {
        statusBar()->showMessage(QStringLiteral("Select a layer first."), 3000);
        return;
    }
    const comp::LayerRecord &layer = doc().project.manifest.layers[index];
    if (layer.isGroup || layer.imageFile.isEmpty() || !doc().project.images.contains(layer.id)) {
        statusBar()->showMessage(QStringLiteral("The active layer has no pixels to filter."), 3000);
        return;
    }

    QString reason;
    if (!comp::canApplyFilter(kind, &reason)) {
        // Remove Background is the one kind this build refuses, because it asks for Apple Vision.
        // The subject estimate stands in for it on the CPU rather than leaving the entry dead; every
        // other refusal keeps its message.
        if (kind == comp::FilterKind::RemoveBackground) {
            removeBackgroundWithSubjectEstimate(layer);
            return;
        }
        showError(comp::filterKindName(kind), reason);
        return;
    }

    comp::FilterSettings settings;
    // Camera Raw is the develop sheet itself, on the layer's pixels rather than a camera file.
    if (kind == comp::FilterKind::CameraRaw) {
        RawDevelopDialog sheet(doc().project.images.value(layer.id), QStringLiteral("Camera Raw"), this);
        if (sheet.exec() != QDialog::Accepted)
            return;
        settings.develop = sheet.settings();
        applyFilterToLayer(kind, layer.id, settings);
        return;
    }
    if (!askFilterSettings(kind, &settings))
        return;

    // Progressive Blur places its line on the layer first: the canvas shows it and the ends can be
    // dragged, then Enter applies it and Escape puts it away. Every other filter runs straight away.
    if (kind == comp::FilterKind::ProgressiveBlur) {
        beginProgressiveBlurLine(kind, layer.id, settings);
        return;
    }

    applyFilterToLayer(kind, layer.id, settings);
}

void MainWindow::removeBackgroundWithSubjectEstimate(const comp::LayerRecord &layer)
{
    // This build has no Apple Vision, so the mask comes from the same image-processing estimate
    // Select > Subject uses: what stands out from the border color, largest connected region,
    // softened edge. It is not a segmentation model, and the status line says so when it finishes.
    const QSize documentSize(doc().project.manifest.width, doc().project.manifest.height);
    QImage canvas = m_flattened;
    if (canvas.isNull() || canvas.size() != documentSize)
        canvas = comp::Compositor(doc().project).render();
    const comp::Selection subject = comp::Selection::subjectEstimate(canvas);
    if (!subject.isActive() || subject.bounds().isEmpty()) {
        statusBar()->showMessage(
            QStringLiteral("No subject stood out from the background, so nothing was removed."), 5000);
        return;
    }

    QImage filtered =
        doc().project.images.value(layer.id).convertToFormat(QImage::Format_RGBA8888_Premultiplied);
    const QTransform toDocument = layer.transform.localToDocument();
    for (int y = 0; y < filtered.height(); ++y) {
        uchar *line = filtered.scanLine(y);
        for (int x = 0; x < filtered.width(); ++x) {
            // Layer pixels are in the layer's own grid, so each asks about the document pixel it
            // lands on, the way the selection-limited filters do.
            const QPointF document = toDocument.map(QPointF(x + 0.5, y + 0.5));
            const double cover = subject.coverageAt(int(std::floor(document.x())), int(std::floor(document.y())));
            if (cover >= 1.0)
                continue;
            uchar *pixel = line + x * 4;
            // Premultiplied, so scaling all four channels by the coverage is blending to transparent.
            for (int channel = 0; channel < 4; ++channel)
                pixel[channel] = uchar(pixel[channel] * cover + 0.5);
        }
    }

    doc().history->push(doc().project, comp::filterKindName(comp::FilterKind::RemoveBackground));
    doc().project.images[layer.id] = filtered.convertToFormat(QImage::Format_RGBA8888);
    doc().dirty = true;
    rebuildComposite();
    updateTitle();
    updateActions();
    statusBar()->showMessage(
        QStringLiteral("Background removed with the subject estimate, not a segmentation model."), 6000);
}

void MainWindow::beginProgressiveBlurLine(comp::FilterKind kind, const QUuid &layerID,
                                         const comp::FilterSettings &settings)
{
    if (!m_canvas)
        return;
    m_filterLineActive = true;
    m_filterLineKind = kind;
    m_filterLineLayerID = layerID;
    m_filterLineSettings = settings;
    m_filterLineSettings.progressiveHasLine = true;
    m_canvas->setFilterLine(true, m_filterLineSettings.progressiveStart, m_filterLineSettings.progressiveEnd);
    statusBar()->showMessage(
        QStringLiteral("Drag the ends of the line, then press Enter to apply (Escape cancels)."), 6000);
}

void MainWindow::applyFilterToLayer(comp::FilterKind kind, const QUuid &layerID, const comp::FilterSettings &settings)
{
    const int index = comp::layerIndex(doc().project.manifest).value(layerID, -1);
    if (index < 0)
        return;
    const comp::LayerRecord &layer = doc().project.manifest.layers[index];
    QString reason;
    const QImage original = doc().project.images.value(layer.id);
    QImage premultiplied = original.convertToFormat(QImage::Format_RGBA8888_Premultiplied);
    QImage filtered = premultiplied;
    if (!comp::applyFilter(kind, filtered, settings, &reason)) {
        showError(comp::filterKindName(kind), reason);
        return;
    }

    // Limited to the selection: layer pixels are in the layer's own grid, so each is placed
    // through the layer's transform before the selection is asked about it.
    if (doc().selection.isActive()) {
        const QTransform toDocument = layer.transform.localToDocument();
        for (int y = 0; y < filtered.height(); ++y) {
            uchar *line = filtered.scanLine(y);
            const uchar *base = premultiplied.constScanLine(y);
            for (int x = 0; x < filtered.width(); ++x) {
                const QPointF document = toDocument.map(QPointF(x + 0.5, y + 0.5));
                const double cover = doc().selection.coverageAt(int(std::floor(document.x())),
                                                           int(std::floor(document.y())));
                if (cover >= 1.0)
                    continue;
                uchar *pixel = line + x * 4;
                for (int channel = 0; channel < 4; ++channel) {
                    const double from = base[x * 4 + channel];
                    pixel[channel] = uchar(std::clamp(from + (pixel[channel] - from) * cover, 0.0, 255.0) + 0.5);
                }
            }
        }
    }

    doc().history->push(doc().project, comp::filterKindName(kind));
    doc().project.images[layer.id] = filtered.convertToFormat(QImage::Format_RGBA8888);
    // A deep layer's sixteen-bit pixels are the ones that matter, so the filter runs at that depth
    // too rather than leaving them behind a filtered eight-bit copy. Kinds with no form at this depth
    // keep the pixels they had, which `applyFilterToDeep` says by returning false.
    if (doc().project.deep.contains(layer.id)) {
        const QImage deepBefore = doc().project.deep.value(layer.id);
        QImage deep = deepBefore;
        if (comp::applyFilterToDeep(kind, deep, settings)) {
            // The same selection cap the eight-bit pass gets, at this depth.
            if (doc().selection.isActive() && deep.format() == QImage::Format_RGBA64_Premultiplied
                && deepBefore.format() == QImage::Format_RGBA64_Premultiplied) {
                const QTransform toDocument = layer.transform.localToDocument();
                for (int y = 0; y < deep.height(); ++y) {
                    auto *line = reinterpret_cast<quint16 *>(deep.scanLine(y));
                    const auto *base = reinterpret_cast<const quint16 *>(deepBefore.constScanLine(y));
                    for (int x = 0; x < deep.width(); ++x) {
                        const QPointF document = toDocument.map(QPointF(x + 0.5, y + 0.5));
                        const double cover = doc().selection.coverageAt(int(std::floor(document.x())),
                                                                       int(std::floor(document.y())));
                        if (cover >= 1.0)
                            continue;
                        for (int channel = 0; channel < 4; ++channel) {
                            const double from = base[x * 4 + channel];
                            const double mixed = from + (line[x * 4 + channel] - from) * cover;
                            line[x * 4 + channel] = quint16(std::clamp(mixed, 0.0, 65535.0) + 0.5);
                        }
                    }
                }
            }
            doc().project.deep[layer.id] = deep;
        }
    }
    doc().dirty = true;
    rebuildComposite();
    updateTitle();
    updateActions();
    statusBar()->showMessage(QStringLiteral("Applied %1").arg(comp::filterKindName(kind)), 3000);
}