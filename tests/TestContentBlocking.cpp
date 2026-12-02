/*
 * Copyright (c) 2026-present, the Superbird developers.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <Libraries/LibWebView/SuperbirdContentBlockingFormat.h>
#include <UI/Qt/Superbird/Core/Module.h>
#include <UI/Qt/Superbird/Modules/ContentBlocking/ContentBlockingActions.h>

#include <cassert>
#include <iostream>
#include <string>
#include <vector>

namespace {

using namespace Superbird::ContentBlockingFormat;

void test_expiry_parsing()
{
    assert(parse_list_expiry_seconds("! Expires: 4 days\n||a.com^\n") == 4 * 86400);
    assert(parse_list_expiry_seconds("! Title: Quick fixes\n! Expires: 4 days\n! Diff-Expires: 4 hours\n||a.com^\n") == 4 * 3600);
    assert(parse_list_expiry_seconds("! Diff-Expires: 30 minutes\n") == minimum_expiry_seconds);
    assert(parse_list_expiry_seconds("! Expires: 90 minutes\n") == 90 * 60);
    assert(parse_list_expiry_seconds("! Expires: 30 days\n") == maximum_expiry_seconds);
    assert(parse_list_expiry_seconds("! Expires: +4 hours\n") == default_expiry_seconds);
    assert(parse_list_expiry_seconds("! Expires: -1 hours\n") == default_expiry_seconds);
    assert(parse_list_expiry_seconds("! Expires: 0 hours\n") == default_expiry_seconds);
    assert(parse_list_expiry_seconds("! Expires: garbage\n") == default_expiry_seconds);
    assert(parse_list_expiry_seconds("", "uboQuickFixes") == quick_fixes_default_expiry_seconds);
    assert(parse_list_expiry_seconds("", "uboFilters") == default_expiry_seconds);
    // Stops scanning after first non-comment rule line.
    assert(parse_list_expiry_seconds("||ads.example^\n! Expires: 2 hours\n") == default_expiry_seconds);
    // Allows [Adblock Plus 2.0] header before comments.
    assert(parse_list_expiry_seconds("[Adblock Plus 2.0]\n! Expires: 6 hours\n||ads.example^\n") == 6 * 3600);
    // Handles CRLF and huge numbers without overflow.
    assert(parse_list_expiry_seconds("! Expires: 999999999999 days\r\n") == maximum_expiry_seconds);
}

void test_trust_and_ubo_list_classification()
{
    assert(is_trusted_list_id("uboFilters"));
    assert(is_trusted_list_id("uboBadware"));
    assert(is_trusted_list_id("uboPrivacy"));
    assert(is_trusted_list_id("uboUnbreak"));
    assert(is_trusted_list_id("uboQuickFixes"));
    assert(!is_trusted_list_id("easyList"));
    assert(!is_trusted_list_id("easyPrivacy"));
    assert(!is_trusted_list_id("peterLowe"));
    assert(!is_trusted_list_id("urlhaus"));
    assert(!is_trusted_list_id("custom"));

    assert(is_ubo_only_list_id("uboFilters"));
    assert(is_ubo_only_list_id("peterLowe"));
    assert(is_ubo_only_list_id("urlhaus"));
    assert(!is_ubo_only_list_id("easyList"));
    assert(!is_ubo_only_list_id("easyPrivacy"));
}

void test_bundle_serialization_ubo_and_default_modes()
{
    std::vector<ListEntry> lists = {
        { .id = "easyList", .trusted = false, .is_hosts_format = false, .contents = "||ad.example^" },
        { .id = "uboFilters", .trusted = true, .is_hosts_format = false, .contents = "example.com##+js(set, a, 1)" },
        { .id = "bad id\ntrust=1", .trusted = false, .is_hosts_format = true, .contents = "0.0.0.0 tracker.test" },
    };

    auto ubo_bundle = build_bundle_string(true, lists, "##.custom", false, "[{\"name\":\"set.js\"}]");
    assert(ubo_bundle.starts_with("!superbird:meta version=1 mode=ubo logger=0\n"));

    auto logged_bundle = build_bundle_string(true, {}, "##.custom", false, "", "", true);
    assert(logged_bundle.starts_with("!superbird:meta version=1 mode=ubo logger=1\n"));
    assert(ubo_bundle.find("!superbird:list id=easyList trust=0 format=standard bytes=13\n||ad.example^\n") != std::string::npos);
    assert(ubo_bundle.find("!superbird:list id=uboFilters trust=1 format=standard bytes=27\nexample.com##+js(set, a, 1)\n") != std::string::npos);
    // Header ID sanitization prevents whitespace/newline header injection.
    assert(ubo_bundle.find("!superbird:list id=bad_id_trust_1 trust=0 format=hosts bytes=20\n0.0.0.0 tracker.test\n") != std::string::npos);
    assert(ubo_bundle.find("!superbird:list id=custom trust=0 format=standard bytes=9\n##.custom\n") != std::string::npos);
    assert(ubo_bundle.find("!superbird:resources bytes=19\n[{\"name\":\"set.js\"}]\n") != std::string::npos);
    assert(ubo_bundle.ends_with("!superbird:end\n"));

    auto trusted_custom_bundle = build_bundle_string(true, {}, "##+js(trusted-set-cookie)", true, "");
    assert(trusted_custom_bundle.find("!superbird:list id=custom trust=1 format=standard bytes=25\n") != std::string::npos);

    // Default Ladybird mode drops uBO-only lists and writes raw rules without !superbird: headers.
    auto default_bundle = build_bundle_string(false, lists, "##.custom", true, "[{\"name\":\"set.js\"}]");
    assert(default_bundle.find("!superbird:") == std::string::npos);
    assert(default_bundle.find("||ad.example^") != std::string::npos);
    assert(default_bundle.find("example.com##+js(set, a, 1)") == std::string::npos);
    assert(default_bundle.find("##.custom") != std::string::npos);

    // Empty inputs yield empty output in both modes.
    assert(build_bundle_string(true, {}, "", false, "").empty());
    assert(build_bundle_string(false, {}, "", false, "").empty());

    // Per-site cosmetic switch rules
    auto hosts = parse_host_list("Example.COM, , sub.site.org, example.com");
    assert(hosts.size() == 2);
    assert(hosts[0] == "example.com");
    assert(hosts[1] == "sub.site.org");
    assert(serialize_host_list(hosts) == "example.com,sub.site.org");
    auto switches = build_site_switches_rules({ "example.com", "bad host\n##.x" });
    assert(switches == "@@||example.com^$elemhide,generichide\n");
    auto bundle_with_switches = build_bundle_string(true, {}, "##.ad", false, "", switches);
    assert(bundle_with_switches.find("!superbird:list id=site-switches trust=0 format=standard") != std::string::npos);
    assert(bundle_with_switches.find("@@||example.com^$elemhide,generichide\n") != std::string::npos);
}

void test_module_info_and_settings_schema()
{
    auto info = Superbird::content_blocking_module_info();
    assert(info.id == "content_blocking"sv);
    assert(info.enabled_by_default);
    // Naming constraint: never "uBlock Origin".
    std::string name(info.name.characters_without_null_termination(), info.name.length());
    std::string desc(info.description.characters_without_null_termination(), info.description.length());
    assert(name.find("uBlock Origin") == std::string::npos);
    assert(desc.find("uBlock Origin") == std::string::npos);
    assert(name.find("uBO-compatible") != std::string::npos);

    auto schema = Superbird::module_settings_schema_json(info);
    assert(schema.find("\"engine_mode\"") != std::string::npos);
    assert(schema.find("\"default\":\"ubo\"") != std::string::npos);
    assert(schema.find("\"Default Ladybird blocker\"") != std::string::npos);
    assert(schema.find("\"trust_custom_filters\"") != std::string::npos);
    assert(schema.find("\"enable_logger\"") != std::string::npos);
    assert(schema.find("uBlock Origin") == std::string::npos);
}

void test_characterize_format_helpers()
{
    // Duration units, case and spacing.
    assert(parse_duration_seconds("2 Days") == 2 * 86400);
    assert(parse_duration_seconds("3d") == 3 * 86400);
    assert(parse_duration_seconds(" 5 HRS ") == 5 * 3600);
    assert(parse_duration_seconds("2hr") == 2 * 3600);
    assert(parse_duration_seconds("1 hour") == 3600);
    assert(parse_duration_seconds("120 mins") == 120 * 60);
    assert(parse_duration_seconds("61m") == 61 * 60);
    assert(parse_duration_seconds("10 min") == minimum_expiry_seconds);
    assert(parse_duration_seconds("4 days (update frequency)") == 4 * 86400);
    assert(parse_duration_seconds("4 weeks") == std::nullopt);
    assert(parse_duration_seconds("4") == std::nullopt);
    assert(parse_duration_seconds("days") == std::nullopt);
    assert(parse_duration_seconds("") == std::nullopt);
    assert(parse_duration_seconds("0 days") == std::nullopt);
    assert(parse_duration_seconds("15 days") == maximum_expiry_seconds);
    assert(parse_duration_seconds("20161 minutes") == maximum_expiry_seconds);
    assert(parse_duration_seconds("20160 minutes") == maximum_expiry_seconds);
    assert(parse_duration_seconds("99999999999999999999999 m") == maximum_expiry_seconds);

    // Expiry header scanning details.
    assert(parse_list_expiry_seconds("!Expires:2 hours\n") == 2 * 3600);
    assert(parse_list_expiry_seconds("! expires: 2 hours\n") == 2 * 3600);
    assert(parse_list_expiry_seconds("! Expires:\n") == default_expiry_seconds);
    assert(parse_list_expiry_seconds("\n\n! Title\n! Expires: 3 hours\n") == 3 * 3600);
    assert(parse_list_expiry_seconds("! Expires: bad\n! Expires: 7 hours\n", "uboQuickFixes") == 7 * 3600);
    std::string long_header(2040, '!');
    long_header.append("\n! Expires: 2 hours\n");
    assert(parse_list_expiry_seconds(long_header) == default_expiry_seconds);

    // Header ids.
    assert(sanitize_header_id("") == "list");
    assert(sanitize_header_id("a.b-c_d9") == "a.b-c_d9");
    assert(sanitize_header_id("a=b c") == "a_b_c");

    // Host lists and site switches.
    assert(parse_host_list("").empty());
    assert(parse_host_list(" , ,").empty());
    assert((parse_host_list("B.test,a.test,b.TEST") == std::vector<std::string> { "b.test", "a.test" }));
    assert(serialize_host_list({}) == "");
    assert(serialize_host_list({ "x" }) == "x");
    using Hosts = std::vector<std::string>;
    assert((with_cosmetic_filtering_for_host({ "a", "b" }, "c", false) == Hosts { "a", "b", "c" }));
    assert((with_cosmetic_filtering_for_host({ "a", "b" }, "a", false) == Hosts { "a", "b" }));
    assert((with_cosmetic_filtering_for_host({ "a", "b" }, "a", true) == Hosts { "b" }));
    assert((with_cosmetic_filtering_for_host({ "a", "b" }, "c", true) == Hosts { "a", "b" }));
    assert(build_site_switches_rules({}) == "");
    assert(build_site_switches_rules({ " [::1]:8080 ", "", "a_b.test", "ok-1.test" }) == "@@||[::1]:8080^$elemhide,generichide\n@@||ok-1.test^$elemhide,generichide\n");
}

void test_characterize_exact_bundle_bytes()
{
    std::vector<ListEntry> lists = {
        { .id = "", .trusted = true, .is_hosts_format = false, .contents = "" },
        { .id = "peterLowe", .trusted = false, .is_hosts_format = true, .contents = "0.0.0.0 a" },
    };
    auto bundle = build_bundle_string(true, lists, "##.c", true, "[]", "@@||h^$elemhide,generichide\n", true);
    assert(bundle
        == "!superbird:meta version=1 mode=ubo logger=1\n"
           "!superbird:list id=list trust=1 format=standard bytes=0\n\n"
           "!superbird:list id=peterLowe trust=0 format=hosts bytes=9\n0.0.0.0 a\n"
           "!superbird:list id=custom trust=1 format=standard bytes=4\n##.c\n"
           "!superbird:list id=site-switches trust=0 format=standard bytes=28\n@@||h^$elemhide,generichide\n\n"
           "!superbird:resources bytes=2\n[]\n"
           "!superbird:end\n");

    // An empty list entry still produces a bundle; only resources or switches also do.
    assert(!build_bundle_string(true, { { .id = "x", .contents = "" } }, "", false).empty());
    assert(build_bundle_string(true, {}, "", false, "[]") == "!superbird:meta version=1 mode=ubo logger=0\n!superbird:resources bytes=2\n[]\n!superbird:end\n");
    assert(build_bundle_string(true, {}, "", false, "", "s") == "!superbird:meta version=1 mode=ubo logger=0\n!superbird:list id=site-switches trust=0 format=standard bytes=1\ns\n!superbird:end\n");

    // Default mode keeps list order, ignores trust, resources, switches and logger.
    auto plain = build_bundle_string(false, { { .id = "a", .contents = "A" }, { .id = "urlhaus", .contents = "U" }, { .id = "b", .contents = "B" } }, "C", true, "[]", "s", true);
    assert(plain == "A\nB\nC\n");
    assert(build_bundle_string(false, { { .id = "a", .contents = "" } }, "", false) == "\n");
}

}

int main()
{
    test_expiry_parsing();
    test_trust_and_ubo_list_classification();
    test_bundle_serialization_ubo_and_default_modes();
    test_module_info_and_settings_schema();
    test_characterize_format_helpers();
    test_characterize_exact_bundle_bytes();
    std::cout << "TestContentBlocking: all assertions passed\n";
    return 0;
}
