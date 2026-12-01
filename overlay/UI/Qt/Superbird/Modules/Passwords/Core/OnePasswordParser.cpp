/*
 * Copyright (c) 2026, Superbird contributors.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <UI/Qt/Superbird/Modules/Passwords/Core/MiniJson.h>
#include <UI/Qt/Superbird/Modules/Passwords/Core/OnePasswordParser.h>

#include <algorithm>
#include <cctype>
#include <cstdlib>

namespace Superbird::Passwords {

namespace {

std::string ascii_upper(std::string_view s)
{
    std::string out;
    out.reserve(s.size());
    for (char c : s)
        out.push_back(static_cast<char>(std::toupper(static_cast<unsigned char>(c))));
    return out;
}

} // namespace

std::optional<std::vector<CredentialSummary>> OnePasswordParser::parse_item_list(
    std::string_view json,
    std::string_view account_id)
{
    auto root = MiniJson::Parser::parse(json);
    if (!root || !root->is_array())
        return std::nullopt;

    std::vector<CredentialSummary> items;
    for (auto const& entry : *root->as_array()) {
        if (!entry.is_object())
            continue;
        auto id = entry.get_string("id");
        if (id.empty())
            continue;

        CredentialSummary summary;
        summary.provider = ProviderKind::OnePassword;
        summary.provider_account_id = std::string(account_id);
        summary.id = std::move(id);
        summary.name = entry.get_string("title");
        summary.username = entry.get_string("additional_information");
        summary.has_password = true;

        if (auto const* fav = entry.get("favorite"))
            summary.favorite = fav->as_bool(false);

        if (auto const* urls = entry.get("urls"); urls && urls->is_array()) {
            for (auto const& url_obj : *urls->as_array()) {
                auto href = url_obj.get_string("href");
                if (!href.empty())
                    summary.uris.push_back({ std::move(href), UriMatchType::BaseDomain });
            }
        }

        if (auto const* tags = entry.get("tags"); tags && tags->is_array()) {
            for (auto const& tag : *tags->as_array()) {
                if (tag.is_string() && ascii_upper(*tag.as_string()) == "FAVORITE")
                    summary.favorite = true;
            }
        }

        items.push_back(std::move(summary));
    }
    return items;
}

std::optional<CredentialSecret> OnePasswordParser::parse_item_detail(std::string_view json)
{
    auto root = MiniJson::Parser::parse(json);
    if (!root || !root->is_object())
        return std::nullopt;

    CredentialSecret secret;
    if (auto const* fields = root->get("fields"); fields && fields->is_array()) {
        for (auto const& field : *fields->as_array()) {
            if (!field.is_object())
                continue;
            auto purpose = ascii_upper(field.get_string("purpose"));
            auto type = ascii_upper(field.get_string("type"));
            auto id = ascii_upper(field.get_string("id"));
            auto value = field.get_string("value");

            if (purpose == "USERNAME" || (secret.username.empty() && id == "USERNAME")) {
                secret.username = std::move(value);
            } else if (purpose == "PASSWORD" || (secret.password.empty() && id == "PASSWORD" && type == "CONCEALED")) {
                secret.password = std::move(value);
            } else if (purpose == "NOTES" && !value.empty()) {
                secret.notes = std::move(value);
            } else if (type == "OTP") {
                auto totp_code = field.get_string("totp");
                if (!totp_code.empty())
                    secret.precomputed_totp = std::move(totp_code);
                if (!value.empty())
                    secret.totp_uri = std::move(value);
            }
        }
    }

    if (secret.username.empty())
        secret.username = root->get_string("additional_information");

    return secret;
}

std::optional<std::string> OnePasswordParser::parse_otp_output(std::string_view output)
{
    while (!output.empty() && std::isspace(static_cast<unsigned char>(output.front())))
        output.remove_prefix(1);
    while (!output.empty() && std::isspace(static_cast<unsigned char>(output.back())))
        output.remove_suffix(1);
    if (output.size() < 6 || output.size() > 8)
        return std::nullopt;
    for (char c : output) {
        if (c < '0' || c > '9')
            return std::nullopt;
    }
    return std::string(output);
}

}
