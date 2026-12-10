#include "ValueCells.h"

#include <QCoreApplication>
#include <QScrollBar>
#include <QShortcut>
#include <QStyledItemDelegate>
#include <QTimer>
#include <QTreeWidget>
#include <QWheelEvent>
#include <algorithm>

namespace {
constexpr int kAsked = Qt::UserRole + 90; // in the item, so that it goes with it when the tree is cleared

class UnderWidget final : public QStyledItemDelegate
{
public:
    UnderWidget(QTreeWidget *tree) : QStyledItemDelegate(tree), m_tree(tree) {}

protected:
    void initStyleOption(QStyleOptionViewItem *option, const QModelIndex &index) const override
    {
        QStyledItemDelegate::initStyleOption(option, index);
        if (m_tree->indexWidget(index)) option->text.clear();
    }

private:
    QTreeWidget *m_tree;
};
} // namespace

ValueCells::ValueCells(QTreeWidget *tree, int column, Maker make) : QObject(tree), m_tree(tree), m_column(column), m_make(std::move(make))
{
    tree->setItemDelegateForColumn(column, new UnderWidget(tree));
    const auto later = [this] { schedule(); };
    connect(tree->verticalScrollBar(), &QScrollBar::valueChanged, this, later);
    connect(tree, &QTreeWidget::itemExpanded, this, later);
    connect(tree, &QTreeWidget::itemCollapsed, this, later);
    // A row filtered in or out, a sheet filled again: the viewport is painted again
    tree->viewport()->installEventFilter(this);
}

void ValueCells::schedule()
{
    if (m_scheduled) return;
    m_scheduled = true;
    QTimer::singleShot(0, this, [this] {
        m_scheduled = false;
        furnish();
    });
}

void ValueCells::furnish()
{
    if (!m_tree->isVisible()) return;
    const int bottom = m_tree->viewport()->height();
    for (auto *item = m_tree->itemAt(0, 0); item && m_tree->visualItemRect(item).top() < bottom; item = m_tree->itemBelow(item)) {
        if (item->data(m_column, kAsked).toBool()) continue;
        item->setData(m_column, kAsked, true);
        ValueCell cell = m_make(item);
        if (!cell.widget) continue;
        cell.widget->setFixedHeight(std::max(14, m_tree->visualItemRect(item).height()));
        cell.widget->installEventFilter(this);
        for (QWidget *w : cell.widget->findChildren<QWidget *>()) w->installEventFilter(this);
        // Esc in a value: back to the sheet
        auto *back = new QShortcut(QKeySequence(Qt::Key_Escape), cell.widget);
        back->setContext(Qt::WidgetWithChildrenShortcut);
        connect(back, &QShortcut::activated, m_tree, [tree = m_tree] { tree->setFocus(Qt::TabFocusReason); });
        if (cell.show) cell.show();
        m_tree->setItemWidget(item, m_column, cell.widget);
        m_cells.emplace_back(cell.widget, std::move(cell.show));
    }
}

void ValueCells::refresh()
{
    m_cells.erase(std::remove_if(m_cells.begin(), m_cells.end(), [](const auto &c) { return !c.first; }), m_cells.end());
    for (const auto &[widget, show] : m_cells)
        if (widget && show) show();
}

bool ValueCells::eventFilter(QObject *watched, QEvent *event)
{
    if (watched == m_tree->viewport()) {
        if (event->type() == QEvent::Paint || event->type() == QEvent::Show || event->type() == QEvent::Resize) schedule();
        return false;
    }
    // A value taken hold of selects its row, so that what acts on the selection acts on it
    if (event->type() == QEvent::MouseButtonPress || event->type() == QEvent::FocusIn) {
        const auto *w = static_cast<QWidget *>(watched);
        QTreeWidgetItem *item = m_tree->itemAt(w->mapTo(m_tree->viewport(), w->rect().center()));
        if (item && !item->isSelected()) m_tree->setCurrentItem(item);
        return false;
    }
    if (event->type() != QEvent::Wheel) return false;
    // The wheel scrolls the sheet: it does not move a value passing under it
    const auto *wheel = static_cast<QWheelEvent *>(event);
    QWidget *view = m_tree->viewport();
    QWheelEvent copy(view->mapFromGlobal(wheel->globalPosition()), wheel->globalPosition(), wheel->pixelDelta(), wheel->angleDelta(),
                     wheel->buttons(), wheel->modifiers(), wheel->phase(), wheel->inverted(), wheel->source());
    QCoreApplication::sendEvent(view, &copy);
    event->accept();
    return true;
}
