/*
 * Copyright (c) 2026, Superbird contributors.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <UI/Qt/ChromeStyle.h>
#include <UI/Qt/Superbird/Modules/Passwords/UI/PasswordsStyle.h>
#include <UI/Qt/Theme.h>

#include <QPalette>
#include <QWidget>

namespace Superbird::Passwords {

namespace {

// A translucent panel color, laid over the panel's surface so it can fill a control.
QColor over_surface(Ladybird::Theme::PanelColors const& panel, QColor const& color)
{
    return Ladybird::ChromeStyle::mix(panel.surface, color, color.alphaF());
}

QString css(QColor const& color)
{
    return Ladybird::ChromeStyle::style_sheet_color(color);
}

}

QPalette chrome_palette_under(QWidget const& panel)
{
    if (auto const* parent = panel.parentWidget())
        return Ladybird::Theme::chrome_palette(*parent);
    return Ladybird::Theme::chrome_palette(panel);
}

Ladybird::Theme::PanelColors const& panel_colors(QWidget const& panel)
{
    return Ladybird::Theme::panel(chrome_palette_under(panel));
}

QString panel_controls_style_sheet(Ladybird::Theme::PanelColors const& panel, QString const& scope)
{
    auto prefix = scope.isEmpty() ? QString {} : scope + " ";

    QString rules = R"(
{p}QLabel {
    color: {text};
    background: transparent;
}

{p}QLineEdit, {p}QComboBox {
    color: {text};
    background: {control};
    border: 1px solid {edge};
    border-radius: 6px;
    padding: 5px 8px;
}

{p}QLineEdit:focus, {p}QComboBox:focus {
    border-color: {accent};
}

{p}QLineEdit:disabled, {p}QComboBox:disabled {
    color: {muted};
    background: transparent;
}

{p}QComboBox {
    padding-right: 22px;
    /* The list popup, so its rows can be styled on macOS too. */
    combobox-popup: 0;
}

{p}QComboBox::drop-down {
    subcontrol-origin: padding;
    subcontrol-position: top right;
    width: 20px;
    border: 0;
}

{p}QComboBox QAbstractItemView {
    color: {text};
    background: {surface};
    border: 1px solid {edge};
    border-radius: 6px;
    padding: 4px;
    outline: 0;
    selection-color: #ffffff;
    selection-background-color: {selected};
}

{p}QPushButton {
    color: {text};
    background: {control};
    border: 1px solid {edge};
    border-radius: 6px;
    padding: 5px 12px;
}

{p}QPushButton:hover {
    border-color: {accent};
}

{p}QPushButton:pressed {
    background: {pressed};
}

{p}QPushButton:disabled {
    color: {muted};
}

{p}QCheckBox {
    color: {body};
    background: transparent;
    spacing: 8px;
}

{p}QCheckBox:disabled {
    color: {muted};
}

{p}QSlider::groove:horizontal {
    height: 4px;
    background: {control};
    border-radius: 2px;
}

{p}QSlider::sub-page:horizontal {
    background: {primary};
    border-radius: 2px;
}

{p}QSlider::handle:horizontal {
    width: 14px;
    height: 14px;
    margin: -5px 0;
    border-radius: 7px;
    background: #ffffff;
    border: 1px solid {edge};
}

{p}QTabWidget::pane {
    background: transparent;
    border: 1px solid {edge};
    border-radius: 8px;
    top: -1px;
}

{p}QTabWidget QStackedWidget, {p}QTabWidget QStackedWidget > QWidget {
    background: transparent;
}

{p}QTabBar {
    background: transparent;
}

{p}QTabBar::tab {
    color: {muted};
    background: transparent;
    border: 0;
    border-radius: 6px;
    padding: 6px 12px;
    margin: 0 4px 6px 0;
}

{p}QTabBar::tab:hover {
    color: {text};
}

{p}QTabBar::tab:selected {
    color: {text};
    background: {control};
}

{p}QScrollArea, {p}QScrollArea > QWidget > QWidget {
    background: transparent;
    border: 0;
}

{p}QScrollBar:vertical {
    background: transparent;
    width: 10px;
    margin: 0;
}

{p}QScrollBar::handle:vertical {
    background: {muted};
    border-radius: 4px;
    min-height: 20px;
}

{p}QScrollBar::add-line:vertical, {p}QScrollBar::sub-line:vertical {
    height: 0;
}

{p}QScrollBar::add-page:vertical, {p}QScrollBar::sub-page:vertical {
    background: transparent;
}
)";

    rules.replace("{p}", prefix);
    rules.replace("{text}", css(panel.text));
    rules.replace("{body}", css(panel.body));
    rules.replace("{muted}", css(panel.muted));
    rules.replace("{surface}", css(panel.surface));
    rules.replace("{control}", css(over_surface(panel, panel.control)));
    rules.replace("{pressed}", css(over_surface(panel, panel.pressed)));
    rules.replace("{edge}", css(over_surface(panel, panel.edge)));
    rules.replace("{accent}", css(Ladybird::Theme::accent()));
    rules.replace("{primary}", css(Ladybird::Theme::primary()));
    rules.replace("{selected}", css(Ladybird::Theme::selected_row()));

    QStringList fields;
    for (auto const* selector : { "QLineEdit", "QComboBox" })
        fields.append(prefix + selector);
    return rules + Ladybird::ChromeStyle::panel_text_selection_style_sheet(fields, panel.text);
}

void apply_panel_style(QWidget& widget, QString const& style_sheet)
{
    // Start again from the inherited palette, so every switch between light and dark is seen. The style sheet comes off
    // first, as Qt puts back the palette a widget had when its style sheet was applied. Every role is then set
    // explicitly, as a widget that a style sheet styles resolves unset roles against the application's palette.
    widget.setStyleSheet({});
    widget.setPalette(QPalette {});
    auto const& panel = panel_colors(widget);
    auto palette = Ladybird::Theme::interface_palette(widget.palette());
    if (&panel != &Ladybird::Theme::panel()) {
        // A panel over a private window's chrome is dark even when the interface is light, which the interface's
        // palette doesn't know, so its roles are taken from the panel colors, as interface_palette() does.
        palette.setColor(QPalette::Window, panel.surface);
        palette.setColor(QPalette::WindowText, panel.text);
        palette.setColor(QPalette::Base, panel.page);
        palette.setColor(QPalette::Text, panel.text);
        palette.setColor(QPalette::Button, panel.surface);
        palette.setColor(QPalette::ButtonText, panel.body);
        palette.setColor(QPalette::Link, panel.link);
        for (auto role : { QPalette::WindowText, QPalette::Text, QPalette::ButtonText })
            palette.setColor(QPalette::Disabled, role, panel.muted);
    }
    palette.setColor(QPalette::PlaceholderText, panel.muted);
    palette.setResolveMask(~QPalette::ResolveMask { 0 });
    widget.setPalette(palette);
    for (auto* child : widget.findChildren<QWidget*>())
        child->setPalette(palette);
    widget.setStyleSheet(style_sheet);
}

}
