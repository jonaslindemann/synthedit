#include "theme.hpp"

#include <QApplication>
#include <QPalette>
#include <QStyleFactory>
#include <QStyleHints>

namespace {

struct Colors {
    const char *window, *panel, *field, *button, *hover, *border, *text, *muted, *disabled, *accent, *onAccent,
        *selected, *warning;
};

constexpr Colors kDark{"#161b25", "#1f2633", "#0b0f16", "#2b3444", "#374357", "#3f4b60", "#e6ebf2",
                       "#a3aebd", "#667184", "#4fdcab", "#07221a", "#1f4a40", "#ffb454"};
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
constexpr const char *kSheet = R"(
QGroupBox { background: @panel; border: 1px solid @border; border-radius: 6px; margin-top: 0px; padding-top: 22px; }
QGroupBox::title { subcontrol-origin: border; subcontrol-position: top left; left: 10px; top: 6px;
    color: @text; font-weight: bold; }
QGroupBox QLabel { color: @muted; }
QGroupBox QLabel:disabled { color: @disabled; }
QPushButton, QToolButton { background: @button; border: 1px solid @border; border-radius: 5px; padding: 5px 12px; }
QToolButton { padding: 3px 18px 3px 8px; }
QPushButton:hover, QToolButton:hover { background: @hover; }
QPushButton:pressed, QToolButton:pressed { background: @field; }
QPushButton:focus { border-color: @accent; }
QPushButton:disabled, QToolButton:disabled { color: @disabled; background: @panel; }
QPushButton#writeButton { background: @accent; color: @onAccent; border-color: @accent; font-weight: bold; }
QPushButton#writeButton:disabled { background: @panel; color: @disabled; border-color: @border; }
QToolButton::menu-indicator { subcontrol-origin: padding; subcontrol-position: center right; right: 4px; }
QLineEdit#voiceName, QLineEdit#librarySearch { background: @field; border: 1px solid @border; border-radius: 4px;
    padding: 3px 5px; }
QLineEdit#voiceName:focus, QLineEdit#librarySearch:focus { border-color: @accent; }
QCheckBox::indicator { width: 13px; height: 13px; border: 1px solid @muted; border-radius: 3px; background: @field; }
QCheckBox::indicator:checked { background: @accent; border-color: @accent; }
QCheckBox::indicator:disabled { border-color: @border; }
QStatusBar { background: @panel; border-top: 1px solid @border; }
QStatusBar::item { border: none; }
QTabWidget::pane { border: none; border-top: 1px solid @border; }
QTabBar::tab { background: transparent; color: @muted; padding: 6px 14px; border: none;
    border-bottom: 2px solid transparent; }
QTabBar::tab:hover { color: @text; }
QTabBar::tab:selected { color: @text; border-bottom-color: @accent; }
QTabBar::tab:disabled { color: @disabled; }
QDockWidget::title { background: @panel; padding: 6px; }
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

} // namespace

void applyTheme(Theme theme)
{
    const auto &colors = theme == Theme::Dark ? kDark : kLight;
#if QT_VERSION >= QT_VERSION_CHECK(6, 8, 0)
    // Also colours the window's title bar.
    QGuiApplication::styleHints()->setColorScheme(theme == Theme::Dark ? Qt::ColorScheme::Dark
                                                                       : Qt::ColorScheme::Light);
#endif
    QApplication::setStyle(QStyleFactory::create("Fusion"));
    QApplication::setPalette(palette(colors));
    qApp->setStyleSheet(sheet(colors));
}
