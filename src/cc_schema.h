/**
 * cc_schema.h — CommandCode usage data model + defensive parsers.
 *
 * Endpoints (unofficial, same as `cmd` CLI /usage):
 *   GET /alpha/whoami                     (account; orgId feeds the rest)
 *   GET /alpha/billing/credits?orgId=     (balance + 5h/weekly windows)
 *   GET /alpha/billing/subscriptions?orgId=
 *   GET /alpha/usage/summary?orgId=&since=
 *
 * Parsing rules mirror the community reference implementation: every field
 * is validated (finite, >= 0) and every section tracks its own presence —
 * an unavailable section must render "n/a", never a fake zero.
 *
 * No Arduino includes here on purpose: cc_parse.cpp is unit-tested in the
 * native PlatformIO env against captured JSON fixtures.
 */
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <ctime>

namespace cc {

struct WindowLimit {
    float used = 0;
    float cap = 0;
    uint32_t resetAtEpoch = 0;  // 0 = unknown
    bool present = false;

    // 0..100; 0 when cap missing (render n/a instead)
    float percent() const { return (present && cap > 0.f) ? used / cap * 100.f : 0.f; }
};

enum class Status : uint8_t {
    Ok,            // >=1 section parsed, no auth error
    Partial,       // sections missing but something rendered
    AuthInvalid,   // 401/403 anywhere -> token dead
    Unreachable,   // DNS/TLS/TCP failed
    Timeout,       // overall budget exceeded
    ParseFail,     // HTTP 200 but nothing recognized
};

struct UsageSnapshot {
    // account (/alpha/whoami)
    bool accountPresent = false;
    char login[40] = {0};
    char orgId[40] = {0};
    char keyName[32] = {0};

    // credits (/alpha/billing/credits)
    bool creditsPresent = false;
    float monthlyCredits = 0, purchasedCredits = 0, freeCredits = 0, remainingCredits = 0;
    WindowLimit fiveHour, weekly;

    // subscription (/alpha/billing/subscriptions)
    bool subPresent = false;
    char plan[24] = {0};
    char periodEndIso[28] = {0};   // raw string member ("" if not a string)
    // currentPeriodEnd normalized to epoch seconds (0 = unknown). Kept beside
    // periodEndIso because parseIso8601() is lenient: a bare "2026-09-01"
    // would be rewritten by a derived ISO string, and the raw text is what the
    // provisioning UI/tests assert.
    uint32_t periodEndEpoch = 0;

    // usage summary (/alpha/usage/summary)
    bool summaryPresent = false;
    float totalCost = 0;
    uint32_t totalCount = 0;
    uint32_t totalTokens = 0;
    bool hasTokens = false;

    uint32_t fetchedAtEpoch = 0;  // 0 = never synced
    Status status = Status::ParseFail;
};

// Derived "MONTHLY" window (the official usage dashboard shows 5h / weekly /
// monthly bars, but the API's windowLimits only expose two — and the credits
// section exposes only the CURRENT balance, no granted/used pair). Convention:
// cycle-to-date spend (summary.totalCost) against the start-of-period credit
// allowance, derived spend-invariantly as (totalCost + remainingCredits) —
// spend plus what is still left (remainingCredits = monthly + purchased +
// free). Resetting at the subscription period end. Percent is bounded at 100
// as long as the summary window and the balance cover the same period;
// top-ups during the period can only push it down, never above 100. The old
// cap = remainingCredits read 268% and growing (see docs/api-notes.md).
// Present only when both sides parsed; renders "n/a" otherwise — never a fake
// zero.
inline WindowLimit monthlyWindow(const UsageSnapshot& s) {
    WindowLimit w;
    if (s.summaryPresent && s.creditsPresent &&
        (s.totalCost + s.remainingCredits) > 0.f) {
        w.used = s.totalCost;
        w.cap = s.totalCost + s.remainingCredits;
        w.resetAtEpoch = s.periodEndEpoch;
        w.present = true;
    }
    return w;
}

// "Resets in 42m" / "Resets in 3h 41m" / "Resets in 6d 23h" / "Resets on Sep 2".
// Three unpadded relative bands (< 1 h -> minutes, < 1 d -> hours+minutes,
// < 7 d -> days+hours), then an absolute UTC date. ASCII only: the CYD's
// built-in Montserrat lacks em-dash/middot glyphs (see cd07b90). `now` is a
// parameter (not time(nullptr)) so the native tests are deterministic; the
// LVGL caller passes wall-clock time. Lives in the header (like monthlyWindow)
// because it is pure data-model presentation the shared UI and the host tests
// both need.
inline void resetText(const WindowLimit& w, uint32_t nowEpoch, char* out, size_t n) {
    if (!w.present) { snprintf(out, n, "n/a"); return; }
    if (!w.resetAtEpoch) { out[0] = '\0'; return; }
    const int32_t left = static_cast<int32_t>(w.resetAtEpoch - nowEpoch);
    if (left <= 0) { snprintf(out, n, "Resets now"); return; }
    if (left < 3600) {
        snprintf(out, n, "Resets in %dm", (int)(left / 60));
    } else if (left < 86400) {
        snprintf(out, n, "Resets in %dh %dm", (int)(left / 3600),
                 (int)(left % 3600 / 60));
    } else if (left < 7 * 86400) {
        snprintf(out, n, "Resets in %dd %dh", (int)(left / 86400),
                 (int)(left % 86400 / 3600));
    } else {
        time_t t = static_cast<time_t>(w.resetAtEpoch);
        struct tm tmv;
        // 32-bit time_t (Arduino core 2.x): a post-2038 epoch goes negative
        // and gmtime_r fails — show an empty caption, not garbage fields.
        if (!gmtime_r(&t, &tmv)) { out[0] = '\0'; return; }
        char mon[4];
        strftime(mon, sizeof mon, "%b", &tmv);
        snprintf(out, n, "Resets on %s %d", mon, (int)tmv.tm_mday);
    }
}

namespace parse {

// Each returns true when at least one meaningful value landed in `snap`.
// `json` is the raw HTTP body. Never throws; malformed input => false.
bool whoami(const char* json, size_t len, UsageSnapshot& snap);
bool credits(const char* json, size_t len, UsageSnapshot& snap);
bool subscription(const char* json, size_t len, UsageSnapshot& snap);
bool summary(const char* json, size_t len, UsageSnapshot& snap);

}  // namespace parse

const char* statusName(Status s);

}  // namespace cc
