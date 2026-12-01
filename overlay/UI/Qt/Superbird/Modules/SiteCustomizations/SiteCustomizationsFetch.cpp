/*
 * Copyright (c) 2026, Superbird contributors.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <UI/Qt/Superbird/Modules/SiteCustomizations/SiteCustomizationsFetch.h>
#include <UI/Qt/Superbird/Modules/SiteCustomizations/SiteCustomizationsModel.h>

#include <QCoreApplication>
#include <QMetaObject>

#include <curl/curl.h>

#include <memory>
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

void fetch_text(std::string url, std::function<void(bool, std::string)> callback)
{
    std::thread([url = std::move(url), callback = std::move(callback)]() mutable {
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
            curl_easy_setopt(curl, CURLOPT_PROTOCOLS_STR, "http,https");
            curl_easy_setopt(curl, CURLOPT_REDIR_PROTOCOLS_STR, "http,https");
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


// Reads every library a script asks for that the person does not already hold, one after another, since a library may
// itself be large and the list is short. The answer is the libraries in the header's order, or why one was not read.
namespace {

struct Gathering : std::enable_shared_from_this<Gathering> {
    std::vector<std::string> wanted;
    Libraries held;
    Libraries found;
    std::function<void(bool ok, Libraries, std::string error)> done;

    void step(size_t index)
    {
        if (index == wanted.size()) {
            done(true, std::move(found), {});
            return;
        }
        for (auto const& library : held) {
            if (library.first == wanted[index]) {
                found.push_back(library);
                step(index + 1);
                return;
            }
        }
        fetch_text(wanted[index], [self = shared_from_this(), index](bool ok, std::string text) {
            if (!ok) {
                self->done(false, {}, "The library " + self->wanted[index] + " could not be read: " + text);
                return;
            }
            self->found.emplace_back(self->wanted[index], std::move(text));
            self->step(index + 1);
        });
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
