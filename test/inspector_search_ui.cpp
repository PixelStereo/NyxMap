// The layer inspector's header as in the mockup: the layer's picture, its name, what it is and its size; "Search a
// parameter" shows only the rows whose name holds the text (in every tab), stays through a rebuild, and shows again
// only what it hid. The fold boxes say what they hold on their title row. The preview's toolbar: the size on the left,
// Fit / Snap / Test card on the right.
#include "Engine.h"
#include "InspectorWidgets.h"
#include <pxs/devicemanager/IconRail.h>
#include "LayerInspector.h"
#include "MappingView.h"
#include "PreviewWorkspace.h"
#include "LayerTable.h"
#include <pxs/FoldBox.h>
#include "Widgets.h"
#include <QAbstractButton>
#include <QApplication>
#include <QFrame>
#include <QComboBox>
#include <QFile>
#include <QFormLayout>
#include <QTemporaryDir>
#include <QGroupBox>
#include <QLabel>
#include <QLineEdit>
#include <QTabBar>
#include <QTabWidget>
#include <QToolButton>
#include <QUndoStack>
#include <cstdio>

namespace {
// Every named row of the inspector's forms (in every tab): its name, and whether it is shown
struct Row {
    QFormLayout *form;
    int row;
    QString name;
};
// The row is kept by the search: its name, or the title of the box it is in, holds the text
bool kept(const Row &r, const QString &text)
{
    if (r.name.contains(text, Qt::CaseInsensitive)) return true;
    for (QWidget *w = r.form->parentWidget(); w; w = w->parentWidget())
        if (auto *box = qobject_cast<QGroupBox *>(w)) return box->title().contains(text, Qt::CaseInsensitive);
    return false;
}
std::vector<Row> namedRows(QWidget *root)
{
    std::vector<Row> rows;
    for (QFormLayout *form : root->findChildren<QFormLayout *>())
        for (int r = 0; r < form->rowCount(); ++r) {
            QLayoutItem *item = form->itemAt(r, QFormLayout::LabelRole);
            auto *label = item ? qobject_cast<QLabel *>(item->widget()) : nullptr;
            if (label && !label->text().trimmed().isEmpty()) rows.push_back({form, r, label->text()});
        }
    return rows;
}
} // namespace

int main(int argc, char **argv)
{
    QApplication app(argc, argv);
    theme::applyToApplication(app); // the look of the application, as main() installs it: the roles are drawn by its one style sheet
    app.setApplicationName("NyxMapInspectorSearchUITest");
    int failures = 0;
    auto check = [&](bool ok, const char *reason) {
        if (!ok) { ++failures; std::printf("FAIL inspector_search_ui: %s\n", reason); }
    };
    auto pump = [&] {
        for (int k = 0; k < 3; ++k) {
            app.processEvents();
            QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        }
    };
    const QByteArray shots = qgetenv("NYXMAP_TEST_SHOTS");
    Engine engine;
    engine.setFadesManual(true);
    const int index = engine.addLayer("Title");
    engine.setLayerText(index);

    // --- The inspector's header and its search
    {
        QUndoStack undo;
        LayerInspector inspector(&engine, &undo);
        inspector.resize(380, 1200);
        inspector.setLayer(index);
        inspector.show();
        pump();
        auto *picture = inspector.findChild<QLabel *>("layerHeadPicture");
        auto *subtitle = inspector.findChild<QLabel *>("layerHeadSubtitle");
        auto *name = inspector.findChild<QLineEdit *>("layerHeadName");
        auto *search = inspector.findChild<QLineEdit *>("inspectorSearch");
        check(picture && picture->size() == QSize(64, 38), "the header shows the layer's picture, 64 × 38");
        check(name && name->text() == "Title", "the header shows the layer's name");
        check(subtitle && subtitle->text().startsWith("Text generator · ") && subtitle->text().contains(" × "),
              "under it, what the layer is and its size");
        check(search && search->placeholderText() == "Search a parameter", "the header has the parameter search");
        if (!search) return 1;
        QImage red(112, 64, QImage::Format_RGB32);
        red.fill(Qt::red);
        inspector.setLayerPicture(engine.layerId(index), red);
        check(picture && picture->pixmap().toImage().pixelColor(32 * picture->devicePixelRatioF(), 19 * picture->devicePixelRatioF()) == QColor(Qt::red),
              "the layer's picture given by the window shows in the header");

        // A row hidden by the inspector itself (not by the search) stays hidden when the search is cleared
        std::vector<Row> rows = namedRows(&inspector);
        check(rows.size() > 6, "the inspector has named parameter rows");
        // (the opacity is in the Composite strip, always shown: the search goes through the tabs, the matte's channel here)
        auto opacity = std::find_if(rows.begin(), rows.end(), [](const Row &r) { return r.name.contains("Channel", Qt::CaseInsensitive); });
        check(opacity != rows.end(), "one of them is the track matte's channel");
        if (rows.size() < 2 || opacity == rows.end()) return 1;
        const Row hiddenByCode = rows.front().form == opacity->form && rows.front().row == opacity->row ? rows.back() : rows.front();
        hiddenByCode.form->setRowVisible(hiddenByCode.row, false);
        int shownBefore = 0;
        for (const Row &r : rows) shownBefore += r.form->isRowVisible(r.row) ? 1 : 0;

        search->setText("chan");
        pump();
        int shown = 0;
        bool others = false;
        for (const Row &r : namedRows(&inspector))
            if (r.form->isRowVisible(r.row)) {
                ++shown;
                others |= !kept(r, "chan");
            }
        check(shown >= 1 && !others, "searching shows only the rows whose name holds the text");
        auto *tabs = inspector.findChild<QTabWidget *>("layerCategoryTabs");
        int tabsShown = 0;
        for (int t = 0; tabs && t < tabs->count(); ++t) tabsShown += tabs->isTabVisible(t) ? 1 : 0;
        check(tabs && tabsShown < tabs->count(), "the tabs without such a row are put aside");
        if (!shots.isEmpty()) inspector.grab().save(QString::fromLocal8Bit(shots) + "/inspector-search.png");

        // Cleared: every row it hid is back, the one the inspector hid itself stays hidden
        search->clear();
        pump();
        int shownAfter = 0;
        for (const Row &r : namedRows(&inspector)) shownAfter += r.form->isRowVisible(r.row) ? 1 : 0;
        check(!hiddenByCode.form->isRowVisible(hiddenByCode.row), "a row the inspector hid itself stays hidden when the search is cleared");
        check(shownAfter == shownBefore, "cleared, the search shows again every row it hid");
        int visibleTabs = 0;
        for (int t = 0; tabs && t < tabs->count(); ++t) visibleTabs += tabs->isTabVisible(t) ? 1 : 0;
        check(tabs && visibleTabs == tabs->count(), "cleared, every tab is back");

        // The search stays when the inspector is made again (a lock, an animation, a shader's new inputs)
        search->setText("chan");
        pump();
        inspector.rebuild();
        pump();
        search = inspector.findChild<QLineEdit *>("inspectorSearch");
        int afterRebuild = 0, wrong = 0;
        for (const Row &r : namedRows(&inspector))
            if (r.form->isRowVisible(r.row)) {
                ++afterRebuild;
                wrong += kept(r, "chan") ? 0 : 1;
            }
        check(search && search->text() == "chan" && afterRebuild >= 1 && wrong == 0,
              "the search stays through a rebuild of the inspector");
        search->clear();
        pump();
        if (!shots.isEmpty()) inspector.grab().save(QString::fromLocal8Bit(shots) + "/inspector-header.png");
    }

    // --- An ISF generator, as in the mockup: its parameters' rows are searched
    {
        QTemporaryDir dir;
        const QString shader = dir.filePath("Two Inputs.fs");
        QFile f(shader);
        f.open(QIODevice::WriteOnly);
        f.write("/*{\"ISFVSN\":\"2\",\"CATEGORIES\":[\"Test\"],\"INPUTS\":["
                "{\"NAME\":\"brightness\",\"TYPE\":\"float\",\"DEFAULT\":0.5},"
                "{\"NAME\":\"hue\",\"TYPE\":\"float\",\"DEFAULT\":0.2}]}*/\n"
                "void main() { gl_FragColor = vec4(brightness, hue, 0.0, 1.0); }\n");
        f.close();
        const int gen = engine.addLayer("Pattern");
        QString error;
        check(engine.setLayerIsf(gen, shader, &error), "an ISF generator is loaded");
        QUndoStack undo;
        LayerInspector inspector(&engine, &undo);
        inspector.resize(380, 1200);
        inspector.setLayer(gen);
        inspector.show();
        pump();
        auto *subtitle = inspector.findChild<QLabel *>("layerHeadSubtitle");
        check(subtitle && subtitle->text().startsWith(QStringLiteral("ISF generator · ")), "an ISF generator's header says so");
        auto shown = [&](const QString &name) {
            for (const Row &r : namedRows(&inspector))
                if (r.name.compare(name, Qt::CaseInsensitive) == 0 || r.name.startsWith(name, Qt::CaseInsensitive))
                    if (r.form->isRowVisible(r.row)) return true;
            return false;
        };
        check(shown("brightness") && shown("hue"), "the shader's two inputs have their rows");
        {
            auto *strip = inspector.findChild<QFrame *>("compositeStrip");
            auto *colorSpace = inspector.findChild<QComboBox *>("sourceColorSpace");
            check(strip && colorSpace && strip->isAncestorOf(colorSpace), "the colour space is pinned in the strip, under the opacity");
            bool speed = false;
            for (auto *l : strip ? strip->findChildren<QLabel *>() : QList<QLabel *>()) speed = speed || l->text() == QLatin1String("Speed");
            check(speed, "an ISF generator has its speed in the strip");
            for (auto *l : inspector.findChildren<QLabel *>()) // and nowhere else
                if (l->text() == QLatin1String("Speed") && !(strip && strip->isAncestorOf(l))) speed = false;
            check(speed, "its speed is not repeated in the Source tab");
        }
        auto *search = inspector.findChild<QLineEdit *>("inspectorSearch");
        search->setText("hue");
        pump();
        inspector.refreshDynamic(); // what the window calls all along (the playhead, the values)
        pump();
        check(shown("hue") && !shown("brightness"), "searching a shader's input shows its row only");
        if (!shots.isEmpty()) inspector.grab().save(QString::fromLocal8Bit(shots) + "/inspector-search-isf.png");
        search->clear();
        pump();
        check(shown("brightness"), "cleared, the other input is back");
    }

    // --- A viewport: its Warp and Soft Edge say what they hold on their title row
    {
        const int vp = engine.addViewport("Projector 1", QSize(1280, 720));
        QUndoStack undo;
        LayerInspector inspector(&engine, &undo);
        inspector.resize(380, 1400);
        inspector.setLayer(vp);
        inspector.show();
        pump();
        QStringList summaries;
        for (QLabel *l : inspector.findChildren<QLabel *>("foldSummary")) summaries << l->property("summary").toString();
        check(summaries.contains("Not edited") || summaries.contains("Corner pin") || summaries.contains(QStringLiteral("Mesh 4 × 4")),
              "the Warp box says how the warp is edited");
        check(summaries.contains("none"), "the Soft Edge box says it has no ramp");
        auto *subtitle = inspector.findChild<QLabel *>("layerHeadSubtitle");
        check(subtitle && subtitle->text() == QStringLiteral("Viewport · 1280 × 720"), "a viewport's header says so, with its size");
        for (auto *tabs : inspector.findChildren<QTabWidget *>("layerCategoryTabs"))
            for (int t = 0; t < tabs->count(); ++t)
                if (tabs->tabText(t) == "Spatial") tabs->setCurrentIndex(t);
        pump();
        if (std::getenv("NYXMAP_LIST_SHEETS"))
            for (auto *g : inspector.findChildren<QGroupBox *>())
                std::printf("  BOX [%s] folded=%d visible=%d h=%d max=%d enabled=%d\n", qPrintable(g->title()), dynamic_cast<pxs::FoldBox *>(g) ? dynamic_cast<pxs::FoldBox *>(g)->folded() : -1,
                            g->isVisible(), g->height(), g->maximumHeight(), g->isEnabled());
        bool placed = false;
        for (QLabel *l : inspector.findChildren<QLabel *>("foldSummary"))
            placed |= l->isVisible() && l->width() > 20 && l->geometry().left() > 40 && l->geometry().right() <= l->parentWidget()->width();
        check(placed, "a summary shows on its box's title row, after the chevron and the title");
        if (!shots.isEmpty()) inspector.grab().save(QString::fromLocal8Bit(shots) + "/inspector-viewport.png");
    }

    // --- The preview's toolbar
    {
        auto *mapping = new MappingView(&engine); // the workspace's first view takes it
        PreviewWorkspace previews(&engine, mapping);
        previews.resize(900, 560);
        previews.show();
        pump();
        auto *size = previews.findChild<QLabel *>("previewCompositionSize");
        const QSize comp = engine.compositionSize();
        check(size && size->text() == QStringLiteral("Composition %1 × %2").arg(comp.width()).arg(comp.height()),
              "the toolbar names what the first view shows and its size");
        auto *fit = previews.findChild<QToolButton *>("previewFit");
        auto *snap = previews.findChild<QToolButton *>("previewSnap");
        auto *card = previews.findChild<QToolButton *>("previewTestCard");
        check(fit && snap && card, "the toolbar has Fit, Snap and Test card");
        if (!fit || !snap || !card) return 1;
        const bool magnetWas = magnet::enabled();
        snap->click();
        check(magnet::enabled() != magnetWas && snap->isChecked() == magnet::enabled(), "Snap is the magnetism");
        magnet::setEnabled(true);
        pump();
        check(snap->isChecked(), "Snap follows the magnetism set elsewhere");
        check(card->isEnabled(), "with a viewport, the test card can be shown");
        card->click();
        bool all = true;
        for (int i = 0; i < engine.layerCount(); ++i)
            if (const Layer *l = engine.layer(i); l && l->isViewport) all &= l->testCard;
        check(card->isChecked() && all, "Test card shows every viewport's test card");
        if (!shots.isEmpty()) previews.grab().save(QString::fromLocal8Bit(shots) + "/preview-toolbar.png");
        card->click();
        magnet::setEnabled(magnetWas);
    }

    // --- The categories: a rail of icons, each page's on / off switch, ⌥-click switching without leaving the page
    {
        QUndoStack undo;
        const int row = engine.addLayer("Switched");
        const quint64 id = engine.layerId(row);
        LayerInspector inspector(&engine, &undo);
        inspector.resize(420, 1200);
        inspector.setLayer(row);
        inspector.show();
        pump();
        auto *tabs = inspector.findChild<QTabWidget *>("layerCategoryTabs");
        auto *rail = inspector.rail();
        check(tabs && rail && tabs->tabBar()->isHidden(), "a rail of icons picks the page (the tab bar is hidden)");
        // The entry of a page on the rail, which shows the pages that can be used only
        auto entry = [&](int tab) {
            int e = 0;
            for (int t = 0; tabs && t < tab; ++t) e += tabs->isTabVisible(t) && tabs->isTabEnabled(t);
            return e;
        };
        auto *pageSwitch = inspector.findChild<Switch *>("inspectorPageSwitch");
        auto *title = inspector.findChild<QLabel *>("inspectorPageTitle");
        auto tabNamed = [&](const QString &name) {
            for (int t = 0; tabs && t < tabs->count(); ++t)
                if (tabs->tabText(t).section(' ', 0, 0) == name) return t;
            return -1;
        };
        const int colorTab = tabNamed("Color"), fxTab = tabNamed("FX"), spatialTab = tabNamed("Spatial");
        check(colorTab >= 0 && fxTab >= 0 && spatialTab >= 0 && pageSwitch && title, "Color, FX and Spatial pages, a page title with a switch");
        if (tabs && rail && pageSwitch && title && colorTab >= 0 && fxTab >= 0 && spatialTab >= 0) {
            rail->setCurrent(entry(colorTab));
            pump();
            check(tabs->currentIndex() == colorTab && title->text() == "Color" && pageSwitch->isVisible() && pageSwitch->isChecked(),
                  "a click on its icon shows the page, its title and its switch, on");
            pageSwitch->click();
            pump();
            check(!engine.layer(engine.indexOfId(id))->color.enabled, "the page's switch turns its category off");
            undo.undo();
            pump();
            check(engine.layer(engine.indexOfId(id))->color.enabled, "one undo turns it on again");
            tabs = inspector.findChild<QTabWidget *>("layerCategoryTabs");
            const int shown = tabs ? tabs->currentIndex() : -1;
            rail->switchRequested(entry(tabNamed("FX")));
            pump();
            tabs = inspector.findChild<QTabWidget *>("layerCategoryTabs");
            check(!engine.layer(engine.indexOfId(id))->effectsEnabled, "⌥-click on the FX icon switches the FX off");
            check(tabs && tabs->currentIndex() == shown, "… and the page shown stays");
            rail->switchRequested(entry(tabNamed("Spatial")));
            pump();
            const Layer *l = engine.layer(engine.indexOfId(id));
            check(!l->spatialEnabled && engine.effectiveMapping(*l).isIdentity(), "Spatial off: drawn full frame");
            engine.setParameter(id, "composite/enable", false);
            engine.setParameter(id, "blend_mode", "screen");
            l = engine.layer(engine.indexOfId(id));
            check(!l->compositeEnabled && l->shownBlend() == BlendMode::Normal && l->blend == BlendMode::Screen,
                  "Composite off: drawn Normal, its blend mode kept");
            engine.setParameter(id, "masks/enable", false);
            engine.setParameter(id, "anim/enable", false);
            l = engine.layer(engine.indexOfId(id));
            check(!l->masksEnabled && !l->animsEnabled, "Masks and Anim have their switches");
            if (!shots.isEmpty()) { // each page, as it looks
                inspector.rebuild();
                pump();
                tabs = inspector.findChild<QTabWidget *>("layerCategoryTabs");
                for (int t = 0; tabs && t < tabs->count(); ++t) {
                    if (!tabs->isTabVisible(t)) continue;
                    tabs->setCurrentIndex(t);
                    pump();
                    inspector.grab().save(QString::fromLocal8Bit(shots) + "/inspector-" + tabs->tabText(t).section(' ', 0, 0) + ".png");
                }
            }
        }
    }
    // --- One style sheet for the whole application: no widget of the inspector carries one of its own, on any page, for a layer or a
    // viewport. (A widget takes a role and a state; the colours of a swatch are painted.) The pages are made when they are shown
    {
        QUndoStack undo;
        const int plain = engine.addLayer("No sheet");
        const int vp = engine.addViewport("Projector sheet", QSize(1280, 720));
        for (const int row : {plain, vp}) {
            LayerInspector inspector(&engine, &undo);
            inspector.resize(420, 1400);
            inspector.setLayer(row);
            inspector.show();
            pump();
            auto *tabs = inspector.findChild<QTabWidget *>("layerCategoryTabs");
            check(tabs != nullptr, "the inspector has its pages");
            int carriers = 0;
            QString first;
            for (int t = 0; tabs && t < tabs->count(); ++t) {
                tabs->setCurrentIndex(t);
                pump();
                for (QWidget *w : inspector.findChildren<QWidget *>()) {
                    if (w->styleSheet().isEmpty()) continue;
                    if (!carriers++) first = QString::fromLatin1(w->metaObject()->className()) + QLatin1Char(' ') + w->objectName();
                    if (std::getenv("NYXMAP_LIST_SHEETS")) std::printf("  SHEET %s [%s] %s\n", w->metaObject()->className(), qPrintable(w->objectName()), qPrintable(w->styleSheet().left(70).simplified() + " | text=" + (qobject_cast<QLabel *>(w) ? qobject_cast<QLabel *>(w)->text().left(40) : qobject_cast<QAbstractButton *>(w) ? qobject_cast<QAbstractButton *>(w)->text() : QString()) + " | parent=" + (w->parentWidget() ? QString::fromLatin1(w->parentWidget()->metaObject()->className()) + w->parentWidget()->objectName() : QString())));
                }
            }
            if (carriers) std::printf("  %d widgets with a style sheet, the first: %s\n", carriers, qPrintable(first));
            check(carriers == 0, "no widget of the inspector carries a style sheet of its own");
        }
        // A reset label is underlined under the pointer, and keeps its role's colour when the pointer leaves
        ResetLabel label(QStringLiteral("Opacity"), [] {});
        theme::setRole(&label, "secondary");
        QEvent enter(QEvent::Enter);
        QApplication::sendEvent(&label, &enter);
        check(label.font().underline() && label.styleSheet().isEmpty(), "a reset label is underlined under the pointer");
        QEvent leave(QEvent::Leave);
        QApplication::sendEvent(&label, &leave);
        check(!label.font().underline() && label.property("role").toString() == QLatin1String("secondary"), "and the role stays when the pointer leaves");
    }
    if (const QByteArray shots = qgetenv("NYXMAP_TEST_SHOTS"); !shots.isEmpty()) { // the zoom bar over a view, for a look
        QWidget view;
        view.resize(640, 120);
        view.setStyleSheet(QStringLiteral("background:#000"));
        ZoomBar bar(&view, QStringLiteral("Fit"));
        bar.addButton(QStringLiteral("Layer"), QString())->setCheckable(true);
        bar.addButton(QStringLiteral("Fixtures"), QString());
        bar.addChannelButton([](int) {});
        bar.adjustSize();
        bar.move(20, 20);
        view.show();
        app.processEvents();
        view.grab().save(QString::fromLocal8Bit(shots) + "/zoombar.png");
        LayerTable list;
        std::vector<LayerTable::Row> rows(3);
        for (int i = 0; i < 3; ++i) rows[i].name = QStringLiteral("Layer %1").arg(i);
        list.setRows(rows);
        list.resize(520, 200);
        list.show();
        app.processEvents();
        list.grab().save(QString::fromLocal8Bit(shots) + "/pills-wide.png");
        list.resize(220, 200);
        app.processEvents();
        list.grab().save(QString::fromLocal8Bit(shots) + "/pills-narrow.png");
    }
    if (!failures) std::printf("OK inspector_search_ui\n");
    return failures ? 1 : 0;
}
