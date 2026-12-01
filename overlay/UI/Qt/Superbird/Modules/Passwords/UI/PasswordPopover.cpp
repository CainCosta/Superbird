/*
 * Copyright (c) 2026, Superbird contributors.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <UI/Qt/ChromeStyle.h>
#include <UI/Qt/Superbird/Modules/Passwords/Core/PasswordGenerator.h>
#include <UI/Qt/Superbird/Modules/Passwords/Core/Totp.h>
#include <UI/Qt/Superbird/Modules/Passwords/Keyring/Keyring.h>
#include <UI/Qt/Superbird/Modules/Passwords/PasswordManagerService.h>
#include <UI/Qt/Superbird/Modules/Passwords/UI/PasswordPopover.h>
#include <UI/Qt/Superbird/Modules/Passwords/UI/PasswordsStyle.h>
#include <UI/Qt/Theme.h>

#include <QButtonGroup>
#include <QCheckBox>
#include <QFrame>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPointer>
#include <QPushButton>
#include <QScrollArea>
#include <QSlider>
#include <QStackedWidget>
#include <QVBoxLayout>

#include <algorithm>
#include <chrono>

namespace Superbird::Passwords {

namespace {

constexpr int POPOVER_WIDTH = 368;
constexpr int CARD_MARGIN = 14;
constexpr int MAX_LIST_HEIGHT = 360;

QString provider_badge_text(ProviderKind kind)
{
    switch (kind) {
    case ProviderKind::Bitwarden:
        return "BW";
    case ProviderKind::LocalVault:
        return "Local";
    case ProviderKind::OnePassword:
        return "1P";
    }
    return {};
}

int64_t now_epoch_seconds()
{
    return std::chrono::duration_cast<std::chrono::seconds>(
        std::chrono::system_clock::now().time_since_epoch())
        .count();
}

} // namespace

// The header's Providers button opens setup on the provider the user is actually using:
// an unlocked one first, then one that's set up but locked. With nothing set up yet it
// opens the built-in Local Vault, which needs no account.
static ProviderKind provider_for_setup_button()
{
    auto providers = PasswordManagerService::the().enabled_providers();
    for (auto* p : providers) {
        if (p->status() == ProviderState::Unlocked)
            return p->kind();
    }
    for (auto* p : providers) {
        if (p->status() != ProviderState::Unconfigured)
            return p->kind();
    }
    for (auto* p : providers) {
        if (p->kind() == ProviderKind::LocalVault)
            return ProviderKind::LocalVault;
    }
    return providers.empty() ? ProviderKind::Bitwarden : providers.front()->kind();
}

PasswordPopover::PasswordPopover(QWidget* parent)
    : Ladybird::Popover(parent)
    , m_totp_timer(new QTimer(this))
{
    setAccessibleName("Passwords");
    card().setObjectName("LadybirdMessagePopover");
    card().setFixedWidth(POPOVER_WIDTH);

    auto* root = new QVBoxLayout(&card());
    root->setContentsMargins(CARD_MARGIN, CARD_MARGIN, CARD_MARGIN, CARD_MARGIN);
    root->setSpacing(10);

    // Header row
    auto* header = new QHBoxLayout;
    header->setContentsMargins(0, 0, 0, 0);
    header->setSpacing(6);

    auto* title = new QLabel("Passwords", &card());
    title->setObjectName("LadybirdMessagePopoverTitle");
    header->addWidget(title);
    header->addStretch(1);

    m_sync_btn = new QPushButton("Sync", &card());
    m_sync_btn->setObjectName("SuperbirdPwSmallBtn");
    m_sync_btn->setCursor(Qt::PointingHandCursor);
    connect(m_sync_btn, &QPushButton::clicked, this, [this] {
        PasswordManagerService::the().sync_all();
        m_feedback_label->setText("Syncing vaults…");
    });
    header->addWidget(m_sync_btn);

    m_lock_btn = new QPushButton("Lock", &card());
    m_lock_btn->setObjectName("SuperbirdPwSmallBtn");
    m_lock_btn->setCursor(Qt::PointingHandCursor);
    connect(m_lock_btn, &QPushButton::clicked, this, [this] {
        PasswordManagerService::the().lock_all();
        refresh();
    });
    header->addWidget(m_lock_btn);

    m_setup_btn = new QPushButton("Providers", &card());
    m_setup_btn->setObjectName("SuperbirdPwSmallBtn");
    m_setup_btn->setCursor(Qt::PointingHandCursor);
    connect(m_setup_btn, &QPushButton::clicked, this, [this] {
        hide();
        if (on_open_setup)
            on_open_setup(provider_for_setup_button());
    });
    header->addWidget(m_setup_btn);

    root->addLayout(header);

    // Mode switch row (Logins | Generator)
    auto* mode_row = new QHBoxLayout;
    mode_row->setContentsMargins(0, 0, 0, 0);
    mode_row->setSpacing(6);

    m_tab_logins_btn = new QPushButton("Vault", &card());
    m_tab_logins_btn->setCheckable(true);
    m_tab_logins_btn->setChecked(true);
    m_tab_logins_btn->setObjectName("SuperbirdPwTabBtn");
    m_tab_logins_btn->setCursor(Qt::PointingHandCursor);

    m_tab_gen_btn = new QPushButton("Generator", &card());
    m_tab_gen_btn->setCheckable(true);
    m_tab_gen_btn->setObjectName("SuperbirdPwTabBtn");
    m_tab_gen_btn->setCursor(Qt::PointingHandCursor);

    // The two buttons act as tabs: one is always checked, and the page follows whichever is, however it was checked
    // (a click, the keyboard or an accessibility action).
    auto* mode_group = new QButtonGroup(this);
    mode_group->setExclusive(true);
    mode_group->addButton(m_tab_logins_btn, 0);
    mode_group->addButton(m_tab_gen_btn, 1);
    connect(mode_group, &QButtonGroup::idToggled, this, [this](int id, bool checked) {
        if (!checked)
            return;
        m_stack->setCurrentIndex(id);
        if (id == 1)
            regenerate_password();
        fit_to_contents();
    });

    mode_row->addWidget(m_tab_logins_btn, 1);
    mode_row->addWidget(m_tab_gen_btn, 1);
    root->addLayout(mode_row);

    m_stack = new QStackedWidget(&card());
    m_stack->addWidget(build_logins_page());
    m_stack->addWidget(build_generator_page());
    root->addWidget(m_stack);

    m_feedback_label = new QLabel(&card());
    m_feedback_label->setObjectName("SuperbirdPwFeedback");
    m_feedback_label->setWordWrap(true);
    m_feedback_label->hide();
    root->addWidget(m_feedback_label);

    m_totp_timer->setInterval(1000);
    connect(m_totp_timer, &QTimer::timeout, this, [this] { update_totp_countdowns(); });

    connect(&PasswordManagerService::the(), &PasswordManagerService::stateChanged, this, [this] {
        if (isVisible())
            refresh();
    });

    update_chrome_style();
}

QWidget* PasswordPopover::build_logins_page()
{
    auto* page = new QWidget(&card());
    auto* layout = new QVBoxLayout(page);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(8);

    m_search_edit = new QLineEdit(page);
    m_search_edit->setObjectName("SuperbirdPwSearch");
    m_search_edit->setPlaceholderText("Search logins across unlocked vaults…");
    m_search_edit->setClearButtonEnabled(true);
    m_search_edit->setAttribute(Qt::WA_MacShowFocusRect, false);
    connect(m_search_edit, &QLineEdit::textChanged, this, [this] { rebuild_logins_content(); });
    layout->addWidget(m_search_edit);

    m_scroll_area = new QScrollArea(page);
    m_scroll_area->setWidgetResizable(true);
    m_scroll_area->setFrameShape(QFrame::NoFrame);
    m_scroll_area->setMaximumHeight(MAX_LIST_HEIGHT);
    m_scroll_area->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);

    m_list_container = new QWidget(m_scroll_area);
    m_list_layout = new QVBoxLayout(m_list_container);
    m_list_layout->setContentsMargins(0, 0, 0, 0);
    m_list_layout->setSpacing(6);
    m_scroll_area->setWidget(m_list_container);

    layout->addWidget(m_scroll_area);
    return page;
}

QWidget* PasswordPopover::build_generator_page()
{
    auto* page = new QWidget(&card());
    auto* layout = new QVBoxLayout(page);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(8);

    m_gen_output = new QLineEdit(page);
    m_gen_output->setReadOnly(true);
    m_gen_output->setObjectName("SuperbirdPwGenOutput");
    layout->addWidget(m_gen_output);

    auto* strength_row = new QHBoxLayout;
    m_gen_strength = new QLabel(page);
    m_gen_strength->setObjectName("SuperbirdPwSub");
    strength_row->addWidget(m_gen_strength);
    strength_row->addStretch(1);

    auto* regen_btn = new QPushButton("Regenerate", page);
    regen_btn->setObjectName("SuperbirdPwSmallBtn");
    connect(regen_btn, &QPushButton::clicked, this, [this] { regenerate_password(); });
    strength_row->addWidget(regen_btn);

    auto* copy_btn = new QPushButton("Copy", page);
    copy_btn->setObjectName("SuperbirdPwSmallBtn");
    connect(copy_btn, &QPushButton::clicked, this, [this] {
        auto pw = m_gen_output->text().toStdString();
        PasswordManagerService::the().copy_secret_to_clipboard(pw);
        cleanse_string(pw);
        m_feedback_label->setText("Generated password copied (clears in 30s).");
        m_feedback_label->show();
    });
    strength_row->addWidget(copy_btn);

    auto* fill_btn = new QPushButton("Fill", page);
    fill_btn->setObjectName("SuperbirdPwPrimaryBtn");
    connect(fill_btn, &QPushButton::clicked, this, [this] {
        auto pw = m_gen_output->text().toStdString();
        if (on_fill_generated_password)
            on_fill_generated_password(pw);
        cleanse_string(pw);
        hide();
    });
    strength_row->addWidget(fill_btn);
    layout->addLayout(strength_row);

    m_gen_passphrase_mode = new QCheckBox("Passphrase (words)", page);
    connect(m_gen_passphrase_mode, &QCheckBox::toggled, this, [this] { regenerate_password(); });
    layout->addWidget(m_gen_passphrase_mode);

    auto* len_row = new QHBoxLayout;
    m_gen_length_label = new QLabel("Length: 20", page);
    m_gen_length_slider = new QSlider(Qt::Horizontal, page);
    m_gen_length_slider->setRange(8, 64);
    m_gen_length_slider->setValue(20);
    connect(m_gen_length_slider, &QSlider::valueChanged, this, [this](int val) {
        m_gen_length_label->setText(m_gen_passphrase_mode->isChecked()
                ? QString("Words: %1").arg(std::clamp(val / 4, 3, 10))
                : QString("Length: %1").arg(val));
        regenerate_password();
    });
    len_row->addWidget(m_gen_length_label);
    len_row->addWidget(m_gen_length_slider, 1);
    layout->addLayout(len_row);

    auto* checks = new QHBoxLayout;
    m_gen_upper = new QCheckBox("A-Z", page);
    m_gen_upper->setChecked(true);
    m_gen_lower = new QCheckBox("a-z", page);
    m_gen_lower->setChecked(true);
    m_gen_digits = new QCheckBox("0-9", page);
    m_gen_digits->setChecked(true);
    m_gen_symbols = new QCheckBox("!@#", page);
    m_gen_symbols->setChecked(true);
    for (auto* cb : { m_gen_upper, m_gen_lower, m_gen_digits, m_gen_symbols }) {
        connect(cb, &QCheckBox::toggled, this, [this] { regenerate_password(); });
        checks->addWidget(cb);
    }
    layout->addLayout(checks);

    m_gen_no_ambiguous = new QCheckBox("Avoid ambiguous characters (I, l, 1, O, 0)", page);
    connect(m_gen_no_ambiguous, &QCheckBox::toggled, this, [this] { regenerate_password(); });
    layout->addWidget(m_gen_no_ambiguous);

    regenerate_password();
    return page;
}

void PasswordPopover::set_page_url(std::string url)
{
    m_page_url = std::move(url);
}

void PasswordPopover::focus_search()
{
    m_tab_logins_btn->setChecked(true);
    m_search_edit->setFocus();
    m_search_edit->selectAll();
}

void PasswordPopover::show_logins_tab()
{
    m_tab_logins_btn->setChecked(true);
}

void PasswordPopover::show_generator_tab()
{
    if (m_tab_gen_btn->isChecked())
        regenerate_password();
    else
        m_tab_gen_btn->setChecked(true);
}

void PasswordPopover::showEvent(QShowEvent* event)
{
    refresh();
    m_totp_timer->start();
    Ladybird::Popover::showEvent(event);
    // The first time the popover shows, its rows are only polished now, so they are measured again once they are.
    QTimer::singleShot(0, this, [this] {
        if (isVisible())
            fit_to_contents();
    });
}

void PasswordPopover::hideEvent(QHideEvent* event)
{
    m_totp_timer->stop();
    Ladybird::Popover::hideEvent(event);
}

void PasswordPopover::refresh()
{
    auto& svc = PasswordManagerService::the();
    bool any_unlocked = svc.any_provider_unlocked();
    m_lock_btn->setVisible(any_unlocked);
    m_sync_btn->setVisible(any_unlocked);
    m_search_edit->setVisible(any_unlocked);
    rebuild_logins_content();
}

void PasswordPopover::fit_to_contents()
{
    // A scroll area asks for little room whatever it holds, so the list was squeezed into a short box that had to be
    // scrolled. It is given the height of its rows instead, up to a limit, with wrapped text measured at the width it
    // actually gets.
    if (m_list_layout) {
        // NB: Rows added to a popover that is already showing are only shown on a later pass of the event loop, and a
        //     layout leaves out rows that are not shown yet. Locking a vault from the popover thus measured a list of
        //     nothing and left only the header, until the popover was opened again. The rows are shown right away.
        for (int i = 0; i < m_list_layout->count(); ++i) {
            if (auto* row = m_list_layout->itemAt(i)->widget(); row && row->isHidden() && !row->testAttribute(Qt::WA_WState_ExplicitShowHide))
                row->show();
        }
        m_list_layout->activate();
        auto list_width = POPOVER_WIDTH - 2 * CARD_MARGIN;
        auto list_height = m_list_layout->hasHeightForWidth()
            ? m_list_layout->totalHeightForWidth(list_width)
            : m_list_layout->totalSizeHint().height();
        m_scroll_area->setFixedHeight(std::clamp(list_height, 0, MAX_LIST_HEIGHT));
    }

    // Only the page in view decides the height, so the Vault page doesn't keep the Generator page's height.
    for (int i = 0; i < m_stack->count(); ++i) {
        auto* page = m_stack->widget(i);
        page->setSizePolicy(QSizePolicy::Preferred, i == m_stack->currentIndex() ? QSizePolicy::Preferred : QSizePolicy::Ignored);
    }
    m_stack->adjustSize();
    card().adjustSize();
    adjustSize();
}

void PasswordPopover::rebuild_logins_content()
{
    m_totp_buttons.clear();
    while (QLayoutItem* item = m_list_layout->takeAt(0)) {
        if (auto* w = item->widget()) {
            // Hidden now, as it is only deleted later and would otherwise still be drawn under the new rows.
            w->hide();
            w->deleteLater();
        }
        delete item;
    }

    auto& svc = PasswordManagerService::the();
    auto providers = svc.enabled_providers();

    add_account_notices();

    // 1. Unlocked credentials (matching site or search query)
    auto query = m_search_edit->text().trimmed().toStdString();
    std::vector<CredentialSummary> items;
    QString section_title;
    if (svc.any_provider_unlocked()) {
        if (!query.empty()) {
            items = svc.search(query);
            section_title = QString("Search Results (%1)").arg(items.size());
        } else {
            items = svc.match_for_url(m_page_url);
            section_title = QString("Matching This Site (%1)").arg(items.size());
        }

        auto* header = new QLabel(section_title, m_list_container);
        header->setObjectName("SuperbirdPwSection");
        m_list_layout->addWidget(header);

        if (items.empty()) {
            auto* empty = new QLabel(query.empty() ? "No saved logins match this site." : "No matching logins found.", m_list_container);
            empty->setObjectName("SuperbirdPwSub");
            m_list_layout->addWidget(empty);
        } else {
            for (auto const& cred : items) {
                auto* row = new QFrame(m_list_container);
                row->setObjectName("SuperbirdPwRow");
                auto* rl = new QHBoxLayout(row);
                rl->setContentsMargins(8, 6, 8, 6);
                rl->setSpacing(6);

                auto* fill_btn = new QPushButton(row);
                fill_btn->setObjectName("SuperbirdPwFillRow");
                fill_btn->setCursor(Qt::PointingHandCursor);
                // A long name or username is cut short with an ellipsis rather than widening every row past the
                // popover's edge, which hid the copy buttons. The button takes what width the row leaves it.
                auto text_room = POPOVER_WIDTH - 2 * CARD_MARGIN - 190;
                auto metrics = fill_btn->fontMetrics();
                QString name = QString::fromStdString(cred.name.empty() ? cred.username : cred.name);
                QString label = metrics.elidedText(name, Qt::ElideRight, text_room);
                QString tooltip = name;
                if (!cred.username.empty() && cred.username != cred.name) {
                    auto user = QString::fromStdString(cred.username);
                    label += "\n" + metrics.elidedText(user, Qt::ElideRight, text_room);
                    tooltip += "\n" + user;
                }
                // Saved for a sister site (live.com on outlook.com): say which, so it isn't mistaken for this site's.
                if (!cred.shared_from_site.empty()) {
                    auto from = QStringLiteral("Saved for ") + QString::fromStdString(cred.shared_from_site);
                    label += "\n" + metrics.elidedText(from, Qt::ElideRight, text_room);
                    tooltip += "\n" + from;
                }
                fill_btn->setText(label);
                fill_btn->setToolTip(tooltip);
                fill_btn->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
                fill_btn->setMinimumWidth(0);
                connect(fill_btn, &QPushButton::clicked, this, [this, cred] {
                    if (on_fill_credential)
                        on_fill_credential(cred);
                    hide();
                });
                rl->addWidget(fill_btn, 1);

                auto* badge = new QLabel(provider_badge_text(cred.provider), row);
                badge->setObjectName("SuperbirdPwBadge");
                rl->addWidget(badge);

                if (!cred.username.empty()) {
                    auto* copy_user = new QPushButton("User", row);
                    copy_user->setObjectName("SuperbirdPwActionBtn");
                    copy_user->setToolTip("Copy username");
                    copy_user->setCursor(Qt::PointingHandCursor);
                    connect(copy_user, &QPushButton::clicked, this, [this, u = cred.username] {
                        PasswordManagerService::the().copy_plain_to_clipboard(u);
                        m_feedback_label->setText("Username copied.");
                        m_feedback_label->show();
                    });
                    rl->addWidget(copy_user);
                }

                if (cred.has_password) {
                    auto* copy_pass = new QPushButton("Pass", row);
                    copy_pass->setObjectName("SuperbirdPwActionBtn");
                    copy_pass->setToolTip("Copy password (auto-clears in 30s)");
                    copy_pass->setCursor(Qt::PointingHandCursor);
                    connect(copy_pass, &QPushButton::clicked, this, [this, cred] {
                        PasswordManagerService::the().reveal_secret(cred, [this](std::optional<CredentialSecret> secret, std::string err) {
                            if (!secret) {
                                m_feedback_label->setText(QString::fromStdString(err));
                                m_feedback_label->show();
                                return;
                            }
                            PasswordManagerService::the().copy_secret_to_clipboard(secret->password);
                            m_feedback_label->setText("Password copied (clears in 30s).");
                            m_feedback_label->show();
                        });
                    });
                    rl->addWidget(copy_pass);
                }

                if (cred.has_totp) {
                    auto* copy_totp = new QPushButton("TOTP", row);
                    copy_totp->setObjectName("SuperbirdPwActionBtn");
                    copy_totp->setToolTip("Copy TOTP code (auto-clears in 30s)");
                    copy_totp->setCursor(Qt::PointingHandCursor);
                    m_totp_buttons.push_back(copy_totp);
                    connect(copy_totp, &QPushButton::clicked, this, [this, cred] {
                        PasswordManagerService::the().reveal_secret(cred, [this](std::optional<CredentialSecret> secret, std::string err) {
                            if (!secret) {
                                m_feedback_label->setText(QString::fromStdString(err));
                                m_feedback_label->show();
                                return;
                            }
                            std::string code;
                            if (secret->totp_uri) {
                                if (auto generated = Totp::generate_from_uri(*secret->totp_uri, now_epoch_seconds()))
                                    code = generated->code;
                            } else if (secret->precomputed_totp) {
                                code = *secret->precomputed_totp;
                            }
                            if (code.empty()) {
                                m_feedback_label->setText("Could not generate TOTP code.");
                                m_feedback_label->show();
                                return;
                            }
                            PasswordManagerService::the().copy_secret_to_clipboard(code);
                            m_feedback_label->setText(QString("TOTP %1 copied (clears in 30s).").arg(QString::fromStdString(code)));
                            m_feedback_label->show();
                        });
                    });
                    rl->addWidget(copy_totp);
                }

                m_list_layout->addWidget(row);
            }
        }
    }

    // 2. Providers section. Every enabled provider is listed, so one that is unlocked doesn't look missing; only the
    //    locked and unconfigured ones offer something to do.
    if (!providers.empty()) {
        auto* pheader = new QLabel("Providers", m_list_container);
        pheader->setObjectName("SuperbirdPwSection");
        m_list_layout->addWidget(pheader);

        for (auto* p : providers) {
            auto* box = new QFrame(m_list_container);
            box->setObjectName("SuperbirdPwRow");
            auto* bl = new QVBoxLayout(box);
            bl->setContentsMargins(8, 8, 8, 8);
            bl->setSpacing(6);

            auto* top = new QHBoxLayout;
            auto* name_lbl = new QLabel(QString::fromStdString(p->display_label()), box);
            name_lbl->setObjectName("SuperbirdPwName");
            // A long account email wraps instead of widening the row past the popover's fixed width.
            name_lbl->setWordWrap(true);
            name_lbl->setMinimumWidth(0);
            top->addWidget(name_lbl, 1);

            if (p->status() == ProviderState::Unlocked) {
                auto* state_lbl = new QLabel("Unlocked", box);
                state_lbl->setObjectName("SuperbirdPwSub");
                top->addWidget(state_lbl);
                bl->addLayout(top);
            } else if (p->status() == ProviderState::Unconfigured) {
                auto* setup_btn = new QPushButton("Set Up…", box);
                setup_btn->setObjectName("SuperbirdPwSmallBtn");
                setup_btn->setCursor(Qt::PointingHandCursor);
                auto kind = p->kind();
                connect(setup_btn, &QPushButton::clicked, this, [this, kind] {
                    hide();
                    if (on_open_setup)
                        on_open_setup(kind);
                });
                top->addWidget(setup_btn);
                bl->addLayout(top);
                if (kind == ProviderKind::OnePassword) {
                    auto* hint = new QLabel("Needs the 1Password command-line tool (op), and Integrate with 1Password CLI turned on in the 1Password app's Developer settings.", box);
                    hint->setObjectName("SuperbirdPwSub");
                    hint->setWordWrap(true);
                    bl->addWidget(hint);
                }
            } else {
                // Locked provider
                if (p->capabilities().supports_biometric_unlock) {
                    auto* bio_btn = new QPushButton(p->kind() == ProviderKind::OnePassword ? QStringLiteral("Unlock via 1Password")
                                                  : Keyring::supports_biometrics()               ? QStringLiteral("Unlock with Touch ID")
                                                                                                 : QStringLiteral("Unlock with Keyring"),
                        box);
                    bio_btn->setObjectName("SuperbirdPwPrimaryBtn");
                    bio_btn->setCursor(Qt::PointingHandCursor);
                    auto kind = p->kind();
                    connect(bio_btn, &QPushButton::clicked, this, [this, kind] {
                        auto* prov = PasswordManagerService::the().provider(kind);
                        if (!prov)
                            return;
                        m_feedback_label->setText("Unlocking…");
                        m_feedback_label->show();
                        UnlockRequest req;
                        req.method = (kind == ProviderKind::OnePassword) ? UnlockMethod::DesktopDelegated : UnlockMethod::Biometric;
                        prov->unlock(req, [this](bool ok, std::string err) {
                            if (!ok) {
                                m_feedback_label->setText(QString::fromStdString(err));
                                m_feedback_label->show();
                            } else {
                                m_feedback_label->hide();
                            }
                            refresh();
                        });
                    });
                    bl->addLayout(top);
                    // On its own line, as next to the vault's name and account it pushed the row past the popover's edge.
                    bl->addWidget(bio_btn);
                } else {
                    bl->addLayout(top);
                }

                if (p->kind() != ProviderKind::OnePassword) {
                    auto* pw_row = new QHBoxLayout;
                    auto* pw_edit = new QLineEdit(box);
                    pw_edit->setEchoMode(QLineEdit::Password);
                    pw_edit->setPlaceholderText("Master password…");
                    pw_edit->setAttribute(Qt::WA_MacShowFocusRect, false);
                    auto* unlock_btn = new QPushButton("Unlock", box);
                    unlock_btn->setObjectName("SuperbirdPwSmallBtn");
                    unlock_btn->setCursor(Qt::PointingHandCursor);

                    auto do_unlock = [this, pw_edit, kind = p->kind()] {
                        auto* prov = PasswordManagerService::the().provider(kind);
                        if (!prov)
                            return;
                        UnlockRequest req;
                        req.method = UnlockMethod::MasterPassword;
                        req.master_password = pw_edit->text().toStdString();
                        pw_edit->clear();
                        prov->unlock(req, [this, kind](bool ok, std::string err) {
                            if (!ok) {
                                m_feedback_label->setText(QString::fromStdString(err));
                                m_feedback_label->show();
                            } else {
                                m_feedback_label->hide();
                                if (PasswordManagerService::the().can_offer_biometric(kind)
                                    && std::find(m_biometric_offers.begin(), m_biometric_offers.end(), kind) == m_biometric_offers.end())
                                    m_biometric_offers.push_back(kind);
                            }
                            refresh();
                        });
                        cleanse_string(req.master_password);
                    };

                    connect(pw_edit, &QLineEdit::returnPressed, this, do_unlock);
                    connect(unlock_btn, &QPushButton::clicked, this, do_unlock);
                    pw_row->addWidget(pw_edit, 1);
                    pw_row->addWidget(unlock_btn);
                    bl->addLayout(pw_row);
                }
            }
            m_list_layout->addWidget(box);
        }
    }

    m_list_layout->addStretch(1);
    update_totp_countdowns();
    fit_to_contents();
    // Rows added to a popover that is already showing are only shown on the next pass of the event loop, and until
    // then the layout measures them as empty. Typing a search left the list squeezed to nothing, so the popover is
    // measured again once they are shown.
    QTimer::singleShot(0, this, [this] {
        if (isVisible())
            fit_to_contents();
    });
}

void PasswordPopover::add_account_notices()
{
    auto& svc = PasswordManagerService::the();
    auto biometric_name = Keyring::supports_biometrics() ? QStringLiteral("Touch ID") : QStringLiteral("your system keyring");

    auto make_box = [this](QString const& text) {
        auto* box = new QFrame(m_list_container);
        box->setObjectName("SuperbirdPwRow");
        auto* layout = new QVBoxLayout(box);
        layout->setContentsMargins(8, 8, 8, 8);
        layout->setSpacing(6);
        auto* label = new QLabel(text, box);
        label->setObjectName("SuperbirdPwSub");
        label->setWordWrap(true);
        layout->addWidget(label);
        return box;
    };

    // Offer Touch ID right after a password unlock, once per vault unless declined.
    std::erase_if(m_biometric_offers, [&](ProviderKind kind) { return !svc.can_offer_biometric(kind); });
    for (auto kind : m_biometric_offers) {
        auto* prov = svc.provider(kind);
        if (!prov)
            continue;
        auto vault_name = kind == ProviderKind::Bitwarden ? QStringLiteral("Bitwarden") : QStringLiteral("your Local Vault");
        auto* box = make_box(QString("Unlock %1 with %2 next time?").arg(vault_name, biometric_name));
        auto* buttons = new QHBoxLayout;
        auto* yes = new QPushButton("Turn On", box);
        yes->setObjectName("SuperbirdPwPrimaryBtn");
        yes->setCursor(Qt::PointingHandCursor);
        auto* no = new QPushButton("Not Now", box);
        no->setObjectName("SuperbirdPwSmallBtn");
        no->setCursor(Qt::PointingHandCursor);
        buttons->addStretch(1);
        buttons->addWidget(no);
        buttons->addWidget(yes);
        qobject_cast<QVBoxLayout*>(box->layout())->addLayout(buttons);
        connect(yes, &QPushButton::clicked, this, [this, kind, biometric_name] {
            std::erase(m_biometric_offers, kind);
            bool ok = PasswordManagerService::the().enable_biometric(kind);
            auto unlock_name = Keyring::supports_biometrics() ? QStringLiteral("Touch ID") : QStringLiteral("Keyring");
            m_feedback_label->setText(ok ? QString("%1 unlock is on. You can turn it off in Passwords setup.").arg(unlock_name)
                                         : QString("Couldn't turn on %1.").arg(biometric_name));
            m_feedback_label->show();
            refresh();
        });
        connect(no, &QPushButton::clicked, this, [this, kind] {
            std::erase(m_biometric_offers, kind);
            PasswordManagerService::the().decline_biometric_offer(kind);
            refresh();
        });
        m_list_layout->addWidget(box);
    }

    // Bitwarden's server session ended while the vault stayed unlocked (e.g. via Touch ID):
    // the cached logins still work, and the master password reconnects it.
    auto& bw = svc.bitwarden();
    if (svc.is_provider_enabled(ProviderKind::Bitwarden) && bw.status() == ProviderState::Unlocked && bw.session_expired()) {
        auto* box = make_box("Bitwarden's session ended, so it can't sync. Enter your master password to reconnect.");
        auto* row = new QHBoxLayout;
        auto* pw_edit = new QLineEdit(box);
        pw_edit->setEchoMode(QLineEdit::Password);
        pw_edit->setPlaceholderText("Master password…");
        pw_edit->setAttribute(Qt::WA_MacShowFocusRect, false);
        auto* go = new QPushButton("Reconnect", box);
        go->setObjectName("SuperbirdPwSmallBtn");
        go->setCursor(Qt::PointingHandCursor);
        row->addWidget(pw_edit, 1);
        row->addWidget(go);
        qobject_cast<QVBoxLayout*>(box->layout())->addLayout(row);
        auto reconnect = [this, pw_edit] {
            auto pw = pw_edit->text().toStdString();
            pw_edit->clear();
            m_feedback_label->setText("Reconnecting to Bitwarden…");
            m_feedback_label->show();
            PasswordManagerService::the().bitwarden().reconnect_with_password(pw, [this, guard = QPointer(this)](bool ok, std::string err) {
                if (!guard)
                    return;
                m_feedback_label->setText(ok ? QStringLiteral("Reconnected and synced.") : QString::fromStdString(err));
                m_feedback_label->show();
                refresh();
            });
            cleanse_string(pw);
        };
        connect(pw_edit, &QLineEdit::returnPressed, this, reconnect);
        connect(go, &QPushButton::clicked, this, reconnect);
        m_list_layout->addWidget(box);
    }
}

void PasswordPopover::update_totp_countdowns()
{
    uint32_t rem = 30 - static_cast<uint32_t>(now_epoch_seconds() % 30);
    for (auto* btn : m_totp_buttons) {
        if (btn)
            btn->setText(QString("OTP %1s").arg(rem));
    }
}

void PasswordPopover::regenerate_password()
{
    std::string generated;
    if (m_gen_passphrase_mode->isChecked()) {
        PassphraseGeneratorOptions opts;
        opts.word_count = static_cast<size_t>(std::clamp(m_gen_length_slider->value() / 4, 3, 10));
        generated = PasswordGenerator::generate_passphrase(opts);
    } else {
        PasswordGeneratorOptions opts;
        opts.length = static_cast<size_t>(m_gen_length_slider->value());
        opts.uppercase = m_gen_upper->isChecked();
        opts.lowercase = m_gen_lower->isChecked();
        opts.digits = m_gen_digits->isChecked();
        opts.symbols = m_gen_symbols->isChecked();
        opts.avoid_ambiguous = m_gen_no_ambiguous->isChecked();
        generated = PasswordGenerator::generate_password(opts);
    }

    auto strength = PasswordGenerator::estimate_strength(generated);
    m_gen_output->setText(QString::fromStdString(generated));
    m_gen_strength->setText(QString("%1 (%2 bits)").arg(QString::fromUtf8(strength.label.data())).arg(static_cast<int>(strength.entropy_bits)));
    cleanse_string(generated);
}

void PasswordPopover::update_chrome_style()
{
    auto const& panel = panel_colors(*this);
    auto css = [](QColor const& color) { return Ladybird::ChromeStyle::style_sheet_color(color); };
    auto over_surface = [&](QColor const& color) { return Ladybird::ChromeStyle::mix(panel.surface, color, color.alphaF()); };

    auto text = css(panel.text);
    auto muted = css(panel.muted);
    auto control = css(over_surface(panel.control));
    auto edge = css(over_surface(panel.edge));
    auto accent = css(Ladybird::Theme::accent());
    auto primary = css(Ladybird::Theme::primary());

    // The plain controls come first, so the rules naming the popover's own widgets below win over them.
    auto style_sheet = panel_controls_style_sheet(panel)
        + Ladybird::ChromeStyle::message_popover_style_sheet(chrome_palette_under(*this))
        + QString(
            "QFrame#SuperbirdPwRow { background: %1; border: 1px solid %3; border-radius: 8px; }"
            "QPushButton#SuperbirdPwFillRow { text-align: left; border: none; background: transparent; color: %2; padding: 2px 4px; }"
            "QPushButton#SuperbirdPwFillRow:hover { color: %4; }"
            "QPushButton#SuperbirdPwSmallBtn, QPushButton#SuperbirdPwActionBtn, QPushButton#SuperbirdPwTabBtn { background: transparent; color: %2; border: 1px solid %3; border-radius: 6px; padding: 3px 8px; font-size: 12px; }"
            "QPushButton#SuperbirdPwSmallBtn:hover, QPushButton#SuperbirdPwActionBtn:hover, QPushButton#SuperbirdPwTabBtn:hover { border-color: %4; }"
            "QPushButton#SuperbirdPwTabBtn:checked { background: %6; color: white; border-color: %6; }"
            "QPushButton#SuperbirdPwPrimaryBtn { background: %6; color: white; border: none; border-radius: 6px; padding: 4px 10px; font-size: 12px; }"
            "QLabel#SuperbirdPwName { color: %2; font-weight: 600; }"
            "QLabel#SuperbirdPwSection { color: %5; font-size: 11px; font-weight: 600; text-transform: uppercase; }"
            "QLabel#SuperbirdPwSub, QLabel#SuperbirdPwFeedback { color: %5; font-size: 12px; }"
            "QLabel#SuperbirdPwBadge { color: %5; border: 1px solid %3; border-radius: 4px; padding: 1px 5px; font-size: 10px; }")
              .arg(control, text, edge, accent, muted, primary);
    apply_panel_style(*this, style_sheet);
}

}
