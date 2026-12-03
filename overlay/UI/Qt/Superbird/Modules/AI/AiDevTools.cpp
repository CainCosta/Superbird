/*
 * Copyright (c) 2026, Superbird contributors.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

// The AI's developer tools: the console, the network, cookies and storage, JavaScript, HTML and layout, the
// accessibility checks, pictures of an element or of the whole page, pointer input, and the site survey. What needs the
// page's own process goes through the tab's view in the Hub (Hub/SuperbirdDevTools.h); the rest reads the page's
// accessibility tree or its HTML.

#include <LibURL/Parser.h>
#include <LibWebView/Settings.h>
#include <UI/Qt/Application.h>
#include <UI/Qt/BrowserWindow.h>
#include <UI/Qt/RemoteView.h>
#include <UI/Qt/Superbird/Core/WindowHost.h>
#include <UI/Qt/Superbird/Modules/AI/AiModule.h>
#include <UI/Qt/Superbird/Modules/AI/AiService.h>
#include <UI/Qt/Superbird/Modules/AI/AiText.h>
#include <UI/Qt/Superbird/Modules/AI/Core/AiPolicy.h>
#include <UI/Qt/Superbird/Modules/AI/Core/BrowserTheme.h>
#include <UI/Qt/Superbird/Modules/AI/Core/DevLog.h>
#include <UI/Qt/Superbird/Modules/AI/Core/PageAudit.h>
#include <UI/Qt/RemoteDownloads.h>
#include <UI/Qt/Tab.h>
#include <UI/Qt/Theme.h>
#if defined(SUPERBIRD_MODULE_WORKSPACES)
#    include <UI/Qt/Superbird/Modules/Workspaces/WorkspacesModule.h>
#endif

#include <QBuffer>
#include <QElapsedTimer>
#include <QImage>
#include <QTimer>

#include <algorithm>
#include <chrono>
#include <map>
#include <set>

namespace Superbird {

using namespace Ai;
namespace Sc = Web::Superbird::SiteCustomization;

static constexpr int DEVTOOLS_TIMEOUT_MS = 10'000;
static constexpr size_t MAX_HTML_BYTES = 64 * 1024;
static constexpr int SURVEY_PAGE_TIMEOUT_MS = 15'000;
static constexpr int SURVEY_SETTLE_MS = 800;
static constexpr int SURVEY_LOOK_SETTLE_MS = 2500;
// How long a page where none of the look_for selectors has shown yet is read again, and how often.
static constexpr int SURVEY_LOOK_WAIT_MS = 10'000;
static constexpr int SURVEY_LOOK_RETRY_MS = 1500;
static constexpr int DEFAULT_SURVEY_PAGES = 6;
static constexpr int MAX_SURVEY_PAGES = 8;
static constexpr size_t MAX_SURVEY_SELECTORS = 10;

static int64_t now_ms()
{
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
}

struct AiService::DevWatch {
    ConsoleLog console;
    NetworkLog network;
    bool ready { false };
    std::vector<std::function<void(DevWatch*)>> waiting;
};

// MARK: The Hub

void AiService::devtools_request(Ladybird::Tab& tab, Json request, std::function<void(std::optional<Json>)> callback)
{
    tab.ensure_loaded();
    auto answered = std::make_shared<bool>(false);
    auto alive = call_alive();
    auto finish = [answered, alive, callback](std::optional<Json> answer) {
        if (*answered)
            return;
        *answered = true;
        if (alive())
            callback(std::move(answer));
    };
    auto serialized = request.serialize();
    // NB: What an AI sent is not checked for UTF-8 on the way in, so it is here.
    auto text = String::from_utf8(StringView { serialized.data(), serialized.size() });
    if (text.is_error()) {
        auto error = Json::object();
        error.set("error", Json::string("The arguments are not valid UTF-8."));
        finish(std::move(error));
        return;
    }
    tab.view().superbird_devtools(text.release_value(), [finish](String reply) {
        finish(Json::parse(to_std(reply)));
    });
    QTimer::singleShot(DEVTOOLS_TIMEOUT_MS, this, [finish] { finish(std::nullopt); });
}

void AiService::watch_tab(Ladybird::Tab& tab, std::function<void(DevWatch*)> callback)
{
    tab.ensure_loaded();
    auto* view = &tab.view();
    auto*& watch = m_dev_watches[view];
    if (watch && watch->ready) {
        callback(watch);
        return;
    }
    if (!watch) {
        watch = new DevWatch;
        view->on_superbird_devtools_event = [this, view](String const& text) {
            auto* watch = m_dev_watches.value(view);
            auto event = Json::parse(to_std(text));
            if (!watch || !event)
                return;
            auto kind = event->string_at("kind").value_or("");
            auto id = static_cast<uint64_t>(event->integer_at("id").value_or(0));
            auto headers_of = [&](Json const* list) {
                Headers headers;
                if (list && list->is_array()) {
                    for (auto const& pair : list->items()) {
                        if (pair.is_array() && pair.items().size() == 2)
                            headers.emplace_back(pair.items()[0].as_string(), pair.items()[1].as_string());
                    }
                }
                return headers;
            };
            if (kind == "console") {
                watch->console.add({ event->string_at("level").value_or("log"), event->string_at("text").value_or(""), event->string_at("source").value_or(""), event->integer_at("time").value_or(0) });
            } else if (kind == "request") {
                watch->network.start(id, event->string_at("method").value_or("GET"), event->string_at("url").value_or(""), event->string_at("initiator").value_or(""), headers_of(event->find("headers")), event->string_at("body").value_or(""), event->integer_at("time").value_or(now_ms()));
            } else if (kind == "response") {
                watch->network.response(id, static_cast<uint32_t>(event->integer_at("status").value_or(0)), headers_of(event->find("headers")));
            } else if (kind == "body") {
                watch->network.body(id, event->string_at("chunk").value_or(""));
            } else if (kind == "finished") {
                auto size = event->integer_at("size");
                watch->network.finish(id, size ? std::optional<uint64_t>(static_cast<uint64_t>(*size)) : std::nullopt, event->number_at("duration_ms"), event->string_at("failure").value_or(""));
            }
        };
        connect(view, &QObject::destroyed, this, [this, view] {
            auto* gone = m_dev_watches.take(view);
            if (!gone)
                return;
            // NB: Calls waiting for the tab are answered: it is gone.
            auto waiting = std::move(gone->waiting);
            delete gone;
            for (auto& waiter : waiting)
                waiter(nullptr);
        });
    }
    watch->waiting.push_back(std::move(callback));
    if (watch->waiting.size() > 1)
        return;
    auto request = Json::object();
    request.set("op", Json::string("watch"));
    devtools_request(tab, std::move(request), [this, view](std::optional<Json> answer) {
        auto* watch = m_dev_watches.value(view);
        if (!watch)
            return;
        watch->ready = answer.has_value() && !answer->find("error");
        auto waiting = std::move(watch->waiting);
        watch->waiting.clear();
        for (auto& waiter : waiting)
            waiter(watch->ready ? watch : nullptr);
    });
}

void AiService::forget_dev_watches()
{
    auto watches = std::move(m_dev_watches);
    m_dev_watches.clear();
    for (auto it = watches.begin(); it != watches.end(); ++it) {
        auto* view = it.key();
        auto* watch = it.value();
        view->on_superbird_devtools_event = nullptr;
        // NB: The page stops reporting to the Hub, and the Hub forgets what it kept for it.
        view->superbird_devtools("{\"op\":\"unwatch\"}"_string, [](String) { });
        auto waiting = std::move(watch->waiting);
        delete watch;
        for (auto& waiter : waiting)
            waiter(nullptr);
    }
}

// MARK: Console and network

void AiService::console_logs(Json const& arguments, std::string const& app_name, Done done)
{
    auto target = resolve_tab(arguments, done);
    if (!target.has_value())
        return;
    mark_driven(*target->tab, app_name);
    auto errors_only = arguments.string_at("level") == "errors";
    auto clear = arguments.boolean_at("clear").value_or(false);
    auto alive = call_alive();
    QPointer<Ladybird::Tab> tab = target->tab;
    // NB: The page sends what its console printed before Superbird listened, a moment after it starts to.
    watch_tab(*target->tab, [this, tab, errors_only, clear, done, alive](DevWatch* watch) {
        if (!watch) {
            done(ToolResult::error(std::string(PAGE_DID_NOT_ANSWER)));
            return;
        }
        QTimer::singleShot(300, this, [this, tab, errors_only, clear, done, alive] {
            if (!alive())
                return;
            // NB: Looked up again, as the tab may have closed in the meantime.
            auto* watch = tab ? m_dev_watches.value(&tab->view()) : nullptr;
            if (!watch) {
                done(ToolResult::error(std::string(TAB_NOT_AVAILABLE)));
                return;
            }
            auto text = watch->console.format(errors_only);
            if (clear)
                watch->console.clear();
            done(ToolResult::text(std::move(text)));
        });
    });
}

void AiService::network_log(Json const& arguments, std::string const& app_name, Done done)
{
    auto target = resolve_tab(arguments, done);
    if (!target.has_value())
        return;
    mark_driven(*target->tab, app_name);
    auto filter = arguments.string_at("filter").value_or("");
    auto bodies = arguments.boolean_at("include_bodies").value_or(false);
    watch_tab(*target->tab, [filter, bodies, done](DevWatch* watch) {
        if (!watch) {
            done(ToolResult::error(std::string(PAGE_DID_NOT_ANSWER)));
            return;
        }
        done(ToolResult::text(watch->network.format(filter, bodies)));
    });
}

// MARK: Cookies and storage

void AiService::cookies(Json const& arguments, std::string const& app_name, Done done)
{
    auto target = resolve_tab(arguments, done);
    if (!target.has_value())
        return;
    mark_driven(*target->tab, app_name);
    auto tab_address = to_std(target->tab->url().serialize());
    auto address = arguments.string_at("url").value_or(tab_address);
    // NB: Only the cookies of web pages; an address of the browser's own is not one an AI may see.
    if (!is_address_available(address) || !(address.starts_with("http://") || address.starts_with("https://"))) {
        done(ToolResult::error(std::string(ADDRESS_NOT_AVAILABLE)));
        return;
    }
    // NB: And only of the tab's own site, as the page could read them itself: its host, or a host it is part of or
    //     that is part of it.
    // NB: Read as the browser reads it (a \\ in an address is a /), and sent on as read, so what is checked is what is
    //     asked for.
    auto parsed = URL::Parser::basic_parse(StringView { address.data(), address.size() });
    if (!parsed.has_value() || !parsed->host().has_value()) {
        done(ToolResult::error(std::string(ADDRESS_NOT_AVAILABLE)));
        return;
    }
    address = to_std(parsed->serialize());
    auto host = url_host(address);
    auto tab_host = url_host(tab_address);
    auto related = [](std::string const& a, std::string const& b) { return a == b || a.ends_with("." + b) || b.ends_with("." + a); };
    auto strip_www = [](std::string text) { return text.starts_with("www.") ? text.substr(4) : text; };
    if (host.empty() || tab_host.empty() || !(related(host, tab_host) || related(strip_www(host), strip_www(tab_host)))) {
        done(ToolResult::error("cookies lists the cookies of the tab's own site. Open a tab at that address and pass its tab_id."));
        return;
    }
    auto request = Json::object();
    request.set("op", Json::string("cookies"));
    request.set("url", Json::string(address));
    devtools_request(*target->tab, std::move(request), [done](std::optional<Json> answer) {
        if (!answer || answer->find("error")) {
            done(ToolResult::error(answer ? answer->string_at("error").value_or("") : std::string(PAGE_DID_NOT_ANSWER)));
            return;
        }
        std::vector<CookieFacts> list;
        if (auto const* cookies = answer->find("cookies"); cookies && cookies->is_array()) {
            for (auto const& cookie : cookies->items()) {
                CookieFacts facts;
                facts.name = cookie.string_at("name").value_or("");
                facts.value = cookie.string_at("value").value_or("");
                facts.domain = cookie.string_at("domain").value_or("");
                facts.path = cookie.string_at("path").value_or("");
                facts.http_only = cookie.boolean_at("http_only").value_or(false);
                facts.secure = cookie.boolean_at("secure").value_or(false);
                facts.same_site = cookie.string_at("same_site").value_or("");
                facts.expires_seconds = cookie.integer_at("expires");
                list.push_back(std::move(facts));
            }
        }
        done(ToolResult::text(format_cookies(list)));
    });
}

void AiService::storage(Json const& arguments, std::string const& app_name, Done done)
{
    auto target = resolve_tab(arguments, done);
    if (!target.has_value())
        return;
    mark_driven(*target->tab, app_name);
    auto kind = arguments.string_at("kind").value_or("local");
    auto request = Json::object();
    request.set("op", Json::string("storage"));
    request.set("kind", Json::string(kind));
    devtools_request(*target->tab, std::move(request), [kind, done](std::optional<Json> answer) {
        if (!answer || answer->find("error")) {
            done(ToolResult::error(answer ? answer->string_at("error").value_or("") : std::string(PAGE_DID_NOT_ANSWER)));
            return;
        }
        if (auto indexed = answer->string_at("indexeddb")) {
            done(ToolResult::text(*indexed));
            return;
        }
        std::string text;
        if (auto const* items = answer->find("items"); items && items->is_array()) {
            for (auto const& pair : items->items()) {
                if (pair.is_array() && pair.items().size() == 2)
                    text += pair.items()[0].as_string() + " = " + pair.items()[1].as_string() + "\n";
            }
        }
        done(ToolResult::text(text.empty() ? "Nothing in " + kind + "Storage for this page." : text));
    });
}

// MARK: JavaScript, HTML and layout

// Runs code in the page and calls back with what it gave, as text, or with nothing when the page did not answer.
static void run_in_page(AiService& service, Ladybird::Tab& tab, std::string code, std::function<void(std::optional<Json>)> callback, std::function<void(Ladybird::Tab&, Json, std::function<void(std::optional<Json>)>)> const& request)
{
    (void)service;
    auto message = Json::object();
    message.set("op", Json::string("evaluate"));
    message.set("code", Json::string(std::move(code)));
    request(tab, std::move(message), std::move(callback));
}

static std::string value_text(Json const& answer)
{
    auto type = answer.string_at("type").value_or("undefined");
    if (type == "string" || type == "number" || type == "boolean" || type == "bigint")
        return answer.string_at("text").value_or("");
    if (type == "object")
        return answer.string_at("class").value_or("Object") + " " + answer.string_at("preview").value_or("");
    return type;
}

void AiService::evaluate(Json const& arguments, std::string const& app_name, Done done)
{
    auto target = resolve_tab(arguments, done);
    if (!target.has_value())
        return;
    mark_driven(*target->tab, app_name);
    auto code = arguments.string_at("expression").value_or("");
    QPointer<Ladybird::Tab> tab = target->tab;
    // NB: Page script can read a password field, so a page with one is refused, as for try_script.
    fetch_tree(*target->tab, [this, tab, code, done](std::optional<PageTree> page) {
        if (!tab) {
            done(ToolResult::error(std::string(TAB_NOT_AVAILABLE)));
            return;
        }
        if (!page) {
            done(ToolResult::error(std::string(PAGE_DID_NOT_ANSWER)));
            return;
        }
        for (auto const& node : page->nodes()) {
            if (node.is_password) {
                done(ToolResult::error("This page has a password field, so JavaScript is not run on it. Use read_page, get_html or inspect_page instead."));
                return;
            }
        }
        run_in_page(*this, *tab, code, [done](std::optional<Json> answer) {
            if (!answer) {
                done(ToolResult::error(std::string(PAGE_DID_NOT_ANSWER)));
                return;
            }
            if (auto error = answer->string_at("error")) {
                done(ToolResult::error(*error));
                return;
            }
            done(ToolResult::text(cap_text(value_text(*answer), 64 * 1024)));
        },
            [this](Ladybird::Tab& tab, Json message, std::function<void(std::optional<Json>)> callback) { devtools_request(tab, std::move(message), std::move(callback)); });
    });
}

static constexpr int PAGE_HTML_TIMEOUT_MS = 8000;

// The page runs in another process than this one, so the elements are read from the page's own HTML, which the browser
// serializes for Reader View. No script of an AI, or of Superbird's, runs in the page for this.
void AiService::with_page_inspector(Json const& arguments, std::string const& app_name, std::function<void(PageInspector&, Done)> use, Done done)
{
    auto target = resolve_tab(arguments, done);
    if (!target.has_value())
        return;
    mark_driven(*target->tab, app_name);
    target->tab->ensure_loaded();
    auto answered = std::make_shared<bool>(false);
    auto finish_once = [answered, done](ToolResult result) {
        if (*answered)
            return;
        *answered = true;
        done(std::move(result));
    };
    QPointer<Ladybird::Tab> tab = target->tab;
    auto asked_address = to_std(target->tab->url().serialize());
    auto promise = target->tab->view().request_reader_document();
    promise->when_resolved([this, tab, asked_address, use, finish_once](String& html) {
        // NB: The page may have gone somewhere else, or out of reach, while it was read.
        if (!tab || !is_tab_usable(*tab) || to_std(tab->url().serialize()) != asked_address) {
            finish_once(ToolResult::error(std::string(TAB_NOT_AVAILABLE)));
            return;
        }
        PageInspector inspector(std::string_view(html.bytes_as_string_view().characters_without_null_termination(), html.bytes().size()));
        use(inspector, finish_once);
    });
    promise->when_rejected([finish_once](Error const&) {
        finish_once(ToolResult::error(std::string(PAGE_DID_NOT_ANSWER)));
    });
    QTimer::singleShot(PAGE_HTML_TIMEOUT_MS, this, [finish_once] {
        finish_once(ToolResult::error(std::string(PAGE_DID_NOT_ANSWER)));
    });
}

void AiService::get_html(Json const& arguments, std::string const& app_name, Done done)
{
    auto selector = arguments.string_at("selector").value_or("");
    with_page_inspector(arguments, app_name, [selector](PageInspector& inspector, Done done) {
        auto answer = inspector.html(selector, MAX_HTML_BYTES);
        done(answer.error.empty() ? ToolResult::text(std::move(answer.text)) : ToolResult::error(std::move(answer.error)));
    },
        std::move(done));
}

void AiService::layout(Json const& arguments, std::string const& app_name, Done done)
{
    auto target = resolve_tab(arguments, done);
    if (!target.has_value())
        return;
    mark_driven(*target->tab, app_name);
    auto selector = Json::string(arguments.string_at("selector").value_or("")).serialize();
    // NB: Superbird's own code, which reads boxes and styles and nothing a field holds, so it runs on any page.
    auto code = "(() => { try { const all = document.querySelectorAll(" + selector + R"JS(); const e = all[0];
if (!e) return JSON.stringify({ count: 0 });
const r = e.getBoundingClientRect(); const c = getComputedStyle(e); const style = {};
const always = ['display', 'position', 'box-sizing', 'width', 'height'];
for (const k of ['display', 'position', 'top', 'left', 'right', 'bottom', 'width', 'height', 'min-width', 'max-width', 'margin', 'padding', 'border-width', 'box-sizing', 'overflow-x', 'overflow-y', 'z-index', 'float', 'visibility', 'opacity', 'transform', 'flex-direction', 'flex-wrap', 'justify-content', 'align-items', 'align-content', 'gap', 'flex', 'align-self', 'order', 'grid-template-columns', 'grid-template-rows', 'grid-template-areas', 'grid-auto-flow', 'grid-column', 'grid-row']) {
  const v = c.getPropertyValue(k);
  if (always.includes(k) || (v && !['normal', 'none', 'auto', '0px', 'visible', 'static', '1', 'nowrap', 'row', 'stretch', '0'].includes(v))) style[k] = v;
}
const parent = e.parentElement ? getComputedStyle(e.parentElement) : null;
return JSON.stringify({ count: all.length, box: { x: Math.round(r.x), y: Math.round(r.y), width: Math.round(r.width), height: Math.round(r.height) },
  page_scroll: { x: Math.round(scrollX), y: Math.round(scrollY) }, viewport: { width: innerWidth, height: innerHeight },
  parent: parent ? { tag: e.parentElement.tagName.toLowerCase(), display: parent.display, position: parent.position } : null,
  children: e.children.length, style });
} catch (error) { return JSON.stringify({ error: String(error) }); } })())JS";
    run_in_page(*this, *target->tab, code, [done](std::optional<Json> answer) {
        if (!answer || answer->find("error")) {
            done(ToolResult::error(answer ? answer->string_at("error").value_or("") : std::string(PAGE_DID_NOT_ANSWER)));
            return;
        }
        auto result = Json::parse(answer->string_at("text").value_or(""));
        if (!result) {
            done(ToolResult::error(std::string(PAGE_DID_NOT_ANSWER)));
            return;
        }
        if (auto error = result->string_at("error")) {
            done(ToolResult::error("That selector cannot be used: " + *error));
            return;
        }
        if (result->integer_at("count").value_or(0) == 0) {
            done(ToolResult::error("Nothing on the page matches that selector."));
            return;
        }
        done(ToolResult::text(result->serialize()));
    },
        [this](Ladybird::Tab& tab, Json message, std::function<void(std::optional<Json>)> callback) { devtools_request(tab, std::move(message), std::move(callback)); });
}

void AiService::accessibility_audit(Json const& arguments, std::string const& app_name, Done done)
{
    auto target = resolve_tab(arguments, done);
    if (!target.has_value())
        return;
    mark_driven(*target->tab, app_name);
    fetch_tree(*target->tab, [done](std::optional<PageTree> page) {
        if (!page) {
            done(ToolResult::error(std::string(PAGE_DID_NOT_ANSWER)));
            return;
        }
        done(ToolResult::text(format_audit(Ai::accessibility_audit(*page))));
    });
}

// MARK: Pictures

static std::string png_base64(QImage const& image)
{
    QByteArray png;
    QBuffer buffer(&png);
    buffer.open(QIODevice::WriteOnly);
    image.save(&buffer, "PNG");
    return png.toBase64().toStdString();
}

void AiService::element_screenshot(Ladybird::Tab& tab, std::string const& ref, bool scrolled, Done done)
{
    QPointer<Ladybird::Tab> guarded = &tab;
    fetch_tree(tab, [this, guarded, ref, scrolled, done](std::optional<PageTree> page) {
        auto const* node = page && guarded ? page->find_ref(ref) : nullptr;
        if (!node) {
            done(ToolResult::error("There is no element " + ref + " on the page now. Read the page again for current refs."));
            return;
        }
        auto& view = guarded->view();
        bool in_view = node->x >= 0 && node->y >= 0 && node->x + node->width <= view.width() && node->y + node->height <= view.height();
        if (!in_view && !scrolled) {
            // NB: The picture is of what shows, so the element is brought into view first.
            view.perform_accessibility_action(node->id, "scroll_into_view"_string);
            QTimer::singleShot(400, this, [this, guarded, ref, done] {
                if (guarded)
                    element_screenshot(*guarded, ref, true, done);
                else
                    done(ToolResult::error(std::string(TAB_NOT_AVAILABLE)));
            });
            return;
        }
        auto scale = view.device_pixel_ratio() * view.zoom_level();
        QRect css_box(node->x, node->y, node->width, node->height);
        QRect box(static_cast<int>(node->x * scale), static_cast<int>(node->y * scale), static_cast<int>(node->width * scale), static_cast<int>(node->height * scale));
        view.take_frame_snapshot([this, guarded, css_box, box, done](Optional<Gfx::ShareableBitmap> snapshot) {
            auto const* bitmap = snapshot.has_value() && snapshot->is_valid() ? snapshot->bitmap() : nullptr;
            if (!bitmap) {
                if (guarded)
                    hidden_screenshot(*guarded, css_box, done);
                else
                    done(ToolResult::error("The page has nothing to show yet."));
                return;
            }
            QImage image(bitmap->scanline_u8(0), bitmap->width(), bitmap->height(), bitmap->pitch(), QImage::Format_RGB32);
            auto cropped = box.intersected(image.rect());
            if (cropped.isEmpty()) {
                done(ToolResult::error("That element has no visible box."));
                return;
            }
            done(ToolResult::image(png_base64(image.copy(cropped)), "image/png"));
        });
    });
}

void AiService::full_page_screenshot(Ladybird::Tab& tab, Done done)
{
    auto request = Json::object();
    request.set("op", Json::string("document_screenshot"));
    devtools_request(tab, std::move(request), [done](std::optional<Json> answer) {
        if (!answer || !answer->string_at("png")) {
            done(ToolResult::error(answer ? answer->string_at("error").value_or("") : std::string(PAGE_DID_NOT_ANSWER)));
            return;
        }
        done(ToolResult::image(*answer->string_at("png"), "image/png"));
    });
}

void AiService::hidden_screenshot(Ladybird::Tab& tab, std::optional<QRect> box, Done done)
{
    // Where the page is scrolled to and how large it is, to find what shows in the picture of the whole document.
    auto request = Json::object();
    request.set("op", Json::string("evaluate"));
    request.set("code", Json::string("JSON.stringify([scrollX, scrollY, innerWidth, innerHeight, Math.max(document.documentElement.scrollWidth, innerWidth)])"));
    QPointer<Ladybird::Tab> guarded = &tab;
    devtools_request(tab, std::move(request), [this, guarded, box, done](std::optional<Json> answer) {
        auto metrics = answer ? Json::parse(answer->string_at("text").value_or("")) : std::nullopt;
        if (!guarded || !metrics || !metrics->is_array() || metrics->items().size() != 5) {
            done(ToolResult::error("The page has nothing to show yet."));
            return;
        }
        auto const& m = metrics->items();
        QRect css(static_cast<int>(m[0].as_number()), static_cast<int>(m[1].as_number()), static_cast<int>(m[2].as_number()), static_cast<int>(m[3].as_number()));
        if (box)
            css = QRect(css.x() + box->x(), css.y() + box->y(), box->width(), box->height());
        auto document_width = m[4].as_number();
        auto shot = Json::object();
        shot.set("op", Json::string("document_screenshot"));
        devtools_request(*guarded, std::move(shot), [css, document_width, done](std::optional<Json> answer) {
            auto png = answer ? answer->string_at("png") : std::nullopt;
            auto image = png ? QImage::fromData(QByteArray::fromBase64(QByteArray::fromStdString(*png)), "PNG") : QImage();
            if (image.isNull()) {
                done(ToolResult::error(answer ? answer->string_at("error").value_or("The page has nothing to show yet.") : std::string(PAGE_DID_NOT_ANSWER)));
                return;
            }
            // NB: The document is painted in device pixels, at the scale its width gives.
            auto scale = document_width > 0 ? image.width() / document_width : 1.0;
            QRect pixels(static_cast<int>(css.x() * scale), static_cast<int>(css.y() * scale), static_cast<int>(css.width() * scale), static_cast<int>(css.height() * scale));
            auto cropped = pixels.intersected(image.rect());
            if (cropped.isEmpty()) {
                done(ToolResult::error("That part of the page has no visible box."));
                return;
            }
            done(ToolResult::image(png_base64(image.copy(cropped)), "image/png"));
        });
    });
}

// MARK: Pointer

static Web::MouseEvent pointer_event(Web::MouseEvent::Type type, Web::DevicePixelPoint position, Web::UIEvents::MouseButton button, Web::UIEvents::MouseButton buttons, int click_count)
{
    return Web::MouseEvent { type, position, Gfx::IntPoint { position.x().value(), position.y().value() }.to_type<Web::DevicePixels>(), button, buttons, Web::UIEvents::KeyModifier::Mod_None, 0, 0, 0, 0, Web::WheelDeltaPrecision::Discrete, Web::ScrollGesturePhase::None, click_count, nullptr };
}

static Web::UIEvents::MouseButton button_named(std::string const& name)
{
    if (name == "right")
        return Web::UIEvents::MouseButton::Secondary;
    if (name == "middle")
        return Web::UIEvents::MouseButton::Middle;
    return Web::UIEvents::MouseButton::Primary;
}

// Presses and lets go of a button at a point, once or twice, with the moves in between that a hand makes.
static void click_at_point(Ladybird::RemoteView& view, Web::DevicePixelPoint point, Web::UIEvents::MouseButton button, int count)
{
    view.enqueue_input_event(pointer_event(Web::MouseEvent::Type::MouseMove, point, Web::UIEvents::MouseButton::None, Web::UIEvents::MouseButton::None, 0));
    for (int click = 1; click <= count; ++click) {
        view.enqueue_input_event(pointer_event(Web::MouseEvent::Type::MouseDown, point, button, button, click));
        view.enqueue_input_event(pointer_event(Web::MouseEvent::Type::MouseUp, point, button, Web::UIEvents::MouseButton::None, click));
    }
}

void AiService::pointer_click(Json const& arguments, std::string const& app_name, bool at_point, Done done)
{
    auto target = resolve_tab(arguments, done);
    if (!target.has_value())
        return;
    if (!app_name.empty())
        mark_driven(*target->tab, app_name);
    auto button_name = arguments.string_at("button").value_or("left");
    auto count = static_cast<int>(std::clamp<int64_t>(arguments.integer_at("count").value_or(1), 1, 2));
    QPointer<Ladybird::Tab> tab = target->tab;
    auto act = [this, tab, button_name, count, done](double x, double y, std::string const& what) {
        if (!tab) {
            done(ToolResult::error(std::string(TAB_NOT_AVAILABLE)));
            return;
        }
        auto& view = tab->view();
        auto scale = view.device_pixel_ratio() * view.zoom_level();
        Web::DevicePixelPoint point { static_cast<int>(x * scale), static_cast<int>(y * scale) };
        auto click = [tab, point, button_name, count, done, what] {
            if (!tab) {
                done(ToolResult::error(std::string(TAB_NOT_AVAILABLE)));
                return;
            }
            click_at_point(tab->view(), point, button_named(button_name), count);
            done(ToolResult::text(std::string(count == 2 ? "Double-clicked " : button_name == "left" ? "Clicked " : button_name == "right" ? "Right-clicked " : "Middle-clicked ") + what + "."));
        };
        if (button_name != "right") {
            click();
            return;
        }
        // NB: A right click is for the page: the browser's menu for it stays closed.
        auto request = Json::object();
        request.set("op", Json::string("suppress_context_menus"));
        request.set("ms", Json::integer(1500));
        devtools_request(*tab, std::move(request), [click](std::optional<Json>) { click(); });
    };
    if (at_point) {
        auto x = arguments.number_at("x").value_or(-1);
        auto y = arguments.number_at("y").value_or(-1);
        auto& view = target->tab->view();
        if (x < 0 || y < 0 || x > view.width() || y > view.height()) {
            done(ToolResult::error("That point is outside what the page shows, which is " + std::to_string(view.width()) + " by " + std::to_string(view.height()) + " CSS pixels."));
            return;
        }
        // NB: Whatever is under the point decides, so a point on a password field is refused like typing into one.
        fetch_tree(*target->tab, [act, x, y, done](std::optional<PageTree> page) {
            if (!page) {
                done(ToolResult::error(std::string(PAGE_DID_NOT_ANSWER)));
                return;
            }
            for (auto const& node : page->nodes()) {
                if (node.is_password && x >= node.x && x <= node.x + node.width && y >= node.y && y <= node.y + node.height) {
                    done(ToolResult::error(std::string(PASSWORD_FIELD_REFUSED)));
                    return;
                }
            }
            act(x, y, "at " + std::to_string(static_cast<int>(x)) + "," + std::to_string(static_cast<int>(y)));
        });
        return;
    }
    auto ref = arguments.string_at("ref").value_or("");
    fetch_tree(*target->tab, [act, ref, done](std::optional<PageTree> page) {
        auto const* node = page ? page->find_ref(ref) : nullptr;
        if (!node) {
            done(ToolResult::error(page ? "There is no element " + ref + " on the page now. Read the page again for current refs." : std::string(PAGE_DID_NOT_ANSWER)));
            return;
        }
        if (node->is_disabled) {
            done(ToolResult::error("That element is disabled."));
            return;
        }
        act(node->x + node->width / 2.0, node->y + node->height / 2.0, ref);
    });
}

void AiService::drag(Json const& arguments, std::string const& app_name, Done done)
{
    auto target = resolve_tab(arguments, done);
    if (!target.has_value())
        return;
    mark_driven(*target->tab, app_name);
    auto from_ref = arguments.string_at("from_ref").value_or("");
    auto to_ref = arguments.string_at("to_ref");
    auto to_x = arguments.number_at("to_x");
    auto to_y = arguments.number_at("to_y");
    if (!to_ref && !(to_x && to_y)) {
        done(ToolResult::error("Give to_ref, or to_x and to_y."));
        return;
    }
    QPointer<Ladybird::Tab> tab = target->tab;
    auto alive = call_alive();
    fetch_tree(*target->tab, [this, tab, from_ref, to_ref, to_x, to_y, done, alive](std::optional<PageTree> page) {
        if (!tab || !page) {
            done(ToolResult::error(std::string(tab ? PAGE_DID_NOT_ANSWER : TAB_NOT_AVAILABLE)));
            return;
        }
        auto const* from = page->find_ref(from_ref);
        auto const* to = to_ref ? page->find_ref(*to_ref) : nullptr;
        if (!from || (to_ref && !to)) {
            done(ToolResult::error("There is no element " + (from ? *to_ref : from_ref) + " on the page now. Read the page again for current refs."));
            return;
        }
        auto& view = tab->view();
        auto scale = view.device_pixel_ratio() * view.zoom_level();
        auto point = [scale](double x, double y) { return Web::DevicePixelPoint { static_cast<int>(x * scale), static_cast<int>(y * scale) }; };
        auto start = point(from->x + from->width / 2.0, from->y + from->height / 2.0);
        auto end = to ? point(to->x + to->width / 2.0, to->y + to->height / 2.0) : point(*to_x, *to_y);
        auto primary = Web::UIEvents::MouseButton::Primary;
        view.enqueue_input_event(pointer_event(Web::MouseEvent::Type::MouseMove, start, Web::UIEvents::MouseButton::None, Web::UIEvents::MouseButton::None, 0));
        view.enqueue_input_event(pointer_event(Web::MouseEvent::Type::MouseDown, start, primary, primary, 1));
        // NB: In steps, as pages tell a drag from a click by the moves between, and some wait for a few.
        QPointer<Ladybird::Tab> guarded = tab;
        auto steps = std::make_shared<int>(0);
        auto timer = new QTimer(this);
        timer->setInterval(16);
        connect(timer, &QTimer::timeout, this, [guarded, steps, start, end, primary, timer, done, alive, from_ref, to_ref] {
            constexpr int STEPS = 12;
            if (!guarded || !alive()) {
                timer->stop();
                timer->deleteLater();
                if (alive())
                    done(ToolResult::error(std::string(TAB_NOT_AVAILABLE)));
                return;
            }
            auto& view = guarded->view();
            auto step = ++*steps;
            auto x = start.x().value() + (end.x().value() - start.x().value()) * step / STEPS;
            auto y = start.y().value() + (end.y().value() - start.y().value()) * step / STEPS;
            Web::DevicePixelPoint at { x, y };
            view.enqueue_input_event(pointer_event(Web::MouseEvent::Type::MouseMove, at, Web::UIEvents::MouseButton::None, primary, 0));
            if (step >= STEPS) {
                view.enqueue_input_event(pointer_event(Web::MouseEvent::Type::MouseUp, end, primary, Web::UIEvents::MouseButton::None, 1));
                timer->stop();
                timer->deleteLater();
                done(ToolResult::text("Dragged " + from_ref + " to " + (to_ref ? *to_ref : std::string("the point")) + "."));
            }
        });
        timer->start();
    });
}

// MARK: Survey and scope

Ladybird::Tab* AiService::open_ai_tab(Ladybird::BrowserWindow& window, URL::URL const& url)
{
    auto& tab = window.create_new_tab(Web::HTML::ActivateTab::No, Ladybird::BrowserWindow::TabLocation::end());
    tab.navigate(url);
#if defined(SUPERBIRD_MODULE_WORKSPACES)
    auto* module = static_cast<WorkspacesModule*>(window.superbird().module(WorkspacesModule::MODULE_ID));
    if (module && module->is_active())
        module->place_in_ai_workspace(tab);
#endif
    return &tab;
}

void AiService::survey_site(Json const& arguments, std::string const& app_name, Done done)
{
    auto target = resolve_tab(arguments, done);
    if (!target.has_value())
        return;
    mark_driven(*target->tab, app_name);
    auto wanted = static_cast<size_t>(std::clamp<int64_t>(arguments.integer_at("pages").value_or(DEFAULT_SURVEY_PAGES), 1, MAX_SURVEY_PAGES));
    auto keep_open = arguments.boolean_at("keep_open").value_or(false);
    auto start_url = to_std(target->tab->url().serialize());
    auto host = url_host(start_url);
    if (host.empty()) {
        done(ToolResult::error("survey_site works on a web page (http or https)."));
        return;
    }
    // The site: the host without a leading www., so www.example.com and shop.example.com are both in example.com.
    auto site = host.starts_with("www.") ? host.substr(4) : host;
    auto in_site = [site](std::string const& url) {
        auto url_site = url_host(url);
        return !url_site.empty() && (url_site == site || url_site.ends_with("." + site));
    };
    std::vector<std::string> look_for;
    if (auto const* list = arguments.find("look_for"); list && list->is_array()) {
        for (auto const& selector : list->items()) {
            if (!selector.as_string().empty() && look_for.size() < MAX_SURVEY_SELECTORS)
                look_for.push_back(selector.as_string());
        }
    }
    std::vector<std::string> asked_urls;
    if (auto const* list = arguments.find("urls"); list && list->is_array()) {
        for (auto const& item : list->items()) {
            auto given = item.as_string().substr(0, item.as_string().find('#'));
            // NB: Checked as the browser will open it, so a host the check sees is the host that is opened.
            auto parsed = URL::Parser::basic_parse(StringView { given.data(), given.size() });
            auto url = parsed.has_value() ? to_std(parsed->serialize()) : std::string {};
            if (url.empty() || !in_site(url) || !is_address_available(url)) {
                done(ToolResult::error("Every address in urls must be a web page of " + site + " (http or https), and " + given + " is not one."));
                return;
            }
            if (asked_urls.size() < MAX_SURVEY_PAGES && std::find(asked_urls.begin(), asked_urls.end(), url) == asked_urls.end())
                asked_urls.push_back(url);
        }
    }
    QPointer<Ladybird::Tab> tab = target->tab;
    QPointer<Ladybird::BrowserWindow> window = target->window;

    struct Sample {
        std::string url;
        std::string fingerprint;
        // Each look_for selector and what it found on the page: a number of elements, or why it was not counted.
        std::vector<std::pair<std::string, std::string>> found;
        // The tab the page is open in, when it is kept open.
        std::string tab_id;
    };
    struct Survey {
        std::string start_url;
        std::string site;
        std::vector<std::string> look_for;
        bool keep_open { false };
        std::map<std::string, std::vector<std::string>> shapes;
        std::set<std::string> subdomains;
        std::vector<Sample> samples;
        size_t pending { 0 };
        bool finished { false };
    };
    auto survey = std::make_shared<Survey>();
    survey->start_url = start_url;
    survey->site = site;
    survey->look_for = look_for;
    survey->keep_open = keep_open;

    auto report = [survey, done]() {
        if (survey->finished)
            return;
        survey->finished = true;
        std::string text = "Site " + survey->site + ", from " + survey->start_url + "\n\nAddress shapes seen in links:\n";
        for (auto const& [shape, urls] : survey->shapes) {
            text += "  " + shape + " (" + std::to_string(urls.size()) + "): ";
            for (size_t index = 0; index < urls.size() && index < 3; ++index)
                text += (index ? ", " : "") + urls[index];
            text += "\n";
        }
        text += "\nLayouts of the pages sampled:\n";
        std::map<std::string, std::vector<std::string>> by_fingerprint;
        for (auto const& sample : survey->samples) {
            text += "- " + sample.url + " (" + url_path_shape(sample.url) + ")" + (sample.tab_id.empty() ? "" : ", open as tab " + sample.tab_id) + "\n";
            auto const& fingerprint = sample.fingerprint;
            for (size_t start = 0; start < fingerprint.size();) {
                auto end = fingerprint.find('\n', start);
                text += "    " + fingerprint.substr(start, end - start) + "\n";
                start = end == std::string::npos ? fingerprint.size() : end + 1;
            }
            for (auto const& [selector, found] : sample.found)
                text += "    found " + selector + " -> " + found + "\n";
            // NB: The landmarks are the page's chrome; classes on body also tell page kinds apart.
            by_fingerprint[fingerprint].push_back(url_host(sample.url) + url_path_shape(sample.url));
        }
        text += "\nShapes that share a layout:\n";
        for (auto const& [fingerprint, shapes] : by_fingerprint) {
            text += "  ";
            for (size_t index = 0; index < shapes.size(); ++index)
                text += (index ? " = " : "") + shapes[index];
            text += "\n";
        }
        if (!survey->look_for.empty()) {
            text += "\nWhere what you looked for shows:\n";
            for (auto const& selector : survey->look_for) {
                std::string where;
                for (auto const& sample : survey->samples) {
                    for (auto const& [looked, found] : sample.found) {
                        if (looked == selector && !found.empty() && found[0] >= '1' && found[0] <= '9')
                            where += (where.empty() ? "" : ", ") + url_host(sample.url) + url_path_shape(sample.url) + " (" + found + ")";
                    }
                }
                text += "  " + selector + ": " + (where.empty() ? "on none of the pages sampled" : where) + "\n";
            }
            text += "A selector that finds nothing on a page is not wrong: the element may show only on other pages, further down, after the page loads more, or when signed in. Give urls of pages where it should show, or look on an open tab with find_text and inspect_page, before you decide it is not there.\n";
        }
        if (!survey->subdomains.empty()) {
            text += "\nSubdomains linked:";
            for (auto const& subdomain : survey->subdomains)
                text += " " + subdomain;
            text += "\n";
            std::map<std::string, std::set<std::string>> landmarks_by_host;
            for (auto const& sample : survey->samples) {
                auto at = sample.fingerprint.find("landmarks:");
                landmarks_by_host[url_host(sample.url)].insert(at == std::string::npos ? "" : sample.fingerprint.substr(at));
            }
            std::set<std::string> chromes;
            for (auto const& [host, landmarks] : landmarks_by_host)
                chromes.insert(landmarks.begin(), landmarks.end());
            text += landmarks_by_host.size() < 2 ? "Their chrome was not compared: no page of another subdomain was sampled.\n"
                : chromes.size() == 1                ? "The subdomains sampled share the same chrome (landmarks), so domain() may fit.\n"
                                                     : "The subdomains sampled have different chrome (landmarks), so keep to url-prefix() or a host-pinned regexp().\n";
        }
        if (survey->keep_open) {
            text += "\nThe pages the survey opened stay open in the AI workspace, listed above with their tab ids. A try_theme shows on every one its rules match, so check each with screenshot and check_scope (tab_ids), and close those tabs, and only those, with close_tab when you are done.\n";
        }
        done(ToolResult::text(std::move(text)));
    };

    auto alive = call_alive();
    // NB: look_until is when to stop reading a page again in which nothing looked for has shown yet: apps such as YouTube
    //     build their shelves and menus seconds after the page has loaded.
    auto read_page = std::make_shared<std::function<void(Ladybird::Tab&, std::string, std::string, int64_t, std::function<void()>)>>();
    *read_page = [this, survey, alive, weak_read_page = std::weak_ptr(read_page)](Ladybird::Tab& page_tab, std::string url, std::string tab_id, int64_t look_until, std::function<void()> next) {
        auto promise = page_tab.view().request_reader_document();
        auto answered = std::make_shared<bool>(false);
        QPointer<Ladybird::Tab> page = &page_tab;
        // NB: Held while the page answers, so a read again can still happen once the survey's setup has returned.
        auto read_again = weak_read_page.lock();
        promise->when_resolved([this, survey, alive, read_again, page, url, tab_id, look_until, next, answered](String& html) {
            if (*answered)
                return;
            *answered = true;
            PageInspector inspector(std::string_view(html.bytes_as_string_view().characters_without_null_termination(), html.bytes().size()));
            Sample sample { url, inspector.layout_fingerprint(), {}, tab_id };
            bool found_some = false;
            for (auto const& selector : survey->look_for) {
                auto count = inspector.count(selector);
                found_some |= count.error.empty() && count.text != "0";
                sample.found.emplace_back(selector, count.error.empty() ? count.text + " elements" : "not counted (" + count.error + ")");
            }
            if (!survey->look_for.empty() && !found_some && now_ms() < look_until && read_again && alive()) {
                QTimer::singleShot(SURVEY_LOOK_RETRY_MS, this, [this, survey, alive, read_again, page, url, tab_id, look_until, next, sample = std::move(sample)]() mutable {
                    if (page && is_tab_usable(*page) && alive()) {
                        (*read_again)(*page, url, tab_id, look_until, next);
                        return;
                    }
                    survey->samples.push_back(std::move(sample));
                    next();
                });
                return;
            }
            survey->samples.push_back(std::move(sample));
            next();
        });
        promise->when_rejected([next, answered](Error const&) {
            if (!*answered) {
                *answered = true;
                next();
            }
        });
        QTimer::singleShot(SURVEY_PAGE_TIMEOUT_MS, this, [next, answered] {
            if (!*answered) {
                *answered = true;
                next();
            }
        });
    };

    fetch_tree(*target->tab, [this, tab, window, survey, wanted, asked_urls, read_page, report, done, alive](std::optional<PageTree> page) {
        if (!tab || !window || !page) {
            done(ToolResult::error(std::string(PAGE_DID_NOT_ANSWER)));
            return;
        }
        std::set<std::string> seen { survey->start_url };
        for (auto const& node : page->nodes()) {
            if (node.role != "link" || node.url.empty())
                continue;
            auto link_host = url_host(node.url);
            if (link_host.empty() || !(link_host == survey->site || link_host.ends_with("." + survey->site)))
                continue;
            auto url = node.url.substr(0, node.url.find('#'));
            if (!seen.insert(url).second || !is_address_available(url))
                continue;
            if (link_host != url_host(survey->start_url))
                survey->subdomains.insert(link_host);
            auto& group = survey->shapes[link_host + url_path_shape(url)];
            if (group.size() < 20)
                group.push_back(url);
        }
        // The pages asked for first, then the site's home page, then one page from each shape in turn, so the sample
        // covers as many kinds of page as it can.
        std::vector<std::string> sample;
        auto limit = std::max(wanted, asked_urls.size());
        auto add = [&](std::string const& url) {
            if (sample.size() < limit && url != survey->start_url && std::find(sample.begin(), sample.end(), url) == sample.end())
                sample.push_back(url);
        };
        for (auto const& url : asked_urls)
            add(url);
        auto start_host = url_host(survey->start_url);
        auto home = survey->start_url.substr(0, survey->start_url.find("://") + 3) + start_host + "/";
        if (is_address_available(home))
            add(home);
        for (size_t round = 0; sample.size() < limit && round < 3; ++round) {
            for (auto const& [shape, urls] : survey->shapes) {
                if (round < urls.size())
                    add(urls[round]);
            }
        }
        // The page the survey starts from is one of the samples, read as it shows.
        survey->pending = sample.size() + 1;
        auto one_done = [survey, report] {
            if (survey->pending > 0 && --survey->pending == 0)
                report();
        };
        auto look_until = now_ms() + SURVEY_LOOK_WAIT_MS;
        // NB: The tab the survey starts from is not one it opened, so it is never listed among the tabs to close.
        (*read_page)(*tab, survey->start_url, std::string {}, look_until, one_done);
        // NB: A page looked through for something gets longer to build itself, since apps fill in their feeds late.
        auto settle_ms = survey->look_for.empty() ? SURVEY_SETTLE_MS : SURVEY_LOOK_SETTLE_MS;
        for (auto const& url : sample) {
            auto parsed = URL::Parser::basic_parse(StringView { url.data(), url.size() });
            if (!parsed.has_value()) {
                one_done();
                continue;
            }
            QPointer<Ladybird::Tab> opened = open_ai_tab(*window, *parsed);
            auto keep_open = survey->keep_open;
            auto close_and_continue = [opened, one_done, keep_open, alive] {
                if (opened && (!keep_open || !alive()))
                    opened->request_close();
                one_done();
            };
            // NB: Waits for the load, then a moment for the page's script to build it, then reads it and closes it.
            auto started = std::make_shared<QElapsedTimer>();
            started->start();
            auto poll = std::make_shared<std::function<void()>>();
            *poll = [this, opened, url, read_page, close_and_continue, started, settle_ms, keep_open, weak_poll = std::weak_ptr(poll), alive] {
                auto poll = weak_poll.lock();
                if (!poll)
                    return;
                if (!opened || !alive()) {
                    close_and_continue();
                    return;
                }
                if (opened->is_loading() && started->elapsed() < SURVEY_PAGE_TIMEOUT_MS) {
                    QTimer::singleShot(250, this, [poll] { (*poll)(); });
                    return;
                }
                QTimer::singleShot(settle_ms, this, [this, opened, url, read_page, close_and_continue, keep_open, alive] {
                    if (!opened || !is_tab_usable(*opened) || !alive()) {
                        close_and_continue();
                        return;
                    }
                    (*read_page)(*opened, url, keep_open ? tab_id_for(*opened) : std::string {}, now_ms() + SURVEY_LOOK_WAIT_MS, close_and_continue);
                });
            };
            QTimer::singleShot(500, this, [poll] { (*poll)(); });
        }
    });
}

void AiService::check_scope(Json const& arguments, std::string const& app_name, Done done)
{
    auto source = arguments.string_at("source").value_or("");
    auto kind = Sc::kind_of_source(source);
    if (!kind) {
        done(ToolResult::error("That is neither a UserCSS theme (/* ==UserStyle== */) nor a user script (// ==UserScript==)."));
        return;
    }
    auto parsed = Sc::parse(*kind, source);
    if (!parsed.error.empty()) {
        done(ToolResult::error(parsed.error));
        return;
    }
    std::vector<std::string> urls;
    if (auto const* list = arguments.find("urls"); list && list->is_array()) {
        for (auto const& url : list->items())
            urls.push_back(url.as_string());
    }
    std::vector<QPointer<Ladybird::Tab>> tabs;
    if (auto const* list = arguments.find("tab_ids"); list && list->is_array()) {
        for (auto const& id : list->items()) {
            auto one = Json::object();
            one.set("tab_id", Json::string(id.as_string()));
            std::string problem;
            auto target = resolve_tab(one, problem);
            if (!target.has_value()) {
                done(ToolResult::error("Tab " + id.as_string() + ": " + problem));
                return;
            }
            tabs.emplace_back(target->tab);
            urls.push_back(to_std(target->tab->url().serialize()));
        }
    }
    if (urls.empty()) {
        done(ToolResult::error("Give urls or tab_ids to check."));
        return;
    }
    std::string text = std::string(*kind == Sc::Kind::Theme ? "Theme" : "Script") + " \"" + parsed.name + "\":\n";
    for (auto const& url : urls)
        text += (Sc::applies(parsed, url) ? "  runs on      " : "  does not run ") + url + "\n";
    // A theme's selectors, counted on the open tabs it runs on.
    if (*kind != Sc::Kind::Theme || tabs.empty()) {
        done(ToolResult::text(std::move(text)));
        return;
    }
    auto state = std::make_shared<std::pair<std::string, size_t>>(std::move(text), tabs.size());
    for (auto const& tab : tabs) {
        auto url = to_std(tab->url().serialize());
        std::string css;
        for (auto const& section : parsed.sections) {
            bool section_applies = section.patterns.empty();
            for (auto const& pattern : section.patterns)
                section_applies |= Sc::applies({ pattern }, {}, url);
            if (section_applies)
                css += section.css + "\n";
        }
        auto finish_one = [state, done] {
            if (--state->second == 0)
                done(ToolResult::text(state->first));
        };
        if (css.empty()) {
            finish_one();
            continue;
        }
        auto selectors = css_rule_selectors(css);
        auto one = Json::object();
        one.set("tab_id", Json::string(tab_id_for(*tab)));
        with_page_inspector(one, app_name, [state, url, selectors](PageInspector& inspector, Done finished) {
            state->first += "\nOn " + url + ":\n";
            bool some_found_nothing = false;
            for (auto const& selector : selectors) {
                auto count = inspector.count(selector);
                some_found_nothing |= count.error.empty() && count.text == "0";
                state->first += "  " + selector + " -> " + (count.error.empty() ? count.text + " elements" : "not counted (" + count.error + ")") + "\n";
            }
            // NB: An agent took a 0 for a wrong selector and gave up on hiding what was only on other pages.
            if (some_found_nothing)
                state->first += "  A 0 is not wrong when the element shows on other pages, further down or later: survey_site with look_for tells where it shows.\n";
            finished(ToolResult::text({}));
        },
            [finish_one](ToolResult) { finish_one(); });
    }
}

// MARK: Files and downloads

void AiService::run_own_javascript(Ladybird::Tab& tab, std::string code, std::function<void(std::optional<std::string>)> callback)
{
    auto request = Json::object();
    request.set("op", Json::string("evaluate"));
    request.set("code", Json::string(std::move(code)));
    devtools_request(tab, std::move(request), [callback](std::optional<Json> answer) {
        if (!answer || answer->find("error")) {
            callback(std::nullopt);
            return;
        }
        callback(answer->string_at("text"));
    });
}

void AiService::list_downloads(Done done)
{
    auto downloads = Ladybird::RemoteDownloads::the().downloads_of_session(WebView::IsPrivate::No);
    if (downloads.is_empty()) {
        done(ToolResult::text("No downloads."));
        return;
    }
    std::string text;
    size_t shown = 0;
    for (size_t index = downloads.size(); index > 0 && shown < 30; --index, ++shown) {
        auto const& download = downloads[index - 1];
        // NB: The address without its query, which can hold a token, and the file's name, not where the person keeps it.
        auto address = to_std(download.url.serialize());
        address = address.substr(0, address.find_first_of("?#"));
        text += address + " -> " + std::string(download.destination.basename().characters_without_null_termination(), download.destination.basename().length()) + " | ";
        switch (download.status) {
        case WebView::FileDownloader::DownloadStatus::InProgress:
            text += "downloading";
            break;
        case WebView::FileDownloader::DownloadStatus::Completed:
            text += "done";
            break;
        default:
            text += download.error.has_value() ? "failed: " + to_std(*download.error) : std::string("stopped");
            break;
        }
        text += " | " + std::to_string(download.downloaded_size) + (download.total_size.has_value() ? " of " + std::to_string(*download.total_size) : std::string()) + " bytes\n";
    }
    text += "Downloads go to the person's downloads folder; reading a file there asks the person first.";
    done(ToolResult::text(std::move(text)));
}

// MARK: Debugger

void AiService::debugger_tool(std::string const& name, Json const& arguments, std::string const& app_name, Done done)
{
    auto target = resolve_tab(arguments, done);
    if (!target.has_value())
        return;
    mark_driven(*target->tab, app_name);
    auto request = Json::object();
    if (name == "set_breakpoint") {
        request.set("op", Json::string(arguments.boolean_at("remove").value_or(false) ? "remove_breakpoint" : "set_breakpoint"));
        request.set("url", Json::string(arguments.string_at("url").value_or("")));
        request.set("line", Json::integer(arguments.integer_at("line").value_or(1)));
        if (auto column = arguments.integer_at("column"))
            request.set("column", Json::integer(*column));
    } else if (name == "debugger_state") {
        request.set("op", Json::string("debugger_status"));
    } else if (name == "resume" || name == "step") {
        request.set("op", Json::string("resume"));
        request.set("mode", Json::string(name == "resume" ? "continue" : arguments.string_at("how").value_or("over")));
    } else if (name == "get_scope") {
        request.set("op", Json::string("scope"));
        request.set("frame", Json::integer(arguments.integer_at("frame").value_or(0)));
    } else {
        request.set("op", Json::string("debugger_detach"));
    }
    QPointer<Ladybird::Tab> tab = target->tab;
    auto alive = call_alive();
    auto send = [this, tab, name, request, done, alive]() mutable {
        if (!alive())
            return;
        if (!tab) {
            done(ToolResult::error(std::string(TAB_NOT_AVAILABLE)));
            return;
        }
        devtools_request(*tab, std::move(request), [this, tab, name, done](std::optional<Json> answer) {
            if (!answer || answer->find("error")) {
                done(ToolResult::error(answer ? answer->string_at("error").value_or("") : std::string(PAGE_DID_NOT_ANSWER)));
                return;
            }
            if (name == "set_breakpoint") {
                done(ToolResult::text("Done. When the page reaches it, it pauses: see debugger_state, then step, get_scope or resume. A page left paused is let go after a minute."));
            } else if (name == "resume" || name == "step") {
                // NB: A step pauses again a moment later; say where.
                QTimer::singleShot(400, this, [this, tab, name, done, alive = call_alive()] {
                    if (!alive())
                        return;
                    if (!tab) {
                        done(ToolResult::error(std::string(TAB_NOT_AVAILABLE)));
                        return;
                    }
                    auto status = Json::object();
                    status.set("op", Json::string("debugger_status"));
                    devtools_request(*tab, std::move(status), [name, done](std::optional<Json> answer) {
                        auto paused = answer && answer->boolean_at("paused").value_or(false);
                        done(ToolResult::text(paused ? "Paused again: " + answer->find("pause")->serialize() : std::string(name == "resume" ? "Running." : "Stepped; the page ran on without pausing.")));
                    });
                });
            } else if (name == "debugger_state") {
                done(ToolResult::text(answer->boolean_at("paused").value_or(false) ? "Paused: " + answer->find("pause")->serialize() : std::string("Running (not paused).")));
            } else if (name == "get_scope") {
                done(ToolResult::text(answer->find("scopes") ? cap_text(answer->find("scopes")->serialize(), 64 * 1024) : std::string("[]")));
            } else {
                done(ToolResult::text("The debugger is detached; breakpoints are gone."));
            }
        });
    };
    // NB: It goes through watch_tab, so turning AI off lets the debugger go.
    auto watched = [this, tab, send, done]() mutable {
        if (!tab) {
            done(ToolResult::error(std::string(TAB_NOT_AVAILABLE)));
            return;
        }
        watch_tab(*tab, [send, done](DevWatch* watch) mutable {
            if (!watch) {
                done(ToolResult::error(std::string(TAB_NOT_AVAILABLE)));
                return;
            }
            send();
        });
    };
    // NB: Setting a breakpoint and reading a frame's variables show what a page holds, so a page with a password field
    //     is refused, as for evaluate. Stepping, resuming and letting go never are, so a tab can always be released.
    if (name != "set_breakpoint" && name != "get_scope") {
        watched();
        return;
    }
    fetch_tree(*target->tab, [tab, watched, done](std::optional<PageTree> page) mutable {
        if (!tab || !page) {
            done(ToolResult::error(std::string(tab ? PAGE_DID_NOT_ANSWER : TAB_NOT_AVAILABLE)));
            return;
        }
        for (auto const& node : page->nodes()) {
            if (node.is_password) {
                done(ToolResult::error("This page has a password field, so breakpoints and variables are not read on it."));
                return;
            }
        }
        watched();
    });
}

// MARK: Performance and keyboard

void AiService::performance_stats(Json const& arguments, std::string const& app_name, Done done)
{
    auto target = resolve_tab(arguments, done);
    if (!target.has_value())
        return;
    mark_driven(*target->tab, app_name);
    auto* view = &target->tab->view();
    // NB: The browser samples every tab's process; the latest sample is kept from the first time an AI asks.
    if (!m_performance.contains(view)) {
        m_performance.insert(view, nullptr);
        auto previous = std::make_shared<decltype(view->on_performance_stats)>(std::move(view->on_performance_stats));
        view->on_performance_stats = [this, view, previous](WebView::TabPerformanceStats const& stats) {
            m_performance.insert(view, std::make_shared<WebView::TabPerformanceStats>(stats));
            if (*previous)
                (*previous)(stats);
        };
        connect(view, &QObject::destroyed, this, [this, view] { m_performance.remove(view); });
    }
    QPointer<Ladybird::Tab> tab = target->tab;
    auto code = std::string(R"JS((() => { const n = performance.getEntriesByType('navigation')[0]; const r = performance.getEntriesByType('resource');
const round = v => Math.round(v);
return JSON.stringify({ navigation: n ? { type: n.type, dns_ms: round(n.domainLookupEnd - n.domainLookupStart), connect_ms: round(n.connectEnd - n.connectStart),
  first_byte_ms: round(n.responseStart - n.requestStart), response_ms: round(n.responseEnd - n.responseStart), dom_interactive_ms: round(n.domInteractive),
  dom_content_loaded_ms: round(n.domContentLoadedEventEnd), load_ms: round(n.loadEventEnd), transfer_bytes: n.transferSize } : null,
  paint: Object.fromEntries(performance.getEntriesByType('paint').map(e => [e.name, round(e.startTime)])),
  resources: r.length, slowest_resources: [...r].sort((a, b) => b.duration - a.duration).slice(0, 5).map(e => ({ url: e.name.slice(0, 200), ms: round(e.duration), type: e.initiatorType })),
  dom_elements: document.getElementsByTagName('*').length }); })())JS");
    // NB: A first sample comes within a couple of seconds.
    auto wait = m_performance.value(view) ? 0 : 2000;
    QTimer::singleShot(wait, this, [this, tab, code, done, alive = call_alive()] {
        if (!alive())
            return;
        if (!tab) {
            done(ToolResult::error(std::string(TAB_NOT_AVAILABLE)));
            return;
        }
        auto sample = m_performance.value(&tab->view());
        run_own_javascript(*tab, code, [sample, done](std::optional<std::string> timing) {
            std::string text;
            if (sample) {
                text += "process (shared with " + std::to_string(sample->other_tabs_sharing_processes) + " other tabs):";
                if (sample->cpu_percent.has_value())
                    text += " cpu " + std::to_string(static_cast<int>(*sample->cpu_percent)) + "%";
                if (sample->memory_bytes.has_value())
                    text += " | memory " + std::to_string(*sample->memory_bytes / (1024 * 1024)) + " MB";
                if (sample->frames_per_second.has_value())
                    text += " | " + std::to_string(static_cast<int>(*sample->frames_per_second)) + " fps";
                text += " | down " + std::to_string(sample->download_bytes_per_second) + " B/s, up " + std::to_string(sample->upload_bytes_per_second) + " B/s\n";
            } else {
                text += "process: no sample yet (the browser samples tabs every few seconds)\n";
            }
            text += "page: " + timing.value_or("the page did not answer") + "\n";
            done(ToolResult::text(std::move(text)));
        });
    });
}

void AiService::keyboard_nav_audit(Json const& arguments, std::string const& app_name, Done done)
{
    auto target = resolve_tab(arguments, done);
    if (!target.has_value())
        return;
    mark_driven(*target->tab, app_name);
    auto steps = static_cast<int>(std::clamp<int64_t>(arguments.integer_at("steps").value_or(40), 1, 100));
    QPointer<Ladybird::Tab> tab = target->tab;
    // Superbird's own code: what has the focus, described by its tag, ids and name, never by what it holds.
    static constexpr char const* DESCRIBE = R"JS((() => { const e = document.activeElement;
if (!e || e === document.body || e === document.documentElement) return JSON.stringify({ none: true });
const s = getComputedStyle(e); const r = e.getBoundingClientRect();
let key = e.tagName.toLowerCase() + (e.id ? '#' + e.id : ''); let p = e; let path = '';
while (p && p !== document.body && path.length < 300) { const i = p.parentElement ? [...p.parentElement.children].indexOf(p) : 0; path = '/' + p.tagName.toLowerCase() + i + path; p = p.parentElement; }
const name = (e.getAttribute('aria-label') || e.getAttribute('title') || (e.type === 'password' ? '' : (e.innerText || e.placeholder || e.alt || '')) || '').trim().replace(/\s+/g, ' ').slice(0, 60);
return JSON.stringify({ path, key, name, type: e.type || '', role: e.getAttribute('role') || '', tabindex: e.getAttribute('tabindex'),
  indicator: (s.outlineStyle !== 'none' && parseFloat(s.outlineWidth) > 0) || s.boxShadow !== 'none',
  visible: r.width > 0 && r.height > 0 && s.visibility !== 'hidden' }); })())JS";
    static constexpr char const* START = R"JS((() => { if (document.activeElement) document.activeElement.blur();
const all = [...document.querySelectorAll('a[href],area[href],button,input,select,textarea,iframe,summary,[tabindex],[contenteditable=""],[contenteditable=true]')]
  .filter(e => !e.disabled && e.getAttribute('tabindex') !== '-1' && e.type !== 'hidden' && e.getClientRects().length > 0);
return JSON.stringify({ focusable: all.length, positive_tabindex: all.filter(e => e.tabIndex > 0).length }); })())JS";

    struct Audit {
        QPointer<Ladybird::Tab> tab;
        int steps { 0 };
        int taken { 0 };
        std::string start;
        std::vector<Json> order;
        bool finished { false };
    };
    auto audit = std::make_shared<Audit>();
    audit->tab = tab;
    audit->steps = steps;
    auto alive = call_alive();
    auto report = [audit, done] {
        if (audit->finished)
            return;
        audit->finished = true;
        std::string text = "Start: " + audit->start + "\nFocus order after each Tab:\n";
        std::map<std::string, int> seen;
        std::vector<std::string> problems;
        int unseen_indicator = 0, invisible = 0;
        std::string first_path;
        for (size_t index = 0; index < audit->order.size(); ++index) {
            auto const& step = audit->order[index];
            if (step.boolean_at("none").value_or(false)) {
                text += "  " + std::to_string(index + 1) + ". (nothing: focus left the page)\n";
                continue;
            }
            auto path = step.string_at("path").value_or("");
            if (first_path.empty())
                first_path = path;
            text += "  " + std::to_string(index + 1) + ". " + step.string_at("key").value_or("?");
            if (auto name = step.string_at("name"); name && !name->empty())
                text += " \"" + *name + "\"";
            if (auto tabindex = step.string_at("tabindex"); tabindex && !tabindex->empty())
                text += " tabindex=" + *tabindex;
            if (!step.boolean_at("indicator").value_or(true)) {
                text += " [no visible focus outline]";
                ++unseen_indicator;
            }
            if (!step.boolean_at("visible").value_or(true)) {
                text += " [focused but not visible]";
                ++invisible;
            }
            text += "\n";
            seen[path]++;
            // NB: Focus that comes back to the same few elements before reaching the rest is a trap.
            if (index >= 2 && path == audit->order[index - 1].string_at("path").value_or("") && path == audit->order[index - 2].string_at("path").value_or(""))
                problems.push_back("Focus is stuck on " + step.string_at("key").value_or("?") + ": Tab does not move it (a keyboard trap).");
        }
        if (!first_path.empty() && seen[first_path] > 1) {
            size_t cycle = 0;
            for (size_t index = 1; index < audit->order.size(); ++index) {
                if (audit->order[index].string_at("path").value_or("") == first_path) {
                    cycle = index;
                    break;
                }
            }
            text += "The order cycles back to the first element after " + std::to_string(cycle) + " stops.\n";
        }
        if (unseen_indicator)
            problems.push_back(std::to_string(unseen_indicator) + " stops show no focus outline or shadow (WCAG 2.4.7). Check them with screenshot.");
        if (invisible)
            problems.push_back(std::to_string(invisible) + " stops focus something that cannot be seen.");
        text += problems.empty() ? "No traps or missing focus outlines found in these steps.\n" : "Problems:\n";
        for (auto const& problem : problems)
            text += "- " + problem + "\n";
        done(ToolResult::text(std::move(text)));
    };
    auto step = std::make_shared<std::function<void()>>();
    *step = [this, audit, report, alive, weak_step = std::weak_ptr(step)] {
        auto step = weak_step.lock();
        if (!step || audit->finished || !alive())
            return;
        if (!audit->tab) {
            report();
            return;
        }
        if (audit->taken >= audit->steps) {
            report();
            return;
        }
        ++audit->taken;
        send_key(*audit->tab, { "Tab", false });
        QTimer::singleShot(80, this, [this, audit, report, step] {
            if (!audit->tab) {
                report();
                return;
            }
            run_own_javascript(*audit->tab, DESCRIBE, [this, audit, report, step](std::optional<std::string> text) {
                auto json = text ? Json::parse(*text) : std::nullopt;
                if (!json) {
                    report();
                    return;
                }
                audit->order.push_back(*json);
                // NB: Twice round the page is enough to see its order and any cycle.
                if (audit->order.size() > 3 && json->string_at("path") == audit->order.front().string_at("path") && audit->order.size() * 2 > static_cast<size_t>(audit->steps)) {
                    report();
                    return;
                }
                QTimer::singleShot(0, this, [step] { (*step)(); });
            });
        });
    };
    run_own_javascript(*tab, START, [audit, step, done](std::optional<std::string> text) {
        if (!text) {
            done(ToolResult::error(std::string(PAGE_DID_NOT_ANSWER)));
            return;
        }
        audit->start = *text;
        (*step)();
    });
}

// MARK: The browser's look

static std::string color_theme_name(WebView::ColorTheme theme)
{
    switch (theme) {
#define __ENUMERATE_COLOR_THEME(name, string) \
    case WebView::ColorTheme::name:           \
        return string;
        ENUMERATE_COLOR_THEMES(__ENUMERATE_COLOR_THEME)
#undef __ENUMERATE_COLOR_THEME
    }
    return "neutral";
}

void AiService::browser_theme(Done done)
{
    // NB: The colors of a normal window, never a private one's, which an AI never sees.
    auto const& chrome = Ladybird::Theme::chrome();
    auto const& panel = Ladybird::Theme::panel();
    auto hex = [](QColor const& color) { return to_std(color.name(QColor::HexRgb)); };
    // NB: Fills such as the address field and hover are see-through overlays; each is given as the solid color it
    //     makes on what it sits on, since its own color (black or white) is not what shows.
    auto on = [&hex](QColor const& color, QColor const& backdrop) {
        auto alpha = color.alphaF();
        auto mix = [alpha](float top, float bottom) { return top * alpha + bottom * (1 - alpha); };
        return hex(QColor::fromRgbF(mix(color.redF(), backdrop.redF()), mix(color.greenF(), backdrop.greenF()), mix(color.blueF(), backdrop.blueF())));
    };
    auto const& appearance = Ladybird::Application::settings().appearance();

    BrowserTheme theme;
    theme.dark = Ladybird::Theme::is_dark();
    theme.color_theme = color_theme_name(appearance.color_theme);
    theme.website_color_scheme = appearance.website_color_scheme == WebView::ThemePreference::Dark ? "dark"
        : appearance.website_color_scheme == WebView::ThemePreference::Light                       ? "light"
                                                                                                   : "system";
    theme.accent = hex(Ladybird::Theme::accent());
    theme.accent_fill = hex(Ladybird::Theme::accent_fill());
    theme.chrome = {
        { "toolbar", hex(chrome.toolbar) },
        { "strip", hex(chrome.strip) },
        { "sidebar", hex(chrome.sidebar) },
        { "field", on(chrome.field, chrome.toolbar) },
        { "text", hex(chrome.text) },
        { "muted", hex(chrome.muted) },
        { "icon", hex(chrome.icon) },
        { "hover", on(chrome.hover, chrome.toolbar) },
        { "divider", hex(chrome.divider) },
    };
    theme.panel = {
        { "surface", hex(panel.surface) },
        { "text", hex(panel.text) },
        { "body", hex(panel.body) },
        { "muted", hex(panel.muted) },
        { "separator", hex(panel.separator) },
        { "control", on(panel.control, panel.surface) },
        { "page", hex(panel.page) },
        { "edge", on(panel.edge, panel.surface) },
        { "link", hex(panel.link) },
        { "warning", hex(panel.warning) },
    };
    done(ToolResult::text(browser_theme_json(theme).serialize()));
}

// MARK: Dispatch

bool AiService::run_dev_tool(std::string const& name, Json const& arguments, std::string const& app_name, Done done)
{
    if (name == "console_logs")
        console_logs(arguments, app_name, std::move(done));
    else if (name == "network_log")
        network_log(arguments, app_name, std::move(done));
    else if (name == "cookies")
        cookies(arguments, app_name, std::move(done));
    else if (name == "storage")
        storage(arguments, app_name, std::move(done));
    else if (name == "evaluate")
        evaluate(arguments, app_name, std::move(done));
    else if (name == "get_html")
        get_html(arguments, app_name, std::move(done));
    else if (name == "layout")
        layout(arguments, app_name, std::move(done));
    else if (name == "accessibility_audit")
        accessibility_audit(arguments, app_name, std::move(done));
    else if (name == "click_at")
        pointer_click(arguments, app_name, true, std::move(done));
    else if (name == "drag")
        drag(arguments, app_name, std::move(done));
    else if (name == "survey_site")
        survey_site(arguments, app_name, std::move(done));
    else if (name == "check_scope")
        check_scope(arguments, app_name, std::move(done));
    else if (name == "list_downloads")
        list_downloads(std::move(done));
    else if (name == "browser_theme")
        browser_theme(std::move(done));
    else if (name == "set_breakpoint" || name == "debugger_state" || name == "resume" || name == "step" || name == "get_scope" || name == "detach_debugger")
        debugger_tool(name, arguments, app_name, std::move(done));
    else if (name == "performance_stats")
        performance_stats(arguments, app_name, std::move(done));
    else if (name == "keyboard_nav_audit")
        keyboard_nav_audit(arguments, app_name, std::move(done));
    else
        return false;
    return true;
}

}
