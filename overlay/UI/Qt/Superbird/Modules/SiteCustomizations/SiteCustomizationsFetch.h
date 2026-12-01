/*
 * Copyright (c) 2026, Superbird contributors.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#pragma once

#include <functional>
#include <string>
#include <utility>
#include <vector>

namespace Superbird::SiteCustomizations {

// Reads a web page's text in the background, for a file the person is installing and the libraries its header asks
// for. The callback runs on the UI thread with the text, or with why it could not be read.
// `https_only` refuses http, a redirect to it included.
void fetch_text(std::string url, std::function<void(bool ok, std::string text_or_error)> callback, bool https_only = false);

// A script's libraries: address and text.
using Libraries = std::vector<std::pair<std::string, std::string>>;

// The libraries' texts, in order, as compose_script takes them.
std::vector<std::string> library_sources(Libraries const&);

// Reads every library a script asks for that is not already held, one after another, since a library may itself be
// large and the list is short. The answer is the libraries in the header's order, or why one was not read.
void gather_libraries(std::vector<std::string> wanted, Libraries held, std::function<void(bool ok, Libraries, std::string error)> done);

}
