#pragma once
//
// The window: the canvas in the middle, the layer stack beside it, and the commands that
// edit a document — a marquee selection, the filters that run on the active layer, and undo.

#include "Clipboard.h"
#include "ColorPicker.h"
#include "CompPackage.h"
#include "Compositor.h"
#include "Brush.h"
#include "Filters.h"
#include "Heal.h"
#include "History.h"
#include "Handles.h"
#include "Pixels.h"
#include "SmartEdit.h"
#include "Tiles.h"
#include "Selection.h"
#include "Shortcuts.h"

#include <QColor>
#include <QHash>
#include <QVector>
#include <QElapsedTimer>
#include <QLabel>
#include <QMainWindow>
#include <QString>
#include <QStringList>

#include <memory>
#include <vector>

class CanvasView;
class TitleBar;
class QAction;
class QCheckBox;
class QComboBox;
class QDockWidget;
class QDoubleSpinBox;
class QMenu;
class QMenuBar;
class QLabel;
class QLineEdit;
class QSlider;
class QPushButton;
class QTreeWidget;
class QFileSystemWatcher;
class QTimer;
class QTabBar;
class QTreeWidgetItem;

class MainWindow : public QMainWindow {
    Q_OBJECT

public:
    explicit MainWindow(QWidget *parent = nullptr);

    /// The small pictures the layer list is showing, top of the stack first. Empty rows are null.
    QList<QIcon> layerIconList() const;

    /// Moves the navigator zoom slider to `fraction` of its travel, as a click on it would.
    void setNavigatorZoomFraction(double fraction);
    /// Layer > Link Mask: whether the mask travels with its layer.
    void maskLinkCommand();
    /// Shows a draft text record on a layer without committing it, remembering the pixels so a
    /// cancelled preview can be put back. This is what the dialogs preview with.
    void previewTextDraft(const QUuid &layerID, const comp::TextLayerRecord &draft);
    /// Puts back everything a preview replaced.
    void clearTextPreview();
    /// Editing a text layer in the canvas rather than in a dialog: the caret sits where the layer was
    /// clicked, typing goes in there, Escape puts the pixels back and Return keeps them.
    void beginTextEditing(const QUuid &layerID, const QPointF &documentPoint);
    void textEditInsert(const QString &text);
    void textEditBackspace();
    void textEditSetCaret(int index);
    /// Picks out the word the caret sits in, the way a double click does.
    void textEditSelectWord();
    /// Redraws the highlight over the picked out stretch, or clears it.
    void updateTextSelection();
    void textEditCommit();
    void textEditCancel();
    bool textEditing() const { return m_textEditing; }
    int textCaret() const { return m_textCaret; }
    /// Keeps the caret where it is drawn from.
    void showTextCaret();
    /// Draws the draft on the layer, so what is typed shows as it is typed.
    void refreshTextEdit();
    /// The keys while a text layer is being edited: characters go in, backspace takes one out, Escape
    /// puts the pixels back and Return keeps them.
    void keyPressEvent(QKeyEvent *event) override;
    /// The Type tool's dialog, used both to place a text layer and to edit one.
    bool askTextRecord(comp::TextLayerRecord *record, const QUuid &previewLayer = QUuid());
    /// Opens that dialog on a text layer (the active one when `layerID` is null) and applies it.
    void editTextCommand(const QUuid &layerID = QUuid());
    /// Applies an edited text record: the layer is drawn again and takes the new size, one history step.
    void applyTextEdit(const QUuid &layerID, const comp::TextLayerRecord &record);
    /// Applies the filter whose line is being placed, or puts it away without touching the layer.
    void finishFilterLine(bool apply);
    /// Filter > Progressive Blur from its settings on: the canvas shows the line and waits for Enter.
    /// Public so a headless check can place the line and drag it without a modal dialog.
    void beginProgressiveBlurLine(comp::FilterKind kind, const QUuid &layerID,
                                  const comp::FilterSettings &settings);
    void applyFilterToLayer(comp::FilterKind kind, const QUuid &layerID, const comp::FilterSettings &settings);
    /// Edit > Paste Layers into New Document: a new tab holding the clipboard, its canvas the size of
    /// what the layers cover.
    void pasteLayersIntoNewDocumentCommand();
    /// Show Mask Alone: the canvas shows the active layer's mask in gray instead of the picture.
    /// 0 adds a mask, 1 adds one from the selection, 2 deletes it, 3 inverts it, 4 applies it.
    void maskCommand(int which);
    /// The color the canvas is showing at a document point, which is the mask view when one is on.
    QColor canvasColorAt(const QPoint &documentPoint) const;
    void toggleMaskAloneCommand();
    bool viewsMaskAlone() const;
    QString maskAloneDescription() const;
    /// Auto-Select: a press with the Move tool picks the topmost layer under the pointer.
    void setTransformAutoSelect(bool on);
    bool transformAutoSelect() const;
    /// Picks the layer under a document point when Auto-Select is on, and returns what is active
    /// afterwards (empty when there is no document).
    QString pickLayerAtPoint(const QPointF &point);
    QString activeLayerName() const;
    /// Where the active layer sits, for headless checks of dragging it.
    QPointF activeLayerOrigin() const;
    /// The active layer's text record, when it is a text layer: for headless checks of editing.
    std::optional<comp::TextLayerRecord> activeLayerTextRecord() const;
    /// The active layer's pixels, for the same.
    QImage activeLayerPixels() const;

    /// How many layers the stack holds, and whether the active one is a folder. For headless checks.'
    int layerCount() const;
    bool activeLayerIsGroup() const;

    /// The color panel: typing a hex or steering HSB sets the active swatch. False when the text'
    /// was not a color, in which case nothing changed.
    bool setColorHex(const QString &hex);
    /// Which swatch the hex field and the HSB sliders steer.
    void useBackgroundSwatch(bool background);
    QString foregroundHex() const;
    QString backgroundHex() const;

    /// The canvas zoom, which the navigator slider follows.
    double canvasZoom() const;
    /// Where the navigator slider sits, 0 to 1, which follows the canvas zoom.
    double navigatorZoomFraction() const;

    bool openProject(const QString &path);

    /// Imports a .psd/.psb as an unsaved project.
    void importPhotoshopFile(const QString &path);
    /// Makes the layer with this name active, for headless checks that need to paint.
    bool selectLayerNamed(const QString &name);
    /// How many times an open file has been reloaded because it changed on disk.
    int reloadCount() const { return m_reloads; }
    /// Clicks the navigator thumbnail at `fraction` across and down, for headless checks.
    void clickNavigator(double fraction);
    /// Where the canvas is looking, in document pixels, as text.
    QString canvasCentreDescription() const;
    /// Dragging tab `from` to `to`, for headless checks.
    void moveTab(int from, int to) { moveDocument(from, to); }
    /// The open documents in tab order, as paths joined by commas.
    QString documentOrderDescription() const;
    /// Turns the canvas grid on, which --screenshot uses to check the overlay.
    void showGridOverlay(bool on);
    /// Turns the per-pixel grid on, for checking it at a zoom where it draws.
    void showPixelGridOverlay(bool on);
    /// Sets the canvas zoom, so a screenshot can show what only appears when zoomed in.
    void setCanvasZoom(double zoom);
    /// Layer > Group Layers: wraps the layers the list has selected in a new folder.
    void groupSelectedLayersCommand();
    void newGuideCommand();
    void clearGuidesCommand();

    /// The cost of the last composite of the whole document: layer pixels made, and milliseconds.
    qint64 lastCompositePixels() const { return m_lastCompositePixels; }
    /// What the canvas painting actually cost: how many paints there were, the median and worst
    /// duration, and the median gap between paints. Out-parameters keep this header free of the
    /// canvas type.
    void paintStatistics(int *paints, double *medianMs, double *maxMs, double *medianIntervalMs,
                         double *p95IntervalMs = nullptr, double *maxIntervalMs = nullptr) const;
    double lastCompositeMillis() const { return m_lastCompositeMillis; }
    /// How many composites have been made, and their average cost: a stroke is a run of them.
    int compositeCount() const { return m_compositeCount; }
    double compositeAverageMillis() const
    {
        return m_compositeCount > 0 ? m_compositeMillisTotal / m_compositeCount : 0.0;
    }

protected:
    void closeEvent(QCloseEvent *event) override;
    bool eventFilter(QObject *watched, QEvent *event) override;
    /// A file the host opened for us (a Finder double-click, a Dock drop) arrives as a
    /// QFileOpenEvent, which the window routes by what the file is.
    bool event(QEvent *event) override;
    /// Keeps the title bar's zoom button in step when the window is maximized or restored.
    void changeEvent(QEvent *event) override;

private:
    void buildMenus();
    void buildLayout();
    /// The frameless window's own title bar, with the menus beneath it.
    void buildTitleBar();
    /// The Clone Stamp's panel: built the first time View > Clone Source asks for it, so the three
    /// docks the window starts with remain the set the `--panels` check reports, and tabbed with
    /// the same group as Layers, Navigator and Color once it exists.
    void ensureCloneSourceDock();
    /// View > Clone Source: shows that panel, or puts it away.
    void showCloneSourceDock(bool visible);
    /// Puts the sampled source point, or a dash when there is none, in the panel's label.
    void updateCloneSourceLabel();
    void rebuildComposite();
    /// Redraws the navigator thumbnail and its viewport box.
    void updateNavigator();
    /// Pans the canvas to the document point under a click in the navigator.
    void panFromNavigator(const QPoint &labelPoint);
    void populateLayers();
    void rebuildLayerOrder();
    void updateStatus();
    void updateTitle();
    void updateActions();

    // Host integration: the portable part of what the original gets from AppKit.
    /// Opens a path the application was handed from outside, routing it by what the file is.
    bool openFromHost(const QString &path);
    /// A picture opened from such a path: a document of its own when none is open, otherwise a
    /// layer in the document on screen.
    bool openImageFromHost(const QString &path);
    /// File > Show in File Manager: the folder holding the open project.
    void showInFileManager();
    /// The recent list as QSettings keeps it, newest first, and the menu that shows it.
    void loadRecentFiles();
    void saveRecentFiles() const;
    void addRecentFile(const QString &path);
    void removeRecentFile(const QString &path);
    void clearRecentFiles();
    void refreshRecentMenu();

    bool saveProject(bool saveAs);
    void exportPNG();
    void closeProject();
    bool maybeSave();
    void showError(const QString &title, const QString &message);

    // Editing
    int activeLayerIndex() const;
    void applyFilterCommand(comp::FilterKind kind);
    /// Filter > Remove Background without Vision: the subject estimate masks out everything that is
    /// not the subject, and those pixels turn transparent. Not a segmentation model, and it says so.
    void removeBackgroundWithSubjectEstimate(const comp::LayerRecord &layer);
    bool askFilterSettings(comp::FilterKind kind, comp::FilterSettings *settings);
    void undo();
    void redo();
    void clearSelection();

    // Painting
    void beginStroke(const QPointF &documentPoint);
    /// Paints one dab or segment into a patch and records it, instead of copying the whole layer.
    void paintTiledSegment(const QPointF &from, const QPointF &to, bool singleDab);
    /// Throws away a stroke that has not been committed.
    void cancelStroke();
    /// Filter > Content-Aware Fill: previewed through a SmartEdit, applied with Return, or dropped
    /// with Escape.
    void contentAwareFillCommand();
    void applyPendingEdit();
    bool hasPendingEdit() const { return m_pendingEdit.isActive(); }
    void continueStroke(const QPointF &documentPoint);
    void endStroke();
    void updateHealPreview();
    void applyGradient(const QPointF &from, const QPointF &to);
    void applyShape(const QRectF &rect);
    void placeText(const QPointF &documentPoint);
    void applyCrop(const QRectF &rect);
    void trimToContentCommand();
    void rotateCanvasCommand(int degrees);
    void copyPixels(bool cut);
    void pastePixelsCommand();
    void copyLayerCommand();
    void pasteLayerCommand();
    void refreshSelectionOutline();
    QPointF toLayerPixels(const QPointF &documentPoint) const;
    double layerScale() const;

    // Document edits
    void canvasSizeCommand();
    void imageSizeCommand();
    void cropToSelection();
    void flipCanvasCommand(bool horizontal);
    void flipLayerCommand(bool horizontal);
    void transformLayerCommand();
    /// Edit > Transform > Distort: the active layer's four corners become handles on the canvas, and
    /// Return keeps the warp while Escape drops it.
    void distortLayerCommand();
    void commitDistort();
    void cancelDistort();

    /// Every enabled command in one searchable list.
    void showCommandPalette();

    // Shortcuts: the map is the source of truth, and the menus ask it for their keys.
    void refreshTabs();
    /// Reorders the open documents when a tab is dragged.
    void moveDocument(int from, int to);
    void switchToDocument(int index);
    void closeCurrentDocument();

    /// Watching the open files, so an edit from outside is picked up instead of silently lost.
    void watchOpenFiles();
    void handleExternalChange(const QString &path);

    void loadShortcuts();
    void saveShortcuts();
    void applyShortcuts();
    void registerAction(const QString &id, QAction *action);
    void showShortcutDialog();

    // Layer commands
    void newLayerCommand();
    void duplicateLayerCommand();
    void deleteLayerCommand();
    void renameLayerCommand();
    void mergeDownCommand();
    void mergeGroupCommand();
    void flattenCommand();
    void showLayerMenu(const QPoint &position);
    void exportJPEG();
    void importImagesCommand();
    void exportWidePNG();
    void exportTIFF();
    void exportPDF();
    void exportEXR();
    void exportCmyk();
    void colorRangeCommand();
    void blurMaskCommand();
    void selectMaskCommand();
    /// Select > Subject: the subject estimate over the flattened canvas becomes the selection, as
    /// one history step; when it finds nothing, the selection is left alone and the status bar says so.
    void selectSubjectCommand();
    void featherSelectionCommand();
    void expandSelectionCommand();
    void contractSelectionCommand();
    /// Applies a Select > Modify result as one history step and refreshes everything after it.
    bool modifySelection(const comp::Selection &next, const QString &name);

    /// One open document: its project, where it came from, its undo stack, its selection, and the
    /// layer the tools act on. Several of these are open at once, one per tab.
    struct DocumentState {
        DocumentState() = default;
        DocumentState(DocumentState &&) = default;
        DocumentState &operator=(DocumentState &&) = default;
        DocumentState(const DocumentState &) = delete;
        DocumentState &operator=(const DocumentState &) = delete;

        comp::Project project;
        QString path;
        bool hasProject = false;
        bool dirty = false;
        std::unique_ptr<comp::History> history;
        comp::Selection selection;
        QUuid activeLayerID;
        int unsupportedLayers = 0;
    };
    /// The document the window is showing. With none open this is an empty one that writing to is
    /// harmless — every command checks `hasProject` first anyway.
    DocumentState &doc();
    const DocumentState &doc() const;

    std::vector<std::unique_ptr<DocumentState>> m_documents;
    int m_current = -1; // index into m_documents, −1 when none is open

    CanvasView *m_canvas = nullptr;
    /// The window draws no frame, so this strip is its title bar, and the menu bar lives below it.
    TitleBar *m_titleBar = nullptr;
    QMenuBar *m_menuBar = nullptr;
    /// File > Open Recent, rebuilt whenever the list changes.
    QMenu *m_recentMenu = nullptr;
    /// The paths that menu lists, newest first, as QSettings keeps them.
    QStringList m_recentFiles;
    /// File > Show in File Manager, disabled while no saved document is open.
    QAction *m_showInFileManagerAction = nullptr;
    QTabBar *m_tabs = nullptr;
    QLabel *m_tabPill = nullptr;
    QFileSystemWatcher *m_watcher = nullptr;
    QTimer *m_reloadTimer = nullptr;
    QString m_pendingReload;
    int m_reloads = 0;
    QTreeWidget *m_layers = nullptr;
    QLabel *m_toolHeader = nullptr;
    QLabel *m_navigator = nullptr;
    QLabel *m_navigatorInfo = nullptr;
    /// The Color dock, which the Clone Source panel is tabbed beside once it is first shown.
    QDockWidget *m_colorDock = nullptr;
    /// The Clone Stamp's panel and the parts the window keeps in step with it.
    QDockWidget *m_cloneDock = nullptr;
    QAction *m_cloneDockAction = nullptr;
    QLabel *m_cloneSourceLabel = nullptr;
    QCheckBox *m_cloneAligned = nullptr;
    /// A stroke redraws many times a second; the navigator can lag it without being noticed.
    QElapsedTimer m_navigatorClock;
    /// Layer surfaces kept between composites, so a stroke only repaints the layer it touches.
    comp::CompositeCache m_compositeCache;
    /// What the last composite cost, for the CLI checks and for anyone watching performance.
    qint64 m_lastCompositePixels = 0;
    int m_compositeCount = 0;
    double m_compositeMillisTotal = 0.0;
    double m_lastCompositeMillis = 0.0;
    QSlider *m_navigatorZoom = nullptr;
    QPushButton *m_foregroundSwatch = nullptr;
    QPushButton *m_backgroundSwatch = nullptr;
    QLineEdit *m_colorHex = nullptr;
    QSlider *m_hueSlider = nullptr;
    QSlider *m_saturationSlider = nullptr;
    QSlider *m_brightnessSlider = nullptr;
    QColor m_foreground{ 0, 0, 0 };
    QColor m_background{ 255, 255, 255 };
    bool m_editingBackground = false;
    comp::PickerHSB m_pickerHsb;

    /// Puts the swatches, the hex field and the HSB sliders back in step with the active color.
    void syncColorDock();
    /// Takes the picker at its word and makes it the active color.
    void applyPickerColor();
    QLabel *m_status = nullptr;
    QAction *m_undoAction = nullptr;
    QAction *m_redoAction = nullptr;
    QAction *m_marqueeAction = nullptr;
    /// Select > Subject: disabled while no document is open.
    QAction *m_subjectAction = nullptr;
    /// Select > Modify: disabled while nothing is selected.
    QAction *m_featherAction = nullptr;
    QAction *m_expandAction = nullptr;
    QAction *m_contractAction = nullptr;
    /// Edit > Transform > Distort: disabled while there is no layer with pixels to warp.
    QAction *m_distortAction = nullptr;
    /// The values the Select > Modify dialogs open with, remembered as the others are.
    double m_featherRadius = 2.0;
    int m_expandPixels = 10;
    int m_contractPixels = 10;
    QDoubleSpinBox *m_brushSize = nullptr;
    QDoubleSpinBox *m_brushHardness = nullptr;
    QDoubleSpinBox *m_blurRadiusSpin = nullptr;
    QDoubleSpinBox *m_brushOpacity = nullptr;
    /// The Spot Healing brush's mode, from the tool bar's combo: the heal kernel implements both
    /// Content-Aware and Proximity Match, so the choice reaches the stroke.
    QComboBox *m_healModeCombo = nullptr;
    comp::HealMode m_healMode = comp::HealMode::ContentAware;
    /// The Smudge tool's strength, as a percentage in the brush bar.
    QSlider *m_smudgeStrengthSlider = nullptr;
    QPushButton *m_brushColorButton = nullptr;
    comp::BrushSettings m_brush;
    /// The digit of a two-digit opacity entry, and when it was typed: a second digit within half a
    /// second pairs with it.
    int m_lastOpacityDigit = -1;
    double m_lastOpacityTime = 0;
    QUuid m_strokeLayerID;
    QPointF m_strokeLastPoint;
    /// The sample before it, which gives the curve its tangent as a stroke is painted.
    QPointF m_strokePrevPoint;
    QImage m_strokeLimit; // the selection in the layer's own grid
    /// The layer's 8-bit pixels as they were before the stroke, so what paint touched can be folded
    /// back into the 16-bit or HDR pixels at the end without rounding the rest of the layer.
    QImage m_strokeBase;
    QImage m_maskStrokeImage; // the mask being painted, as coverage in an alpha channel
    bool m_stroking = false;
    bool m_healStroke = false;
    QImage m_healCoverage;   // where the Spot Healing brush has been, in layer pixels
    bool m_paintOnMask = false;
    QImage m_flattened;      // the last composite, which the wand samples
    int m_wandTolerance = 24;
    int m_wandRadius = 0;   // averages the reference color, as the original wand does
    QVector<QColor> m_colorRangeInclude;
    int m_colorRangeFuzziness = 32;
    /// Colors the Color Range must leave out, which is what the original offers alongside the one
    /// it samples.
    QVector<QColor> m_colorRangeExclude;
    bool m_wandGlobal = false;
    bool m_gradientRadial = false;
    /// The gradient opacity, which the number keys set while that tool is in hand.
    double m_gradientOpacity = 1;
    /// The line a progressive blur ramps along, while it is being placed.
    bool m_filterLineActive = false;
    comp::FilterKind m_filterLineKind = comp::FilterKind::ProgressiveBlur;
    QUuid m_filterLineLayerID;
    comp::FilterSettings m_filterLineSettings;
    bool m_shapeEllipse = false;
    /// The Shape tool draws a straight line along the drag's diagonal instead of a box.
    bool m_shapeLine = false;
    /// Continuous corners on the Shape tool, as the original Smoothing checkbox.
    bool m_shapeSmoothing = false;
    double m_shapeCornerRadius = 0;
    QDoubleSpinBox *m_shapeRadius = nullptr;
    /// The Shape tool's fill / stroke choice and the stroke width it uses.
    QComboBox *m_shapeStyleCombo = nullptr;
    QDoubleSpinBox *m_shapeStrokeSpin = nullptr;
    double m_textSize = 48;

    // The Clone Stamp.
    QPointF m_cloneSource;
    QPointF m_cloneOffset;
    QImage m_cloneSnapshot;
    bool m_hasCloneSource = false;
    bool m_cloneStroke = false;
    bool m_smudgeStroke = false;
    /// The Blur brush, which softens from the picture the stroke started from.
    bool m_blurStroke = false;
    QImage m_blurSource;
    double m_blurRadius = 8;
    double m_smudgeStrength = 0.5;

    // Layers copied out of a document, kept across documents so they can be pasted into another.
    comp::LayerClipboard m_layerClipboard;
    /// Which document the clipboard came from, so a paste into another one can be centred.
    QUuid m_layerClipboardDocument;
    /// The text layer being edited in the canvas, the draft its pixels show, and what it looked like
    /// before the edit started.
    bool m_textEditing = false;
    QUuid m_textEditLayer;
    int m_textCaret = 0;
    /// The stretch of text a double click picked out, as [start, end) in the draft. An empty pair
    /// means nothing is picked out and typing inserts at the caret as usual.
    int m_textSelectStart = -1;
    int m_textSelectEnd = -1;
    comp::TextLayerRecord m_textDraft;
    comp::TextLayerRecord m_textEditRecord;
    QImage m_textEditOriginal;
    /// The pixels a text dialog's preview replaced, by layer, so cancelling puts them back.
    QHash<QUuid, QImage> m_textPreviewOriginals;
    bool m_snapEnabled = true;
    comp::SmartEdit m_pendingEdit;
    QUuid m_pendingEditLayerID;
    comp::TiledImage m_strokeTiles;
    bool m_tiledStroke = false;
    comp::PixelClipboard m_pixelClipboard;
    int m_guideDragIndex = -1;
    Qt::Orientation m_guideAxis = Qt::Horizontal;

    // Dragging a transform handle: what the layer looked like when the drag started.
    QUuid m_transformLayerID;
    int m_transformHandle = 0;
    QRectF m_transformStartBounds;
    QPointF m_transformStartPoint;
    comp::Transform m_transformStartTransform;
    bool m_paintOnMaskSupported() const { return m_paintOnMask; }

    // Moving the active layer with the Move tool.
    QUuid m_moveLayerID;
    QPointF m_moveStart;
    QPointF m_moveOrigin;
    bool m_moving = false;
    bool m_transformAutoSelect = false;
    bool m_maskAlone = false;
    QUuid m_maskAloneLayer;

    // Free Transform running on the canvas: the layer the corner drag warps, and its pixels as they
    // were before the drag, which is what the warp is computed from when it is committed.
    bool m_distortActive = false;
    QUuid m_distortLayerID;
    QImage m_distortSource;


    // Shortcuts
    comp::ShortcutMap m_shortcuts;
    QHash<QString, QAction *> m_actionById;
};
