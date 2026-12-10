#pragma once
// The values of a sheet, edited in their own cells: a number dragged sideways or double-clicked to type, a switch, a menu, a text,
// a color as its square. A row gets its widget when it is first on screen, so that a sheet costs what is seen of it. The row keeps
// the text of its value (searched, copied, compared): it is only not painted under the widget.
#include <QObject>
#include <QPointer>
#include <QWidget>

#include <functional>
#include <vector>

class QTreeWidget;
class QTreeWidgetItem;

struct ValueCell {
    QWidget *widget = nullptr;   // none: the row stays text
    std::function<void()> show;  // takes the value as it is now (not over what is being dragged or typed)
};

class ValueCells : public QObject
{
public:
    using Maker = std::function<ValueCell(QTreeWidgetItem *)>;
    ValueCells(QTreeWidget *tree, int column, Maker make);

    void refresh(); // every widget shows its value again
    bool eventFilter(QObject *watched, QEvent *event) override;

private:
    void schedule();
    void furnish();

    QTreeWidget *m_tree;
    int m_column;
    Maker m_make;
    std::vector<std::pair<QPointer<QWidget>, std::function<void()>>> m_cells;
    bool m_scheduled = false;
};
