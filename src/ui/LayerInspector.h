#pragma once
#include <QHash>
#include <QPixmap>
#include <pxs/AdsrCurve.h>
#include "Tox.h"
#include <QJsonArray>
#include <QJsonObject>
#include <QPointer>
#include <QVariant>
#include <QWidget>
#include <functional>
#include <memory>
#include <vector>
#include "PxsWidgets.h"

class Engine;
class Mapping;
struct LayerValues;
class QMenu;
class QUndoStack;
class QVBoxLayout;
class QSlider;
class QLabel;
class QPushButton;
class SwatchButton;
class SwatchLabel;
class QListWidget;
class QProgressBar;
class QDoubleSpinBox;
class QButtonGroup;
class QAbstractButton;
class QLineEdit;
class RoiEditor;
class ColorEditor;
class QComboBox;
class QCheckBox;
class QToolButton;
class QGroupBox;
class ParamPanel;
class ParamAnimPanel;
class AnimateMenu;
class QTabWidget;
class FxChainPanel;
namespace pxs { class EffectsView; }
enum class Fx3d;
class LevelMeter;
class ViewportOutputPanel;

// Inspector for the selected layer, group or viewport. Pinned at the top: the picker, its picture, name and switches,
// and the Composite strip (its opacity, and what blends it: blend mode, track matte, viewports; a click opens the
// Composite tab). Below, in sub-tabs: Source (drop zone, color space, transport, speed, transition, sound, generator
// parameters), Composite (blend mode, track matte, the viewports it appears in: everything that decides how it lands
// on the others), Color (added / removed), Spatial (mapping, then its crop: the ROI), Masks (vector shapes only), FX
// (ISF chain), Anim (the animations of its parameters), and for a viewport, Output (size, screen, publishing).
// All edits go through the undo stack. A locked layer shows its settings without allowing edits
// (the transport stays available). A click on a parameter's name resets it; a right-click animates it.
class MaskPanel;
class MattePanel;
namespace pxs::devicemanager { class IconRail; }
class Switch;

class LayerInspector : public QWidget
{
    Q_OBJECT
public:
    LayerInspector(Engine *engine, QUndoStack *undo, QWidget *parent = nullptr);

    void setLayer(int index);
    int layerIndex() const { return m_layer; }
    quint64 layerId() const { return m_layerId; } // the layer its edits go to
    // The other layers selected with it (a multiple selection): each value edited here is set on them too, in the
    // same undo step, when they have it (opacity, ROI, color, transport…; a shader's values on the same shader)
    void setCoTargets(const QList<quint64> &ids);
    QList<quint64> coTargets() const; // the selection without the layer shown
    void rebuild();
    void refreshAfterRecall();
    void refreshDynamic(); // playback position (called periodically)
    void hidePicker();     // no menu of layers: another list picks what it shows (the Viewports tab)
    void refreshMasks();   // the masks changed elsewhere (the preview, undo)
    void refreshSpatial(); // position / scale fields follow the mapping (handles dragged in the preview)
    // The small picture of a layer (the main window grabs one now and then): the header shows the inspected one's
    void setLayerPicture(quint64 id, const QImage &picture);
    // The parameters shown: only those whose name holds this text (empty: all), as typed in "Search a parameter"
    void setSearch(const QString &text);
    void selectMask(int index); // a mask picked or drawn in the preview
    int maskIndex() const { return m_maskIndex; }

signals:
    void layerChanged();   // name, visibility, source: the list must be refreshed
    void mappingChanged(); // the mapping view must be redrawn
    void setInOutRequested(bool in);       // in / out point at the current position
    void rescanLibraryRequested();         // re-read the ISF folders (shaders added in the Finder)
    void projectEdited();                  // saved interface state of the layer changed (not undoable)
    void kindChanged(const QString &kind); // "Layer", "Group" or "Viewport": the title of the tab
    void maskSelected(int index);          // the mask the preview edits (-1: none)
    void layerPickRequested(quint64 id);   // the menu at the top: inspect this layer, group or viewport
    void maskDrawRequested();              // the preview draws a new mask point by point
    void lineDrawRequested();              // a Line generator: the preview draws a new line point by point
    // A Line generator: a pixel mapping fixture of that type on each of its lines, its pixels along it
    void lineFixturesRequested(const QString &typeId, int pixels);
    void timelineRequested(quint64 id); // a timeline drives one of its numbers: open it

private:
    void buildPicker();   // the menu at the top (made once)
    void refreshPicker(); // its items follow the layers (added, renamed, moved), its current one the layer shown
    QString m_pickerKey;
    QWidget *m_pickerRow = nullptr;
    QPointer<QComboBox> m_picker;
    QPointer<QToolButton> m_pickerPrev, m_pickerNext;
    QString layoutKey() const;
    QString m_layoutKey;
    QWidget *buildSource(const LayerValues &s);    // above the tabs: the drop zone, the transition, the speed
    QWidget *buildAudioEffects();   // the Audio FX tab (the FX tab's mechanism, for the sound)
    bool replaceAudioEffects(const QJsonArray &after, const QString &text); // the chain as one undo step
    void refreshAudioMeters();
    QPointer<pxs::EffectsView> m_audioView; // the audio FX chain, shared with the other applications
    QPointer<SwatchLabel> m_sonificationSwatch; // the color a Video Sonification instrument sees
    QPointer<LevelMeter> m_audioSourceMeter, m_audioOutputMeter;
    QWidget *buildSourceTab(const LayerValues &s); // the Source tab
    QWidget *buildViewports(const LayerValues &s); // in the Composite tab: how much of it each viewport shows
    QWidget *buildRoi(const LayerValues &s);
    QWidget *buildColor(const LayerValues &s);
    QLayout *buildColorSpaceRow(const LayerValues &s); // pinned under the speed
    QLayout *buildSpeedRow(const LayerValues &s);     // the media speed row, pinned in the strip under the opacity
    QWidget *buildStrip(const LayerValues &s);       // the Composite strip, pinned under the header
    QWidget *buildCompositing(const LayerValues &s); // the Composite tab
    void refreshStrip();                             // its chips follow the blend, the matte, the viewports
    void showComposite();                            // a chip of the strip clicked: the Composite tab
    QWidget *m_strip = nullptr;                      // made again with the rest, as m_head
    // The categories: a rail of icons (the tab bar, hidden, keeps the names: m_subTab, presets, tests), and above the
    // page shown its title with its on / off switch, and a note when it is off
    pxs::devicemanager::IconRail *m_rail = nullptr;
    std::vector<int> m_railTabs; // the tab of each of its entries
    void showOnRail(int tab);     // marks it, without answering as a click does
    class QHBoxLayout *m_bodyRow = nullptr; // the rail, then m_content (when the window does not take the rail)
    QPointer<QWidget> m_pageHead;
    QPointer<QLabel> m_pageTitle, m_offNote;
    QPointer<Switch> m_pageSwitch;
    QPointer<QWidget> m_offBanner;
    static QString switchOf(const QString &category); // its on / off parameter ("color/enable"…), or none
    bool categoryOn(const QString &category, bool *has = nullptr) const;
    void switchCategory(int tab);                    // on ↔ off, staying where one is
    void refreshRail(bool items);                    // its items (after a rebuild) or only their on / off
    void refreshPageHead();
    void categoryMenu(int tab, const QPoint &global); // right-click on a category: presets, 3D categories
    void decorateLayerChoices();                      // the menus that pick a layer: with their pictures
    QPointer<QToolButton> m_stripBlend, m_stripMatte, m_stripRoutes;
    QPointer<QButtonGroup> m_blendButtons;
    QPointer<MattePanel> m_matte;
    QWidget *buildMapping(const LayerValues &s);
    QPointer<QLabel> m_toxStatus;
    std::vector<std::pair<QPointer<QWidget>, QString>> m_toxFields;
    std::vector<std::pair<QPointer<QWidget>, ToxControl>> m_toxColors;
    bool m_toxRebuildQueued = false;
    QPointer<MaskPanel> m_maskPanel;
    unsigned m_masksRev = 0; // the masks' revision the panel shows
    int m_maskIndex = -1; // the mask selected (kept while the inspector is rebuilt for the same layer)
    QWidget *buildEffects(const LayerValues &s);
    QWidget *effectRowControls(int k, FxChainPanel *panel); // its speed, mask and channels, on its row
    void showEffectParams(); // parameters of the selected effect, swapped without rebuilding the list
    void editMapping(const QString &text, const std::function<void(Mapping &)> &fn, bool merge = false);
    void editWarp(const QString &text, const std::function<void(Mapping &)> &fn); // a viewport's output warp
    void editEffects(const QString &text, const std::function<void()> &op);
    void editSource(const QString &text, const std::function<void()> &op);
    void setProp(int prop, const QVariant &value); // cmd::SetLayerProp::Prop
    // Values by address (Parameter.h): one undo step; nothing on a locked layer
    void setValues(const QJsonObject &values, const QString &text);
    void setValue(const QString &path, const QJsonValue &v, const QString &text) { setValues({{path, v}}, text); }
    void setRoi(const QRectF &r);
    void showAnimation(const QString &param); // the Anim tab, that number's card unfolded
    // The limits of the layer's number at `path`, as declared (Parameter.h); `lo`, `hi` if it has none
    std::pair<double, double> limitsOf(const QString &path, double lo, double hi) const;

    Engine *m_engine;
    QUndoStack *m_undo;
    QList<quint64> m_selection; // the whole selection of its list (the layer shown may be in it or not yet)
    void showSelectionNote();
    QLabel *m_multiNote = nullptr;
    int m_layer = -1;
    int m_selectedEffect = 0;
    int m_selected3dFx = 0; // the row of the 3D FX list whose settings are shown
    QString m_subTab = QStringLiteral("Source"); // the tab shown, by its name: kept from one layer to the next
    quint64 m_layerId = 0;
    std::vector<std::pair<QPointer<NumberBox>, QString>> m_fxSpeeds; // each FX row's speed, and its parameter

    bool m_locked = false;
    QVBoxLayout *m_layout = nullptr;
    QWidget *m_content = nullptr;
    // Above the part that scrolls, always shown: the layer picker, the selection note, Enable / lock / Solo / name
    QWidget *m_pinned = nullptr;
    QVBoxLayout *m_pinnedLayout = nullptr;
    QWidget *m_head = nullptr; // its picture, name, kind and size, Enable / lock / Solo; made again with the rest
    QPointer<QLabel> m_headPicture;
    QHash<quint64, QPixmap> m_pictures; // the layers' small pictures, as the main window gives them
    void showHeadPicture();
    // "Search a parameter" (made once: kept from one layer to the next): the rows of the forms whose name does not
    // hold it are hidden, the boxes and tabs left without any as well. Only what the search hid is shown again
    QLineEdit *m_search = nullptr;
    QWidget *m_searchBox = nullptr;
    QString m_searched; // the text the rows were last filtered with
    void applySearch();
public:
    QWidget *pinnedHeader() const { return m_pinned; } // laid out by the window above the inspector's scroll area
    // The categories' rail: laid out by the window left of the inspector's scroll area (it stays when a page scrolls)
    pxs::devicemanager::IconRail *rail() const { return m_rail; }
private:

    QPointer<QWidget> m_fxDetail;
    QPointer<QWidget> m_fx3dDetail;
    QPointer<SliderField> m_position, m_speed;
    QPointer<QComboBox> m_sourceColorSpace;
    QPointer<RangeField> m_loop;
    QPointer<QButtonGroup> m_playButtons;
    QPointer<QComboBox> m_roiMode;
    QPointer<QWidget> m_roiRanges;
    QPointer<QCheckBox> m_roiKeep;
    QPointer<RoiEditor> m_roi;
    QPointer<ColorEditor> m_colorAdd, m_colorRemove;
    std::vector<std::pair<QPointer<SwatchButton>, QString>> m_textColors;
    QPointer<SliderField> m_temp, m_tint;
    // Followed while a snapshot fades them (as temp / tint)
    QPointer<SliderField> m_opacity, m_volume;
    std::vector<std::pair<QPointer<SliderField>, QString>> m_synthFields;
    QPointer<pxs::curveview::AdsrCurve> m_adsrCurve; // an instrument's envelope
    // 3D: a scene's camera and light, a model's place, a light (their parameters, by prefix)
    void show3dCategoryMenu(quint64 layer, const QStringList &paths, const QPoint &global, bool eject = false);
    void addEjectAction(QMenu &menu); // "Eject Source", in the Source page's menu
    QWidget *build3d(const QStringList &prefixes, const QStringList &except = {}, const std::function<void(class QFormLayout *)> &first = {});
    QWidget *buildModelLayers(); // a model: the layer shown on it, the layer whose luminance pushes its points
    void addLightLookAt(class QFormLayout *form); // a light: the object it looks at
    QWidget *build3dFxChain();                           // a 3D object's FX: a list (none by default), + / − / order, settings below
    void show3dFxParams();                               // the settings of the 3D FX selected in that list
    QWidget *build3dFxSettings(Fx3d kind, quint64 fxId);
    QWidget *buildLightPath();                           // a light's Path: one of its scene's, chosen like what it looks at
    void chooseLightPath(quint64 path);                  // 0: none (its Follow Path FX goes)
    QWidget *buildDisplaceFx(quint64 fxId);              // a Displace FX: the picture whose luminance pushes the points
    QWidget *buildPathFx(Fx3d kind, quint64 fxId);       // a Duplicate or Follow Path FX: its Path
    QWidget *buildInstanceSource();                      // an Instance's original
    void addActiveCameraPicker(class QFormLayout *form); // the camera a scene is seen through path
    void addSceneEnvironment(class QFormLayout *form); // a scene: the layer (an HDRI) around it, lighting it
    void addLayerChoice(class QFormLayout *form, const QString &name, const QString &none, quint64 current, int stage,
                        const QString &objectName, const QString &tip, const QString &undoText,
                        const std::function<bool(quint64, int, QString *)> &set, bool hdr = false);
    QPointer<QLabel> m_modelTriangles;
    std::vector<std::pair<QPointer<QWidget>, QString>> m_3dFields;
    std::vector<std::pair<QPointer<QWidget>, QStringList>> m_3dColors;
    QPointer<ParamPanel> m_generatorParams, m_effectParams;
    struct RouteField {
        quint64 viewport;
        QPointer<SliderField> field;
        std::shared_ptr<float> current; // the value an edit starts from (undo)
    };
    std::vector<RouteField> m_routeFields;
    bool m_previewing = false;
    QPointer<LevelMeter> m_meter; // the layer's output level, in the Source tab
    QPointer<QLabel> m_pictureFact; // known once frames are decoded: kept up to date
    QPointer<QLabel> m_streamState; // a live stream: connecting, live, reconnecting (and why)
    QPointer<QLabel> m_timecodeStatus; // a Timecode generator: where its timecode comes from, kept up to date
    struct TcTransport { // a free run's transport, kept up to date
        QPointer<QAbstractButton> play, pause;
        QPointer<QLineEdit> position, in, out;
        QPointer<QButtonGroup> modes;
        std::function<QString(double)> shown; // seconds of transport as the timecode shown
    };
    std::shared_ptr<TcTransport> m_tcTransport;
    void refreshTimecodeTransport();
    struct ClockUi { // a Countdown, Stopwatch or Clock: what it shows now and its transport, kept up to date
        QPointer<QAbstractButton> play, pause;
        QPointer<QLabel> shown, status;
    };
    std::shared_ptr<ClockUi> m_clockUi;
    void refreshClock();
    QPointer<SliderField> m_genSpeed; // the generator's speed (above the tabs)
    QPointer<ViewportOutputPanel> m_output;
    QPointer<QTabWidget> m_tabs;
    bool m_ejectable = false; // the layer shown has a source to eject
    QPointer<AnimateMenu> m_animate; // right-click on a number: Animate
    QPointer<ParamAnimPanel> m_anims; // the Anim tab
    int m_animTab = -1;
    QStringList m_animated; // the numbers animated when the tabs were built (a ∿ by their names)
    QString m_revealAnim;   // the card to show once rebuilt
    QPointer<QDoubleSpinBox> m_posX, m_posY, m_scaleX, m_scaleY, m_rotation, m_pivotX, m_pivotY;
    QPointer<QDoubleSpinBox> m_softWidth[4], m_softCurve[4], m_softGamma; // a viewport's soft edge (left, right, top, bottom)
    QPointer<class QComboBox> m_guideMode;
    QPointer<class QCheckBox> m_guideOnly, m_guideRamp;
    QPointer<QDoubleSpinBox> m_softBlack;
    QPointer<QToolButton> m_flipX, m_flipY;                              // and its flip / flop
    bool m_scaleLinked = true;
};
