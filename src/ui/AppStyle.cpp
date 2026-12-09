#include "Widgets.h"

#include <QStyle>
#include <QVariant>
#include <QWidget>

// NyxMap's own roles, in the one style sheet of the application. A widget never carries a sheet of its own: it takes a role
// (and, when it has one, a state) with theme::setRole, and the colours come from the palette's tokens (@muted, @warn, @focus…),
// so that the accent, a new palette and the dark of every panel change in one place.
namespace theme {

QString applicationStyleSheet()
{
    return QStringLiteral(R"(
/* Thin rules between the blocks of a panel */
QFrame[role="rule"] { background:@light; border:0; max-height:1px; min-height:1px; }
QFrame[role="rule"][state="accent"] { background:@focus; }

/* Text */
QLabel[role="hint"] { color:@muted; font-size:11px; }
QLabel[role="stateText"] { color:@muted; font-size:11px; }
QLabel[role="stateText"][state="ok"] { color:@ok; }
QLabel[role="stateText"][state="bad"] { color:@bad; }
QLabel[role="status"] { color:@signal; font-size:11px; }
QLabel[role="error"] { color:@bad; font-family:Menlo,Consolas,monospace; font-size:11px; }
QLabel[role="note"] { color:@warn; background:@alternate; border-radius:3px; padding:4px 6px; }
QLabel[role="foldSummary"] { color:@muted; font-weight:normal; background:transparent; }
QLabel[role="clock"] { font-family:Menlo,Consolas,monospace; font-size:16px; font-weight:bold; }
QLabel[role="sectionTitle"] { font-size:15px; font-weight:600; color:@text; }
QLabel[role="sectionTitle"][state="off"] { color:@muted; }

QLabel[role="helpBadge"] { color:@muted; border:1px solid @light; border-radius:9px; font-size:10px; }

/* The X, Y and Z of a pair or a triplet of fields */
QLabel[role="axis"] { border-radius:4px; font-size:10px; font-weight:600; }
QLabel[role="axis"][state="x"] { color:@bad; background:@alternate; }
QLabel[role="axis"][state="y"] { color:@ok; background:@alternate; }
QLabel[role="axis"][state="z"] { color:@signal; background:@alternate; }

/* A drop target: empty, hovered by a file, loaded, or missing its file */
QLabel[role="dropZone"] { border:2px dashed @light; border-radius:6px; color:@muted; padding:8px; }
QLabel[role="dropZone"][state="hover"] { border:2px dashed @focus; background:@selection; color:@text; }
QLabel[role="dropZone"][state="loaded"] { border:2px solid @focus; background:@selection; color:@text; }
QLabel[role="dropZone"][state="missing"] { border:2px solid @bad; background:@alternate; color:@bad; }

/* A banner above a page: what is off, and the way to turn it on */
QWidget[role="banner"] { background:@alternate; border-radius:5px; }
QWidget[role="banner"] QLabel { color:@bad; }
QWidget[role="banner"] QToolButton { color:@bad; border:0; text-decoration:underline; background:transparent; }

/* The filter pills (layer list and Media Bin): All is filled when everything is shown; a kind shown is dark with its
   colour and a line under it, one put aside is dimmed */
QToolButton[role="filterPill"] { background:@dark; color:#6f6f79; border:1px solid @midlight; border-bottom:3px solid @midlight;
    border-radius:8px; padding:5px 10px; font-weight:600; }
QToolButton[role="filterPill"][state="compact"] { padding:2px 2px; }
QToolButton[role="filterPill"]:hover { background:@light; }
QToolButton[role="filterPill"]:checked { background:@button; border:1px solid @light; }
QToolButton[role="filterPill"][kind="All"]:checked { color:#a3afc6; border-bottom:3px solid #a3afc6; }
QToolButton[role="filterPill"][kind="Video"]:checked { color:#a598cf; border-bottom:3px solid #a598cf; }
QToolButton[role="filterPill"][kind="3D"]:checked { color:#6fb9c4; border-bottom:3px solid #6fb9c4; }
QToolButton[role="filterPill"][kind="Audio"]:checked { color:#62ad80; border-bottom:3px solid #62ad80; }
QToolButton[role="filterPill"][kind="Zones"]:checked { color:#4fae8c; border-bottom:3px solid #4fae8c; }
QToolButton[role="filterPill"][kind="ISF"]:checked { color:#7ba2d8; border-bottom:3px solid #7ba2d8; }
QToolButton[role="filterPill"][kind="All"] { color:#a3afc6; border-bottom:3px solid @light; }
QToolButton[role="filterPill"][kind="All"]:checked { background:#a3afc6; color:@base; border:1px solid #a3afc6; border-bottom:3px solid #a3afc6; }

/* The zoom bar floating over a view */
#zoomBar { background:rgba(20,20,22,215); border:1px solid @light; border-radius:10px; }
#zoomBar QToolButton { background:@button; color:@text; border:1px solid @light; border-radius:6px; padding:3px 10px; min-width:14px; min-height:18px; }
#zoomBar QToolButton:hover { border-color:@focus; }
#zoomBar QToolButton:pressed { background:@midlight; }
#zoomBar QToolButton:checked { background:@midlight; color:@focus; border-color:@focus; }
#zoomBar QToolButton#viewChannel { padding-right:22px; }
#zoomBar QToolButton::menu-indicator { subcontrol-position:right center; right:4px; }
#zoomBar QLabel { color:@muted; padding:0 6px; background:transparent; }

/* Weight, and a warning in a line of text */
QLabel[role="strong"], QCheckBox[role="strong"] { font-weight:bold; }
QLabel[role="alert"] { color:@bad; }
QPushButton[role="plain"] { color:@muted; text-align:left; }
QListWidget[state="off"] { color:@muted; }

/* A card of the animations */
#animCard { background:@alternate; border:1px solid @light; border-radius:4px; }

/* A row of exclusive choices, and the rail of the inspector's pages */
#segmented { background:@dark; border:1px solid @midlight; border-radius:6px; }
#segmented QToolButton { border:0; border-radius:4px; padding:1px 6px; color:@muted; background:transparent; }
#segmented QToolButton:hover { color:@text; }
#segmented QToolButton:checked { background:@fill; color:@onFill; }
#segmented QToolButton:disabled { color:@light; }
#inspectorRail { background:@base; border-right:1px solid @midlight; }

/* Buttons that only show a state: lit with the accent when on */
QToolButton[role="toggle"]:checked, QPushButton[role="toggle"]:checked { background:@fill; color:@onFill; }
QToolButton[role="lock"]:checked { background:@bad; border:1px solid @bad; border-radius:3px; }
QToolButton[role="solo"] { font-weight:bold; min-width:22px; }
QToolButton[role="solo"]:checked { background:@warn; color:@dark; }
QToolButton[role="transport"] { padding:3px 7px; border-radius:3px; }
QToolButton[role="transport"]:checked { background:@fill; color:@onFill; }
QToolButton[role="transport"]:hover:!checked { background:@alternate; }
QToolButton[role="chip"] { border:1px solid @light; border-radius:10px; padding:1px 8px; background:@button; color:@text; font-size:11px; }
QToolButton[role="chip"]:hover, QToolButton[role="chip"][active="true"] { border-color:@focus; }
QToolButton[role="choice"] { border:1px solid @light; border-radius:5px; padding:3px 6px; background:@button; color:@text; text-align:left; }
QToolButton[role="choice"]:checked { background:@fill; border-color:@focus; color:@onFill; }
QToolButton[role="animated"] { color:@warn; font-size:15px; font-weight:bold; padding:0 2px; border:none; }
QToolButton[role="channel"] { font-size:10px; font-weight:bold; color:@muted; padding:0; }
QToolButton[role="channel"]:checked { border-radius:2px; color:white; }
QToolButton[role="channel"][state="red"]:checked { background:#e64646; }
QToolButton[role="channel"][state="green"]:checked { background:#50c85a; }
QToolButton[role="channel"][state="blue"]:checked { background:#508cf0; }
QToolButton[role="channel"][state="alpha"]:checked { background:#c8c8cd; color:@dark; }
QToolButton[role="mask"] { color:@text; background:@button; border:1px solid @light; border-radius:4px; padding:0 5px; }
QToolButton[role="mask"][state="assigned"] { border-color:@focus; }
QToolButton[role="mask"]:hover, QToolButton[role="mask"]:focus { background:@alternate; border-color:@text; }
QToolButton[role="mask"]:pressed { background:@dark; }
QToolButton[role="mask"]:disabled { color:@muted; border-color:@midlight; }

/* A value that is not the default one */
QAbstractSpinBox[state="modified"] { color:@warn; }

/* The layer inspector's header and the strips under it */
#layerInspectorHeader { background:@window; border-bottom:1px solid @light; }
#layerHeadName { background:transparent; border:1px solid transparent; border-radius:4px; color:@text; font-weight:bold; font-size:14px; padding:0 2px; }
#layerHeadName:hover { border-color:@light; }
#layerHeadName:focus { border-color:@focus; background:@dark; }
#layerHeadSubtitle { color:@muted; font-size:11px; padding-left:3px; }
#layerHeadPicture { border:1px solid @light; border-radius:4px; background:@dark; }
#inspectorSearchBox { background:@dark; border:1px solid @light; border-radius:6px; }
#inspectorSearch { background:transparent; border:0; color:@text; font-size:12px; }
#inspectorSearchHint { color:@muted; border:1px solid @light; border-radius:4px; padding:0 5px; font-size:10px; }
#compositeStrip { background:@dark; border:1px solid @midlight; border-radius:6px; }

/* The pages: flat sections (a rule and a title, no frame), one aligned column of names in every form */
QWidget[role="pages"] QGroupBox { font-weight:600; border:0; border-top:1px solid @midlight; border-radius:0; margin-top:26px; padding-top:4px; }
QWidget[role="pages"] QGroupBox::title { subcontrol-origin:margin; subcontrol-position:top left; left:0px; top:7px; padding:0; color:@text; }
QWidget[role="pages"] QGroupBox[foldBox="true"]::title { left:16px; } /* room for the chevron before the title */
QWidget[role="pages"] QGroupBox[title=""] { margin-top:4px; border-top:0; padding-top:0; }
QWidget[role="pages"] QGroupBox[role="flat"] { margin-top:4px; border-top:0; padding-top:0; }
QWidget[role="pages"] QTabWidget::pane { border:0; top:0; }
QLabel[resetLabel="true"][state="hover"], QWidget[role="pages"] QLabel[resetLabel="true"][state="hover"] { color:@focus; text-decoration:underline; }
QWidget[role="pages"] QLabel[resetLabel="true"] { color:@muted; }
)");
}

void setRole(QWidget *widget, const char *role, const char *state)
{
    if (!widget) return;
    widget->setProperty("role", QString::fromLatin1(role));
    setState(widget, state);
}

void setState(QWidget *widget, const char *state)
{
    if (!widget) return;
    const QVariant now = state && *state ? QVariant(QString::fromLatin1(state)) : QVariant();
    if (widget->property("state") == now) return;
    widget->setProperty("state", now);
    // Qt does not look at a property again once the widget is polished: do it, so that a state shows at once
    widget->style()->unpolish(widget);
    widget->style()->polish(widget);
    widget->update();
}

} // namespace theme
