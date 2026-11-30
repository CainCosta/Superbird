/*
 * Copyright (c) 2026, Superbird contributors.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#pragma once

#include <AK/Optional.h>
#include <AK/Types.h>
#include <AK/Utf16String.h>
#include <LibURL/Origin.h>
#include <LibWeb/Export.h>
#include <LibWeb/Forward.h>
#include <LibWebCommon/HTML/CrossProcessId.h>
#include <LibWebCommon/PixelUnits.h>

namespace Web::Superbird {

enum class AutofillFieldKind : u8 {
    None = 0,
    Username = 1,
    Password = 2,
    NewPassword = 3,
    OneTimeCode = 4,
};

struct AutofillFocusedField {
    HTML::CrossProcessId frame_id {};
    Optional<URL::Origin> frame_origin;
    AutofillFieldKind field_kind { AutofillFieldKind::None };
    Optional<DevicePixelRect> input_rect;
    bool has_username { false };
    bool has_password { false };
};

struct SubmittedCredentials {
    URL::Origin origin;
    Utf16String username;
    Utf16String password;
};

WEB_API AutofillFocusedField inspect_focused_field(Page&);

WEB_API bool fill_credentials(
    Page&,
    HTML::CrossProcessId frame_id,
    URL::Origin const& expected_origin,
    Utf16String const& username,
    Utf16String const& password);

WEB_API bool fill_focused_field(
    Page&,
    HTML::CrossProcessId frame_id,
    URL::Origin const& expected_origin,
    Utf16String const& value);

// The login a form submission sends. The password is empty when the form is the username step of a two-step
// sign-in, which carries a username alone.
WEB_API Optional<SubmittedCredentials> extract_submitted_credentials(HTML::HTMLFormElement&);

// The login a page holds in a filled password field when it moves on without submitting a form (a script sign-in
// followed by a navigation or a history.pushState()).
WEB_API Optional<SubmittedCredentials> extract_pending_credentials(DOM::Document&);

// Tells the browser about the login extract_pending_credentials() finds, if there is one.
WEB_API void report_pending_credentials(DOM::Document&);

}
