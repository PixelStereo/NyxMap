// FoldBox: a section of the layer inspector folds to its title row and opens again, by a click on the title, and keeps its state.
#include "FoldBox.h"

#include <QApplication>
#include <QLabel>
#include <QMouseEvent>
#include <QSettings>
#include <QVBoxLayout>
#include <QWidget>

#include <cstdio>

static int failures = 0;
static void check(bool ok, const char *why)
{
    if (!ok) {
        ++failures;
        std::printf("FAIL fold_box_ui: %s\n", why);
    }
}

int main(int argc, char **argv)
{
    QApplication app(argc, argv);
    // Its own settings, named: the fold state is kept in them, and must be read back on every platform
    QCoreApplication::setOrganizationName(QStringLiteral("pxs-nyxmap-tests"));
    QCoreApplication::setApplicationName(QStringLiteral("fold-box-test"));
    const QString title = QStringLiteral("Fold test section");
    QSettings().remove(QStringLiteral("ui/fold/") + title);

    QWidget host;
    auto *column = new QVBoxLayout(&host);
    auto *box = new FoldBox(title);
    column->addWidget(box);
    auto *inside = new QVBoxLayout(box);
    inside->addWidget(new QLabel(QStringLiteral("first row")));
    inside->addWidget(new QLabel(QStringLiteral("second row")));
    host.resize(300, 300);
    host.show();
    QApplication::processEvents();

    const int open = box->height();
    check(!box->folded() && open > 40, "a new section starts open, with its contents");

    box->setFolded(true);
    QApplication::processEvents();
    check(box->folded() && box->height() < open && box->maximumHeight() == box->minimumHeight(),
          "folded, the section is as high as its title row");

    // A click on the title row opens it again; the state is kept under the title
    const QPointF on(10, 4);
    QMouseEvent press(QEvent::MouseButtonPress, on, on, Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
    QApplication::sendEvent(box, &press);
    QApplication::processEvents();
    check(!box->folded() && box->height() == open, "a click on the title row opens it: its contents back in full");
    check(!QSettings().value(QStringLiteral("ui/fold/") + title, true).toBool(), "the open state is kept under the title");

    // A new section with the same title starts as it was left
    box->setFolded(true);
    QSettings().setValue(QStringLiteral("ui/fold/") + title, true);
    FoldBox again(title, false);
    check(again.folded(), "a section with the same title starts folded, as it was left");

    QSettings().remove(QStringLiteral("ui/fold/") + title);
    if (failures == 0) std::printf("OK fold_box_ui\n");
    return failures == 0 ? 0 : 1;
}
