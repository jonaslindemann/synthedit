#include "theme.hpp"

#include <QApplication>
#include <QFontDatabase>
#include <QKeyEvent>
#include <QPalette>
#include <QProxyStyle>
#include <QStyleFactory>
#include <QStyleHints>
#include <QWidget>

#ifdef Q_OS_WIN
#include <windows.h>

#include <dwmapi.h>
#endif

namespace {

struct Colors {
    const char *window, *panel, *field, *button, *hover, *border, *text, *muted, *disabled, *accent, *onAccent,
        *selected, *warning;
};

constexpr Colors kDark{"#161b25", "#1f2633", "#0b0f16", "#2b3444", "#374357", "#3f4b60", "#e6ebf2",
                       "#a3aebd", "#7b879b", "#4fdcab", "#07221a", "#1f4a40", "#ffb454"};
constexpr Colors kLight{"#eef1f4", "#ffffff", "#ffffff", "#f6f8fa", "#e6ebf0", "#c3ccd6", "#1b222c",
                        "#566273", "#9aa4b1", "#0b7f5f", "#ffffff", "#cdebe1", "#a34700"};

QPalette palette(const Colors &c)
{
    QPalette p;
    const auto set = [&](QPalette::ColorRole role, const char *color, const char *disabled) {
        p.setColor(role, QColor(color));
        p.setColor(QPalette::Disabled, role, QColor(disabled));
    };
    set(QPalette::Window, c.window, c.window);
    set(QPalette::WindowText, c.text, c.disabled);
    set(QPalette::Base, c.field, c.field);
    set(QPalette::AlternateBase, c.panel, c.panel);
    set(QPalette::Text, c.text, c.disabled);
    set(QPalette::PlaceholderText, c.muted, c.disabled);
    set(QPalette::Button, c.button, c.panel);
    set(QPalette::ButtonText, c.text, c.disabled);
    set(QPalette::BrightText, c.warning, c.disabled); // problems in the status bar
    set(QPalette::Highlight, c.accent, c.disabled);
    set(QPalette::HighlightedText, c.onAccent, c.window);
    set(QPalette::Link, c.accent, c.disabled);
    set(QPalette::ToolTipBase, c.panel, c.panel);
    set(QPalette::ToolTipText, c.text, c.disabled);
    p.setColor(QPalette::Light, QColor(c.hover));
    p.setColor(QPalette::Midlight, QColor(c.button));
    p.setColor(QPalette::Mid, QColor(c.border));
    p.setColor(QPalette::Dark, QColor(c.border));
    p.setColor(QPalette::Shadow, QColor(c.field));
#if QT_VERSION >= QT_VERSION_CHECK(6, 6, 0)
    p.setColor(QPalette::Accent, QColor(c.accent));
#endif
    return p;
}

// Only boxes, buttons, tabs and lists. Number boxes, lists of choices and sliders are left to
// the style, which takes its colours from the palette.
// Menus look like those of Windows 11; Windows itself rounds them, see WindowsLook.
constexpr const char *kSheet = R"(
QGroupBox { background: @panel; border: 1px solid @border; border-radius: 6px; margin-top: 0px; padding-top: 22px; }
QGroupBox::title { subcontrol-origin: border; subcontrol-position: top left; left: 10px; top: 6px;
    color: @text; font-weight: 600; }
QGroupBox QLabel { color: @muted; }
QGroupBox QLabel[headline="true"] { color: @text; }
QGroupBox QLabel:disabled, QGroupBox QLabel[headline="true"]:disabled { color: @disabled; }
QPushButton, QToolButton { background: @button; border: 1px solid @border; border-radius: 5px; padding: 5px 12px; }
QToolButton { padding: 3px 18px 3px 8px; }
QPushButton[picker="true"] { text-align: left; padding: 3px 8px; }
QPushButton:hover, QToolButton:hover { background: @hover; }
QPushButton:pressed, QToolButton:pressed { background: @field; }
QPushButton:focus { border-color: @accent; }
QPushButton:checked { background: @selected; border-color: @accent; }
QPushButton:disabled, QToolButton:disabled { color: @disabled; background: @panel; }
QPushButton#writeButton { background: @accent; color: @onAccent; border-color: @accent; font-weight: 600; }
QPushButton#writeButton:disabled { background: @panel; color: @disabled; border-color: @border; }
QToolButton::menu-indicator { subcontrol-origin: padding; subcontrol-position: center right; right: 4px; }
QLineEdit#voiceName, QLineEdit#librarySearch { background: @field; border: 1px solid @border; border-radius: 4px;
    padding: 3px 5px; }
QLineEdit#voiceName:focus, QLineEdit#librarySearch:focus { border-color: @accent; }
QCheckBox::indicator { width: 13px; height: 13px; border: 1px solid @muted; border-radius: 3px; background: @field; }
QCheckBox::indicator:checked { background: @accent; border-color: @accent; }
QCheckBox::indicator:disabled { border-color: @border; }
QMenuBar { background: transparent; border: none; padding: 3px 4px; }
QMenuBar::item { background: transparent; color: @text; padding: 5px 10px; border-radius: 4px; }
QMenuBar::item:selected, QMenuBar::item:pressed { background: @button; }
QMenuBar::item:disabled { color: @disabled; }
QMenu { background: @panel; border: none; padding: 4px; }
QMenu::item { background: transparent; color: @text; padding: 6px 28px 6px 12px; margin: 1px 0px; border-radius: 4px; }
QMenu::item:selected { background: @button; }
QMenu::item:disabled { background: transparent; color: @disabled; }
QMenu::separator { height: 1px; background: @border; margin: 4px 0px; }
QStatusBar { background: @panel; border-top: 1px solid @border; }
QStatusBar::item { border: none; }
QTabBar { qproperty-drawBase: 0; }
QTabWidget::pane { border: none; border-top: 1px solid @border; }
QTabBar::tab { background: transparent; color: @muted; padding: 6px 14px; border: none;
    border-bottom: 2px solid transparent; }
QTabBar::tab:hover { color: @text; }
QTabBar::tab:selected { color: @text; border-bottom-color: @accent; }
QTabBar::tab:disabled { color: @disabled; }
QListWidget, QTreeWidget { background: @field; border: 1px solid @border; border-radius: 4px; outline: none; }
QListWidget::item { padding: 4px; }
QListWidget::item:hover, QTreeWidget::item:hover { background: @button; }
QListWidget::item:selected, QTreeWidget::item:selected { background: @selected; color: @text; }
QHeaderView::section { background: @panel; color: @muted; border: none; border-bottom: 1px solid @border;
    padding: 4px; }
QToolTip { background: @panel; color: @text; border: 1px solid @border; }
)";

QString sheet(const Colors &c)
{
    QString s = kSheet;
    for (const auto &[name, color] :
         {std::pair{"@panel", c.panel}, std::pair{"@border", c.border}, std::pair{"@text", c.text},
          std::pair{"@muted", c.muted}, std::pair{"@disabled", c.disabled}, std::pair{"@button", c.button},
          std::pair{"@hover", c.hover}, std::pair{"@field", c.field}, std::pair{"@accent", c.accent},
          std::pair{"@onAccent", c.onAccent}, std::pair{"@selected", c.selected}})
        s.replace(name, color);
    return s;
}

// As in Windows, the letters to press with Alt are underlined only once Alt has been pressed.
class Style : public QProxyStyle {
public:
    Style() : QProxyStyle(QStyleFactory::create("Fusion"))
    {}

    int styleHint(StyleHint hint, const QStyleOption *option, const QWidget *widget,
                  QStyleHintReturn *data) const override
    {
        return hint == SH_UnderlineShortcut ? underline : QProxyStyle::styleHint(hint, option, widget, data);
    }

    static inline bool underline = false;
};

class WindowsLook : public QObject {
public:
    using QObject::QObject;

    bool eventFilter(QObject *object, QEvent *event) override
    {
        switch (event->type())
        {
        case QEvent::KeyPress:
            if (static_cast<QKeyEvent *>(event)->key() == Qt::Key_Alt)
                setUnderline(true);
            break;
        case QEvent::MouseButtonPress:
        case QEvent::ApplicationDeactivate:
            setUnderline(false);
            break;
        case QEvent::Show:
            if (auto *widget = qobject_cast<QWidget *>(object); widget && widget->windowType() == Qt::Popup)
                roundCorners(*widget);
            break;
        default:
            break;
        }
        return QObject::eventFilter(object, event);
    }

private:
    static void setUnderline(bool on)
    {
        if (Style::underline == on)
            return;
        Style::underline = on;
        for (auto *widget : QApplication::allWidgets())
            widget->update();
    }

    static void roundCorners([[maybe_unused]] QWidget &popup)
    {
#ifdef Q_OS_WIN
        if (QGuiApplication::platformName() != "windows")
            return;
        const int round = 2; // DWMWCP_ROUND; Windows 10 does not know it and keeps the corners square
        DwmSetWindowAttribute(reinterpret_cast<HWND>(popup.winId()), 33 /* DWMWA_WINDOW_CORNER_PREFERENCE */, &round,
                              sizeof round);
#endif
    }
};

// The font of Windows 11, where there is one.
const QString kFont = "Segoe UI Variable Text";
constexpr int kFontSize = 10;

void applyFont()
{
    if (QFontDatabase::hasFamily(kFont))
        QApplication::setFont(QFont(kFont, kFontSize));
}

// Qt takes the fonts of these from Windows, again whenever the colour scheme changes.
QString fontSheet()
{
    if (!QFontDatabase::hasFamily(kFont))
        return {};
    return QString("QMenuBar, QMenu, QAbstractItemView, QStatusBar, QMessageBox, QToolTip "
                   "{ font-family: \"%1\"; font-size: %2pt; }")
        .arg(kFont)
        .arg(kFontSize);
}

} // namespace

void applyTheme(Theme theme)
{
    const auto &colors = theme == Theme::Dark ? kDark : kLight;
#if QT_VERSION >= QT_VERSION_CHECK(6, 8, 0)
    // Also colours the window's title bar.
    QGuiApplication::styleHints()->setColorScheme(theme == Theme::Dark ? Qt::ColorScheme::Dark
                                                                       : Qt::ColorScheme::Light);
#endif
    static QObject *look = nullptr;
    if (!look)
    {
        look = new WindowsLook(qApp);
        qApp->installEventFilter(look);
        applyFont();
    }
    QApplication::setStyle(new Style);
    QApplication::setPalette(palette(colors));
    qApp->setStyleSheet(sheet(colors) + fontSheet());
}
