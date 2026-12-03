/*
 * Copyright (c) 2026, Superbird contributors.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#pragma once

#include <QIcon>
#include <QPointer>
#include <QString>
#include <QUrl>
#include <QWidget>

#include <functional>
#include <string>

class QStackedWidget;
class QVBoxLayout;

namespace Superbird {

// The AI pane of a window. At the top, the themes and scripts of the current tab's site, when the window has them; under
// it, the conversation: one for each site, so every Outlook tab shares one and NYTimes has its own. "Follow me" keeps a
// conversation on screen while the person goes to other sites, and stopping it sends the conversation back to its own
// site. The person picks an agent (Claude Code or Codex) in the pane's menu; an orb shows what the agent is doing, and
// the pane shows the latest question and answer, with the earlier ones a click away. The agents run as separate
// programs in the AI folder and keep their own sign-in; one program holds every site's conversation, and they go on
// after a restart. It takes all its colors from the interface theme.
class AcpPane final : public QWidget {
public:
    // What the pane asks of its window.
    struct Window {
        // The icon of a tab of the site, if a tab of it is open.
        std::function<QIcon(std::string const& site)> site_icon;
        // Brings a tab of the site to the front; false when none is open.
        std::function<bool(std::string const& site)> go_to_site;
        // Opens a link from an answer in a new tab.
        std::function<void(QUrl const&)> open_url;
        // The site whose tabs are marked changed: a conversation follows the person, or just went back home.
        std::function<void()> marked_site_changed;
    };

    explicit AcpPane(Window, QWidget* parent = nullptr);
    ~AcpPane() override;

    void focus_input();
    // Follows a change of the AI folder or of whether agents ask first.
    void settings_changed();
    // Follows a change of the appearance, the color theme or the contrast.
    void restyle();
    // Puts the site's themes and scripts above the conversation. The pane caps it at a third of its height.
    void set_site_section(QWidget*);
    // The section takes the whole pane in place of the conversation, which is kept, as the person manages the site's
    // themes and scripts; or gives it back.
    void set_site_section_expanded(bool);
    // Puts the start of a message in the current agent's box, for the person to finish.
    void start_message(QString const&);

    // The site of the current tab (a registrable domain, or Ai::BROWSER_SITE), whose conversation the pane shows unless
    // one follows the person.
    void set_site(std::string const&);
    std::string const& site() const { return m_site; }
    // A tab's icon changed, which the header may show.
    void site_icon_changed();
    // The address of the current tab's page, for the chips the pane offers on it.
    void set_page(std::string const& url);
    // The site whose tabs are marked as the home of a conversation that follows the person, or that just went back
    // there; empty when none is.
    std::string marked_site() const;

    void select_agent(int index);
    int agent_index() const;
    Window const& window_hooks() const { return m_window; }
    void marked_site_changed();

private:
    bool event(QEvent*) override;
    void paintEvent(QPaintEvent*) override;
    void resizeEvent(QResizeEvent*) override;

    void fit_site_section();

    Window m_window;
    std::string m_site;
    QVBoxLayout* m_layout { nullptr };
    QStackedWidget* m_header_tools { nullptr };
    QStackedWidget* m_pages { nullptr };
    QPointer<QWidget> m_site_section;
    bool m_site_section_expanded { false };
    bool m_restyle_pending { false };
};

}
