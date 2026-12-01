/*
 * Copyright (c) 2026, Superbird contributors.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <AK/TemporaryChange.h>
#include <AK/Time.h>
#include <LibURL/Parser.h>
#include <UI/Qt/BrowserWindow.h>
#include <UI/Qt/JavaScriptDialog.h>
#include <UI/Qt/NotificationBar.h>
#include <UI/Qt/RemoteView.h>
#include <UI/Qt/StringUtils.h>
#include <UI/Qt/Superbird/Core/ModuleRegistry.h>
#include <UI/Qt/Superbird/Core/WindowHost.h>
#include <UI/Qt/Superbird/Modules/AI/AiModule.h>
#include <UI/Qt/Superbird/Modules/AI/AiService.h>
#include <UI/Qt/Superbird/Modules/AI/Core/AiPolicy.h>
#include <UI/Qt/Superbird/Modules/AI/Core/Tools.h>
#include <UI/Qt/Superbird/Modules/AI/ProcessIdentity.h>
#include <UI/Qt/Superbird/Core/Confirm.h>
#include <UI/Qt/Tab.h>
#include <UI/Qt/TabBar.h>
#include <LibWebCommon/WebView/AccessibilityNodeData.h>

#include <QApplication>
#include <QBoxLayout>
#include <QBuffer>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QImage>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QSocketNotifier>
#include <QTimer>
#include <QWheelEvent>

#include <cerrno>
#include <cstring>
#include <chrono>
#include <fcntl.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

namespace Superbird {

using namespace Ai;

// A call that waits for the page gives up after this long.
static constexpr int PAGE_ANSWER_TIMEOUT_MS = 8000;
static constexpr int WAIT_FOR_LIMIT_SECONDS = 30;
static constexpr int WAIT_FOR_POLL_MS = 300;
// How long a tab keeps its marker and its Stop bar after the last thing an AI did in it.
static constexpr int DRIVEN_LINGER_MS = 6000;
static constexpr u32 DRIVEN_MARKER_RGB = 0x8B5CF6;
// How long the person has to answer the question about a new app.
static constexpr int APPROVAL_TIMEOUT_MS = 60'000;
// What one app may have the browser hold for it: requests waiting for the person's answer, and answers it has not read.
static constexpr size_t MAX_WAITING_REQUESTS = 64;
static constexpr size_t MAX_INCOMING_BYTES = 4 * 1024 * 1024;
static constexpr size_t MAX_OUTGOING_BYTES = 64 * 1024 * 1024;

static std::string to_std(QString const& text)
{
    return text.toStdString();
}

static std::string to_std(String const& text)
{
    return std::string(text.bytes_as_string_view().characters_without_null_termination(), text.bytes().size());
}

static QString to_qt(std::string const& text)
{
    return QString::fromStdString(text);
}

static int64_t now_seconds()
{
    return std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count();
}

struct AiService::Client {
    uint64_t id { 0 };
    int fd { -1 };
    QSocketNotifier* read_notifier { nullptr };
    QSocketNotifier* write_notifier { nullptr };
    std::string incoming;
    std::string outgoing;
    AppIdentity app;
    bool identified { false };
    enum class State : uint8_t { Unknown, Asking, Allowed } state { State::Unknown };
    // Counts the questions asked about this app, so the answer or timeout of an earlier one cannot settle a later one.
    uint64_t question { 0 };
    std::vector<WireRequest> waiting;
};

struct AiService::Driven {
    QPointer<Ladybird::Tab> tab;
    QPointer<Ladybird::NotificationBar> bar;
    std::string app_name;
    // The apps that used the tab, whose approval its Stop takes back.
    std::vector<std::string> app_ids;
    QElapsedTimer since_last_use;
};

struct AiService::ViewState {
    // Each with the flag that says it was answered, so one that timed out can be taken off the list.
    std::vector<std::pair<std::shared_ptr<bool>, std::function<void(std::optional<PageTree>)>>> waiters;
};

AiService& AiService::the()
{
    static AiService* service = new AiService;
    return *service;
}

AiService::AiService() = default;
AiService::~AiService() = default;

bool AiService::is_on() const
{
    return ModuleRegistry::the().is_enabled(AiModule::MODULE_ID) && !m_windows.empty();
}

void AiService::add_window(AiModule& module)
{
    m_windows.push_back(&module);
    refresh();
}

void AiService::remove_window(AiModule& module)
{
    std::erase(m_windows, &module);
    refresh();
}

void AiService::refresh()
{
    if (is_on())
        start_listening();
    else
        stop_listening();
}

// MARK: Approvals

static Optional<ByteString> approvals_path()
{
    auto const& directory = WindowHost::persistent_data_directory();
    if (!directory.has_value())
        return {};
    return ByteString::formatted("{}/ai-approved-apps.json", *directory);
}

void AiService::load_approvals()
{
    if (m_approvals_loaded)
        return;
    m_approvals_loaded = true;
    auto path = approvals_path();
    if (!path.has_value())
        return;
    QFile file(QString::fromUtf8(path->characters()));
    if (file.open(QIODevice::ReadOnly))
        m_approvals = ApprovedApps::from_json(file.readAll().toStdString());
}

void AiService::save_approvals()
{
    auto path = approvals_path();
    if (!path.has_value())
        return;
    QFile file(QString::fromUtf8(path->characters()));
    QDir().mkpath(QFileInfo(file).absolutePath());
    if (file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        file.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner);
        file.write(QByteArray::fromStdString(m_approvals.to_json()));
    }
}

std::vector<Ai::ApprovedApp> const& AiService::approved_apps()
{
    // NB: Read the file here too, so the list shows the apps approved before a restart before any of them connects.
    load_approvals();
    return m_approvals.apps();
}

std::function<bool()> AiService::call_alive() const
{
    if (m_current_call == 0)
        return [] { return true; };
    // A call is over once it is answered, which Stop, the app going away and turning AI off all do.
    return [this, call_id = m_current_call] { return m_in_flight.contains(call_id); };
}

void AiService::forget_app(std::string const& id)
{
    load_approvals();
    if (m_approvals.remove(id))
        save_approvals();
    for (auto& [client_id, client] : m_clients) {
        if (client->app.id == id && client->state == Client::State::Allowed)
            client->state = Client::State::Unknown;
    }
}

void AiService::remove_driven_entries()
{
    std::vector<QPointer<Ladybird::Tab>> tabs;
    for (auto& entry : m_driven) {
        // NB: Later, as Stop on the bar is what may have called this.
        if (entry->bar)
            entry->bar->deleteLater();
        tabs.push_back(entry->tab);
    }
    m_driven.clear();
    for (auto const& tab : tabs) {
        if (tab)
            tab_markers_changed(*tab);
    }
}

void AiService::stop()
{
    ++m_stop_generation;
    end_trial();
    // The apps that are doing something now and those that did something in a tab still marked, whether or not a call
    // is running at this moment.
    std::vector<std::string> apps;
    for (auto const& [call_id, flight] : m_in_flight) {
        if (auto it = m_clients.find(flight.client_id); it != m_clients.end())
            apps.push_back(it->second->app.id);
    }
    for (auto const& entry : m_driven)
        apps.insert(apps.end(), entry->app_ids.begin(), entry->app_ids.end());
    std::vector<uint64_t> calls;
    for (auto const& [call_id, flight] : m_in_flight)
        calls.push_back(call_id);
    for (auto call_id : calls)
        finish(call_id, ToolResult::error(std::string(STOPPED_BY_USER)));
    for (auto const& app : apps)
        forget_app(app);
    remove_driven_entries();
}

void AiService::ask_to_allow(Client& client)
{
    client.state = Client::State::Asking;
    auto* window = front_window();
    if (!window) {
        resolve_approval(client.id, false);
        return;
    }
    auto client_id = client.id;
    auto asked = ++client.question;
    auto name = to_qt(client.app.name);
    // Whether this question is still the one waiting for an answer.
    auto is_current = [this, client_id, asked] {
        auto it = m_clients.find(client_id);
        return it != m_clients.end() && it->second->state == Client::State::Asking && it->second->question == asked;
    };
    // NB: The program's path is shown as well as its name, so a program that only calls itself "Claude" can be told
    //     from the real one.
    auto* popover = ask_to_confirm(*window, QString("Let %1 use your tabs?").arg(name),
        QString("%1 wants to read pages, open and close tabs, click and type in your normal windows. Passwords and private windows stay hidden. You can take this back under AI connections.\n\nProgram: %2").arg(name, to_qt(client.app.id)),
        "Allow", [this, client_id, is_current] {
            if (is_current())
                resolve_approval(client_id, true);
        },
        [this, client_id, is_current] {
            if (is_current())
                resolve_approval(client_id, false);
        });
    QPointer<QWidget> question = popover;
    QTimer::singleShot(APPROVAL_TIMEOUT_MS, this, [this, client_id, question, is_current] {
        if (!is_current())
            return;
        if (question)
            question->close();
        if (is_current())
            resolve_approval(client_id, false);
    });
}

void AiService::resolve_approval(uint64_t client_id, bool allowed)
{
    auto it = m_clients.find(client_id);
    if (it == m_clients.end())
        return;
    auto& client = *it->second;
    auto waiting = std::move(client.waiting);
    client.waiting.clear();
    if (!allowed) {
        // NB: Asking again on the next call is deliberate: a closed or ignored question is not a no.
        client.state = Client::State::Unknown;
        for (auto& request : waiting) {
            m_in_flight.emplace(m_next_call_id, InFlight { client_id, request.id });
            finish(m_next_call_id++, ToolResult::error(std::string(APP_NOT_ALLOWED)));
        }
        return;
    }
    load_approvals();
    m_approvals.approve(client.app.id, client.app.name, now_seconds());
    save_approvals();
    client.state = Client::State::Allowed;
    for (auto& request : waiting)
        run_request(client_id, std::move(request));
}

// MARK: Connections

static void make_non_blocking(int fd)
{
    fcntl(fd, F_SETFL, fcntl(fd, F_GETFL) | O_NONBLOCK);
    fcntl(fd, F_SETFD, FD_CLOEXEC);
}

void AiService::start_listening()
{
    if (m_listen_fd >= 0)
        return;
    auto path = socket_path();
    sockaddr_un address {};
    address.sun_family = AF_UNIX;
    if (path.size() >= sizeof(address.sun_path))
        return;
    std::memcpy(address.sun_path, path.c_str(), path.size() + 1);

    // NB: Only a folder made here is closed to others: an existing one, such as /tmp or wherever SUPERBIRD_AI_SOCKET
    //     points, is the person's to set. The socket itself is made for its owner alone.
    auto directory = QFileInfo(to_qt(path)).absolutePath();
    if (!QFileInfo::exists(directory)) {
        QDir().mkpath(directory);
        QFile::setPermissions(directory, QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner);
    }

    int fd = ::socket(AF_UNIX, SOCK_STREAM, 0);
    if (fd < 0)
        return;
    // A socket file is left behind when the browser quits without closing it; a live browser answers the connect.
    if (::connect(fd, reinterpret_cast<sockaddr*>(&address), sizeof(address)) == 0) {
        ::close(fd);
        return;
    }
    ::close(fd);
    fd = ::socket(AF_UNIX, SOCK_STREAM, 0);
    if (fd < 0)
        return;
    ::unlink(path.c_str());
    auto old_mask = ::umask(0177);
    auto bound = ::bind(fd, reinterpret_cast<sockaddr*>(&address), sizeof(address)) == 0;
    ::umask(old_mask);
    if (!bound || ::listen(fd, 8) != 0) {
        ::close(fd);
        return;
    }
    make_non_blocking(fd);
    m_listen_fd = fd;
    m_listening_path = path;
    m_listen_notifier = new QSocketNotifier(fd, QSocketNotifier::Read, this);
    connect(m_listen_notifier, &QSocketNotifier::activated, this, [this] { accept_connections(); });

    if (!m_sweep_timer) {
        m_sweep_timer = new QTimer(this);
        m_sweep_timer->setInterval(1000);
        connect(m_sweep_timer, &QTimer::timeout, this, [this] { sweep_driven(); });
        m_sweep_timer->start();
    }
}

void AiService::stop_listening()
{
    end_trial();
    if (m_listen_fd < 0)
        return;
    delete m_listen_notifier;
    m_listen_notifier = nullptr;
    ::close(m_listen_fd);
    m_listen_fd = -1;
    ::unlink(m_listening_path.c_str());
    std::vector<uint64_t> ids;
    for (auto const& [id, client] : m_clients)
        ids.push_back(id);
    for (auto id : ids)
        drop_client(id);
    remove_driven_entries();
    if (m_sweep_timer) {
        m_sweep_timer->stop();
        m_sweep_timer->deleteLater();
        m_sweep_timer = nullptr;
    }
}

void AiService::accept_connections()
{
    while (true) {
        int fd = ::accept(m_listen_fd, nullptr, nullptr);
        if (fd < 0)
            return;
        make_non_blocking(fd);
#if defined(__APPLE__)
        int no_sigpipe = 1;
        setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &no_sigpipe, sizeof(no_sigpipe));
#endif
        auto client = std::make_unique<Client>();
        client->id = m_next_client_id++;
        client->fd = fd;
        if (auto processes = launching_processes(fd)) {
            if (auto identity = identify_app(*processes)) {
                client->app = *identity;
                client->identified = true;
            }
        }
        auto id = client->id;
        client->read_notifier = new QSocketNotifier(fd, QSocketNotifier::Read, this);
        connect(client->read_notifier, &QSocketNotifier::activated, this, [this, id] { read_from(id); });
        client->write_notifier = new QSocketNotifier(fd, QSocketNotifier::Write, this);
        client->write_notifier->setEnabled(false);
        connect(client->write_notifier, &QSocketNotifier::activated, this, [this, id] {
            if (auto it = m_clients.find(id); it != m_clients.end())
                flush(*it->second);
        });
        m_clients.emplace(id, std::move(client));
    }
}

void AiService::drop_client(uint64_t client_id)
{
    auto it = m_clients.find(client_id);
    if (it == m_clients.end())
        return;
    auto client = std::move(it->second);
    m_clients.erase(it);
    delete client->read_notifier;
    delete client->write_notifier;
    ::close(client->fd);
    for (auto flight = m_in_flight.begin(); flight != m_in_flight.end();) {
        if (flight->second.client_id == client_id)
            flight = m_in_flight.erase(flight);
        else
            ++flight;
    }
}

void AiService::read_from(uint64_t client_id)
{
    auto it = m_clients.find(client_id);
    if (it == m_clients.end())
        return;
    auto& client = *it->second;
    char buffer[65536];
    while (true) {
        auto count = ::read(client.fd, buffer, sizeof(buffer));
        if (count > 0) {
            client.incoming.append(buffer, static_cast<size_t>(count));
            // NB: Read no more than this before the lines are handled; the socket is read again for the rest.
            if (client.incoming.size() > MAX_INCOMING_BYTES)
                break;
            continue;
        }
        if (count < 0 && (errno == EAGAIN || errno == EWOULDBLOCK))
            break;
        if (count < 0 && errno == EINTR)
            continue;
        drop_client(client_id);
        return;
    }
    size_t newline;
    while ((newline = client.incoming.find('\n')) != std::string::npos) {
        auto line = client.incoming.substr(0, newline);
        client.incoming.erase(0, newline + 1);
        if (auto request = parse_wire_request(line))
            handle_request(client, std::move(*request));
        // NB: A request can end in the app being dropped, which frees the client.
        if (!m_clients.contains(client_id))
            return;
    }
    // What is left is a line not finished yet, and no honest one comes close to this size.
    if (client.incoming.size() > MAX_INCOMING_BYTES) {
        drop_client(client_id);
        return;
    }
}

void AiService::flush(Client& client)
{
    while (!client.outgoing.empty()) {
        auto count = ::write(client.fd, client.outgoing.data(), client.outgoing.size());
        if (count > 0) {
            client.outgoing.erase(0, static_cast<size_t>(count));
            continue;
        }
        if (count < 0 && errno == EINTR)
            continue;
        if (count < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
            client.write_notifier->setEnabled(true);
            return;
        }
        // The other end went away; its read notifier finds out and drops it.
        client.outgoing.clear();
        return;
    }
    client.write_notifier->setEnabled(false);
}

void AiService::finish(uint64_t call_id, ToolResult result)
{
    auto flight = m_in_flight.find(call_id);
    if (flight == m_in_flight.end())
        return;
    auto info = flight->second;
    m_in_flight.erase(flight);
    auto it = m_clients.find(info.client_id);
    if (it == m_clients.end())
        return;
    auto& client = *it->second;
    client.outgoing += serialize_wire_response({ info.request_id, std::move(result) }) + "\n";
    flush(client);
    // An app that does not read its answers is not held on to.
    if (client.outgoing.size() > MAX_OUTGOING_BYTES) {
        auto client_id = client.id;
        QTimer::singleShot(0, this, [this, client_id] { drop_client(client_id); });
    }
}

void AiService::handle_request(Client& client, WireRequest request)
{
    if (!client.identified) {
        m_in_flight.emplace(m_next_call_id, InFlight { client.id, request.id });
        finish(m_next_call_id++, ToolResult::error(std::string(APP_NOT_ALLOWED)));
        return;
    }
    load_approvals();
    if (client.state == Client::State::Unknown && m_approvals.is_approved(client.app.id))
        client.state = Client::State::Allowed;
    if (client.state == Client::State::Allowed) {
        run_request(client.id, std::move(request));
        return;
    }
    if (client.waiting.size() >= MAX_WAITING_REQUESTS) {
        m_in_flight.emplace(m_next_call_id, InFlight { client.id, request.id });
        finish(m_next_call_id++, ToolResult::error("Too many calls are waiting for the person to allow this app."));
        return;
    }
    client.waiting.push_back(std::move(request));
    if (client.state == Client::State::Unknown)
        ask_to_allow(client);
}

void AiService::run_request(uint64_t client_id, WireRequest request)
{
    auto it = m_clients.find(client_id);
    if (it == m_clients.end())
        return;
    auto call_id = m_next_call_id++;
    m_in_flight.emplace(call_id, InFlight { client_id, request.id });
    if (m_approvals.note_use(it->second->app.id, now_seconds()))
        save_approvals();

    auto const* spec = find_tool(request.tool);
    if (!spec) {
        finish(call_id, ToolResult::error("There is no tool named " + request.tool + "."));
        return;
    }
    if (auto problem = validate_arguments(*spec, request.arguments)) {
        finish(call_id, ToolResult::error(*problem));
        return;
    }
    // NB: The call the tools are working for, so what they do later can tell whether it is still wanted.
    TemporaryChange current_call { m_current_call, call_id };
    TemporaryChange current_app { m_current_app_id, it->second->app.id };
    run_tool(request.tool, request.arguments, it->second->app.name, [this, call_id](ToolResult result) { finish(call_id, std::move(result)); });
}

// MARK: Tabs

Ladybird::BrowserWindow* AiService::front_window() const
{
    auto is_ours = [&](Ladybird::BrowserWindow* window) {
        if (!window || window->is_private() == WebView::IsPrivate::Yes)
            return false;
        for (auto* module : m_windows) {
            if (&module->window() == window)
                return true;
        }
        return false;
    };
    auto* active = qobject_cast<Ladybird::BrowserWindow*>(QApplication::activeWindow());
    if (is_ours(active))
        return active;
    for (auto* module : m_windows) {
        if (is_ours(&module->window()))
            return &module->window();
    }
    return nullptr;
}

std::string AiService::tab_id_for(Ladybird::Tab& tab)
{
    std::erase_if(m_tab_ids, [](auto const& entry) { return entry.first.isNull(); });
    for (auto const& [known, id] : m_tab_ids) {
        if (known == &tab)
            return std::to_string(id);
    }
    m_tab_ids.emplace_back(&tab, m_next_tab_id);
    return std::to_string(m_next_tab_id++);
}

static TabFacts facts_of(Ladybird::BrowserWindow& window, Ladybird::Tab& tab)
{
    return { window.is_private() == WebView::IsPrivate::Yes, to_std(tab.url().serialize()) };
}

Optional<AiService::Target> AiService::resolve_tab(Json const& arguments, std::string& problem)
{
    auto wanted = arguments.string_at("tab_id");
    if (!wanted) {
        auto* window = front_window();
        if (!window || !window->current_tab()) {
            problem = "There is no normal window open.";
            return {};
        }
        auto* tab = window->current_tab();
        if (auto why = why_tab_is_not_available(facts_of(*window, *tab))) {
            problem = std::string(*why);
            return {};
        }
        return Target { tab, window };
    }
    for (auto const& [known, id] : m_tab_ids) {
        if (!known || std::to_string(id) != *wanted)
            continue;
        for (auto* module : m_windows) {
            auto& window = module->window();
            if (window.tab_index(known) < 0)
                continue;
            if (auto why = why_tab_is_not_available(facts_of(window, *known))) {
                problem = std::string(*why);
                return {};
            }
            return Target { known, &window };
        }
    }
    problem = std::string(TAB_NOT_AVAILABLE);
    return {};
}

void AiService::list_tabs(Done done)
{
    auto* front = front_window();
    std::string text;
    for (auto* module : m_windows) {
        auto& window = module->window();
        if (window.is_private() == WebView::IsPrivate::Yes)
            continue;
        for (int index = 0; index < window.tab_count(); ++index) {
            auto* tab = window.tab_at(index);
            if (!tab || why_tab_is_not_available(facts_of(window, *tab)))
                continue;
            auto showing = tab == window.current_tab() && &window == front;
            text += "tab " + tab_id_for(*tab) + " | " + to_std(tab->title()) + " | " + to_std(tab->url().serialize());
            if (showing)
                text += " | showing";
            for (auto const& label : window.superbird().tab_context(*tab))
                text += " | " + to_std(label);
            text += "\n";
        }
    }
    if (text.empty())
        text = "There are no tabs open.";
    done(ToolResult::text(std::move(text)));
}

void AiService::open_tab(Json const& arguments, Done done)
{
    auto* window = front_window();
    if (!window) {
        done(ToolResult::error("There is no normal window open."));
        return;
    }
    auto address = normalize_address(arguments.string_at("url").value_or("about:newtab"));
    if (!address) {
        done(ToolResult::error(std::string(ADDRESS_NOT_AVAILABLE)));
        return;
    }
    auto url = URL::Parser::basic_parse(StringView { address->data(), address->size() });
    if (!url.has_value()) {
        done(ToolResult::error(std::string(ADDRESS_NOT_AVAILABLE)));
        return;
    }
    auto background = arguments.boolean_at("background").value_or(false);
    auto& tab = window->create_new_tab(background ? Web::HTML::ActivateTab::No : Web::HTML::ActivateTab::Yes, Ladybird::BrowserWindow::TabLocation::after_current_tab());
    tab.navigate(*url);
    done(ToolResult::text("Opened tab " + tab_id_for(tab) + " at " + *address + "."));
}

void AiService::select_tab(Json const& arguments, Done done)
{
    std::string problem;
    auto target = resolve_tab(arguments, problem);
    if (!target.has_value()) {
        done(ToolResult::error(problem));
        return;
    }
    target->window->tab_widget().set_current_tab(target->tab);
    done(ToolResult::text("Showing tab " + arguments.string_at("tab_id").value_or("") + "."));
}

void AiService::close_tab(Json const& arguments, Done done)
{
    std::string problem;
    auto target = resolve_tab(arguments, problem);
    if (!target.has_value()) {
        done(ToolResult::error(problem));
        return;
    }
    target->tab->request_close();
    done(ToolResult::text("Closed tab " + arguments.string_at("tab_id").value_or("") + "."));
}

void AiService::navigate(Json const& arguments, std::string const& app_name, Done done)
{
    std::string problem;
    auto target = resolve_tab(arguments, problem);
    if (!target.has_value()) {
        done(ToolResult::error(problem));
        return;
    }
    mark_driven(*target->tab, app_name);
    auto action = arguments.string_at("action").value_or("url");
    target->tab->ensure_loaded();
    if (action == "back" || action == "forward") {
        auto delta = action == "back" ? -1 : 1;
        // Going back can reach any page the tab showed, built-in ones included, so where it lands is checked first.
        auto items = target->tab->view().session_history_traversal_items(delta);
        if (items.is_empty()) {
            done(ToolResult::error(action == "back" ? "There is no page to go back to." : "There is no page to go forward to."));
            return;
        }
        if (!is_address_available(to_std(items.first().url.serialize()))) {
            done(ToolResult::error(std::string(ADDRESS_NOT_AVAILABLE)));
            return;
        }
        target->tab->view().traverse_the_history_by_delta(delta);
    } else if (action == "reload") {
        target->tab->view().reload();
    } else {
        auto address = arguments.string_at("url").and_then([](auto const& text) { return normalize_address(text); });
        auto url = address ? URL::Parser::basic_parse(StringView { address->data(), address->size() }) : Optional<URL::URL> {};
        if (!url.has_value()) {
            done(ToolResult::error(std::string(ADDRESS_NOT_AVAILABLE)));
            return;
        }
        target->tab->navigate(*url);
    }
    done(ToolResult::text("Done."));
}

// MARK: Reading

void AiService::fetch_tree(Ladybird::Tab& tab, std::function<void(std::optional<PageTree>)> callback)
{
    tab.ensure_loaded();
    auto* view = &tab.view();
    auto*& state = m_view_states[view];
    if (!state) {
        state = new ViewState;
        auto previous = std::make_shared<decltype(view->on_accessibility_tree_received)>(std::move(view->on_accessibility_tree_received));
        view->on_accessibility_tree_received = [this, view, previous](u64 sequence, auto const& tree) {
            if (*previous)
                (*previous)(sequence, tree);
            auto it = m_view_states.find(view);
            if (it == m_view_states.end() || (*it)->waiters.empty())
                return;
            auto waiters = std::move((*it)->waiters);
            (*it)->waiters.clear();
            auto nodes = tree.decode();
            std::optional<PageTree> page;
            if (!nodes.is_error()) {
                auto data = nodes.release_value();
                WebView::resolve_accessibility_bounds(data.span());
                std::vector<PageNode> converted;
                converted.reserve(data.size());
                for (auto const& node : data) {
                    PageNode out;
                    out.id = node.id;
                    out.parent_id = node.parent_id;
                    for (auto child : node.child_ids)
                        out.child_ids.push_back(child);
                    out.role = to_std(node.role.to_string());
                    out.name = to_std(node.name);
                    out.value = to_std(node.details->value);
                    out.url = to_std(node.details->url);
                    out.x = node.bounds.x();
                    out.y = node.bounds.y();
                    out.width = node.bounds.width();
                    out.height = node.bounds.height();
                    out.heading_level = node.heading_level;
                    out.is_focused = node.is_focused;
                    out.is_disabled = node.is_disabled;
                    out.is_editable = node.is_editable;
                    out.is_password = node.is_password;
                    out.is_selected = node.is_selected;
                    out.is_multi_line = node.is_multi_line;
                    out.checked = static_cast<PageNode::Checked>(node.checked_state);
                    out.is_expanded = node.expanded_state == WebView::AccessibilityNodeData::ExpandedState::Expanded;
                    out.is_collapsed = node.expanded_state == WebView::AccessibilityNodeData::ExpandedState::Collapsed;
                    converted.push_back(std::move(out));
                }
                page.emplace(std::move(converted));
            }
            for (auto& waiter : waiters)
                waiter.second(page);
        };
        connect(view, &QObject::destroyed, this, [this, view] {
            if (auto* gone = m_view_states.take(view))
                delete gone;
        });
    }
    // Several waiters share one answer; a late one is told the page did not answer.
    auto answered = std::make_shared<bool>(false);
    auto alive = call_alive();
    QPointer<Ladybird::Tab> asked_tab = &tab;
    auto asked_address = to_std(tab.url().serialize());
    state->waiters.emplace_back(answered, [this, answered, callback, alive, asked_tab, asked_address](std::optional<PageTree> page) {
        if (*answered)
            return;
        *answered = true;
        // Nothing more happens for a call that was stopped, or whose app went away, while the page was answering.
        if (!alive())
            return;
        // NB: The tree may be of a page the tab left while it was asked, which may be one an AI may not see.
        if (!asked_tab || to_std(asked_tab->url().serialize()) != asked_address || !is_tab_usable(*asked_tab))
            page.reset();
        callback(std::move(page));
    });
    QTimer::singleShot(PAGE_ANSWER_TIMEOUT_MS, this, [this, view, answered, callback, alive] {
        if (*answered)
            return;
        *answered = true;
        // NB: A page that never answers does not gather waiters.
        if (auto it = m_view_states.find(view); it != m_view_states.end())
            std::erase_if((*it)->waiters, [&](auto const& waiter) { return waiter.first == answered; });
        if (!alive())
            return;
        callback(std::nullopt);
    });
    view->request_accessibility_tree();
}

bool AiService::is_tab_usable(Ladybird::Tab& tab)
{
    for (auto* module : m_windows) {
        auto& window = module->window();
        if (window.tab_index(&tab) >= 0)
            return !why_tab_is_not_available(facts_of(window, tab));
    }
    return false;
}

static std::string page_did_not_answer()
{
    return "The page did not answer. It may still be loading; try again in a moment.";
}

void AiService::read_tree(Json const& arguments, std::string const& app_name, std::string const& tool, Done done)
{
    std::string problem;
    auto target = resolve_tab(arguments, problem);
    if (!target.has_value()) {
        done(ToolResult::error(problem));
        return;
    }
    mark_driven(*target->tab, app_name);
    auto needle = arguments.string_at("text").value_or("");
    fetch_tree(*target->tab, [tool, needle, done](std::optional<PageTree> page) {
        if (!page) {
            done(ToolResult::error(page_did_not_answer()));
            return;
        }
        if (tool == "read_page") {
            done(ToolResult::text(page->outline()));
        } else if (tool == "page_text") {
            done(ToolResult::text(page->text()));
        } else {
            std::string text;
            for (auto const& match : page->find_text(needle))
                text += (match.ref.empty() ? "" : match.ref + ": ") + match.text + "\n";
            done(ToolResult::text(text.empty() ? "Nothing on the page matches." : text));
        }
    });
}

void AiService::screenshot(Json const& arguments, std::string const& app_name, Done done)
{
    std::string problem;
    auto target = resolve_tab(arguments, problem);
    if (!target.has_value()) {
        done(ToolResult::error(problem));
        return;
    }
    mark_driven(*target->tab, app_name);
    target->tab->ensure_loaded();
    target->tab->view().take_frame_snapshot([done](Optional<Gfx::ShareableBitmap> snapshot) {
        auto const* bitmap = snapshot.has_value() && snapshot->is_valid() ? snapshot->bitmap() : nullptr;
        if (!bitmap) {
            done(ToolResult::error("The page has nothing to show yet."));
            return;
        }
        QImage image(bitmap->scanline_u8(0), bitmap->width(), bitmap->height(), bitmap->pitch(), QImage::Format_RGB32);
        QByteArray png;
        QBuffer buffer(&png);
        buffer.open(QIODevice::WriteOnly);
        image.save(&buffer, "PNG");
        done(ToolResult::image(png.toBase64().toStdString(), "image/png"));
    });
}

void AiService::wait_for(Json const& arguments, std::string const& app_name, Done done)
{
    std::string problem;
    auto target = resolve_tab(arguments, problem);
    if (!target.has_value()) {
        done(ToolResult::error(problem));
        return;
    }
    mark_driven(*target->tab, app_name);
    auto seconds = std::min<double>(arguments.number_at("seconds").value_or(0), WAIT_FOR_LIMIT_SECONDS);
    auto text = arguments.string_at("text");
    auto gone = arguments.string_at("text_gone");
    auto alive = call_alive();
    if (!text && !gone) {
        QTimer::singleShot(static_cast<int>(seconds * 1000), this, [done, alive] {
            if (alive())
                done(ToolResult::text("Done waiting."));
        });
        return;
    }
    struct Waiting {
        QPointer<Ladybird::Tab> tab;
        QElapsedTimer started;
        double limit_ms { 0 };
        bool finished { false };
    };
    auto waiting = std::make_shared<Waiting>();
    waiting->tab = target->tab;
    waiting->started.start();
    waiting->limit_ms = (seconds > 0 ? seconds : WAIT_FOR_LIMIT_SECONDS) * 1000;
    auto poll = std::make_shared<std::function<void()>>();
    // NB: The poll holds itself only weakly; the timer and the page's answer it waits on hold it.
    *poll = [this, waiting, text, gone, done, alive, weak_poll = std::weak_ptr(poll)] {
        auto poll = weak_poll.lock();
        if (waiting->finished || !poll)
            return;
        if (!alive()) {
            waiting->finished = true;
            return;
        }
        auto give_up = [&] {
            waiting->finished = true;
            done(ToolResult::error("Timed out waiting."));
        };
        if (!waiting->tab || waiting->started.elapsed() > waiting->limit_ms) {
            give_up();
            return;
        }
        fetch_tree(*waiting->tab, [this, waiting, text, gone, done, poll](std::optional<PageTree> page) {
            if (waiting->finished)
                return;
            if (page && ((text && page->contains_text(*text)) || (gone && !page->contains_text(*gone)))) {
                waiting->finished = true;
                done(ToolResult::text("Done waiting."));
                return;
            }
            QTimer::singleShot(WAIT_FOR_POLL_MS, this, [poll] { (*poll)(); });
        });
    };
    (*poll)();
}

// MARK: Acting

void AiService::act_on_element(std::string const& tool, Json const& arguments, std::string const& app_name, Done done)
{
    std::string problem;
    auto target = resolve_tab(arguments, problem);
    if (!target.has_value()) {
        done(ToolResult::error(problem));
        return;
    }
    mark_driven(*target->tab, app_name);
    auto ref = arguments.string_at("ref").value_or("");
    QPointer<Ladybird::Tab> tab = target->tab;
    fetch_tree(*target->tab, [this, tab, tool, ref, arguments, done](std::optional<PageTree> page) {
        if (!tab) {
            done(ToolResult::error(std::string(TAB_NOT_AVAILABLE)));
            return;
        }
        if (!page) {
            done(ToolResult::error(page_did_not_answer()));
            return;
        }
        auto const* node = page->find_ref(ref);
        if (!node) {
            done(ToolResult::error("There is no element " + ref + " on the page now. Read the page again for current refs."));
            return;
        }
        auto& view = tab->view();
        auto id = node->id;
        if (tool == "click") {
            if (node->is_disabled) {
                done(ToolResult::error("That element is disabled."));
                return;
            }
            view.perform_accessibility_action(id, "click"_string);
            done(ToolResult::text("Clicked " + ref + "."));
        } else if (tool == "type") {
            if (auto why = PageTree::why_cannot_type_into(*node)) {
                done(ToolResult::error(*why));
                return;
            }
            auto text = arguments.string_at("text").value_or("");
            auto typed = String::from_utf8(StringView { text.data(), text.size() });
            if (typed.is_error()) {
                done(ToolResult::error("The text is not valid UTF-8."));
                return;
            }
            auto characters = [](std::string const& value) {
                i32 count = 0;
                for (unsigned char byte : value)
                    count += (byte & 0xC0) != 0x80;
                return count;
            };
            view.perform_accessibility_action(id, "focus"_string);
            auto length = characters(node->value);
            if (arguments.boolean_at("clear").value_or(false) && length > 0) {
                view.perform_accessibility_text_action(id, "delete_text"_string, 0, length, {});
                length = 0;
            }
            view.perform_accessibility_text_action(id, "insert_text"_string, length, length, typed.release_value());
            if (arguments.boolean_at("submit").value_or(false))
                send_key(*tab, { "Enter", false });
            done(ToolResult::text("Typed into " + ref + "."));
        } else if (tool == "select_option") {
            auto wanted = arguments.string_at("option").value_or("");
            auto lower = [](std::string text) {
                for (auto& character : text)
                    character = static_cast<char>(std::tolower(static_cast<unsigned char>(character)));
                return text;
            };
            std::vector<std::string> available;
            std::vector<int64_t> pending(node->child_ids.begin(), node->child_ids.end());
            // NB: Bounded, as a tree whose ids point back up would never end.
            for (size_t visits = 0; !pending.empty() && visits < 100'000; ++visits) {
                auto child_id = pending.back();
                pending.pop_back();
                auto const* child = page->find(child_id);
                if (!child)
                    continue;
                if (child->role == "option" || child->role == "menuitem") {
                    available.push_back(child->name);
                    if (lower(child->name) == lower(wanted)) {
                        view.perform_accessibility_text_action(child->id, "set_selected"_string, 1, 1, {});
                        done(ToolResult::text("Chose " + child->name + "."));
                        return;
                    }
                }
                pending.insert(pending.end(), child->child_ids.begin(), child->child_ids.end());
            }
            std::string options;
            for (auto const& option : available)
                options += (options.empty() ? "" : ", ") + option;
            done(ToolResult::error("That element has no option \"" + wanted + "\"." + (options.empty() ? "" : " Its options are: " + options + ".")));
        } else {
            // hover
            auto scale = view.device_pixel_ratio() * view.zoom_level();
            Web::DevicePixelPoint center { static_cast<int>((node->x + node->width / 2.0) * scale), static_cast<int>((node->y + node->height / 2.0) * scale) };
            view.enqueue_input_event(Web::MouseEvent { Web::MouseEvent::Type::MouseMove, center, Gfx::IntPoint { center.x().value(), center.y().value() }.to_type<Web::DevicePixels>(), Web::UIEvents::MouseButton::None, Web::UIEvents::MouseButton::None, Web::UIEvents::KeyModifier::Mod_None, 0, 0, 0, 0, Web::WheelDeltaPrecision::Discrete, Web::ScrollGesturePhase::None, 0, nullptr });
            done(ToolResult::text("Moved the pointer over " + ref + "."));
        }
    });
}

void AiService::send_key(Ladybird::Tab& tab, KeyPress const& press)
{
    static constexpr struct {
        std::string_view name;
        int key;
        char const* text;
    } NAMED[] = {
        { "Enter", Qt::Key_Return, "\r" }, { "Tab", Qt::Key_Tab, "\t" }, { "Escape", Qt::Key_Escape, "" },
        { "Backspace", Qt::Key_Backspace, "" }, { "Delete", Qt::Key_Delete, "" }, { "Space", Qt::Key_Space, " " },
        { "ArrowUp", Qt::Key_Up, "" }, { "ArrowDown", Qt::Key_Down, "" }, { "ArrowLeft", Qt::Key_Left, "" },
        { "ArrowRight", Qt::Key_Right, "" }, { "Home", Qt::Key_Home, "" }, { "End", Qt::Key_End, "" },
        { "PageUp", Qt::Key_PageUp, "" }, { "PageDown", Qt::Key_PageDown, "" },
    };
    int key = 0;
    QString text;
    for (auto const& named : NAMED) {
        if (named.name == press.key) {
            key = named.key;
            text = QString::fromLatin1(named.text);
        }
    }
    if (key == 0) {
        auto character = QChar::fromLatin1(press.key[0]);
        key = character.toUpper().unicode();
        text = press.shift ? QString(character.toUpper()) : QString(character);
    }
    auto modifiers = press.shift ? Qt::ShiftModifier : Qt::NoModifier;
    auto& view = tab.view();
    QKeyEvent down(QEvent::KeyPress, key, modifiers, text);
    QApplication::sendEvent(&view, &down);
    QKeyEvent up(QEvent::KeyRelease, key, modifiers, text);
    QApplication::sendEvent(&view, &up);
}

void AiService::press_key(Json const& arguments, std::string const& app_name, Done done)
{
    std::string problem;
    auto target = resolve_tab(arguments, problem);
    if (!target.has_value()) {
        done(ToolResult::error(problem));
        return;
    }
    auto press = parse_key_press(arguments.string_at("key").value_or(""));
    if (!press) {
        done(ToolResult::error("That is not a key Superbird presses. Use a name such as Enter, Tab, Escape, ArrowDown or PageDown, or a single character, with Shift+ in front if needed."));
        return;
    }
    mark_driven(*target->tab, app_name);
    target->window->tab_widget().set_current_tab(target->tab);
    QPointer<Ladybird::Tab> tab = target->tab;
    fetch_tree(*target->tab, [this, tab, press = *press, done](std::optional<PageTree> page) {
        if (!tab) {
            done(ToolResult::error(std::string(TAB_NOT_AVAILABLE)));
            return;
        }
        // A key goes to whatever has the focus, so the focus decides: no key reaches a password field.
        if (!page) {
            done(ToolResult::error(page_did_not_answer()));
            return;
        }
        if (auto const* focused = page->focused(); focused && focused->is_password) {
            done(ToolResult::error(std::string(PASSWORD_FIELD_REFUSED)));
            return;
        }
        send_key(*tab, press);
        done(ToolResult::text("Pressed " + std::string(press.shift ? "Shift+" : "") + press.key + "."));
    });
}

void AiService::scroll(Json const& arguments, std::string const& app_name, Done done)
{
    std::string problem;
    auto target = resolve_tab(arguments, problem);
    if (!target.has_value()) {
        done(ToolResult::error(problem));
        return;
    }
    mark_driven(*target->tab, app_name);
    target->window->tab_widget().set_current_tab(target->tab);
    auto& view = target->tab->view();
    if (auto ref = arguments.string_at("ref")) {
        QPointer<Ladybird::Tab> tab = target->tab;
        fetch_tree(*target->tab, [tab, ref = *ref, done](std::optional<PageTree> page) {
            auto const* node = page && tab ? page->find_ref(ref) : nullptr;
            if (!node) {
                done(ToolResult::error("There is no element " + ref + " on the page now. Read the page again for current refs."));
                return;
            }
            tab->view().perform_accessibility_action(node->id, "scroll_into_view"_string);
            done(ToolResult::text("Scrolled " + ref + " into view."));
        });
        return;
    }
    auto direction = arguments.string_at("direction").value_or("down");
    auto vertical = direction == "up" || direction == "down";
    auto amount = static_cast<int>(arguments.integer_at("amount").value_or(vertical ? view.height() * 8 / 10 : view.width() * 8 / 10));
    auto sign = (direction == "up" || direction == "left") ? -1 : 1;
    auto scale = view.device_pixel_ratio() * view.zoom_level();
    Web::DevicePixelPoint position { static_cast<int>(view.width() * scale / 2), static_cast<int>(view.height() * scale / 2) };
    // NB: A wheel event of the page's own kind, not a Qt one sent to the view: on macOS the view reads a Qt wheel event
    //     against AppKit's momentum scrolling, which an event made here does not have.
    double dx = vertical ? 0 : sign * amount;
    double dy = vertical ? sign * amount : 0;
    auto ticks = [](double pixels) { return Web::wheel_tick_120ths_from_pixel_delta(pixels, Web::WheelDeltaPrecision::Precise); };
    view.enqueue_input_event(Web::MouseEvent { Web::MouseEvent::Type::MouseWheel, position, Gfx::IntPoint { position.x().value(), position.y().value() }.to_type<Web::DevicePixels>(), Web::UIEvents::MouseButton::None, Web::UIEvents::MouseButton::None, Web::UIEvents::KeyModifier::Mod_None, dx, dy, ticks(dx), ticks(dy), Web::WheelDeltaPrecision::Precise, Web::ScrollGesturePhase::None, 0, nullptr });
    done(ToolResult::text("Scrolled " + direction + "."));
}

void AiService::handle_dialog(Json const& arguments, std::string const& app_name, Done done)
{
    std::string problem;
    auto target = resolve_tab(arguments, problem);
    if (!target.has_value()) {
        done(ToolResult::error(problem));
        return;
    }
    mark_driven(*target->tab, app_name);
    QPointer<Ladybird::Tab> tab = target->tab;
    auto accept = arguments.string_at("action") == "accept";
    auto text = arguments.string_at("text");
    // A page opens its dialog a moment after the click that asked for it, so look for a little while.
    auto attempt = std::make_shared<std::function<void(int)>>();
    auto alive = call_alive();
    // NB: Held weakly by itself, strongly by the timer that runs it next.
    *attempt = [this, tab, accept, text, done, alive, weak_attempt = std::weak_ptr(attempt)](int tries_left) {
        auto attempt = weak_attempt.lock();
        if (!attempt || !alive())
            return;
        if (!tab) {
            done(ToolResult::error(std::string(TAB_NOT_AVAILABLE)));
            return;
        }
        // NB: The dialog has no Q_OBJECT, so Qt's own child lookup by type does not accept it.
        Ladybird::JavaScriptDialog* dialog = nullptr;
        for (auto* child : tab->view().children()) {
            if ((dialog = dynamic_cast<Ladybird::JavaScriptDialog*>(child)) && dialog->is_open())
                break;
            dialog = nullptr;
        }
        if (!dialog) {
            if (tries_left <= 0) {
                done(ToolResult::error("The page is not showing a dialog."));
                return;
            }
            QTimer::singleShot(100, this, [attempt, tries_left] { (*attempt)(tries_left - 1); });
            return;
        }
        if (accept) {
            if (!is_tab_usable(*tab)) {
                done(ToolResult::error(std::string(TAB_NOT_AVAILABLE)));
                return;
            }
            if (text && dialog->type() == Ladybird::JavaScriptDialog::Type::Prompt)
                dialog->set_prompt_text(to_qt(*text));
            dialog->accept();
            done(ToolResult::text("Accepted the dialog."));
        } else {
            dialog->dismiss();
            done(ToolResult::text("Dismissed the dialog."));
        }
    };
    (*attempt)(20);
}

void AiService::run_tool(std::string const& name, Json const& arguments, std::string const& app_name, Done done)
{
    if (name == "list_tabs")
        list_tabs(std::move(done));
    else if (name == "read_page" || name == "page_text" || name == "find_text")
        read_tree(arguments, app_name, name, std::move(done));
    else if (name == "screenshot")
        screenshot(arguments, app_name, std::move(done));
    else if (name == "wait_for")
        wait_for(arguments, app_name, std::move(done));
    else if (name == "open_tab")
        open_tab(arguments, std::move(done));
    else if (name == "select_tab")
        select_tab(arguments, std::move(done));
    else if (name == "close_tab")
        close_tab(arguments, std::move(done));
    else if (name == "navigate")
        navigate(arguments, app_name, std::move(done));
    else if (name == "press_key")
        press_key(arguments, app_name, std::move(done));
    else if (name == "scroll")
        scroll(arguments, app_name, std::move(done));
    else if (name == "handle_dialog")
        handle_dialog(arguments, app_name, std::move(done));
    else if (run_site_tool(name, arguments, app_name, done))
        return;
    else
        act_on_element(name, arguments, app_name, std::move(done));
}

// MARK: Marker and Stop bar

Optional<u32> AiService::marker_for(Ladybird::Tab& tab) const
{
    for (auto const& entry : m_driven) {
        if (entry->tab == &tab)
            return DRIVEN_MARKER_RGB;
    }
    return {};
}

void AiService::tab_markers_changed(Ladybird::Tab& tab)
{
    for (auto* module : m_windows) {
        if (module->window().tab_index(&tab) >= 0)
            module->window().superbird().tab_markers_changed();
    }
}

void AiService::mark_driven(Ladybird::Tab& tab, std::string const& app_name)
{
    auto note_app = [&](Driven& entry) {
        if (!m_current_app_id.empty() && std::find(entry.app_ids.begin(), entry.app_ids.end(), m_current_app_id) == entry.app_ids.end())
            entry.app_ids.push_back(m_current_app_id);
    };
    for (auto& entry : m_driven) {
        if (entry->tab == &tab) {
            entry->since_last_use.restart();
            note_app(*entry);
            return;
        }
    }
    auto entry = std::make_unique<Driven>();
    entry->tab = &tab;
    entry->app_name = app_name;
    note_app(*entry);
    entry->since_last_use.start();
    if (auto* layout = qobject_cast<QBoxLayout*>(tab.layout())) {
        Vector<Ladybird::NotificationBar::Button> buttons;
        // NB: Stop deletes the bar, so it runs once the bar's own click is over.
        buttons.append({ "Stop", [this] { QTimer::singleShot(0, this, [this] { stop(); }); } });
        entry->bar = new Ladybird::NotificationBar(tab, QString("%1 is using this tab.").arg(to_qt(app_name)), std::move(buttons), {});
        entry->bar->set_icon(Ladybird::ChromeIcon::Warning);
        layout->insertWidget(0, entry->bar);
        entry->bar->show();
    }
    m_driven.push_back(std::move(entry));
    tab_markers_changed(tab);
}

void AiService::sweep_driven()
{
    for (auto it = m_driven.begin(); it != m_driven.end();) {
        auto& entry = **it;
        // A call still running keeps its tab marked, however long it takes.
        bool idle = entry.since_last_use.elapsed() > DRIVEN_LINGER_MS && m_in_flight.empty();
        if (!entry.tab || idle) {
            auto tab = entry.tab;
            if (entry.bar)
                entry.bar->deleteLater();
            it = m_driven.erase(it);
            if (tab)
                tab_markers_changed(*tab);
        } else {
            ++it;
        }
    }
}

}
