/*
 * Copyright (c) 2026, Superbird contributors.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <UI/Qt/Superbird/Modules/Passwords/UI/SaveCredentialBar.h>
#include <UI/Qt/Tab.h>

#include <QBoxLayout>
#include <QMenu>
#include <QTimer>

namespace Superbird::Passwords {

SaveCredentialBar::~SaveCredentialBar()
{
    dismiss();
}

void SaveCredentialBar::dismiss()
{
    if (m_bar) {
        if (m_tab && m_tab->layout())
            m_tab->layout()->removeWidget(m_bar);
        m_bar->hide();
        m_bar->deleteLater();
        m_bar = nullptr;
    }
    m_tab = nullptr;
}

void SaveCredentialBar::mount(
    Ladybird::Tab& tab,
    QString const& message,
    Vector<Ladybird::NotificationBar::Button> buttons,
    Function<void()> on_close)
{
    dismiss();
    auto* layout = qobject_cast<QBoxLayout*>(tab.layout());
    if (!layout)
        return;

    m_tab = &tab;
    m_bar = new Ladybird::NotificationBar(tab, message, AK::move(buttons), AK::move(on_close));
    // The bar asks whether to save or update a login, which is no warning.
    m_bar->set_icon(Ladybird::ChromeIcon::Passkey);
    layout->insertWidget(0, m_bar);
    m_bar->show();
}

static QString provider_name(ProviderKind kind)
{
    return QString::fromUtf8(provider_kind_name(kind).data(), static_cast<qsizetype>(provider_kind_name(kind).size()));
}

void SaveCredentialBar::show_save_prompt(
    Ladybird::Tab& tab,
    std::string const& host,
    std::string const& username,
    std::vector<SaveTarget> const& targets,
    std::function<void(ProviderKind)> on_save,
    std::function<void()> on_never,
    std::function<void()> on_dismiss)
{
    if (targets.empty())
        return;

    auto primary = targets[0];
    auto where = provider_name(primary.kind);
    if (primary.needs_unlock)
        where = QString("%1 (locked)").arg(where);
    QString msg = username.empty()
        ? QString("Save login for %1 to %2?").arg(QString::fromStdString(host), where)
        : QString("Save login for %1 (%2) to %3?").arg(QString::fromStdString(host), QString::fromStdString(username), where);

    Vector<Ladybird::NotificationBar::Button> buttons;
    buttons.append({ primary.needs_unlock ? "Unlock and Save" : "Save", [this, kind = primary.kind, on_save] {
                        dismiss();
                        if (on_save)
                            on_save(kind);
                    } });

    if (targets.size() > 1) {
        buttons.append({ "Choose Provider…", [this, targets, on_save] {
                            if (!m_bar)
                                return;
                            QMenu menu(m_bar);
                            std::optional<ProviderKind> chosen;
                            for (auto target : targets) {
                                auto label = provider_name(target.kind);
                                if (target.needs_unlock)
                                    label = QString("%1 (locked)").arg(label);
                                auto* act = menu.addAction(label);
                                QObject::connect(act, &QAction::triggered, m_bar, [&chosen, kind = target.kind] {
                                    chosen = kind;
                                });
                            }
                            menu.exec(QCursor::pos());
                            if (!chosen.has_value())
                                return;
                            dismiss();
                            if (on_save)
                                on_save(*chosen);
                        } });
    }

    buttons.append({ "Never for this site", [this, on_never] {
                        dismiss();
                        if (on_never)
                            on_never();
                    } });

    mount(tab, msg, AK::move(buttons), [this, on_dismiss] {
        dismiss();
        if (on_dismiss)
            on_dismiss();
    });
}

void SaveCredentialBar::show_update_prompt(
    Ladybird::Tab& tab,
    std::string const& host,
    CredentialSummary const& existing,
    std::function<void()> on_update,
    std::function<void()> on_save_as_new,
    std::function<void()> on_dismiss)
{
    QString msg = existing.username.empty()
        ? QString("Update the password for %1 in %2?").arg(QString::fromStdString(host), provider_name(existing.provider))
        : QString("Update the password for %1 on %2 in %3?")
              .arg(QString::fromStdString(existing.username), QString::fromStdString(host), provider_name(existing.provider));

    Vector<Ladybird::NotificationBar::Button> buttons;
    buttons.append({ "Update", [this, on_update] {
                        dismiss();
                        if (on_update)
                            on_update();
                    } });
    buttons.append({ "Save as New", [this, on_save_as_new] {
                        dismiss();
                        if (on_save_as_new)
                            on_save_as_new();
                    } });

    mount(tab, msg, AK::move(buttons), [this, on_dismiss] {
        dismiss();
        if (on_dismiss)
            on_dismiss();
    });
}

void SaveCredentialBar::show_saved_notice(Ladybird::Tab& tab, QString const& message)
{
    mount(tab, message, {}, [this] { dismiss(); });
    if (!m_bar)
        return;
    m_bar->set_icon(Ladybird::ChromeIcon::CheckCircle);
    QTimer::singleShot(4000, m_bar, [this, bar = m_bar] {
        if (m_bar == bar)
            dismiss();
    });
}

void SaveCredentialBar::show_error(Ladybird::Tab& tab, QString const& message, std::function<void()> on_retry)
{
    Vector<Ladybird::NotificationBar::Button> buttons;
    if (on_retry) {
        buttons.append({ "Try Again", [this, on_retry] {
                            dismiss();
                            on_retry();
                        } });
    }
    mount(tab, message, AK::move(buttons), [this] { dismiss(); });
    if (m_bar)
        m_bar->set_icon(Ladybird::ChromeIcon::Warning);
}

}
