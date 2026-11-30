#include "MediaBin.h"
#include "Model3D.h"
#include "IsfThumbnailer.h"
#include "AudioResources.h"
#include "Engine.h"
#include "ImageFile.h"
#include "LiveInput.h"
#include "Psd.h"

#include <QAction>
#include <QCoreApplication>
#include <QDateTime>
#include <QDesktopServices>
#include <QSet>
#include <QTimer>
#include <functional>
#include <QDir>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QFileDialog>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QColorSpace>
#include "ColorInfo.h"
#include <QCheckBox>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QToolButton>
#include <QButtonGroup>
#include <QImageReader>
#include <QLabel>
#include <QMap>
#include <QMenu>
#include <QMessageBox>
#include <QMimeData>
#include <QPointer>
#include <QProcess>
#include <QPushButton>
#include <QSettings>
#include <QSlider>
#include <QThreadPool>
#include <QLineEdit>
#include <functional>
#include <QTreeWidget>
#include <QTreeWidgetItemIterator>
#include <QPainter>
#include <QMouseEvent>
#include <QPainterPath>
#include <QRegularExpression>
#include <QFrame>
#include <QStyledItemDelegate>
#include <QUrl>
#include <QVBoxLayout>

namespace {
// UsedRole: not removable (used, or always there); UsersRole: how many layers use it
enum Role { PathRole = Qt::UserRole + 1, MissingRole, UsedRole, IsfRole, CategoryRole, UsersRole, GroupOrderRole };

// The picture sizes of the list (the footer slider): the thumbnails are read at 96×54, the largest step
const QSize kThumbSizes[3] = {QSize(44, 26), QSize(58, 34), QSize(96, 54)};

// The colour of each kind, the same as its media button and its layer row
QColor kindColour(const QTreeWidgetItem *item)
{
    const QTreeWidgetItem *top = item;
    for (const QTreeWidgetItem *it = item; it; it = it->parent()) {
        if (it->text(0) == QLatin1String("ISF")) return QColor("#7ba2d8");
        top = it;
    }
    const QString root = top->text(0);
    if (root == QLatin1String("Video")) return QColor("#a598cf");
    if (root == QLatin1String("Audio")) return QColor("#62ad80");
    if (root == QLatin1String("3D")) return QColor("#6fb9c4");
    return QColor("#a3afc6");
}

QColor mixColour(const QColor &a, const QColor &b, double t)
{
    return QColor::fromRgbF(float(a.redF() + (b.redF() - a.redF()) * t), float(a.greenF() + (b.greenF() - a.greenF()) * t),
                            float(a.blueF() + (b.blueF() - a.blueF()) * t));
}

// A group's name without its count ("Videos (6)" -> "Videos", 6); -1 when it has none
QString groupName(const QString &text, int *count)
{
    static const QRegularExpression counted(QStringLiteral("^(.*?)\\s*\\((\\d+)\\)$"));
    const QRegularExpressionMatch m = counted.match(text);
    *count = m.hasMatch() ? m.captured(2).toInt() : -1;
    return m.hasMatch() ? m.captured(1) : text;
}

int leafCount(const QTreeWidgetItem *it)
{
    int n = it->childCount() == 0 && !it->data(0, PathRole).toString().isEmpty() ? 1 : 0;
    for (int c = 0; c < it->childCount(); ++c) n += leafCount(it->child(c));
    return n;
}

bool replaceable(const QTreeWidgetItem *it);

// The rows of the Media Bin, drawn as in the mockup. A file is a card: a bar in its kind's colour, its picture (or a
// stand-in: sound levels, LIVE, a missing file's warning), its name over its details, and a badge with the layers that
// use it (Relink for a missing file). A group is a header in its kind's colour with its count on the right. Only the
// drawing changes: the items keep their texts and roles (the columns still sort and the Columns menu still chooses
// what a card tells)
class BinCard : public QStyledItemDelegate
{
public:
    explicit BinCard(QTreeWidget *tree) : QStyledItemDelegate(tree), m_tree(tree) {}
    std::function<void(QTreeWidgetItem *)> onRelink; // the Relink badge of a missing file

    QSize sizeHint(const QStyleOptionViewItem &option, const QModelIndex &index) const override
    {
        const QTreeWidgetItem *item = m_tree->itemFromIndex(index);
        if (!item || index.column() != 0) return QStyledItemDelegate::sizeHint(option, index);
        const QFontMetrics fm(option.font);
        if (isFile(item)) return QSize(200, std::max(m_tree->iconSize().height(), fm.height() * 2 + 2) + 12);
        return QSize(200, depth(item) == 0 ? fm.height() + 14 : fm.height() + 10);
    }

    void paint(QPainter *painter, const QStyleOptionViewItem &option, const QModelIndex &index) const override
    {
        const QTreeWidgetItem *item = m_tree->itemFromIndex(index);
        if (!item || index.column() != 0) return QStyledItemDelegate::paint(painter, option, index);
        painter->save();
        painter->setRenderHint(QPainter::Antialiasing);
        if (isFile(item)) paintCard(painter, option, item);
        else paintGroup(painter, option, item);
        painter->restore();
    }

    bool editorEvent(QEvent *event, QAbstractItemModel *model, const QStyleOptionViewItem &option, const QModelIndex &index) override
    {
        if (event->type() == QEvent::MouseButtonRelease && onRelink) {
            auto *mouse = static_cast<QMouseEvent *>(event);
            QTreeWidgetItem *item = m_tree->itemFromIndex(index);
            if (mouse->button() == Qt::LeftButton && item && isFile(item) && relinkable(item) &&
                badgeRect(option, item).contains(mouse->position().toPoint())) {
                onRelink(item);
                return true;
            }
        }
        return QStyledItemDelegate::editorEvent(event, model, option, index);
    }

private:
    static bool isFile(const QTreeWidgetItem *it) { return !it->data(0, PathRole).toString().isEmpty(); }
    static int depth(const QTreeWidgetItem *it)
    {
        int d = 0;
        for (const QTreeWidgetItem *up = it->parent(); up; up = up->parent()) ++d;
        return d;
    }
    static bool relinkable(const QTreeWidgetItem *it) { return it->data(0, MissingRole).toBool() && replaceable(it); }
    static QRect cardRect(const QStyleOptionViewItem &option) { return option.rect.adjusted(2, 2, -4, -2); }
    static QFont smallFont(const QFont &base)
    {
        QFont f = base;
        f.setPointSizeF(std::max(8.0, base.pointSizeF() - 1.5));
        return f;
    }

    // The badge on the right: Relink (a missing file), "● 2 layers", "unused" or "not found"
    QString badgeText(const QTreeWidgetItem *it) const
    {
        if (it->data(0, MissingRole).toBool()) return replaceable(it) ? QStringLiteral("Relink") : QStringLiteral("not found");
        if (m_tree->isColumnHidden(2)) return {};
        const int users = it->data(0, UsersRole).toInt();
        return users ? QStringLiteral("● %1 layer%2").arg(users).arg(users > 1 ? QStringLiteral("s") : QString()) : QStringLiteral("unused");
    }
    QRect badgeRect(const QStyleOptionViewItem &option, const QTreeWidgetItem *it) const
    {
        const QString text = badgeText(it);
        if (text.isEmpty()) return {};
        const QFont f = smallFont(option.font);
        const QFontMetrics fm(f);
        const QRect card = cardRect(option);
        const int w = fm.horizontalAdvance(text) + 14, h = fm.height() + 4;
        return QRect(card.right() - 8 - w, card.center().y() - h / 2 + 1, w, h);
    }

    // What the second line tells: the Info column, and a colour space worth saying (as the Columns menu chooses)
    QString details(const QTreeWidgetItem *it) const
    {
        QStringList parts;
        if (!m_tree->isColumnHidden(1) && !it->text(1).isEmpty()) parts << it->text(1);
        const QString space = it->text(3);
        if (!m_tree->isColumnHidden(3) && !space.isEmpty() && space != QLatin1String("…") && !space.startsWith(QLatin1String("Unknown")) &&
            !space.startsWith(QLatin1String("Unspecified")) && !space.startsWith(QLatin1String("Not applicable")))
            parts << space;
        if (parts.isEmpty() && it->parent()) { // a generator, a shader, an input: what it is
            int n = 0;
            QString kind = groupName(it->parent()->text(0), &n);
            if (it->data(0, IsfRole).toBool() && it->parent()->parent() && it->parent()->parent()->parent() &&
                it->parent()->parent()->parent()->text(0) == QLatin1String("ISF"))
                kind = QStringLiteral("ISF · ") + kind;
            parts << kind;
        }
        return parts.join(QStringLiteral(" · "));
    }

    void paintCard(QPainter *p, const QStyleOptionViewItem &option, const QTreeWidgetItem *it) const
    {
        const bool missing = it->data(0, MissingRole).toBool();
        const bool used = it->data(0, UsersRole).toInt() > 0;
        const bool selected = option.state & QStyle::State_Selected, hover = option.state & QStyle::State_MouseOver;
        const QColor kind = missing ? QColor(255, 110, 95) : kindColour(it);
        const QColor base(31, 31, 36);
        const QRect card = cardRect(option);
        QPainterPath shape;
        shape.addRoundedRect(QRectF(card), 8, 8);
        QColor fill = missing ? QColor(43, 31, 34) : used ? QColor(42, 42, 49) : base;
        if (hover && !selected) fill = fill.lighter(112);
        if (selected) fill = mixColour(QColor(42, 42, 49), kind, 0.22);
        p->fillPath(shape, fill);
        if (selected) p->strokePath(shape, QPen(mixColour(kind, base, 0.25), 1));
        p->save(); // the bar of its kind, along the left edge
        p->setClipPath(shape);
        p->fillRect(QRect(card.left(), card.top(), 3, card.height()), kind);
        p->restore();

        const QSize thumbSize = m_tree->iconSize();
        const QRect thumb(card.left() + 9, card.center().y() - thumbSize.height() / 2 + 1, thumbSize.width(), thumbSize.height());
        paintThumb(p, thumb, it, kind);

        const QRect badge = badgeRect(option, it);
        const QString badgeLabel = badgeText(it);
        const QFont small = smallFont(option.font);
        if (!badgeLabel.isEmpty()) {
            p->setFont(small);
            if (missing && replaceable(it)) {
                p->setBrush(QColor(255, 110, 95));
                p->setPen(Qt::NoPen);
                p->drawRoundedRect(badge, 6, 6);
                QFont bold = small;
                bold.setBold(true);
                p->setFont(bold);
                p->setPen(QColor(22, 22, 27));
            } else if (used && !missing) {
                p->setBrush(QColor(kind.red(), kind.green(), kind.blue(), 0x38));
                p->setPen(Qt::NoPen);
                p->drawRoundedRect(badge, badge.height() / 2.0, badge.height() / 2.0);
                QFont bold = small;
                bold.setBold(true);
                p->setFont(bold);
                p->setPen(mixColour(kind, Qt::white, 0.45));
            } else {
                p->setPen(missing ? QColor(201, 138, 131) : QColor(111, 111, 121));
            }
            p->drawText(badge, Qt::AlignCenter, badgeLabel);
        }

        const int textLeft = thumb.right() + 9;
        const int textRight = (badge.isValid() ? badge.left() : card.right()) - 8;
        const int width = std::max(0, textRight - textLeft);
        QFont name = option.font;
        name.setBold(used || missing);
        const QFontMetrics nameMetrics(name), smallMetrics(small);
        const int top = card.center().y() - (nameMetrics.height() + smallMetrics.height()) / 2 + 1;
        p->setFont(name);
        p->setPen(missing ? QColor(255, 142, 128) : used || selected ? QColor(225, 225, 228) : QColor(164, 164, 173));
        p->drawText(QRect(textLeft, top, width, nameMetrics.height()), Qt::AlignLeft | Qt::AlignVCenter,
                    nameMetrics.elidedText(it->text(0), Qt::ElideMiddle, width));
        p->setFont(small);
        p->setPen(missing ? QColor(201, 138, 131) : used ? QColor(141, 141, 152) : QColor(111, 111, 121));
        const QString second = missing ? QStringLiteral("File not found") : details(it);
        p->drawText(QRect(textLeft, top + nameMetrics.height(), width, smallMetrics.height()), Qt::AlignLeft | Qt::AlignVCenter,
                    smallMetrics.elidedText(second, Qt::ElideRight, width));
    }

    // Its picture, or what stands for it: a missing file's warning, LIVE for a stream or an input, a sound's levels, the
    // initial of a generator
    void paintThumb(QPainter *p, const QRect &r, const QTreeWidgetItem *it, const QColor &kind) const
    {
        const QString path = it->data(0, PathRole).toString();
        QPainterPath shape;
        shape.addRoundedRect(QRectF(r), 5, 5);
        if (it->data(0, MissingRole).toBool()) {
            p->setPen(QPen(kind, 1, Qt::DashLine));
            p->setBrush(Qt::NoBrush);
            p->drawRoundedRect(QRectF(r).adjusted(0.5, 0.5, -0.5, -0.5), 5, 5);
            QFont f = p->font();
            f.setPixelSize(std::max(10, r.height() / 2));
            p->setFont(f);
            p->drawText(r, Qt::AlignCenter, QStringLiteral("⚠"));
            return;
        }
        p->save();
        p->setClipPath(shape);
        const QIcon icon = it->icon(0);
        const bool live = Engine::isStreamUrl(path) || !liveInputUriOfPath(path).isEmpty() || isAudioInputUri(path);
        QTreeWidgetItem *root = const_cast<QTreeWidgetItem *>(it);
        while (root->parent()) root = root->parent();
        const bool audio = root->text(0) == QLatin1String("Audio");
        if (!icon.isNull()) {
            const qreal dpr = p->device() ? p->device()->devicePixelRatioF() : 1.0;
            const QPixmap pm = icon.pixmap(QSize(96, 54));
            const QSize fitted = pm.size().scaled(r.size() * dpr, Qt::KeepAspectRatioByExpanding);
            const QPixmap scaled = pm.scaled(fitted, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
            const QRect source((scaled.width() - int(r.width() * dpr)) / 2, (scaled.height() - int(r.height() * dpr)) / 2,
                               int(r.width() * dpr), int(r.height() * dpr));
            p->drawPixmap(r, scaled, source);
            static const QRegularExpression clock(QStringLiteral("\\b(\\d+:\\d\\d(?::\\d\\d)?)\\b"));
            const QRegularExpressionMatch m = clock.match(it->text(1));
            if (m.hasMatch() && r.height() >= 30) { // its duration over the picture
                QFont f = p->font();
                f.setPixelSize(9);
                p->setFont(f);
                const QString d = m.captured(1);
                const int w = QFontMetrics(f).horizontalAdvance(d) + 6;
                const QRect tag(r.right() - w - 2, r.bottom() - 13, w, 12);
                p->setPen(Qt::NoPen);
                p->setBrush(QColor(0, 0, 0, 180));
                p->drawRoundedRect(tag, 3, 3);
                p->setPen(QColor(225, 225, 228));
                p->drawText(tag, Qt::AlignCenter, d);
            }
        } else if (live) {
            p->fillRect(r, QColor(23, 23, 28));
            QFont f = p->font();
            f.setBold(true);
            f.setPixelSize(std::max(8, r.height() / 3));
            p->setFont(f);
            p->setPen(QColor(111, 185, 196));
            p->drawText(r, Qt::AlignCenter, QStringLiteral("LIVE"));
        } else if (audio) {
            p->fillRect(r, mixColour(QColor(23, 23, 28), kind, 0.16));
            const int bars = 5, gap = 2, pad = std::max(3, r.height() / 7);
            const qreal w = (r.width() - 2.0 * pad - gap * (bars - 1)) / bars;
            const uint seed = qHash(path);
            for (int b = 0; b < bars; ++b) {
                const qreal level = 0.3 + 0.7 * (((seed >> (b * 5)) & 31) / 31.0);
                const qreal h = (r.height() - 2.0 * pad) * level;
                p->fillRect(QRectF(r.left() + pad + b * (w + gap), r.bottom() - pad - h + 1, w, h), kind);
            }
        } else {
            QLinearGradient g(r.topLeft(), r.bottomRight());
            g.setColorAt(0, mixColour(QColor(23, 23, 28), kind, 0.35));
            g.setColorAt(1, mixColour(QColor(23, 23, 28), kind, 0.12));
            p->fillRect(r, g);
            QFont f = p->font();
            f.setBold(true);
            f.setPixelSize(std::max(9, r.height() / 2));
            p->setFont(f);
            p->setPen(mixColour(kind, Qt::white, 0.2));
            p->drawText(r, Qt::AlignCenter, it->text(0).left(1).toUpper());
        }
        p->restore();
    }

    // A group: Video, Audio, 3D in capitals with their bar; their groups in their colour; the ISF categories quieter.
    // The count on the right
    void paintGroup(QPainter *p, const QStyleOptionViewItem &option, const QTreeWidgetItem *it) const
    {
        const int level = depth(it);
        const QColor kind = kindColour(it);
        int count = -1;
        const QString name = groupName(it->text(0), &count);
        if (count < 0) count = leafCount(it);
        const QRect r = option.rect.adjusted(2, 0, -6, 0);
        QFont f = option.font;
        int x = r.left() + 2;
        if (level == 0) {
            p->fillRect(QRect(x, r.center().y() - 7, 3, 14), kind);
            x += 9;
            f.setBold(true);
            f.setCapitalization(QFont::AllUppercase);
            f.setLetterSpacing(QFont::AbsoluteSpacing, 0.8);
            p->setPen(QPen(QColor(44, 44, 51), 1));
            p->drawLine(r.left(), r.bottom(), r.right(), r.bottom());
            p->setPen(kind);
        } else if (level == 1) {
            f = smallFont(f);
            f.setBold(true);
            f.setCapitalization(QFont::AllUppercase);
            f.setLetterSpacing(QFont::AbsoluteSpacing, 0.6);
            p->setPen(mixColour(kind, QColor(31, 31, 36), 0.12));
        } else {
            f.setItalic(true);
            p->setPen(QColor(200, 200, 205));
        }
        p->setFont(f);
        const QFont countFont = smallFont(option.font);
        const QString countText = QStringLiteral("%1 item%2").arg(count).arg(count == 1 ? QString() : QStringLiteral("s"));
        const int countWidth = QFontMetrics(countFont).horizontalAdvance(countText);
        p->drawText(QRect(x, r.top(), std::max(0, r.right() - countWidth - 8 - x), r.height()), Qt::AlignLeft | Qt::AlignVCenter,
                    QFontMetrics(f).elidedText(name, Qt::ElideRight, std::max(0, r.right() - countWidth - 8 - x)));
        p->setFont(countFont);
        p->setPen(QColor(141, 141, 152));
        p->drawText(r, Qt::AlignRight | Qt::AlignVCenter, countText);
    }

    QTreeWidget *m_tree;
};

// One colour rule for every row of the Media Bin, whatever its group: red when its file or source is missing,
// white when a layer uses it, grey when it sits in the bin unused.
QColor binRowColour(bool missing, bool used)
{
    if (missing) return QColor(255, 110, 95);
    return used ? QColor(225, 225, 228) : QColor(170, 170, 175);
}
void setRowColour(QTreeWidgetItem *it, bool missing, bool used)
{
    for (int c = 0; c < 4; ++c) it->setForeground(c, binRowColour(missing, used));
}

class BinItem : public QTreeWidgetItem
{
public:
    using QTreeWidgetItem::QTreeWidgetItem;
    bool operator<(const QTreeWidgetItem &other) const override
    {
        const auto *tree = treeWidget();
        const int column = tree ? tree->sortColumn() : 0;
        const QVariant group = data(0, GroupOrderRole), otherGroup = other.data(0, GroupOrderRole);
        if (group.isValid() && otherGroup.isValid()) {
            // Sorting media must not shuffle their top-level type groups.
            return tree && tree->header()->sortIndicatorOrder() == Qt::DescendingOrder
                       ? group.toInt() > otherGroup.toInt() : group.toInt() < otherGroup.toInt();
        }
        if (column == 2) {
            const int count = data(0, UsersRole).toInt(), otherCount = other.data(0, UsersRole).toInt();
            if (count != otherCount) return count < otherCount;
        } else {
            const int compared = QString::localeAwareCompare(text(column), other.text(column));
            if (compared) return compared < 0;
        }
        const int name = QString::localeAwareCompare(text(0), other.text(0));
        return name ? name < 0 : data(0, PathRole).toString() < other.data(0, PathRole).toString();
    }
};

// Updating a sort key can move an item immediately. Batch updates keep child
// iteration safe and sort once after usage/metadata/discovery changes are complete.
class SortingPause
{
public:
    explicit SortingPause(QTreeWidget *tree) : m_tree(tree), m_enabled(tree->isSortingEnabled())
    { if (m_enabled) m_tree->setSortingEnabled(false); }
    ~SortingPause() { if (m_enabled) m_tree->setSortingEnabled(true); }
private:
    QTreeWidget *m_tree;
    bool m_enabled;
};

// Replace… works on files: media, and ISF generators (not Text, Timecode or the live inputs)
bool replaceable(const QTreeWidgetItem *it)
{
    const QString p = it->data(0, PathRole).toString();
    return !p.isEmpty() && !Engine::isStreamUrl(p) && (!it->data(0, IsfRole).toBool() || Engine::isIsfFile(p));
}

// Media Bin tree: drag items onto layers, drop files to import them.
class BinTree : public QTreeWidget
{
public:
    std::function<void(const QStringList &)> onDrop;

protected:
    QMimeData *mimeData(const QList<QTreeWidgetItem *> &items) const override
    {
        auto *m = new QMimeData;
        QList<QUrl> urls;
        for (QTreeWidgetItem *it : items) {
            const QString p = it->data(0, PathRole).toString();
            // A stream as a (virtual) path, as the live inputs are: dropped onto a layer like a file
            if (!p.isEmpty() && !it->data(0, MissingRole).toBool())
                urls << QUrl::fromLocalFile(Engine::isStreamUrl(p) ? Engine::streamPath(p) : p);
        }
        m->setUrls(urls);
        return m;
    }
    QStringList mimeTypes() const override { return {QStringLiteral("text/uri-list")}; }
    Qt::DropActions supportedDropActions() const override { return Qt::CopyAction; }
    void dragEnterEvent(QDragEnterEvent *e) override
    {
        if (e->source() == this || !e->mimeData()->hasUrls()) {
            e->ignore();
            return;
        }
        e->acceptProposedAction();
    }
    void dragMoveEvent(QDragMoveEvent *e) override
    {
        if (e->source() == this) e->ignore();
        else e->acceptProposedAction();
    }
    void dropEvent(QDropEvent *e) override
    {
        QStringList paths;
        for (const QUrl &u : e->mimeData()->urls())
            if (u.isLocalFile()) paths << u.toLocalFile();
        if (onDrop) onDrop(paths);
        e->acceptProposedAction();
    }
};

QString fmtDuration(double s)
{
    const int t = int(s + 0.5);
    return t >= 3600 ? QStringLiteral("%1:%2:%3").arg(t / 3600).arg((t / 60) % 60, 2, 10, QChar('0')).arg(t % 60, 2, 10, QChar('0'))
                     : QStringLiteral("%1:%2").arg(t / 60, 2, 10, QChar('0')).arg(t % 60, 2, 10, QChar('0'));
}
} // namespace

MediaBin::MediaBin(Engine *engine, QWidget *parent) : QWidget(parent), m_engine(engine)
{
    m_isfThumbs = new IsfThumbnailer(this);
    // Each picture as it comes: on the rows of that shader only (the list is not rebuilt for each)
    connect(m_isfThumbs, &IsfThumbnailer::ready, this, [this](const QString &path, const QImage &picture) {
        m_thumbs[path] = QIcon(QPixmap::fromImage(picture));
        for (QTreeWidgetItemIterator it(m_tree); *it; ++it)
            if ((*it)->data(0, IsfRole).toBool() && (*it)->data(0, PathRole).toString() == path && !(*it)->data(0, MissingRole).toBool())
                (*it)->setIcon(0, m_thumbs[path]);
    });
    auto *v = new QVBoxLayout(this);
    v->setContentsMargins(8, 8, 4, 4);
    v->setSpacing(6);
    auto *head = new QHBoxLayout;
    head->addWidget(new QLabel(QStringLiteral("<b>Media Bin</b>")));
    head->addStretch();
    m_rebuild = new QToolButton;
    m_rebuild->setObjectName(QStringLiteral("rebuild"));
    m_rebuild->setText(QStringLiteral("⟳"));
    m_rebuild->setToolTip(QStringLiteral("Rebuild: read the files again (missing, changed), look for the live inputs and "
                                         "scan the ISF library folders again"));
    head->addWidget(m_rebuild);
    auto *import = new QPushButton(QStringLiteral("Import…"));
    import->setObjectName(QStringLiteral("mediaBinImport"));
    import->setToolTip(QStringLiteral("Add videos, images, sounds or ISF generators, an image sequence (a folder of "
                                      "numbered pictures) or a network stream to the Media Bin"));
    auto *importMenu = new QMenu(import);
    importMenu->addAction(QStringLiteral("Files…"), this, &MediaBin::importDialog);
    importMenu->addAction(QStringLiteral("Image Sequence (Folder)…"), this, &MediaBin::importSequenceDialog);
    importMenu->addAction(QStringLiteral("Add Stream URL…"), this, &MediaBin::addStreamDialog);
    import->setMenu(importMenu);
    import->setStyleSheet(QStringLiteral("QPushButton { background:#a598cf; color:#16161b; border:none; border-radius:6px; padding:4px 12px; "
                                         "font-weight:600; } QPushButton:hover { background:#b6abdb; } "
                                         "QPushButton::menu-indicator { width:0; }"));
    head->addWidget(import);
    v->addLayout(head);
    // The media to show, as coloured buttons (the colour of each kind is the same in the layer list). Video, 3D and Audio
    // add up; All selects them all, or takes them all away when they are all shown
    {
        struct Pill { const char *name; const char *colour; const char *tip; };
        static const Pill pills[5] = {{"All", "#a3afc6", "Show all media"},
                                      {"Video", "#a598cf", "Show videos, images, texts and live inputs"},
                                      {"Audio", "#62ad80", "Show sounds, instruments and audio inputs"},
                                      {"3D", "#6fb9c4", "Show 3D models and primitives"},
                                      {"ISF", "#7ba2d8", "Show the ISF generators and effects"}};
        auto *row = new QHBoxLayout;
        row->setSpacing(6);
        auto *group = new QButtonGroup(this);
        group->setExclusive(false);
        // Shown in this order: All, Video, ISF, 3D, Audio (m_typePills keeps All 0, Video 1, Audio 2, 3D 3, ISF 4)
        for (int i : {0, 1, 4, 3, 2}) {
            auto *pill = new QToolButton;
            pill->setObjectName(QStringLiteral("typePill%1").arg(QLatin1String(pills[i].name)));
            pill->setCheckable(true);
            pill->setChecked(true); // everything shown at first
            pill->setText(QLatin1String(pills[i].name));
            pill->setToolTip(QLatin1String(pills[i].tip));
            pill->setCursor(Qt::PointingHandCursor);
            pill->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
            const QString c = QLatin1String(pills[i].colour);
            // As in the mockup: All filled when everything is shown; a kind shown is dark with its colour, one put aside
            // is dimmed
            pill->setStyleSheet(i == 0 ? QStringLiteral("QToolButton { background:#2a2a31; color:%1; border:1px solid #4a4a52; "
                                                        "border-bottom:3px solid #4a4a52; border-radius:8px; padding:5px 10px; font-weight:600; }"
                                                        "QToolButton:hover { background:#404048; }"
                                                        "QToolButton:checked { background:%1; color:#16161b; border:1px solid %1; "
                                                        "border-bottom:3px solid %1; }").arg(c)
                                       : QStringLiteral("QToolButton { background:#26262b; color:#6f6f79; border:1px solid #3a3a42; "
                                                        "border-bottom:3px solid #3a3a42; border-radius:8px; padding:5px 10px; font-weight:600; }"
                                                        "QToolButton:hover { background:#404048; }"
                                                        "QToolButton:checked { background:#35353b; color:%1; border:1px solid #4a4a52; "
                                                        "border-bottom:3px solid %1; }").arg(c));
            group->addButton(pill, i);
            row->addWidget(pill);
            m_typePills[size_t(i)] = pill;
        }
        connect(group, &QButtonGroup::idClicked, this, [this](int id) {
            const bool all = m_typePills[0]->isChecked();
            if (id == 0) { // All: every kind follows it
                for (int k = 1; k < 5; ++k) setPillChecked(k, all);
            } else {
                m_typePills[0]->blockSignals(true);
                m_typePills[0]->setChecked(m_typePills[1]->isChecked() && m_typePills[2]->isChecked() && m_typePills[3]->isChecked() &&
                                           m_typePills[4]->isChecked());
                m_typePills[0]->blockSignals(false);
            }
            applyFilter();
        });
        v->addLayout(row);
    }
    m_search = new QLineEdit;
    m_search->setPlaceholderText(QStringLiteral("Search…"));
    m_search->setClearButtonEnabled(true);
    m_search->setToolTip(QStringLiteral("Shows only the media and generators whose name contains this text"));
    auto *filters = new QHBoxLayout;
    filters->setSpacing(4);
    filters->addWidget(m_search, 1);
    m_kind = new QComboBox;
    m_kind->setObjectName(QStringLiteral("kindFilter"));
    m_kind->addItems({QStringLiteral("All Kinds"), QStringLiteral("Files"), QStringLiteral("Generators"), QStringLiteral("Inputs"),
                      QStringLiteral("ISF")});
    m_kind->setToolTip(QStringLiteral("Files: videos, images and sounds; Generators; live Inputs; the ISF library"));
    filters->addWidget(m_kind);
    m_usage = new QComboBox;
    m_usage->setObjectName(QStringLiteral("usageFilter"));
    m_usage->addItems({QStringLiteral("All"), QStringLiteral("Used"), QStringLiteral("Unused")});
    m_usage->setToolTip(QStringLiteral("Used: only what the layers use; Unused: only what no layer uses"));
    filters->addWidget(m_usage);
    v->addLayout(filters);
    connect(m_search, &QLineEdit::textChanged, this, &MediaBin::applyFilter);
    connect(m_kind, &QComboBox::currentIndexChanged, this, &MediaBin::applyFilter);
    connect(m_usage, &QComboBox::currentIndexChanged, this, &MediaBin::applyFilter);

    auto *tree = new BinTree;
    m_tree = tree;
    m_tree->setObjectName(QStringLiteral("mediaBinTree"));
    m_tree->setColumnCount(4);
    m_tree->setHeaderLabels({QStringLiteral("File"), QStringLiteral("Info"), QStringLiteral("Layers"), QStringLiteral("Color space")});
    m_tree->setRootIsDecorated(true);
    m_tree->setSelectionMode(QAbstractItemView::ExtendedSelection);
    m_tree->setDragEnabled(true);
    m_tree->setAcceptDrops(true);
    m_tree->setDragDropMode(QAbstractItemView::DragDrop);
    m_tree->setDefaultDropAction(Qt::CopyAction);
    m_tree->setContextMenuPolicy(Qt::CustomContextMenu);
    // Rows of their own heights: a file is a card as tall as its picture, a group a header
    m_tree->setUniformRowHeights(false);
    auto *cards = new BinCard(m_tree);
    cards->onRelink = [this](QTreeWidgetItem *it) {
        m_tree->setCurrentItem(it);
        relinkSelected();
    };
    m_tree->setItemDelegateForColumn(0, cards);
    m_tree->viewport()->setAttribute(Qt::WA_Hover);
    m_tree->setFrameShape(QFrame::NoFrame);
    m_tree->setStyleSheet(QStringLiteral("QTreeView { background:#1f1f24; show-decoration-selected:0; }"
                                         "QTreeView::item:selected, QTreeView::item:hover { background:transparent; }"
                                         "QHeaderView::section { background:#1f1f24; color:#8d8d98; border:none; "
                                         "border-bottom:1px solid #2c2c33; padding:2px 6px; }"));
    m_tree->setIndentation(12); // ISF > Generators > category > shader: keep room for the names
    m_tree->header()->setStretchLastSection(false);
    m_tree->header()->setSectionResizeMode(0, QHeaderView::Stretch);
    m_tree->header()->setSectionResizeMode(1, QHeaderView::Interactive);
    m_tree->header()->setSectionResizeMode(2, QHeaderView::Fixed);
    m_tree->setColumnWidth(1, 120);
    m_tree->setColumnWidth(2, 72);
    m_tree->header()->setSectionResizeMode(3, QHeaderView::Interactive);
    m_tree->setColumnWidth(3, 170);
    auto *header = m_tree->header();
    header->setSectionsClickable(true);
    header->setSortIndicatorShown(true);
    header->setContextMenuPolicy(Qt::CustomContextMenu);
    header->setToolTip(QStringLiteral("Click to sort; click again to reverse. Right-click to choose visible columns."));
    auto *columns = new QToolButton;
    columns->setObjectName(QStringLiteral("mediaBinColumns"));
    columns->setText(QStringLiteral("Columns"));
    columns->setToolTip(QStringLiteral("Choose visible columns; File is always shown"));
    columns->setPopupMode(QToolButton::InstantPopup);
    auto *columnMenu = new QMenu(columns);
    columns->setMenu(columnMenu);
    head->insertWidget(1, columns);
    const QStringList columnKeys{QStringLiteral("file"), QStringLiteral("info"), QStringLiteral("layers"), QStringLiteral("colorSpace")};
    QSettings preferences;
    for (int column = 0; column < m_tree->columnCount(); ++column) {
        const QString key = QStringLiteral("mediaBin/columns/") + columnKeys[column];
        const bool visible = column == 0 || preferences.value(key, true).toBool();
        m_tree->setColumnHidden(column, !visible);
        auto *action = columnMenu->addAction(m_tree->headerItem()->text(column));
        action->setCheckable(true);
        action->setChecked(visible);
        action->setEnabled(column != 0);
        if (column == 0) continue;
        connect(action, &QAction::toggled, this, [this, column, key](bool shown) {
            m_tree->setColumnHidden(column, !shown);
            m_tree->viewport()->update(); // what the cards tell follows the columns shown
            QSettings().setValue(key, shown);
            if (!shown && m_tree->sortColumn() == column) m_tree->sortItems(0, Qt::AscendingOrder);
        });
    }
    connect(header, &QHeaderView::customContextMenuRequested, this, [header, columnMenu](const QPoint &pos) {
        columnMenu->exec(header->mapToGlobal(pos));
    });
    int sortColumn = preferences.value(QStringLiteral("mediaBin/sortColumn"), 0).toInt();
    auto sortOrder = preferences.value(QStringLiteral("mediaBin/sortOrder"), int(Qt::AscendingOrder)).toInt() == int(Qt::DescendingOrder)
                         ? Qt::DescendingOrder : Qt::AscendingOrder;
    if (sortColumn < 0 || sortColumn >= m_tree->columnCount() || m_tree->isColumnHidden(sortColumn)) {
        sortColumn = 0;
        sortOrder = Qt::AscendingOrder;
    }
    header->setSortIndicator(sortColumn, sortOrder);
    connect(header, &QHeaderView::sortIndicatorChanged, this, [](int column, Qt::SortOrder order) {
        QSettings settings;
        settings.setValue(QStringLiteral("mediaBin/sortColumn"), column);
        settings.setValue(QStringLiteral("mediaBin/sortOrder"), int(order));
    });
    m_tree->setTextElideMode(Qt::ElideMiddle);
    m_tree->setToolTip(QStringLiteral("Drag an item onto a layer (layer list, or the Source tab of the layer) to load it.\n"
                                      "ISF FX dragged onto a layer join its FX chain.\n"
                                      "Double-click: load into the selected layer."));
    tree->onDrop = [this](const QStringList &p) { importFiles(p); };
    m_videoRoot = new BinItem(m_tree, {QStringLiteral("Video")});
    m_audioRoot = new BinItem(m_tree, {QStringLiteral("Audio")});
    m_videos = new BinItem(m_videoRoot, {QStringLiteral("Videos")});
    m_images = new BinItem(m_videoRoot, {QStringLiteral("Images")});
    m_3dRoot = new BinItem(m_tree, {QStringLiteral("3D")});
    m_models = new BinItem(m_3dRoot, {QStringLiteral("3D Models")});
    m_models->setToolTip(0, QStringLiteral("FBX, glTF, GLB, OBJ: dropped onto a layer, it goes into a 3D scene (one is made "
                                           "around it); dropped onto a 3D scene, it becomes one of its objects"));
    // The generators, built in, always there: Text, Timecode, Countdown, Stopwatch, Clock, Line
    m_generators = new BinItem(m_videoRoot, {QStringLiteral("Generators")});
    auto generator = [](QTreeWidgetItem *group, const QString &name, const QString &path) {
        auto *it = new BinItem(group);
        it->setData(0, PathRole, path);
        it->setData(0, IsfRole, true); // no file: not relinked
        it->setData(0, MissingRole, false);
        it->setData(0, UsedRole, true); // not removable
        it->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable | Qt::ItemIsDragEnabled);
        it->setText(0, name);
        it->setTextAlignment(2, Qt::AlignCenter);
        setRowColour(it, false, false); // until a layer uses it (show, below)
        return it;
    };
    m_text = generator(m_generators, QStringLiteral("Text"), kTextGeneratorPath);
    m_cursive = generator(m_generators, QStringLiteral("Cursive"), kCursiveGeneratorPath);
    m_timecode = generator(m_generators, QStringLiteral("Timecode"), kTimecodeGeneratorPath);
    for (ClockKind k : {ClockKind::Countdown, ClockKind::Stopwatch, ClockKind::Clock})
        m_clocks[int(k)] = generator(m_generators, clockKindName(k), clockGeneratorPath(k));
    m_line = generator(m_generators, QStringLiteral("Line"), kLineGeneratorPath);
    // Web Page: only when the application has a browser (Qt WebEngine)
    m_web = webPagesAvailable() ? generator(m_generators, QStringLiteral("Web Page"), kWebGeneratorPath) : nullptr;
    // 3D primitives, built in: onto a layer, into a new 3D scene; onto a scene, one of its objects
    m_primitives = new BinItem(m_3dRoot, {QStringLiteral("3D Primitives")});
    auto *primitive = generator(m_primitives, QStringLiteral("Primitive 3D"), Model3D::primitivePath(QStringLiteral("Cube")));
    primitive->setText(1, QStringLiteral("3D primitive"));
    primitive->setText(3, QStringLiteral("Not applicable"));
    primitive->setToolTip(0, QStringLiteral("Add a 3D primitive. Choose its shape in the object's Source tab."));
    auto *shape3d = generator(m_primitives, QStringLiteral("Path"), kPath3dPath);
    shape3d->setText(1, QStringLiteral("3D points"));
    shape3d->setText(3, QStringLiteral("Not applicable"));
    shape3d->setToolTip(0, QStringLiteral("Points laid out by a rule (circle, rectangle, line, grid, spiral, sphere, random): a path "
                                          "for lights and the camera. Drop it onto a 3D scene."));
    auto *camera3d = generator(m_primitives, QStringLiteral("Camera"), kCamera3dPath);
    camera3d->setText(1, QStringLiteral("3D camera"));
    camera3d->setText(3, QStringLiteral("Not applicable"));
    camera3d->setToolTip(0, QStringLiteral("A camera of a 3D scene: several per scene, the scene seen through the one it chooses. "
                                           "It looks at an object (an Empty, a model…) and can follow a Path. Drop it onto a 3D scene."));
    auto *empty3d = generator(m_primitives, QStringLiteral("Empty"), kEmpty3dPath);
    empty3d->setText(1, QStringLiteral("3D point"));
    empty3d->setText(3, QStringLiteral("Not applicable"));
    empty3d->setToolTip(0, QStringLiteral("A point of a 3D scene (a Merge 3D): place objects under it, aim a light or the camera "
                                          "at it. Drop it onto a 3D scene."));
    m_inputs = new BinItem(m_videoRoot, {QStringLiteral("Inputs")});
    m_isf = new BinItem(m_videoRoot, {QStringLiteral("ISF")});
    m_isfGenerators = new BinItem(m_isf, {QStringLiteral("Generators")});

    m_audios = new BinItem(m_audioRoot, {QStringLiteral("Sounds")});
    m_audioGenerators = new BinItem(m_audioRoot, {QStringLiteral("Generators")});
    const auto generatorFolder = AudioResources::generatorsFolder();
    const QDir audioGenerators(generatorFolder);
    if (!generatorFolder.isEmpty())
        for (const auto &[name, file] : {std::pair{QStringLiteral("FM"), QStringLiteral("FM")},
                                         std::pair{QStringLiteral("Granular"), QStringLiteral("Granular")},
                                         std::pair{QStringLiteral("White Noise"), QStringLiteral("White Noise")},
                                         std::pair{QStringLiteral("Pink Noise"), QStringLiteral("Pink Noise")},
                                         std::pair{QStringLiteral("Video Sonification"), QStringLiteral("Video")}}) {
            const QString path = audioGenerators.filePath(file + QStringLiteral(".nyxaudio"));
            if (QFileInfo::exists(path))
                generator(m_audioGenerators, name, path);
        }
    m_audioInputs = new BinItem(m_audioRoot, {QStringLiteral("Inputs")});

    int groupOrder = 0;
    const QList<QTreeWidgetItem *> groups{m_videoRoot, m_audioRoot, m_3dRoot, m_videos, m_images, m_models, m_primitives, m_generators, m_inputs, m_isf,
                                          m_isfGenerators, m_audios, m_audioGenerators, m_audioInputs};
    for (QTreeWidgetItem *group : groups) {
        group->setData(0, GroupOrderRole, groupOrder++);
        QFont f = group->font(0);
        f.setBold(true);
        group->setFont(0, f);
        group->setForeground(0, kindColour(group)); // the group takes its kind's colour, like the media buttons
        group->setFlags(Qt::ItemIsEnabled);
        group->setExpanded(true);
        group->setFirstColumnSpanned(true);
    }
    v->addWidget(m_tree, 1);
    m_inputs->setToolTip(0, QStringLiteral("Cameras, screens and windows, DeckLink inputs, and the NDI, OMT, Syphon and Spout sources "
                                          "found on this machine and the network"));
    m_audioInputs->setToolTip(0, QStringLiteral("The sound inputs of this machine (microphones, sound card inputs): dragged onto a layer, "
                                                "a live sound with its volume, its Audio FX and its levels"));
    m_audioGenerators->setToolTip(0, QStringLiteral("Real-time instruments written in Faust (FM, granular, noise, the sound of the "
                                                    "picture), and your own .dsp programs"));
    auto *look = new QTimer(this); // the network's sources come and go
    look->setInterval(3000);
    connect(look, &QTimer::timeout, this, [this] {
        if (!isVisible()) return;
        refreshInputs();
        refreshAudioInputs();
    });
    look->start();

    // The card under the list, as in the mockup: the selected media larger (the Preview button shows it), its name with
    // Load and New Layer, and the size of the pictures in the list (three steps, kept between sessions)
    auto *card = new QFrame;
    card->setObjectName(QStringLiteral("mediaBinCard"));
    card->setStyleSheet(QStringLiteral("#mediaBinCard { background:#17171c; border:1px solid #2c2c33; border-radius:10px; }"));
    auto *cv = new QVBoxLayout(card);
    cv->setContentsMargins(8, 8, 8, 8);
    cv->setSpacing(6);
    m_preview = new QLabel;
    m_preview->setObjectName(QStringLiteral("mediaPreview"));
    m_preview->setAlignment(Qt::AlignCenter);
    m_preview->setFixedHeight(132);
    m_preview->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
    m_preview->setStyleSheet(QStringLiteral("QLabel { background:#111114; color:#8d8d98; border-radius:7px; }"));
    m_preview->setWordWrap(true);
    m_preview->hide();
    cv->addWidget(m_preview);
    auto *actions = new QHBoxLayout;
    actions->setSpacing(6);
    m_cardName = new QLabel;
    m_cardName->setObjectName(QStringLiteral("mediaBinCardName"));
    m_cardName->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    m_cardName->setStyleSheet(QStringLiteral("QLabel { font-weight:600; color:#e1e1e4; background:transparent; }"));
    actions->addWidget(m_cardName, 1);
    m_load = new QPushButton(QStringLiteral("Load"));
    m_load->setObjectName(QStringLiteral("mediaLoadButton"));
    m_load->setToolTip(QStringLiteral("Load the selected file into the selected layer"));
    m_load->setStyleSheet(QStringLiteral("QPushButton { background:#a598cf; color:#16161b; border:none; border-radius:6px; padding:4px 12px; "
                                         "font-weight:700; } QPushButton:hover { background:#b6abdb; } "
                                         "QPushButton:disabled { background:#33333a; color:#6f6f79; }"));
    m_newLayer = new QPushButton(QStringLiteral("New Layer"));
    m_newLayer->setObjectName(QStringLiteral("mediaNewLayerButton"));
    m_newLayer->setToolTip(QStringLiteral("Load the selected file into a new layer above the selected one"));
    m_newLayer->setStyleSheet(QStringLiteral("QPushButton { background:#2a2a31; color:#e1e1e4; border:1px solid #3d3d46; border-radius:6px; "
                                             "padding:4px 10px; } QPushButton:hover { background:#34343c; } "
                                             "QPushButton:disabled { color:#6f6f79; }"));
    actions->addWidget(m_load);
    actions->addWidget(m_newLayer);
    cv->addLayout(actions);
    auto *sizes = new QHBoxLayout;
    sizes->setSpacing(8);
    auto *sizeLabel = new QLabel(QStringLiteral("Thumbnails"));
    sizeLabel->setStyleSheet(QStringLiteral("QLabel { color:#8d8d98; background:transparent; }"));
    sizes->addWidget(sizeLabel);
    m_thumbSize = new QSlider(Qt::Horizontal);
    m_thumbSize->setObjectName(QStringLiteral("mediaBinThumbSize"));
    m_thumbSize->setRange(0, 2);
    m_thumbSize->setPageStep(1);
    m_thumbSize->setToolTip(QStringLiteral("The size of the pictures in the list"));
    sizes->addWidget(m_thumbSize, 1);
    m_thumbLabel = new QLabel;
    m_thumbLabel->setMinimumWidth(QFontMetrics(m_thumbLabel->font()).horizontalAdvance(QStringLiteral("Medium")));
    m_thumbLabel->setStyleSheet(QStringLiteral("QLabel { color:#8d8d98; background:transparent; }"));
    sizes->addWidget(m_thumbLabel);
    cv->addLayout(sizes);
    v->addWidget(card);
    connect(m_thumbSize, &QSlider::valueChanged, this, [this](int step) {
        QSettings().setValue(QStringLiteral("mediaBin/thumbSize"), step);
        setThumbSize(step);
    });
    m_thumbSize->setValue(qBound(0, preferences.value(QStringLiteral("mediaBin/thumbSize"), 1).toInt(), 2));
    setThumbSize(m_thumbSize->value());

    // Under the card: the rest of what is done to a file
    auto *buttons = new QHBoxLayout;
    buttons->setSpacing(4);
    m_previewButton = new QPushButton(QStringLiteral("Preview"));
    m_previewButton->setObjectName(QStringLiteral("mediaPreviewButton"));
    m_previewButton->setCheckable(true);
    m_previewButton->setToolTip(QStringLiteral("Show the selected media larger, in the card: an image, or the first frame of a video"));
    buttons->addWidget(m_previewButton);
    m_relink = new QPushButton(QStringLiteral("Replace…"));
    m_relink->setToolTip(QStringLiteral("Replace this file (media or ISF generator) with another everywhere it is used "
                                        "(moved file, new version)"));
    m_remove = new QPushButton(QStringLiteral("Remove"));
    m_remove->setToolTip(QStringLiteral("Remove from the Media Bin (only files not used by any layer)"));
#if defined(Q_OS_MACOS)
    m_reveal = new QPushButton(QStringLiteral("Finder"));
#elif defined(Q_OS_WIN)
    m_reveal = new QPushButton(QStringLiteral("Explorer"));
#else
    m_reveal = new QPushButton(QStringLiteral("Folder"));
#endif
    m_reveal->setToolTip(QStringLiteral("Show the file in its folder"));
    for (auto *b : {m_relink, m_remove, m_reveal}) buttons->addWidget(b);
    v->addLayout(buttons);
    m_summary = new QLabel;
    m_summary->setStyleSheet("color:#888; font-size:11px;");
    m_summary->setWordWrap(true);
    v->addWidget(m_summary);

    connect(m_rebuild, &QToolButton::clicked, this, &MediaBin::rebuild);
    connect(m_previewButton, &QPushButton::toggled, this, [this](bool on) {
        m_preview->setVisible(on);
        QSettings().setValue(QStringLiteral("mediabin/preview"), on);
        if (on) refreshPreview();
    });
    m_previewButton->setChecked(QSettings().value(QStringLiteral("mediabin/preview"), false).toBool());
    connect(m_load, &QPushButton::clicked, this, [this] {
        const QString p = m_tree->selectedItems().first()->data(0, PathRole).toString();
        if (!p.isEmpty()) emit useAsSourceRequested(p);
    });
    connect(m_newLayer, &QPushButton::clicked, this, [this] {
        const QString p = m_tree->selectedItems().first()->data(0, PathRole).toString();
        if (!p.isEmpty()) emit loadIntoNewLayerRequested(p);
    });
    connect(m_relink, &QPushButton::clicked, this, &MediaBin::relinkSelected);
    connect(m_remove, &QPushButton::clicked, this, &MediaBin::removeSelected);
    connect(m_reveal, &QPushButton::clicked, this, &MediaBin::revealSelected);
    connect(m_tree, &QTreeWidget::itemSelectionChanged, this, &MediaBin::updateButtons);
    connect(m_tree, &QTreeWidget::customContextMenuRequested, this, &MediaBin::contextMenu);
    connect(m_tree, &QTreeWidget::itemDoubleClicked, this, [this](QTreeWidgetItem *it) {
        const QString p = it->data(0, PathRole).toString();
        if (!p.isEmpty() && !it->data(0, MissingRole).toBool()) emit useAsSourceRequested(p);
    });
    refresh();
    m_tree->setSortingEnabled(true);
}

QString MediaBin::selectedPath() const
{
    const auto items = m_tree->selectedItems();
    return items.isEmpty() ? QString() : items.first()->data(0, PathRole).toString();
}

void MediaBin::refresh()
{
    const SortingPause sorting(m_tree);
    const auto usage = m_engine->mediaUsage();
    const QString selected = selectedPath();

    int nv = 0, ni = 0, na = 0, nm = 0, missing = 0;
    // Update in place: keep selection and scroll position.
    QHash<QString, QTreeWidgetItem *> existing;
    for (QTreeWidgetItem *cat : {m_videos, m_images, m_models, m_audios})
        for (int i = 0; i < cat->childCount(); ++i) existing.insert(cat->child(i)->data(0, PathRole).toString(), cat->child(i));
    QSet<QString> seen;
    for (const auto &r : usage) {
        if (r.audio && AudioGenerator::isRecipe(r.path)) continue; // an instrument: Audio > Generators (refreshAudioGenerators)
        QTreeWidgetItem *cat = r.model ? m_models : r.video ? m_videos : r.audio ? m_audios : m_images;
        QTreeWidgetItem *it = existing.value(r.path);
        if (it && it->parent() != cat) {
            delete it;
            it = nullptr;
        }
        if (!it) {
            it = new BinItem(cat);
            it->setData(0, PathRole, r.path);
            it->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable | Qt::ItemIsDragEnabled);
        }
        seen.insert(r.path);
        (r.model ? nm : r.video ? nv : r.audio ? na : ni)++;
        if (r.missing) ++missing;
        it->setData(0, MissingRole, r.missing);
        it->setData(0, UsedRole, !r.users.isEmpty());
        it->setData(0, UsersRole, int(r.users.size()));
        const bool stream = Engine::isStreamUrl(r.path);
        it->setText(0, stream ? Engine::streamName(r.path) : QFileInfo(r.path).fileName());
        it->setIcon(0, r.missing ? QIcon() : m_thumbs.value(r.path)); // its picture, once read
        if (stream) { // never probed: that would connect to it
            const bool rtsp = r.path.startsWith(QLatin1String("rtsp"), Qt::CaseInsensitive);
            it->setText(1, QStringLiteral("Stream · ") + r.path.section(QLatin1Char(':'), 0, 0).toUpper() +
                               (rtsp ? (m_engine->binStreamTcp(r.path) ? QStringLiteral(" (TCP)") : QStringLiteral(" (UDP)")) : QString()));
            it->setText(3, QStringLiteral("Unknown (live stream)"));
            it->setToolTip(1, QStringLiteral("Live network stream: connected when a layer plays it, again when it drops"));
        } else if (r.missing) {
            it->setText(1, QStringLiteral("missing"));
            it->setText(3, QStringLiteral("Unavailable"));
            m_info.remove(r.path);
        } else {
            if (!m_info.contains(r.path)) probe(r.path);
            const QString info = m_info.value(r.path, QStringLiteral("…"));
            it->setText(1, info.section('\t', 0, 0));
            it->setText(3, info.contains('\t') ? info.section('\t', 2, 2) : QStringLiteral("…"));
            it->setToolTip(3, info.section('\t', 1, 1));
            it->setToolTip(1, info.contains('\t') ? info.section('\t', 0, 0) + QStringLiteral(" · ") + info.section('\t', 1, 1) : info);
        }
        if (r.missing) it->setToolTip(1, QStringLiteral("File not found: ") + r.path);
        // Layer count; details are in the tooltip
        // The usage badge of a file: how many layers use it, or unused (grey)
        it->setText(2, r.users.isEmpty() ? QStringLiteral("unused") : QStringLiteral("● %1 layer%2").arg(r.users.size()).arg(r.users.size() > 1 ? QStringLiteral("s") : QString()));
        it->setTextAlignment(2, Qt::AlignCenter);
        const QString usedBy = r.users.isEmpty() ? QStringLiteral("Unused (imported to the Media Bin)")
                                                 : QStringLiteral("Used by:\n") + r.users.join('\n');
        it->setToolTip(0, r.path + QStringLiteral("\n\n") + usedBy);
        it->setToolTip(2, usedBy);
        setRowColour(it, r.missing, !r.users.isEmpty());
    }
    for (auto e = existing.begin(); e != existing.end(); ++e)
        if (!seen.contains(e.key())) delete e.value();
    m_videos->setText(0, QStringLiteral("Videos (%1)").arg(nv));
    m_images->setText(0, QStringLiteral("Images (%1)").arg(ni));
    m_models->setText(0, QStringLiteral("3D Models (%1)").arg(nm));
    m_audios->setText(0, QStringLiteral("Sounds (%1)").arg(na));
    m_summary->setText(missing ? QStringLiteral("<span style='color:#ff6e5f'>%1 missing file(s): "
                                                "select them, then \"Replace…\"</span>").arg(missing)
                               : QStringLiteral("%1 file(s)").arg(nv + ni + na));
    refreshIsf();
    refreshText();
    refreshInputs();
    refreshAudioGenerators();
    refreshAudioInputs(true);
    if (!selected.isEmpty())
        for (QTreeWidgetItemIterator it(m_tree); *it; ++it) // ISF items are one level deeper (category)
            if ((*it)->data(0, PathRole).toString() == selected) {
                m_tree->setCurrentItem(*it);
                break;
            }
    updateButtons();
    applyFilter();
}

// ISF > Generators: the shaders of the library (bundled, system and added folders) and those used by layers.
// Category a generator is filed under: its first ISF category, "Generator" aside (they all are).
static QString isfCategory(const QStringList &categories)
{
    for (const QString &c : categories) {
        const QString t = c.trimmed();
        if (!t.isEmpty() && t.compare(QStringLiteral("Generator"), Qt::CaseInsensitive) != 0 &&
            t.compare(QStringLiteral("Generators"), Qt::CaseInsensitive) != 0)
            return t;
    }
    return QStringLiteral("Other");
}

// ISF > Generators > <category>: the shaders of the library (bundled, system and added folders) and those used
// by layers, filed by their ISF category.
void MediaBin::refreshIsf()
{
    const SortingPause sorting(m_tree);
    struct Gen {
        QString name, category, description;
        QStringList users;
        bool inLibrary = false, imported = false;
    };
    QMap<QString, Gen> gens;
    for (const IsfEntry &e : m_engine->library().generators())
        gens[QDir::cleanPath(e.path)] = {e.name, isfCategory(e.categories), e.description, {}, true};
    for (const QString &p : m_engine->binItems()) { // generators dropped into the Media Bin
        if (!Engine::isIsfFile(p)) continue;
        Gen &g = gens[QDir::cleanPath(p)];
        g.imported = true;
        if (g.name.isEmpty()) {
            const IsfInstance::Header h = IsfInstance::readHeader(p);
            g.name = QFileInfo(p).completeBaseName();
            g.category = isfCategory(h.categories);
            g.description = h.description;
        }
    }
    {
        Engine::Lock lk(&m_engine->mutex());
        for (int i = 0; i < m_engine->layerCount(); ++i) {
            const Layer *l = m_engine->layer(i);
            if (l->type != SourceType::Isf || l->sourcePath.isEmpty() || isLineGeneratorPath(l->sourcePath)) continue; // Line: under Generators
            Gen &g = gens[QDir::cleanPath(QFileInfo(l->sourcePath).absoluteFilePath())];
            if (g.name.isEmpty()) {
                const IsfInstance::Header h = IsfInstance::readHeader(l->sourcePath);
                g.name = QFileInfo(l->sourcePath).completeBaseName();
                g.category = isfCategory(h.categories);
                g.description = h.description;
            }
            g.users << l->name;
        }
    }
    // Existing items (kept: selection, expanded categories), by path and by category
    QHash<QString, QTreeWidgetItem *> existing, categories;
    for (int c = 0; c < m_isfGenerators->childCount(); ++c) {
        QTreeWidgetItem *cat = m_isfGenerators->child(c);
        categories.insert(cat->data(0, CategoryRole).toString(), cat);
        for (int i = 0; i < cat->childCount(); ++i) existing.insert(cat->child(i)->data(0, PathRole).toString(), cat->child(i));
    }
    QSet<QString> usedCategories;
    for (auto g = gens.cbegin(); g != gens.cend(); ++g) {
        QTreeWidgetItem *cat = categories.value(g->category);
        if (!cat) {
            cat = new BinItem(m_isfGenerators);
            cat->setData(0, CategoryRole, g->category);
            cat->setFlags(Qt::ItemIsEnabled);
            cat->setFirstColumnSpanned(true);
            cat->setExpanded(true);
            QFont f = cat->font(0);
            f.setItalic(true);
            cat->setFont(0, f);
            cat->setForeground(0, QColor(200, 200, 205));
            categories.insert(g->category, cat);
        }
        usedCategories.insert(g->category);
        QTreeWidgetItem *it = existing.take(g.key());
        if (it && it->parent() != cat) { // category changed
            delete it;
            it = nullptr;
        }
        if (!it) {
            it = new BinItem(cat);
            it->setData(0, PathRole, g.key());
            it->setData(0, IsfRole, true);
            it->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable | Qt::ItemIsDragEnabled);
        }
        const bool missing = !QFileInfo::exists(g.key());
        it->setData(0, MissingRole, missing);
        it->setData(0, UsedRole, g->inLibrary || !g->users.isEmpty()); // library shaders stay; imported ones can be removed
        it->setData(0, UsersRole, int(g->users.size()));
        it->setText(0, g->name);
        if (!missing && !m_isfAsked.contains(g.key())) { // its picture, drawn once (IsfThumbnailer)
            m_isfAsked.insert(g.key());
            m_isfThumbs->request(g.key());
        }
        it->setIcon(0, missing ? QIcon() : m_thumbs.value(g.key()));
        it->setText(3, QStringLiteral("Unknown (shader RGB)"));
        it->setText(1, missing ? QStringLiteral("missing") : g->inLibrary ? QString() : g->imported ? QStringLiteral("imported") : QStringLiteral("used by project"));
        it->setText(2, g->users.isEmpty() ? QStringLiteral("—") : QString::number(g->users.size()));
        it->setTextAlignment(2, Qt::AlignCenter);
        const QString usedBy = g->users.isEmpty() ? QStringLiteral("Not used by any layer")
                                                  : QStringLiteral("Used by:\n") + g->users.join('\n');
        it->setToolTip(0, g.key() + (g->description.isEmpty() ? QString() : QStringLiteral("\n\n") + g->description) +
                              QStringLiteral("\n\n") + usedBy);
        it->setToolTip(1, g->description);
        it->setToolTip(2, usedBy);
        setRowColour(it, missing, !g->users.isEmpty());
    }
    qDeleteAll(existing);
    for (auto c = categories.begin(); c != categories.end(); ++c)
        if (!usedCategories.contains(c.key())) delete c.value();
    // Opened at the first fill: an item expanded while still empty may stay folded
    if (!m_isfOpened && m_isfGenerators->childCount() > 0) {
        m_isfOpened = true;
        m_isf->setExpanded(true);
        m_isfGenerators->setExpanded(true);
        for (int c = 0; c < m_isfGenerators->childCount(); ++c) m_isfGenerators->child(c)->setExpanded(true);
    }
    int total = 0;
    for (int c = 0; c < m_isfGenerators->childCount(); ++c) {
        QTreeWidgetItem *cat = m_isfGenerators->child(c);
        cat->setText(0, QStringLiteral("%1 (%2)").arg(cat->data(0, CategoryRole).toString()).arg(cat->childCount()));
        total += cat->childCount();
    }
    m_isfGenerators->setText(0, QStringLiteral("Generators (%1)").arg(total));
}

// What an Inputs group shows: the inputs found now, plus those the layers use that are not there
namespace {
struct InputRow {
    QString uri, name, kind;
    bool present;
};

// Fills `group` with `rows` (the users of each by URI); false when it was already as it is (no flicker)
bool fillInputs(QTreeWidget *tree, QTreeWidgetItem *group, QStringList *signature, const std::vector<InputRow> &rows,
                const QHash<QString, QStringList> &users, const QString &title, const QString &dragTip)
{
    QStringList now;
    for (const InputRow &r : rows) now << r.uri + (r.present ? "+" : "-") + users.value(r.uri).join(',');
    if (now == *signature && group->childCount() == int(rows.size())) return false;
    const SortingPause sorting(tree);
    *signature = now;
    while (group->childCount()) delete group->takeChild(0);
    for (const InputRow &r : rows) {
        auto *it = new BinItem(group);
        it->setData(0, PathRole, liveInputPath(r.uri));
        it->setData(0, IsfRole, true); // no file: not relinked
        it->setData(0, MissingRole, !r.present);
        it->setData(0, UsedRole, true); // not removable: it is there or it is not
        it->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable | Qt::ItemIsDragEnabled);
        it->setText(0, r.name);
        it->setText(3, QStringLiteral("Unknown (live input)"));
        it->setText(1, r.present ? r.kind : r.kind + QStringLiteral(" — not found"));
        const QStringList u = users.value(r.uri);
        it->setData(0, UsersRole, int(u.size()));
        setRowColour(it, !r.present, !u.isEmpty());
        it->setText(2, u.isEmpty() ? QStringLiteral("—") : QString::number(u.size()));
        it->setTextAlignment(2, Qt::AlignCenter);
        it->setToolTip(0, QStringLiteral("%1 input — %2\n%3").arg(r.kind, dragTip, r.uri) +
                              (u.isEmpty() ? QString() : QStringLiteral("\nUsed by: ") + u.join(", ")));
    }
    group->setText(0, QStringLiteral("%1 (%2)").arg(title).arg(group->childCount()));
    return true;
}
} // namespace

// Video > Inputs: the cameras, the screens and windows, the DeckLink inputs, and the NDI, OMT, Syphon and Spout sources
// announced now (looked for again every few seconds while the Media Bin is shown), with the layers that use them
void MediaBin::refreshInputs()
{
    const std::vector<LiveInputInfo> found = Engine::liveInputs();
    QHash<QString, QStringList> users;
    QStringList used; // the inputs the layers use, there or not
    {
        Engine::Lock lk(&m_engine->mutex());
        for (int i = 0; i < m_engine->layerCount(); ++i) {
            const Layer *l = m_engine->layer(i);
            if (l->type != SourceType::Input) continue;
            users[l->sourcePath] << l->name;
            if (!used.contains(l->sourcePath)) used << l->sourcePath;
        }
    }
    std::vector<InputRow> rows;
    for (const LiveInputInfo &i : found) rows.push_back({i.uri, i.name, i.kind, true});
    for (const QString &u : used) {
        bool there = false;
        for (const InputRow &r : rows) there = there || r.uri == u;
        if (!there) rows.push_back({u, liveInputName(u), liveInputKind(u), false});
    }
    if (fillInputs(m_tree, m_inputs, &m_inputsSignature, rows, users, QStringLiteral("Inputs"), QStringLiteral("drag it onto a layer")))
        applyFilter();
}

// Audio > Inputs: the sound inputs of the machine and those the layers use. Listing them opens the audio system, so it is
// done every ten seconds, and at once when asked (`force`: a refresh after a change, the rebuild)
void MediaBin::refreshAudioInputs(bool force)
{
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    const bool list = force ? now - m_audioScanned > 1500 || m_audioScanned == 0 : now - m_audioScanned > 10000;
    if (list) {
        m_audioDevices.clear();
        for (const LiveInputInfo &i : Engine::audioInputs()) m_audioDevices << i.name;
        m_audioScanned = now;
    }
    QHash<QString, QStringList> users;
    QStringList used;
    {
        Engine::Lock lk(&m_engine->mutex());
        for (int i = 0; i < m_engine->layerCount(); ++i) {
            const Layer *l = m_engine->layer(i);
            const SourceType t = l->type != SourceType::None ? l->type : l->missingType;
            if (t != SourceType::Audio || !isAudioInputUri(l->sourcePath)) continue;
            users[l->sourcePath] << l->name;
            if (!used.contains(l->sourcePath)) used << l->sourcePath;
        }
    }
    std::vector<InputRow> rows;
    for (const QString &device : m_audioDevices) rows.push_back({audioInputUri(device), device, QStringLiteral("Audio"), true});
    for (const QString &u : used) {
        bool there = false;
        for (const InputRow &r : rows) there = there || r.uri == u;
        if (!there) rows.push_back({u, audioInputDevice(u).isEmpty() ? QStringLiteral("Default input") : audioInputDevice(u), QStringLiteral("Audio"), false});
    }
    if (fillInputs(m_tree, m_audioInputs, &m_audioInputsSignature, rows, users, QStringLiteral("Inputs"), QStringLiteral("drag it onto a layer")))
        applyFilter();
}

// Audio > Generators: the built-in instruments, and the Faust programs (.dsp) and recipes the project uses or has imported;
// the layers that use each
void MediaBin::refreshAudioGenerators()
{
    const SortingPause sorting(m_tree);
    QHash<QString, QStringList> users;
    QStringList custom;
    {
        Engine::Lock lk(&m_engine->mutex());
        for (int i = 0; i < m_engine->layerCount(); ++i) {
            const Layer *l = m_engine->layer(i);
            const SourceType t = l->type != SourceType::None ? l->type : l->missingType;
            if (t == SourceType::Audio && AudioGenerator::isRecipe(l->sourcePath)) users[l->sourcePath] << l->name;
        }
    }
    QStringList wanted;
    for (const QString &p : m_engine->binItems())
        if (AudioGenerator::isRecipe(p)) wanted << p;
    for (auto u = users.begin(); u != users.end(); ++u) wanted << u.key();
    wanted.removeDuplicates();
    QHash<QString, QTreeWidgetItem *> existing;
    for (int c = 0; c < m_audioGenerators->childCount(); ++c)
        existing.insert(m_audioGenerators->child(c)->data(0, PathRole).toString(), m_audioGenerators->child(c));
    const QString shipped = AudioResources::generatorsFolder();
    for (const QString &p : wanted) {
        const bool builtIn = !shipped.isEmpty() && QDir::cleanPath(QFileInfo(p).absolutePath()) == shipped;
        if (builtIn || existing.contains(p)) continue;
        auto *it = new BinItem(m_audioGenerators);
        it->setData(0, PathRole, p);
        it->setData(0, IsfRole, false); // a file: replaced, revealed
        it->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable | Qt::ItemIsDragEnabled);
        it->setText(0, QFileInfo(p).completeBaseName());
        it->setTextAlignment(2, Qt::AlignCenter);
        existing.insert(p, it);
    }
    for (int c = m_audioGenerators->childCount() - 1; c >= 0; --c) {
        QTreeWidgetItem *it = m_audioGenerators->child(c);
        const QString p = it->data(0, PathRole).toString();
        const bool builtIn = !shipped.isEmpty() && QDir::cleanPath(QFileInfo(p).absolutePath()) == shipped;
        if (!builtIn && !wanted.contains(p)) {
            delete m_audioGenerators->takeChild(c);
            continue;
        }
        const QStringList u = users.value(p);
        const bool missing = !QFileInfo::exists(p);
        it->setData(0, MissingRole, missing);
        it->setData(0, UsersRole, int(u.size()));
        it->setData(0, UsedRole, builtIn || !u.isEmpty());
        it->setText(1, missing ? QStringLiteral("missing") : builtIn ? QString() : QStringLiteral("Faust"));
        it->setText(2, u.isEmpty() ? QStringLiteral("—") : QString::number(u.size()));
        it->setText(3, QStringLiteral("Unspecified (generated)"));
        const QString usedBy = u.isEmpty() ? QStringLiteral("Not used by any layer") : QStringLiteral("Used by:\n") + u.join('\n');
        it->setToolTip(0, (builtIn ? QStringLiteral("Real-time Faust instrument") : p) + QStringLiteral("\n\n") + usedBy);
        it->setToolTip(2, usedBy);
        setRowColour(it, missing, !u.isEmpty());
    }
    m_audioGenerators->setText(0, QStringLiteral("Generators (%1)").arg(m_audioGenerators->childCount()));
}

// The generators: the layers that use each
void MediaBin::refreshText()
{
    const SortingPause sorting(m_tree);
    QStringList texts, timecodes, webs, lines, clocks[3];
    QStringList cursives;
    {
        Engine::Lock lk(&m_engine->mutex());
        for (int i = 0; i < m_engine->layerCount(); ++i) {
            const Layer *l = m_engine->layer(i);
            if (l->type == SourceType::Text) (l->clockGen ? clocks[int(l->clockGen->kind())] : l->timecode ? timecodes : l->text.cursive ? cursives : texts) << l->name;
            if (l->type == SourceType::Web) webs << l->name;
            if (l->type == SourceType::Isf && isLineGeneratorPath(l->sourcePath)) lines << l->name;
        }
    }
    auto show = [](QTreeWidgetItem *it, const QStringList &users, const QString &what) {
        it->setData(0, UsersRole, int(users.size()));
        it->setText(2, users.isEmpty() ? QStringLiteral("—") : QString::number(users.size()));
        const QString usedBy = users.isEmpty() ? QStringLiteral("Not used by any layer") : QStringLiteral("Used by:\n") + users.join('\n');
        it->setToolTip(0, what + QStringLiteral("\n\n") + usedBy);
        it->setToolTip(2, usedBy);
        it->setText(3, QStringLiteral("Unspecified (generated)"));
        setRowColour(it, false, !users.isEmpty());
    };
    show(m_cursive, cursives, QStringLiteral("Cursive generator: a text in a cursive font, written as by a pen over its Writing Time."));
    show(m_text, texts, QStringLiteral("Text generator: type a text; a snapshot that holds another text types it (typewriter)"));
    show(m_timecode, timecodes,
         QStringLiteral("Timecode generator: shows a timecode, from its own clock (time of day, free run) or received "
                        "(LTC, MTC, ATC), and can send it (LTC, MTC)"));
    show(m_clocks[int(ClockKind::Countdown)], clocks[int(ClockKind::Countdown)],
         QStringLiteral("Countdown generator: counts down from a duration, or to a time of day, to zero; then holds, shows "
                        "a text, or goes on into overtime in a color of its own. Start, Pause, Reset from its Source tab, "
                        "OSC, interactions, snapshots and sequences"));
    show(m_clocks[int(ClockKind::Stopwatch)], clocks[int(ClockKind::Stopwatch)],
         QStringLiteral("Chronometer generator: counts up from zero, or from a time of its own. Start, Pause, Reset from its "
                        "Source tab, OSC, interactions, snapshots and sequences"));
    show(m_clocks[int(ClockKind::Clock)], clocks[int(ClockKind::Clock)],
         QStringLiteral("Clock generator: the time of day, 24 h or 12 h, with or without its seconds and its date, in the "
                        "system's time zone or another one"));
    show(m_line, lines,
         QStringLiteral("Line generator: parallel lines, rays from a centre or rings around it; their count, width, "
                        "softness, angle, speed, phase, mirrored, waved or dashed, in a color over a background of their own"));
    if (m_web)
        show(m_web, webs,
             QStringLiteral("Web Page generator: a web page (an address, or a local HTML file) rendered at its own size and "
                            "frame rate, its background transparent if asked; its sound is muted"));
    m_inputs->setText(0, QStringLiteral("Inputs (%1)").arg(m_inputs->childCount()));
}

// A Photoshop file as a layer reads it: its size and how many layers it has to choose from (empty when it cannot)
static QString psdInfo(const QString &path)
{
    QSize canvas;
    const QVector<PsdLayerInfo> layers = isPsdFile(path) ? psdLayers(path, nullptr, &canvas) : QVector<PsdLayerInfo>();
    if (!canvas.isValid()) return {};
    const auto count = std::count_if(layers.begin(), layers.end(), [](const PsdLayerInfo &l) { return !l.group; });
    return QStringLiteral("%1×%2 · PSD, %3 layer%4\tAll its layers, or one of them chosen in the layer's Source tab")
        .arg(canvas.width())
        .arg(canvas.height())
        .arg(count)
        .arg(count == 1 ? QString() : QStringLiteral("s"));
}

void MediaBin::probe(const QString &path)
{
    if (Engine::isToxFile(path)) {
        m_info[path] = QStringLiteral("TouchDesigner component\tGPU TOP source\tUnspecified (generated)");
        return;
    }

    if (m_probing.value(path)) return;
    m_probing[path] = true;
    QPointer<MediaBin> self(this);
    if (Model3D::isModelFile(path)) { // read off the UI thread: its meshes and triangles
        QThreadPool::globalInstance()->start([self, path] {
            Model3D model;
            QString error;
            const QString info =
                model.load(path, &error)
                    ? QStringLiteral("3D model · %1 triangles\t%2 mesh(es), %3 · onto a layer: into a new 3D scene; onto a scene: "
                                     "one of its objects\tNot applicable")
                          .arg(model.triangleCount())
                          .arg(model.meshCount())
                          .arg(QFileInfo(path).suffix().toUpper())
                    : QStringLiteral("unreadable\t%1\tNot applicable").arg(error);
            QMetaObject::invokeMethod(qApp, [self, path, info] {
                if (!self) return;
                self->m_probing.remove(path);
                self->m_info[path] = info;
                self->refresh();
            });
        });
        return;
    }
    const bool image = Engine::isImageFile(path);
    // Read metadata off the UI thread (files on network drives, etc.)
    QThreadPool::globalInstance()->start([self, path, image] {
        QString info;
        QString color = QStringLiteral("Unknown");
        if (QFileInfo(path).isDir()) { // an image sequence: its pictures as a clip (25 fps unless a layer says)
            Engine::SequenceInfo seq;
            VideoSource source;
            VideoDecoder::Info vi;
            if (Engine::detectImageSequence(path, &seq)) {
                source.pattern = seq.pattern;
                source.start = seq.start;
            }
            if (source.isSequence() && VideoDecoder::probe(path, &vi, nullptr, source)) {
                info = QStringLiteral("Sequence · %1 frames · %2×%3 · %4 fps\t%5, from %6 · %7")
                           .arg(vi.frames).arg(vi.width).arg(vi.height).arg(vi.fps, 0, 'g', 4)
                           .arg(seq.pattern).arg(seq.start).arg(vi.codec);
                color = vi.colorSpaceSummary();
            } else {
                info = QStringLiteral("no image sequence");
            }
        }
        AudioStream::Info ai;
        const bool sound = !image && !QFileInfo(path).isDir() && AudioStream::probe(path, &ai);
        const QString soundText = sound ? QStringLiteral("%1 %2 kHz %3")
                                              .arg(ai.codec)
                                              .arg(ai.sampleRate / 1000.0, 0, 'g', 3)
                                              .arg(ai.channels == 1 ? QStringLiteral("mono")
                                                   : ai.channels == 2 ? QStringLiteral("stereo")
                                                                      : QStringLiteral("%1 ch").arg(ai.channels))
                                        : QString();
        if (!info.isEmpty()) {
            // an image sequence, above
        } else if (!image) {
            VideoDecoder::Info vi;
            if (Engine::isAudioFile(path) || !VideoDecoder::probe(path, &vi)) {
                // Sound only
                if (sound) color = QStringLiteral("Not applicable");
                info = sound ? (ai.duration > 0 ? fmtDuration(ai.duration) + QStringLiteral(" · ") : QString()) +
                                   QStringLiteral("%1 kHz").arg(ai.sampleRate / 1000.0, 0, 'g', 3) + QStringLiteral("\t") +
                                   soundText
                             : QStringLiteral("unreadable");
            } else {
                // Short column (resolution · duration); details are in the tooltip
                info = QStringLiteral("%1×%2").arg(vi.width).arg(vi.height);
                if (vi.duration > 0) info += QStringLiteral(" · ") + fmtDuration(vi.duration);
                QStringList more;
                if (vi.fps > 0) more << QStringLiteral("%1 fps").arg(vi.fps, 0, 'g', 4);
                if (!vi.codec.isEmpty()) more << vi.codec;
                more << vi.colorDescription();
                color = vi.colorSpaceSummary();
                more << (sound ? QStringLiteral("sound: ") + soundText : QStringLiteral("no sound"));
                if (vi.bitDepth > 0) info += QStringLiteral(" · %1-bit").arg(vi.bitDepth);
                if (!vi.matrix.isEmpty()) info += QStringLiteral(" · ") + vi.matrix;
                info += QStringLiteral("\t") + more.join(QStringLiteral(" · "));
            }
        } else if (const QString psd = psdInfo(path); !psd.isEmpty()) {
            info = psd;
        } else if (isSvgFile(path)) { // drawn at the composition's size when a layer shows it
            const QSize s = svgRenderSize(path, 0);
            info = s.isValid() ? QStringLiteral("%1×%2 · SVG\tvector drawing, rendered at least as large as the "
                                                "composition, transparent background").arg(s.width()).arg(s.height())
                               : QStringLiteral("unreadable");
            color = QStringLiteral("sRGB");
        } else {
            QImageReader r(path);
            const QSize s = r.size();
            info = s.isValid() ? QStringLiteral("%1×%2 · %3").arg(s.width()).arg(s.height()).arg(QString::fromLatin1(r.format()))
                               : QStringLiteral("unreadable");
            if (s.isValid()) {
                // Its profile from a 1-pixel read (JPEG decodes scaled; other formats may decode in full before
                // scaling, hence the size limit below)
                const QImage::Format fmt = r.imageFormat();
                QStringList tags;
                if (fmt != QImage::Format_Invalid) tags << imageSourceDepth(fmt);
                if (qint64(s.width()) * s.height() <= 64LL * 1024 * 1024) {
                    r.setScaledSize(QSize(1, 1));
                    const QImage sample = r.read();
                    const QColorSpace space = sample.colorSpace();
                    tags << imageColorDescription(space);
                    color = imageColorSpaceName(space);
                } else {
                    tags << QStringLiteral("color profile: not probed (large image)");
                    color = QStringLiteral("Not probed (large image)");
                }
                info += QStringLiteral("\t") + tags.join(QStringLiteral(" · "));
            } else if (const QImage img = readImageFile(path); !img.isNull()) {
                // No Qt plugin for it (OpenEXR, Photoshop, TIFF on Linux): FFmpeg decodes it, as the layer will
                info = QStringLiteral("%1×%2 · FFmpeg\t%3 · %4")
                           .arg(img.width()).arg(img.height())
                           .arg(imageSourceDepth(img.format()), imageColorDescription(img.colorSpace()));
                color = imageColorSpaceName(img.colorSpace());
            }
        }
        // Three fields: short info, tooltip details, explicit source color tags.
        if (!info.contains('\t')) info += '\t';
        info += '\t' + color;
        // Its picture: an image, a video's first frame (a sound or a sequence has none)
        QImage thumb;
        if (image || (!sound && !QFileInfo(path).isDir() && Engine::isVideoFile(path))) thumb = readThumbnail(path, QSize(96, 54), !image);
        QMetaObject::invokeMethod(
            QCoreApplication::instance(),
            [self, path, info, thumb] {
                if (!self) return;
                self->m_info[path] = info;
                if (!thumb.isNull()) self->m_thumbs[path] = QIcon(QPixmap::fromImage(thumb));
                self->m_probing.remove(path);
                self->refresh();
            },
            Qt::QueuedConnection);
    });
}

// The preview follows the selection: the picture of one file, read off the UI thread (a video's first frame), kept
void MediaBin::refreshPreview()
{
    if (!m_preview || !m_previewButton || !m_previewButton->isChecked()) return;
    const auto items = m_tree->selectedItems();
    QString path;
    if (items.size() == 1 && !items.first()->data(0, MissingRole).toBool()) path = items.first()->data(0, PathRole).toString();
    m_previewPath = path;
    if (path.isEmpty()) {
        m_preview->setPixmap(QPixmap());
        m_preview->setText(items.isEmpty() ? QStringLiteral("Select a media to see it here")
                                           : items.size() > 1 ? QStringLiteral("Select one media") : QStringLiteral("No preview"));
        return;
    }
    if (const auto it = m_previews.constFind(path); it != m_previews.constEnd()) {
        showPreview(*it, path);
        return;
    }
    const bool image = Engine::isImageFile(path), video = !image && !Engine::isAudioFile(path) && !QFileInfo(path).isDir() && Engine::isVideoFile(path);
    if (!image && !video) {
        m_preview->setPixmap(QPixmap());
        m_preview->setText(Engine::isAudioFile(path) ? QStringLiteral("Sound: no picture") : QStringLiteral("No preview"));
        return;
    }
    m_preview->setPixmap(QPixmap());
    m_preview->setText(QStringLiteral("…"));
    QPointer<MediaBin> self(this);
    QThreadPool::globalInstance()->start([self, path, video] {
        const QImage picture = readThumbnail(path, QSize(640, 360), video);
        QMetaObject::invokeMethod(
            QCoreApplication::instance(),
            [self, path, picture] {
                if (!self) return;
                if (!picture.isNull()) {
                    if (self->m_previews.size() > 24) self->m_previews.clear();
                    self->m_previews.insert(path, QPixmap::fromImage(picture));
                }
                if (self->m_previewPath == path) {
                    if (picture.isNull()) {
                        self->m_preview->setText(QStringLiteral("No preview"));
                    } else {
                        self->showPreview(self->m_previews.value(path), path);
                    }
                }
            },
            Qt::QueuedConnection);
    });
}

// The picture of the card: filling its rounded frame, PREVIEW in a corner and its size and duration in the other
void MediaBin::showPreview(const QPixmap &picture, const QString &path)
{
    const qreal dpr = m_preview->devicePixelRatioF();
    const QSize size = m_preview->size().expandedTo(QSize(40, 40));
    QPixmap shown(size * dpr);
    shown.setDevicePixelRatio(dpr);
    shown.fill(Qt::transparent);
    QPainter p(&shown);
    p.setRenderHint(QPainter::Antialiasing);
    p.setRenderHint(QPainter::SmoothPixmapTransform);
    const QRect frame(QPoint(0, 0), size);
    QPainterPath rounded;
    rounded.addRoundedRect(QRectF(frame), 7, 7);
    p.setClipPath(rounded);
    p.fillRect(frame, QColor(17, 17, 20));
    const QSize fitted = picture.size().scaled(size, Qt::KeepAspectRatioByExpanding);
    p.drawPixmap(QRect(QPoint((size.width() - fitted.width()) / 2, (size.height() - fitted.height()) / 2), fitted), picture);
    QFont f = font();
    f.setPixelSize(10);
    p.setFont(f);
    const QFontMetrics fm(f);
    auto tag = [&](const QString &text, bool right) {
        const int w = fm.horizontalAdvance(text) + 12, h = fm.height() + 4;
        const QRect r = right ? QRect(size.width() - w - 6, size.height() - h - 6, w, h) : QRect(6, 6, w, h);
        p.setPen(Qt::NoPen);
        p.setBrush(QColor(0, 0, 0, 150));
        p.drawRoundedRect(r, 4, 4);
        p.setPen(QColor(225, 225, 228));
        p.drawText(r, Qt::AlignCenter, text);
    };
    tag(QStringLiteral("PREVIEW"), false);
    const QString info = m_info.value(path).section('\t', 0, 0);
    if (!info.isEmpty()) tag(info, true);
    p.end();
    m_preview->setText(QString());
    m_preview->setPixmap(shown);
}

void MediaBin::setThumbSize(int step)
{
    step = qBound(0, step, 2);
    m_tree->setIconSize(kThumbSizes[step]);
    if (m_thumbLabel) m_thumbLabel->setText(step == 0 ? QStringLiteral("Small") : step == 1 ? QStringLiteral("Medium") : QStringLiteral("Large"));
    m_tree->doItemsLayout(); // the rows take the new height
}

void MediaBin::updateButtons()
{
    bool any = false, removable = false;
    for (QTreeWidgetItem *it : m_tree->selectedItems()) {
        if (it->data(0, PathRole).toString().isEmpty()) continue;
        any = true;
        removable |= !it->data(0, UsedRole).toBool();
    }
    // Load and New Layer: one file that is there (a missing one is only relinked); the same as the Load menu
    const bool loadable = m_tree->selectedItems().size() == 1 && !m_tree->selectedItems().first()->data(0, PathRole).toString().isEmpty() &&
                          !m_tree->selectedItems().first()->data(0, MissingRole).toBool();
    m_load->setEnabled(loadable);
    m_newLayer->setEnabled(loadable);
    // A missing file is relinked: the button says so
    const bool missing = m_tree->selectedItems().size() == 1 && m_tree->selectedItems().first()->data(0, MissingRole).toBool();
    m_relink->setText(missing ? QStringLiteral("Relink") : QStringLiteral("Replace…"));
    // The card names the selected media
    const auto selection = m_tree->selectedItems();
    const QString name = selection.size() == 1 && !selection.first()->data(0, PathRole).toString().isEmpty() ? selection.first()->text(0)
                         : selection.size() > 1 ? QStringLiteral("%1 selected").arg(selection.size())
                                                : QString();
    m_cardName->setText(name.isEmpty() ? QStringLiteral("<span style='color:#6f6f79; font-weight:400'>Select a media</span>")
                                       : name.toHtmlEscaped());
    m_cardName->setToolTip(name);
    m_relink->setEnabled(m_tree->selectedItems().size() == 1 && replaceable(m_tree->selectedItems().first()));
    m_remove->setEnabled(removable);
    m_reveal->setEnabled(any && !m_tree->selectedItems().first()->data(0, MissingRole).toBool() &&
                         !Engine::isStreamUrl(m_tree->selectedItems().first()->data(0, PathRole).toString()));
    refreshPreview();
}

static bool isMedia(const QString &p) { return Engine::isToxFile(p) || Model3D::isModelFile(p) || Engine::isVideoFile(p) || Engine::isImageFile(p) || Engine::isAudioFile(p); }

void MediaBin::importFiles(const QStringList &paths)
{
    QStringList ok, refused;
    for (const QString &p : paths) {
        QFileInfo fi(p);
        if (Model3D::isPrimitivePath(p)) continue; // built in: always in 3D Primitives
        if (const QString url = Engine::streamUrlOfPath(p); !url.isEmpty()) { // a stream (its transport kept)
            if (!m_engine->binItems().contains(url)) m_engine->addBinStream(url, true);
            ok << url;
        } else if (fi.isDir() && Engine::isSequenceFolder(p)) {
            // A folder of numbered pictures: one image sequence, played as a clip
            ok << QDir::cleanPath(fi.absoluteFilePath());
        } else if (fi.isDir()) {
            // A dropped folder: import its videos, images and audio files (top level only)
            for (const QFileInfo &f : QDir(p).entryInfoList(QDir::Files, QDir::Name))
                if (isMedia(f.filePath()) || (Engine::isIsfFile(f.filePath()) && IsfInstance::readHeader(f.filePath()).ok &&
                                              !IsfInstance::readHeader(f.filePath()).isFilter &&
                                              !IsfInstance::readHeader(f.filePath()).isTransition))
                    ok << f.absoluteFilePath();
        } else if (isMedia(p)) {
            ok << fi.absoluteFilePath();
        } else if (Engine::isIsfFile(p)) { // an ISF generator from the Finder
            const IsfInstance::Header h = IsfInstance::readHeader(p);
            if (h.ok && !h.isFilter && !h.isTransition) ok << fi.absoluteFilePath();
            else refused << fi.fileName();
        }
    }
    if (!refused.isEmpty())
        QMessageBox::information(this, QStringLiteral("Media Bin"),
                                 QStringLiteral("Not a generator (effects and transitions are added from a layer's FX tab):\n") +
                                     refused.join('\n'));
    if (ok.isEmpty()) return;
    m_engine->addBinItems(ok);
    refresh();
    emit binEdited();
}

void MediaBin::importDialog()
{
    QSettings s;
    QStringList ext;
    for (const QString &e : Engine::videoExtensions() + Engine::imageExtensions() + Engine::audioExtensions() + Model3D::extensions())
        ext << "*." + e;
    ext << "*.fs" << "*.tox";
    const QStringList files = QFileDialog::getOpenFileNames(this, QStringLiteral("Import to Media Bin"),
                                                            s.value("dirs/video").toString(),
                                                            QStringLiteral("Videos, Images, Audio, 3D Models, ISF and TouchDesigner components (%1);;All Files (*)").arg(ext.join(' ')));
    if (files.isEmpty()) return;
    s.setValue("dirs/video", QFileInfo(files.first()).absolutePath());
    importFiles(files);
}

void MediaBin::importSequenceDialog()
{
    QSettings s;
    const QString folder = QFileDialog::getExistingDirectory(this, QStringLiteral("Import Image Sequence (a folder of numbered pictures)"),
                                                             s.value("dirs/video").toString());
    if (folder.isEmpty()) return;
    s.setValue("dirs/video", QFileInfo(folder).absolutePath());
    if (!Engine::isSequenceFolder(folder)) {
        QMessageBox::information(this, QStringLiteral("Image Sequence"),
                                 QStringLiteral("No image sequence in %1: a sequence is a folder whose pictures (%2) are "
                                                "mostly one numbered series (name0001.exr, name0002.exr…).")
                                     .arg(QDir::toNativeSeparators(folder), Engine::sequenceExtensions().join(QStringLiteral(", "))));
        return;
    }
    importFiles({folder});
}

void MediaBin::addStreamDialog()
{
    QDialog dialog(this);
    dialog.setWindowTitle(QStringLiteral("Add Stream URL"));
    auto *form = new QFormLayout(&dialog);
    auto *url = new QLineEdit;
    url->setObjectName(QStringLiteral("streamUrl"));
    url->setPlaceholderText(QStringLiteral("rtsp://camera.local/stream"));
    url->setMinimumWidth(360);
    url->setToolTip(QStringLiteral("rtsp://, rtmp://, srt://, udp://, rtp://, http(s)://… (HLS .m3u8 or a progressive "
                                   "stream). Played live: no duration, no seeking; connected again when it drops."));
    auto *tcp = new QCheckBox(QStringLiteral("TCP for RTSP"));
    tcp->setChecked(true);
    tcp->setToolTip(QStringLiteral("RTSP over TCP: through firewalls and without lost packets. Off: UDP, lower latency "
                                   "on a clean network"));
    form->addRow(QStringLiteral("URL"), url);
    form->addRow(QString(), tcp);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    form->addRow(buttons);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    connect(buttons, &QDialogButtonBox::accepted, &dialog, [&dialog, url] {
        if (Engine::isStreamUrl(url->text().trimmed())) dialog.accept();
        else
            QMessageBox::information(&dialog, QStringLiteral("Add Stream URL"),
                                     QStringLiteral("Not a stream URL: rtsp://, rtmp://, srt://, udp://, rtp://, tcp:// or http(s)://"));
    });
    if (dialog.exec() != QDialog::Accepted) return;
    m_engine->addBinStream(url->text().trimmed(), tcp->isChecked());
    refresh();
    emit binEdited();
}

void MediaBin::relinkSelected()
{
    const QString from = selectedPath();
    if (from.isEmpty()) return;
    QString start = QFileInfo(from).absolutePath();
    if (!QFileInfo(start).isDir()) start = QSettings().value("dirs/video").toString();
    // A generator by another generator; a media file by any media (a video by an image…) or a generator
    QStringList ext;
    if (!Engine::isIsfFile(from))
        for (const QString &e : Engine::videoExtensions() + Engine::imageExtensions() + Engine::audioExtensions()) ext << "*." + e;
    ext << QStringLiteral("*.fs") << QStringLiteral("*.frag") << QStringLiteral("*.tox");
    const QString to = QFileDialog::getOpenFileName(this, QStringLiteral("Replace \"%1\" with…").arg(QFileInfo(from).fileName()),
                                                    start + "/" + QFileInfo(from).fileName(),
                                                    (Engine::isIsfFile(from) ? QStringLiteral("ISF generators (%1)")
                                                                             : QStringLiteral("Media, ISF and TouchDesigner components (%1)"))
                                                            .arg(ext.join(' ')) +
                                                        QStringLiteral(";;All Files (*)"));
    if (to.isEmpty() || to == from) return;
    emit relinkRequested(from, QFileInfo(to).absoluteFilePath());
}

void MediaBin::removeSelected()
{
    for (QTreeWidgetItem *it : m_tree->selectedItems())
        if (!it->data(0, UsedRole).toBool()) m_engine->removeBinItem(it->data(0, PathRole).toString());
    refresh();
    emit binEdited();
}

void MediaBin::revealSelected()
{
    const QString p = selectedPath();
    if (p.isEmpty()) return;
#if defined(Q_OS_MACOS)
    QProcess::startDetached(QStringLiteral("open"), {QStringLiteral("-R"), p});
#elif defined(Q_OS_WIN)
    QProcess::startDetached(QStringLiteral("explorer"), {QStringLiteral("/select,"), QDir::toNativeSeparators(p)});
#else
    QDesktopServices::openUrl(QUrl::fromLocalFile(QFileInfo(p).absolutePath()));
#endif
}

void MediaBin::fillLoadMenu(QMenu *menu, const QString &p, bool missing)
{
    // A model, a primitive, a Path, a Camera or an Empty belongs to a 3D scene: never to a video or any other 2D layer
    const bool model = Model3D::isModelFile(p) || isPath3dPath(p) || isEmpty3dPath(p) || isCamera3dPath(p);
    if (!model) {
        menu->addAction(QStringLiteral("Load into Selected Layer"), this, [this, p] { emit useAsSourceRequested(p); })->setEnabled(!missing);
    }
    menu->addAction(model ? QStringLiteral("Load into New 3D Scene") : QStringLiteral("Load into New Layer"),
                   this, [this, p] { emit loadIntoNewLayerRequested(p); })->setEnabled(!missing);
    QMenu *into = menu->addMenu(model ? QStringLiteral("Load into 3D Scene / Merge 3D") : QStringLiteral("Load into Layer"));
    {
        Engine::Lock lk(&m_engine->mutex());
        for (int i = 0; i < m_engine->layerCount(); ++i) {
            Layer *l = m_engine->layer(i);
            if (!l || l->isViewport || (model && !l->scene3d && !l->merge3d)) continue;
            if (!model && (l->is3dObject() || l->scene3d)) continue;
            int depth = 0;
            for (quint64 up = l->parent; up; ++depth) {
                const Layer *g = m_engine->layer(m_engine->indexOfId(up));
                up = g ? g->parent : 0;
            }
            const QString label = QStringLiteral("      ").repeated(depth) + l->name;
            const quint64 id = l->id;
            QAction *la = into->addAction(label, this, [this, id, p] {
                const int row = m_engine->indexOfId(id);
                if (row >= 0) emit loadIntoLayerRequested(row, p);
            });
            la->setEnabled((model || !l->isGroup) && !m_engine->isLocked(i));
        }
    }
    into->setEnabled(!missing && !into->isEmpty());
}

void MediaBin::contextMenu(const QPoint &pos)
{
    QTreeWidgetItem *it = m_tree->itemAt(pos);
    const QString p = it ? it->data(0, PathRole).toString() : QString();
    QMenu menu(this);
    if (!p.isEmpty()) {
        const bool missing = it->data(0, MissingRole).toBool();
        const bool isf = it->data(0, IsfRole).toBool();
        fillLoadMenu(&menu, p, missing);
        menu.addSeparator();
        if (isf && !Model3D::isModelFile(p)) menu.addAction(QStringLiteral("Reload ISF"), this, [this, p] { emit reloadIsfRequested(p); })->setEnabled(!missing);
        menu.addAction(QStringLiteral("Replace…"), this, [this, it] {
                m_tree->setCurrentItem(it);
                relinkSelected();
            })->setEnabled(replaceable(it));
        menu.addAction(m_reveal->text(), this, &MediaBin::revealSelected)->setEnabled(!missing);
        menu.addAction(QStringLiteral("Remove from Media Bin"), this, &MediaBin::removeSelected)->setEnabled(!it->data(0, UsedRole).toBool());
        menu.addSeparator();
    }
    menu.addAction(QStringLiteral("Import…"), this, &MediaBin::importDialog);
    menu.addAction(QStringLiteral("Import Image Sequence (Folder)…"), this, &MediaBin::importSequenceDialog);
    menu.addAction(QStringLiteral("Add Stream URL…"), this, &MediaBin::addStreamDialog);
    menu.exec(m_tree->viewport()->mapToGlobal(pos));
}

void MediaBin::rebuild()
{
    const SortingPause sorting(m_tree);
    // Read again: what the files are now (a file found again, a new version), the inputs there, the library's shaders
    m_info.clear();
    m_isfAsked.clear(); // a changed shader is drawn again (an unchanged one is read from the cache)
    for (auto p = m_probing.begin(); p != m_probing.end();) p = p.value() ? std::next(p) : m_probing.erase(p);
    m_inputsSignature.clear();
    m_audioInputsSignature.clear();
    m_audioScanned = 0;
    for (QTreeWidgetItem *cat : {m_videos, m_images, m_models, m_audios})
        for (int i = 0; i < cat->childCount(); ++i) cat->child(i)->setText(1, QStringLiteral("…"));
    emit rebuildRequested(); // the owner scans the ISF library again, then refreshes the bin
    refresh();
}

bool MediaBin::reveal(const QString &path)
{
    const auto find = [&]() -> QTreeWidgetItem * {
        const QString wanted = QDir::cleanPath(path);
        for (QTreeWidgetItemIterator it(m_tree); *it; ++it)
            if (const QString own = (*it)->data(0, PathRole).toString(); !own.isEmpty() && QDir::cleanPath(own) == wanted) return *it;
        return nullptr;
    };
    QTreeWidgetItem *item = find();
    if (!item) {
        refresh();
        item = find();
    }
    if (!item) return false;
    if (item->isHidden()) {
        if (m_search) m_search->clear();
        for (QComboBox *filter : {m_usage, m_kind})
            if (filter) filter->setCurrentIndex(0);
        setTypeIndex(0);
        applyFilter();
    }
    for (QTreeWidgetItem *up = item->parent(); up; up = up->parent()) up->setExpanded(true);
    m_tree->setCurrentItem(item);
    m_tree->scrollToItem(item, QAbstractItemView::PositionAtCenter);
    return true;
}

void MediaBin::setPillChecked(int index, bool on)
{
    if (QToolButton *b = m_typePills[size_t(index)]) b->setChecked(on);
}

// Which kinds are shown: 1 video, 2 audio, 4 3D, 8 ISF (a bit each); All is all of them
int MediaBin::typeMask() const
{
    int mask = 0;
    if (m_typePills[4] && m_typePills[4]->isChecked()) mask |= 8;
    if (m_typePills[1] && m_typePills[1]->isChecked()) mask |= 1;
    if (m_typePills[2] && m_typePills[2]->isChecked()) mask |= 2;
    if (m_typePills[3] && m_typePills[3]->isChecked()) mask |= 4;
    return mask;
}

// Every kind shown (All), as the bin opens and as a reset gives it
void MediaBin::setTypeIndex(int)
{
    for (int k = 0; k < 5; ++k) setPillChecked(k, true);
}

// How many items each button shows: the media under each kind, All being the sum
void MediaBin::updateTypeCounts()
{
    const std::function<int(const QTreeWidgetItem *)> items = [&](const QTreeWidgetItem *it) {
        int n = it->childCount() == 0 && it->data(0, PathRole).isValid() ? 1 : 0;
        for (int c = 0; c < it->childCount(); ++c) n += items(it->child(c));
        return n;
    };
    const int isf = items(m_isf), video = items(m_videoRoot) - isf, audio = items(m_audioRoot), models = items(m_3dRoot);
    const char *names[5] = {"All", "Video", "Audio", "3D", "ISF"};
    const int counts[5] = {video + isf + audio + models, video, audio, models, isf};
    for (int i = 0; i < 5; ++i)
        if (m_typePills[size_t(i)]) m_typePills[size_t(i)]->setText(QStringLiteral("%1 %2").arg(QLatin1String(names[i])).arg(counts[i]));
}

void MediaBin::applyFilter()
{
    updateTypeCounts();
    const QString f = m_search ? m_search->text().trimmed() : QString();
    const int usage = m_usage ? m_usage->currentIndex() : 0; // 0 all, 1 used, 2 unused
    const int mask = typeMask(); // the kinds shown: video 1, audio 2, 3D 4, ISF 8
    const int kind = m_kind ? m_kind->currentIndex() : 0;    // 0 all, 1 files, 2 generators, 3 inputs, 4 ISF
    const bool filtering = !f.isEmpty() || usage != 0;
    // Leaves (media, shaders) match by name and use; a category stays visible if one of its items does
    std::function<bool(QTreeWidgetItem *)> visit = [&](QTreeWidgetItem *it) -> bool {
        if (it->childCount() == 0 && (it->data(0, PathRole).isValid() || it->parent())) {
            const bool item = it->data(0, PathRole).isValid(); // not an empty category
            if (item && !it->isFirstColumnSpanned()) it->setFirstColumnSpanned(true); // a card, the width of the list
            const bool show = item ? (f.isEmpty() || it->text(0).contains(f, Qt::CaseInsensitive) ||
                                      QFileInfo(it->data(0, PathRole).toString()).fileName().contains(f, Qt::CaseInsensitive)) &&
                                         (usage == 0 || (usage == 1) == (it->data(0, UsersRole).toInt() > 0))
                                   : !filtering;
            it->setHidden(!show);
            return show;
        }
        bool any = false;
        for (int c = 0; c < it->childCount(); ++c) any |= visit(it->child(c));
        it->setHidden(filtering && !any);
        if (filtering && any) it->setExpanded(true);
        return any || !filtering;
    };
    const QList<QTreeWidgetItem *> files{m_videos, m_images, m_models, m_audios},
        generators{m_generators, m_primitives, m_audioGenerators},
        inputs{m_inputs, m_audioInputs};
    auto kindMatches = [&](const QTreeWidgetItem *group) {
        return kind == 0 || (kind == 1 && files.contains(group)) || (kind == 2 && generators.contains(group)) ||
               (kind == 3 && inputs.contains(group)) || (kind == 4 && group == m_isf);
    };
    for (QTreeWidgetItem *root : {m_videoRoot, m_audioRoot, m_3dRoot}) {
        bool any = false;
        for (int c = 0; c < root->childCount(); ++c) {
            QTreeWidgetItem *group = root->child(c);
            const bool shown = visit(group);
            // The chosen kind is shown even empty; the other kinds are not. The ISF library has its button, the rest of the
            // Video root the Video one
            const bool buttonOn = root != m_videoRoot || ((group == m_isf) ? (mask & 8) : (mask & 1));
            group->setHidden(!kindMatches(group) || !buttonOn || (!shown && filtering));
            any |= !group->isHidden();
        }
        const bool mediaMatches = (root == m_videoRoot && (mask & 9)) || (root == m_audioRoot && (mask & 2)) || (root == m_3dRoot && (mask & 4));
        root->setHidden(!mediaMatches || (!any && (filtering || kind != 0)));
    }
}
