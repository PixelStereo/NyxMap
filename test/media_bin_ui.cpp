// The Media Bin as in its mockup: each file a card the width of the list, as tall as the picture size chosen, the card
// under the list naming the selected media, Load refused for a missing file.
#include "Engine.h"
#include "MediaBin.h"
#include "RhiDevice.h"
#include <QStandardPaths>
#include <QApplication>
#include <QElapsedTimer>
#include <QFile>
#include <QImage>
#include <QLabel>
#include <QLinearGradient>
#include <QPainter>
#include <QPushButton>
#include <QSlider>
#include <QTemporaryDir>
#include <QThread>
#include <QToolButton>
#include <QTreeWidget>
#include <QTreeWidgetItemIterator>
#include <cstdio>

int main(int argc, char **argv)
{
    QApplication app(argc, argv);
    app.setApplicationName("NyxMapMediaBinUITest");
    QStandardPaths::setTestModeEnabled(true); // the ISF pictures' cache: not the user's
    int failures = 0;
    auto check = [&](bool ok, const char *reason) {
        if (!ok) { ++failures; std::printf("FAIL media_bin_ui: %s\n", reason); }
    };
    QTemporaryDir dir;
    auto picture = [&](const QString &name, const QColor &from, const QColor &to) {
        QImage image(320, 180, QImage::Format_RGB32);
        QPainter p(&image);
        QLinearGradient g(0, 0, 320, 180);
        g.setColorAt(0, from);
        g.setColorAt(1, to);
        p.fillRect(image.rect(), g);
        p.end();
        const QString path = dir.filePath(name);
        image.save(path);
        return path;
    };
    const QString used = picture("plage_coucher.png", QColor("#3b5b8a"), QColor("#e9c37a"));
    const QString spare = picture("boucle_fumee.png", QColor("#1c2b3a"), QColor("#4f7f8c"));
    const QString gone = dir.filePath("logo_client_v3.png");
    {
        const QString moved = picture("logo_client_v3.png", Qt::black, Qt::white);
        Engine engine;
        const int layer = engine.addLayer("Beach");
        check(engine.setLayerFile(layer, used), "a layer plays a picture");
        // An ISF generator: red over its top half, blue under it (its picture is not upside down)
        const QString shader = dir.filePath("Moitie.fs");
        {
            QFile f(shader);
            f.open(QIODevice::WriteOnly);
            f.write("/*{\"ISFVSN\":\"2\",\"CATEGORIES\":[\"Test\"],\"INPUTS\":[]}*/\n"
                    "void main() { gl_FragColor = isf_FragNormCoord.y > 0.5 ? vec4(1.0, 0.0, 0.0, 1.0) : vec4(0.0, 0.0, 1.0, 1.0); }\n");
        }
        engine.addBinItems({spare, moved, shader});
        QFile::remove(moved); // the bin keeps it: missing

        MediaBin bin(&engine);
        bin.resize(420, 800);
        bin.show();
        bin.refresh();
        auto *tree = bin.findChild<QTreeWidget *>("mediaBinTree");
        auto *slider = bin.findChild<QSlider *>("mediaBinThumbSize");
        auto *name = bin.findChild<QLabel *>("mediaBinCardName");
        auto *load = bin.findChild<QPushButton *>("mediaLoadButton");
        check(tree && slider && name && load, "the bin has its list, its card's name, its Load button and its picture size");
        if (!tree || !slider || !name || !load) return 1;
        auto itemOf = [tree](const QString &path) -> QTreeWidgetItem * {
            for (QTreeWidgetItemIterator it(tree); *it; ++it)
                if ((*it)->data(0, Qt::UserRole + 1).toString() == path) return *it;
            return nullptr;
        };
        // The pictures are read off the UI thread: wait for them (the list is rebuilt as they come)
        QElapsedTimer wait;
        wait.start();
        while (wait.elapsed() < 5000 && (!itemOf(used) || itemOf(used)->icon(0).isNull() || !itemOf(spare) || itemOf(spare)->icon(0).isNull())) {
            QCoreApplication::sendPostedEvents(nullptr, QEvent::MetaCall);
            app.processEvents();
            QThread::msleep(2);
        }
        QTreeWidgetItem *beach = itemOf(used), *smoke = itemOf(spare), *logo = itemOf(gone);
        check(beach && smoke && logo, "the bin lists the used, the unused and the missing file");
        if (!beach || !smoke || !logo) return 1;
        check(beach->isFirstColumnSpanned() && smoke->isFirstColumnSpanned() && logo->isFirstColumnSpanned(),
              "a file is a card the width of the list");
        check(logo->data(0, Qt::UserRole + 2).toBool(), "a file removed from the disk is missing");

        slider->setValue(0);
        app.processEvents();
        const int small = tree->visualItemRect(beach).height();
        slider->setValue(2);
        app.processEvents();
        const int large = tree->visualItemRect(beach).height();
        check(small > 0 && large >= small + 20, "the picture size makes the cards taller");
        const int header = tree->visualItemRect(beach->parent()).height();
        check(header > 0 && header < large, "a group is a header, lower than a card");

        slider->setValue(1);
        tree->setCurrentItem(smoke);
        app.processEvents();
        check(name->text().contains("boucle_fumee.png") && load->isEnabled(), "the card names the selected file; it can be loaded");
        tree->setCurrentItem(logo);
        app.processEvents();
        check(name->text().contains("logo_client_v3.png") && !load->isEnabled(), "a missing file is not loaded (it is relinked)");

        // The ISF generator's picture: drawn on a thread of its own (where there is a GPU), else its initial
        if (const auto gpu = rhidevice::create()) {
            QElapsedTimer drawn;
            drawn.start();
            while (drawn.elapsed() < 60000 && (!itemOf(shader) || itemOf(shader)->icon(0).isNull())) {
                QCoreApplication::sendPostedEvents(nullptr, QEvent::MetaCall);
                app.processEvents();
                QThread::msleep(5);
            }
            QTreeWidgetItem *isf = itemOf(shader);
            check(isf && !isf->icon(0).isNull(), "an ISF generator's row gets its picture");
            if (isf && !isf->icon(0).isNull()) {
                const QImage pic = isf->icon(0).pixmap(QSize(96, 54)).toImage();
                const QColor top = pic.pixelColor(pic.width() / 2, pic.height() / 6);
                const QColor bottom = pic.pixelColor(pic.width() / 2, pic.height() * 5 / 6);
                check(top.red() > 200 && top.blue() < 60 && bottom.blue() > 200 && bottom.red() < 60,
                      "the ISF picture is the shader at its default values, the right way up");
            }
        } else {
            std::printf("SKIP media_bin_ui: no GPU, the ISF picture is not checked\n");
        }

        tree->setCurrentItem(beach);
        app.processEvents();
        if (const QByteArray shots = qgetenv("NYXMAP_TEST_SHOTS"); !shots.isEmpty()) {
            bin.grab().save(QString::fromLocal8Bit(shots) + "/media-bin.png");
            if (QTreeWidgetItem *isf = itemOf(shader)) { // the ISF group, with its picture
                tree->scrollToItem(isf, QAbstractItemView::PositionAtCenter);
                app.processEvents();
                bin.grab().save(QString::fromLocal8Bit(shots) + "/media-bin-isf.png");
            }
        }
    }
    if (!failures) std::printf("OK media_bin_ui\n");
    return failures ? 1 : 0;
}
