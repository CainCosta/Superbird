/*
 * Copyright (c) 2026, Superbird contributors.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#pragma once

#include <QPointer>
#include <QString>
#include <QWidget>

class QStackedWidget;
class QToolButton;
class QVBoxLayout;

namespace Superbird {

// The AI pane of a window. At the top, the themes and scripts of the current tab's site, when the window has them; under
// it, the conversation: the person picks an agent (Claude Code or Codex) and talks to it, an orb shows what the agent is
// doing, and the pane shows the latest question and answer, with the earlier ones a click away. The agents run as
// separate programs in the AI folder and keep their own sign-in; the pane passes on the person's answers when they are
// set to ask first. It takes all its colors from the interface theme.
class AcpPane final : public QWidget {
public:
    explicit AcpPane(QWidget* parent = nullptr);
    ~AcpPane() override;

    void focus_input();
    // Follows a change of the AI folder or of whether agents ask first.
    void settings_changed();
    // Follows a change of the appearance, the color theme or the contrast.
    void restyle();
    // Puts the site's themes and scripts above the conversation. The pane caps it at a third of its height.
    void set_site_section(QWidget*);
    // Puts the start of a message in the current agent's box, for the person to finish.
    void start_message(QString const&);

private:
    bool event(QEvent*) override;
    void paintEvent(QPaintEvent*) override;
    void resizeEvent(QResizeEvent*) override;

    void select_agent(int index);
    void show_agent_menu();
    void fit_site_section();

    QVBoxLayout* m_layout { nullptr };
    QToolButton* m_agent_picker { nullptr };
    QStackedWidget* m_header_tools { nullptr };
    QStackedWidget* m_pages { nullptr };
    QPointer<QWidget> m_site_section;
    bool m_restyle_pending { false };
};

}
