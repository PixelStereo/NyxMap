#pragma once
// The inspector's own controls (the layer inspector's redesign):
// - Switch: an on / off toggle, drawn as a small track and knob (a category's page, a section)
// - SegmentedControl: a few exclusive choices side by side, in place of a combo box of five or fewer items. Its API
//   follows QComboBox's (currentIndex, setCurrentIndex, itemData, activated) so it drops in where one was
// - IconRail: the inspector's categories as a vertical rail of icons with their names (in place of a tab bar that ran
//   out of room). A category switched off has its icon struck through; ⌥ / Alt-click switches it without opening it

#include <QAbstractButton>
#include <QVariant>
#include <QWidget>
#include <vector>

class QButtonGroup;
class QToolButton;
class QHBoxLayout;
class QVBoxLayout;

class Switch : public QAbstractButton
{
    Q_OBJECT
public:
    explicit Switch(QWidget *parent = nullptr);
    QSize sizeHint() const override { return QSize(30, 18); }

protected:
    void paintEvent(QPaintEvent *) override;
};

class SegmentedControl : public QWidget
{
    Q_OBJECT
public:
    explicit SegmentedControl(QWidget *parent = nullptr);
    void addItem(const QString &text, const QVariant &data = {}, const QString &tip = {});
    void addItems(const QStringList &texts);
    int count() const { return int(m_buttons.size()); }
    int currentIndex() const;
    void setCurrentIndex(int i); // silent, as QComboBox's when signals are blocked
    void clearCurrent();         // none chosen (values that differ), silent
    QVariant itemData(int i) const;
    QVariant currentData() const { return itemData(currentIndex()); }
    int findData(const QVariant &data) const;
    QString itemText(int i) const;

signals:
    void activated(int index);           // chosen by the user
    void currentIndexChanged(int index); // chosen, or set

private:
    QHBoxLayout *m_layout;
    QButtonGroup *m_group;
    std::vector<QToolButton *> m_buttons;
    std::vector<QVariant> m_data;
};

class IconRail : public QWidget
{
    Q_OBJECT
public:
    explicit IconRail(QWidget *parent = nullptr);
    struct Item {
        QString name;    // the category, as its tab is named ("Source", "Composite", "Audio FX"…)
        int badge = 0;   // a count shown at its corner (0: none)
        bool switchable = false, off = false;
        int tab = -1;    // its tab
    };
    void setItems(const std::vector<Item> &items);
    void setCurrentTab(int tab);
    void setOff(int tab, bool off);
    static void paintIcon(QPainter &p, const QString &category, const QRectF &box); // also the page title's

signals:
    void picked(int tab);                           // a click: show it
    void switchRequested(int tab);                  // ⌥ / Alt-click (or ⌘): switch it, staying where one is
    void menuRequested(int tab, const QPoint &global); // right-click

private:
    class Button;
    QVBoxLayout *m_layout;
    std::vector<Button *> m_buttons;
    int m_current = -1;
};
