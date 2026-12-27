#pragma once
// The inspector's own controls (the layer inspector's redesign):
// - Switch: an on / off toggle, drawn as a small track and knob (a category's page, a section)
// - SegmentedControl: a few exclusive choices side by side, in place of a combo box of five or fewer items. Its API
//   follows QComboBox's (currentIndex, setCurrentIndex, itemData, activated) so it drops in where one was

#include <QAbstractButton>
#include <QVariant>
#include <QWidget>
#include <vector>

class QButtonGroup;
class QToolButton;
class QHBoxLayout;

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

// The icon of a category, stroked with the painter's pen in `box`: on the inspector's rail (pxs::devicemanager::IconRail)
void paintCategoryIcon(QPainter &p, const QString &category, const QRectF &box);
