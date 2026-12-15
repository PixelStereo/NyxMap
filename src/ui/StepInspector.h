#pragma once
#include "Engine.h"
#include "SequencePanel.h"
#include "SnapshotPanel.h"

#include <QSet>
#include <QWidget>
#include <functional>
#include "PxsWidgets.h"

class QComboBox;
class QFrame;
class QLabel;
class QLineEdit;
class QListWidget;
class QPushButton;
class QStackedWidget;
class QTabBar;
class QToolButton;
class QVBoxLayout;
class QTableWidget;
class QTreeWidget;
class QTreeWidgetItem;
class SegmentedControl;

// The inspector of the bottom workspace, on its right in every tab: the timing of the step the sequence list is on (or of the
// snapshot or preset chosen in the library, read only). A step times what it recalls over what the content stores: a mode, a
// time, a curve, and rules for a category or a value. Each value is a line: its delay, its time, its curve, and a bar on a
// timeline; each number says where it comes from (a dot: this step's own rule, its category's, the step's, or as stored).
// The lines are read from the very copy of the content that is played (Engine::stepTiming), so they cannot differ from it.
class StepInspector : public QWidget
{
    Q_OBJECT
public:
    StepInspector(Engine *engine, SequenceWindow *sequences, QWidget *parent = nullptr);
    // The sheet of what a snapshot or a preset holds (its values, with their times) and under it the editor of the value
    // chosen (its value, time, delay and curve), in the Value tab: the inspector of the library's content holds them, as it
    // holds its timing
    void setValuePanels(QWidget *sheet);

signals:
    // A line of the timing of a library item was double-clicked: the value it stands for (the owner, "layer:12", and an address of
    // the line) is to be shown in the sheet
    void valuesRequested(const QString &owner, const QString &path);
    // The step's content is to be edited: the snapshot or preset it recalls, to be chosen in the library
    void contentRequested(bool preset, quint64 id);
    // The Edit view of a step's content: the snapshot or preset it recalls is to be chosen in the library, for its values to show here
    // (the library keeps its tab, and the inspector stays on the step)
    void contentEditRequested(bool preset, quint64 id);
    // The library's content shown here is to be played (out of any sequence), or to take the show as it is now
    void playRequested(bool preset, quint64 id);
    void updateRequested(bool preset, quint64 id);

public slots:
    void showProfile(quint64 id);              // a timing profile, edited here
    void showStep();                           // the sequence list's current step
    void showContent(bool preset, quint64 id); // a snapshot or a preset of the library
    void refresh();                            // something changed: the same subject, read again
    void showValue();                          // the Value tab: a value of the content chosen in the library

private:
    enum class Mode { None, Step, Content, Profile };
    struct Usage {
        int sequence, step, action;
        QString text;
    };
    void build();
    void load();                                   // the content and the fade of the subject, and its report
    void fillHeader();
    void fillCard();
    void fillLanes();
    void fillUsage();
    void fillContentTab();                         // the Content tab: the comparison, or the sheet when it is edited
    void computeCompare();                         // the rows of the comparison (with the show, the step before, another)
    void updateVs();                               // the bar under the tabs: how many values differ
    void chooseCompare(int mode);                  // 0 the show, 1 the step before, 2 another (asked in a menu)
    void setEditing(bool on);                      // the content's sheet in place of the comparison, with its banner
    void refreshLive();                            // the show moved: the comparison follows
    void updateBulk();
    std::vector<Usage> usagesOf(bool preset, quint64 id) const;
    void edit(const std::function<void(StepFade &)> &change); // the step's timing changed: one undo step
    // The same on each selected step, told which snapshot or preset it recalls (to seed a time from the content's length)
    void editEach(const std::function<void(StepFade &, bool preset, quint64 id)> &change);
    double storedFadeOf(bool preset, quint64 id) const;
    double storedLengthOf(bool preset, quint64 id) const;
    QStringList selectedKeys() const;                         // the rule keys of the selected lines (a category's, a value's)
    QList<QTreeWidgetItem *> selectedValues() const;
    void setRule(const QStringList &keys, const std::function<void(StepFade::Rule &)> &change);
    void resetKeys(const QList<QTreeWidgetItem *> &items);
    void commitCell(const QModelIndex &index, double value);
    void chooseCurve(const QStringList &keys, const QPoint &at);
    void chooseAnchor(const QStringList &keys, const QPoint &at);
    double scaleSeconds() const;
    bool editable() const { return (m_mode == Mode::Step || m_mode == Mode::Profile) && m_valid; }
    void editProfile(const std::function<void(StepFade &)> &change); // the profile shown: its timing changed, one undo step
    void fillProfileLines();
    void fillProfileRow();
    void chooseProfile(quint64 id);           // the step uses it (0: none, its values copied into the step)
    void newProfileFromStep();
    std::vector<Usage> profileUsages(quint64 id) const;
    quint64 stepProfile() const { return m_fade.profile; }

    Engine *m_engine;
    SequenceWindow *m_sequences;
    Mode m_mode = Mode::None;
    bool m_valid = false;      // a snapshot or preset step is shown (or a library item)
    bool m_multi = false;      // several steps selected: their mode, time and curve are set together
    std::vector<SequenceWindow::CurrentStep> m_selected;
    bool m_preset = false;
    quint64 m_id = 0;
    quint64 m_prevSnapshot = 0, m_prevPreset = 0; // what the step before the one shown recalls
    bool m_holdStep = false;      // the library is being asked to select the step's content: the inspector stays on the step
    bool m_editShown = false, m_editPreset = false;
    quint64 m_editId = 0;         // the content the sheet was last asked to show for the Edit view
    QString m_number;          // the step's, in the list
    QString m_name, m_chip;
    StepFade m_fade;           // what the step says (or the profile's, or none): what is edited
    StepFade m_resolved;       // as it plays: the profile's, then the step's
    quint64 m_profileId = 0;   // the profile edited (Mode::Profile)
    Engine::StepTimingReport m_report;
    double m_storedFade = 0, m_storedLength = 0;
    QSet<QString> m_open, m_shut; // the categories unfolded, and those the user folded ("layer:12|color")
    bool m_unfoldAll = false;
    bool m_filling = false;

    QLabel *m_multiNote = nullptr;
    QWidget *m_profileRow = nullptr;
    QComboBox *m_profileBox = nullptr;
    QPushButton *m_profileEdit = nullptr, *m_profileRename = nullptr, *m_profileDelete = nullptr;
    QLabel *m_crumb = nullptr, *m_nameLabel = nullptr, *m_placeholder = nullptr;
    QPushButton *m_usedIn = nullptr;
    QPushButton *m_copyHere = nullptr; // Copy for this step: shared content, a copy of its own
    QTabBar *m_tabs = nullptr;
    QStackedWidget *m_pages = nullptr;
    QWidget *m_timing = nullptr, *m_top = nullptr, *m_card = nullptr;
    QFrame *m_banner = nullptr;
    QLabel *m_bannerText = nullptr;
    QListWidget *m_usage = nullptr;
    QWidget *m_valuePage = nullptr;   // the Value tab: what the content holds, and the value chosen in the library
    QVBoxLayout *m_valueLayout = nullptr;
    class QSplitter *m_valueSplit = nullptr;
    QFrame *m_band = nullptr;                    // what is edited, as wide as the inspector, in the colour of its kind
    QLabel *m_scope = nullptr;
    QPushButton *m_bandPlay = nullptr;
    QWidget *m_recalls = nullptr;
    QFrame *m_vsBar = nullptr;
    QLabel *m_vsText = nullptr;
    QPushButton *m_vsSee = nullptr, *m_vsUpdate = nullptr;
    QFrame *m_editBanner = nullptr;
    QLabel *m_editTitle = nullptr, *m_editNote = nullptr;
    QPushButton *m_editCopy = nullptr, *m_editToggle = nullptr, *m_diffOnly = nullptr;
    QWidget *m_compareRow = nullptr, *m_comparePage = nullptr, *m_hiddenRow = nullptr;
    SegmentedControl *m_compareStep = nullptr, *m_compareLibrary = nullptr;
    QLabel *m_hiddenText = nullptr;
    QStackedWidget *m_contentPages = nullptr;
    QTreeWidget *m_compareTree = nullptr;
    std::vector<ContentRow> m_rows;
    QString m_compareTitle, m_compareWhat, m_compareUnavailable, m_rowsSignature;
    int m_compareMode = 0;      // 0 the show, 1 the step before, 2 another
    bool m_otherPreset = false;
    quint64 m_otherId = 0;
    int m_differing = 0, m_differingOwners = 0;
    bool m_editing = false;     // the content's sheet is open, its values being changed
    SegmentedControl *m_modes = nullptr;
    NumberBox *m_seconds = nullptr;
    QToolButton *m_curve = nullptr;
    QLabel *m_total = nullptr, *m_help = nullptr, *m_secondsDot = nullptr, *m_curveDot = nullptr;
    QPushButton *m_reset = nullptr;
    QLineEdit *m_filter = nullptr;
    QPushButton *m_setHere = nullptr, *m_unfold = nullptr;
    QTreeWidget *m_lanes = nullptr;
    QFrame *m_bulk = nullptr;
    QLabel *m_bulkCount = nullptr;
    QWidget *m_curveTiles = nullptr, *m_anchorRow = nullptr;
};
