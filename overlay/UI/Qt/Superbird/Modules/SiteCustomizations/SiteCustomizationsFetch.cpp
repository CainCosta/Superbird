/*
 * Copyright (c) 2026, Superbird contributors.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <UI/Qt/Superbird/Modules/SiteCustomizations/SiteCustomizationsFetch.h>
#include <UI/Qt/Superbird/Modules/SiteCustomizations/SiteCustomizationsModel.h>

#include <QByteArray>
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QMetaObject>

#include <curl/curl.h>

#include <algorithm>
#include <memory>
#include <optional>
#include <thread>

namespace Superbird::SiteCustomizations {

static size_t write_chunk(char* data, size_t size, size_t count, void* user)
{
    auto* out = static_cast<std::string*>(user);
    auto total = size * count;
    // A file longer than a theme or script may be is refused rather than kept in part.
    if (out->size() + total > MAXIMUM_SOURCE_BYTES)
        return 0;
    out->append(data, total);
    return total;
}

void fetch_text(std::string url, std::function<void(bool, std::string)> callback, bool https_only)
{
    std::thread([url = std::move(url), callback = std::move(callback), https_only]() mutable {
        std::string body;
        std::string error;
        bool ok = false;
        if (!url.starts_with("http://") && !url.starts_with("https://")) {
            error = "Only web addresses can be installed from.";
        } else if (CURL* curl = curl_easy_init()) {
            char error_buffer[CURL_ERROR_SIZE] = {};
            curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
            curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
            curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, 10L);
            curl_easy_setopt(curl, CURLOPT_TIMEOUT, 30L);
            curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 1L);
            curl_easy_setopt(curl, CURLOPT_MAXREDIRS, 5L);
            // NB: A library read over https must not be sent on to http by a redirect.
            curl_easy_setopt(curl, CURLOPT_PROTOCOLS_STR, https_only ? "https" : "http,https");
            curl_easy_setopt(curl, CURLOPT_REDIR_PROTOCOLS_STR, https_only ? "https" : "http,https");
            curl_easy_setopt(curl, CURLOPT_SSL_VERIFYPEER, 1L);
            curl_easy_setopt(curl, CURLOPT_SSL_VERIFYHOST, 2L);
#ifdef CURLSSLOPT_NATIVE_CA
            curl_easy_setopt(curl, CURLOPT_SSL_OPTIONS, CURLSSLOPT_NATIVE_CA);
#endif
            curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, write_chunk);
            curl_easy_setopt(curl, CURLOPT_WRITEDATA, &body);
            curl_easy_setopt(curl, CURLOPT_ERRORBUFFER, error_buffer);
            auto result = curl_easy_perform(curl);
            long status = 0;
            curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &status);
            curl_easy_cleanup(curl);
            if (result == CURLE_WRITE_ERROR)
                error = "The file is larger than 2 MB.";
            else if (result != CURLE_OK)
                error = error_buffer[0] ? error_buffer : curl_easy_strerror(result);
            else if (status < 200 || status >= 300)
                error = "The site answered with " + std::to_string(status) + ".";
            else
                ok = true;
        } else {
            error = "Could not start the download.";
        }

        auto* app = QCoreApplication::instance();
        if (!app)
            return;
        QMetaObject::invokeMethod(
            app,
            [ok, text = ok ? std::move(body) : std::move(error), callback = std::move(callback)]() mutable {
                callback(ok, std::move(text));
            },
            Qt::QueuedConnection);
    }).detach();
}

std::vector<std::string> library_sources(Libraries const& libraries)
{
    std::vector<std::string> sources;
    sources.reserve(libraries.size());
    for (auto const& library : libraries)
        sources.push_back(library.second);
    return sources;
}

namespace {

// How many libraries a script may ask for, and how much they may come to together.
constexpr size_t MAXIMUM_LIBRARIES = 20;
constexpr size_t MAXIMUM_LIBRARY_BYTES = 8 * 1024 * 1024;

// The hash a library's address pins it to, as Tampermonkey reads it: "#sha256=<hex or base64>" (or sha384, sha512;
// several may be given, separated by commas). Nothing when the address pins none.
struct Pin {
    QCryptographicHash::Algorithm algorithm;
    QByteArray expected;
};

std::vector<Pin> pins_of(std::string const& url, bool& unreadable)
{
    std::vector<Pin> pins;
    unreadable = false;
    auto hash = url.find('#');
    if (hash == std::string::npos)
        return pins;
    auto fragment = QByteArray::fromStdString(url.substr(hash + 1));
    fragment.replace(';', ',');
    bool weak_only = false;
    for (auto const& part : fragment.split(',')) {
        if (part.trimmed().toLower().startsWith("sha-1")) {
            weak_only = true;
            continue;
        }
        auto equals = part.indexOf('=');
        auto dash = part.indexOf('-');
        auto separator = equals < 0 ? dash : (dash < 0 ? equals : std::min(equals, dash));
        if (separator < 0)
            continue;
        auto name = part.left(separator).trimmed().toLower();
        auto value = part.mid(separator + 1).trimmed();
        std::optional<QCryptographicHash::Algorithm> algorithm;
        if (name == "sha256")
            algorithm = QCryptographicHash::Sha256;
        else if (name == "sha384")
            algorithm = QCryptographicHash::Sha384;
        else if (name == "sha512")
            algorithm = QCryptographicHash::Sha512;
        if (!algorithm.has_value()) {
            // NB: md5 and sha1 can be forged, so they pin nothing; a file pinned only with them is refused.
            if (name == "md5" || name == "sha1" || name == "sha-1")
                weak_only = true;
            continue;
        }
        if (value.isEmpty()) {
            unreadable = true;
            continue;
        }
        pins.push_back({ *algorithm, value });
    }
    if (pins.empty() && weak_only)
        unreadable = true;
    return pins;
}

bool matches_pin(Pin const& pin, std::string const& body)
{
    auto digest = QCryptographicHash::hash(QByteArray::fromStdString(body), pin.algorithm);
    return pin.expected.compare(digest.toHex(), Qt::CaseInsensitive) == 0 || pin.expected == digest.toBase64() || pin.expected == digest.toBase64(QByteArray::Base64UrlEncoding | QByteArray::OmitTrailingEquals) || pin.expected == digest.toBase64(QByteArray::OmitTrailingEquals);
}

// Why a library cannot be used, or nothing.
std::optional<std::string> check_library(std::string const& url, std::string const& body)
{
    bool unreadable = false;
    auto pins = pins_of(url, unreadable);
    if (unreadable)
        return "Its address pins it with a hash Superbird cannot read or does not trust (use sha256, sha384 or sha512).";
    for (auto const& pin : pins) {
        if (!matches_pin(pin, body))
            return "It is not the file its address pins with a hash, so it may have been changed.";
    }
    return std::nullopt;
}

struct Gathering : std::enable_shared_from_this<Gathering> {
    std::vector<std::string> wanted;
    Libraries held;
    Libraries found;
    std::function<void(bool ok, Libraries, std::string error)> done;

    size_t total_bytes { 0 };

    void step(size_t index)
    {
        if (index == 0 && wanted.size() > MAXIMUM_LIBRARIES) {
            done(false, {}, "The script asks for " + std::to_string(wanted.size()) + " libraries; Superbird reads at most " + std::to_string(MAXIMUM_LIBRARIES) + ".");
            return;
        }
        if (index == wanted.size()) {
            done(true, std::move(found), {});
            return;
        }
        // A library the person already holds is used as kept, whatever its address.
        for (auto const& library : held) {
            if (library.first == wanted[index]) {
                found.push_back(library);
                step(index + 1);
                return;
            }
        }
        // NB: Only over https, so what is read is what the site serves, not what someone on the way put there.
        if (!wanted[index].starts_with("https://")) {
            done(false, {}, "The library " + wanted[index] + " is not an https address. Superbird reads libraries only over https.");
            return;
        }
        auto address = wanted[index].substr(0, wanted[index].find('#'));
        fetch_text(
            address, [self = shared_from_this(), index](bool ok, std::string text) {
            if (!ok) {
                self->done(false, {}, "The library " + self->wanted[index] + " could not be read: " + text);
                return;
            }
            if (auto problem = check_library(self->wanted[index], text)) {
                self->done(false, {}, "The library " + self->wanted[index] + " was not used. " + *problem);
                return;
            }
            self->total_bytes += text.size();
            if (self->total_bytes > MAXIMUM_LIBRARY_BYTES) {
                self->done(false, {}, "The script's libraries come to more than 8 MB together.");
                return;
            }
            self->found.emplace_back(self->wanted[index], std::move(text));
            self->step(index + 1);
        },
            true);
    }
};

}

void gather_libraries(std::vector<std::string> wanted, Libraries held, std::function<void(bool ok, Libraries, std::string error)> done)
{
    auto gathering = std::make_shared<Gathering>();
    gathering->wanted = std::move(wanted);
    gathering->held = std::move(held);
    gathering->done = std::move(done);
    gathering->step(0);
}

}
