/*
 * Copyright (c) 2026, Superbird contributors.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#pragma once

#include <QWidget>

class QComboBox;
class QStackedWidget;

namespace Superbird {

// The AI pane of a window: the person picks an agent (Claude Code or Codex) and talks to it. The agents run as separate
// programs in the AI folder and keep their own sign-in; the pane shows what they say and do, and passes on the person's
// answers when they are set to ask first.
class AcpPane final : public QWidget {
public:
    explicit AcpPane(QWidget* parent = nullptr);
    ~AcpPane() override;

    void focus_input();
    // Follows a change of the AI folder or of whether agents ask first.
    void settings_changed();

private:
    QComboBox* m_agents { nullptr };
    QStackedWidget* m_pages { nullptr };
};

}
