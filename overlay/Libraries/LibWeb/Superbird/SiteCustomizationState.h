/*
 * Copyright (c) 2026, Superbird contributors.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#pragma once

#include <AK/StringView.h>
#include <AK/Utf16String.h>
#include <AK/Vector.h>
#include <LibWeb/Export.h>
#include <LibWeb/Forward.h>
#include <LibWeb/Superbird/SiteCustomization.h>

namespace Web::Superbird {

// Makes the regular expressions of @include and regexp() run on the browser's own engine. The browser's UI calls it
// before it matches an address; the web content process does it by itself.
WEB_API void use_ecmascript_regular_expressions();

// The themes and scripts this web content process applies, as the browser last sent them. A private window's process is
// sent only what private windows may use, so nothing here knows what a private window is.
class WEB_API SiteCustomizations {
public:
    static SiteCustomizations& the();

    // Returns false, and keeps what it had, when the text is not what the browser sends.
    bool set_from_json(StringView);

    // The CSS of every theme that applies to the document's address, in the order the browser sent them.
    Utf16String theme_css_for(DOM::Document const&) const;
    // The code of every script that applies to the document's address.
    Vector<Utf16String> scripts_for(DOM::Document const&) const;

private:
    SiteCustomizations() = default;

    std::vector<SiteCustomization::Entry> m_entries;
};

}
