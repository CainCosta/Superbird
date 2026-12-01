/*
 * Copyright (c) 2026, Superbird contributors.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#pragma once

#include <functional>
#include <string>

namespace Superbird::SiteCustomizations {

// Reads a web page's text in the background, for a file the person is installing and the libraries its header asks
// for. The callback runs on the UI thread with the text, or with why it could not be read.
void fetch_text(std::string url, std::function<void(bool ok, std::string text_or_error)> callback);

}
