#pragma once
#include <QColor>
#include <QHash>
#include <QImage>
#include <QList>
#include <QPixmap>
#include <QWidget>
#include <array>
#include <vector>

class QTableWidget;
class QToolButton;

// Layer list, full width at the bottom of the window.
// The layer at the top of the list is drawn above the others. Audio layers have no picture: no opacity or blend.
// "+" creates an empty layer; media dropped on a row (from the Media Bin or the Finder) is loaded into that layer.
// Groups fold and unfold (arrow), layers are dragged onto a group to go into it, or between rows to move.
// Double-click (or F2) on a name renames it; the padlock between visibility and name locks the layer.
// Rows follow the engine's layer indices one to one (members of a folded group are hidden rows).
// A drag of layers from the list: their rows, "3,5"
inline constexpr char kLayerRowsMime[] = "application/x-fulskrin-layer-rows";

class LayerTable : public QWidget
{
    Q_OBJECT
public:
    struct Row {
        quint64 id = 0;
        QString name, tag, source, effects, blend, playback;
        QColor color;               // of its kind
        bool enabled = true, error = false;
        bool noPicture = false; // audio layer: no opacity or blend
        float opacity = 1.f;
        bool hasAudio = false;
        float audioLeft = 0.f, audioRight = 0.f;
        bool viewport = false;      // a viewport: in the block at the top of the list
        bool group = false, collapsed = false; // collapsed: the group itself is folded
        bool hidden = false;        // inside a folded group
        int depth = 0;              // 0 at the top level, 1 in a group, 2 in a group in a group…
        bool locked = false, lockedByGroup = false, effectsOn = true;
        bool solo = false;       // soloed
        bool soloHidden = false; // left out by another layer's solo
        int effectCount = 0;
        int category = 0;        // 1 video (a picture), 2 3D, 3 audio, 4 mapping zone, 5 ISF: what the filter buttons choose
        QString zone;            // the mapping zone this layer is bound to (its name)
        int zoneLayers = -1;     // for a mapping zone: how many layers are bound to it
    };

    explicit LayerTable(QWidget *parent = nullptr);

    bool setRows(const std::vector<Row> &rows); // true if the order, visibility or membership changed
    int currentRow() const;
    void setCurrentRow(int row);
    QList<int> selectedRows() const; // in order
    void startRename(int row);
    QWidget *table() const;
    void setFilter(int mask);     // the kinds shown: a bit each (1 video, 2 3D, 3 audio, 4 zones, 5 ISF); all by default
    void setThumbnail(quint64 id, const QImage &image); // the small picture of a layer, shown in its row

signals:
    void currentRowChanged(int row);
    void rowClicked(int row);
    void selectionChanged(); // the rows selected (selectedRows) changed
    void addClicked();
    void groupClicked();
    void scene3dClicked(QWidget *anchor); // the 3D button: New 3D Scene, Add Light (a menu below it)
    void filesDropped(int row, const QStringList &paths); // row -1: below the last layer
    void visibilityToggled(int row, bool visible);
    void lockToggled(int row);
    void soloToggled(int row);
    void collapseToggled(int row);
    void renamed(int row, const QString &name);
    void opacityEdited(int row, double opacity);
    void blendEdited(int row, int blendMode); // a BlendMode, chosen in the row's menu
    // Rows dragged: inserted before `beforeRow` (-1: at the end), into the group `parentRow` (-1: top level)
    void moveRequested(const QList<int> &rows, int beforeRow, int parentRow);
    void removeClicked();
    void duplicateClicked();
    void contextMenuRequested(int row, const QPoint &globalPos); // right-click on a row (-1: empty area)

private:
    void updateRow(int r, const Row &row);
    void updateRowLevels(int r, const Row &row);
    QTableWidget *m_table;
    std::vector<Row> m_rows, m_raw;
    int m_filter = 0b111110; // video, 3D, audio, zones, ISF
    std::array<class QToolButton *, 6> m_filterPills{}; // by bit: 0 All, 1 Video, 2 3D, 3 Audio, 4 Zones, 5 ISF
    QHash<quint64, QPixmap> m_thumbs;
    bool m_updating = false;
};
