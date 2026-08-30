/**
 * test_cc_parse.cpp — native (host) Unity tests for the CommandCode schema
 * parser against captured JSON fixtures.
 *
 * Run: pio test -e native
 * These tests are the early-warning system for upstream schema drift: when
 * CommandCode renames a field, the fixtures + this file get updated together.
 */
#include <unity.h>
#include <fstream>
#include <sstream>
#include <string>

#include "cc_schema.h"

using namespace cc;

static std::string fixture(const char* name) {
    std::ifstream f(std::string("test/fixtures/") + name);
    std::ostringstream ss;
    ss << f.rdbuf();
    return ss.str();
}

// Load fixture into a temp string; `j`/`len` alias it for the test body.
#define FIXTURE_JSON(path)              \
    const std::string raw = fixture(path); \
    const char* j = raw.c_str();        \
    const size_t len = raw.size()

static UsageSnapshot fresh() { return UsageSnapshot{}; }

void test_whoami_full(void) {
    FIXTURE_JSON("whoami_full.json");
    UsageSnapshot s = fresh();
    TEST_ASSERT_TRUE(parse::whoami(j, len, s));
    TEST_ASSERT_TRUE(s.accountPresent);
    TEST_ASSERT_EQUAL_STRING("acme-labs", s.login);
    TEST_ASSERT_EQUAL_STRING("org_9f8e7d", s.orgId);
    TEST_ASSERT_EQUAL_STRING("workstation", s.keyName);
}

void test_whoami_user_only(void) {
    FIXTURE_JSON("whoami_user_only.json");
    UsageSnapshot s = fresh();
    TEST_ASSERT_TRUE(parse::whoami(j, len, s));
    TEST_ASSERT_EQUAL_STRING("solo-dmytro", s.login);
    TEST_ASSERT_EQUAL_STRING("laptop key", s.keyName);
    TEST_ASSERT_EQUAL_STRING("", s.orgId);
}

void test_credits_full(void) {
    FIXTURE_JSON("credits_full.json");
    UsageSnapshot s = fresh();
    TEST_ASSERT_TRUE(parse::credits(j, len, s));
    TEST_ASSERT_TRUE(s.creditsPresent);
    TEST_ASSERT_FLOAT_WITHIN(0.01, 75.99, s.remainingCredits);
    TEST_ASSERT_TRUE(s.fiveHour.present);
    TEST_ASSERT_FLOAT_WITHIN(0.1, 25.0, s.fiveHour.percent());
    TEST_ASSERT_EQUAL_UINT32(1786800000, s.fiveHour.resetAtEpoch);
    TEST_ASSERT_TRUE(s.weekly.present);
    // ISO "2026-09-02T00:00:00Z" -> 1788307200
    TEST_ASSERT_EQUAL_UINT32(1788307200, s.weekly.resetAtEpoch);
}

void test_credits_epoch_millis_and_zero_sentinel(void) {
    FIXTURE_JSON("credits_epochmillis.json");
    UsageSnapshot s = fresh();
    TEST_ASSERT_TRUE(parse::credits(j, len, s));
    // fiveHour used==0 && cap==0 => skipped, not 100%/0%
    TEST_ASSERT_FALSE(s.fiveHour.present);
    // weekly resetAt 1786800000000 (ms) => seconds
    TEST_ASSERT_TRUE(s.weekly.present);
    TEST_ASSERT_EQUAL_UINT32(1786800000, s.weekly.resetAtEpoch);
    TEST_ASSERT_FLOAT_WITHIN(0.01, 10.0, s.remainingCredits);
}

void test_credits_missing_all_sources(void) {
    FIXTURE_JSON("credits_empty.json");
    UsageSnapshot s = fresh();
    TEST_ASSERT_FALSE(parse::credits(j, len, s));
    TEST_ASSERT_FALSE(s.creditsPresent);  // section absent != zero
}

void test_credits_wrong_types(void) {
    FIXTURE_JSON("credits_types_wrong.json");
    UsageSnapshot s = fresh();
    // monthlyCredits is a string, windows invalid -> whole section rejected
    TEST_ASSERT_FALSE(parse::credits(j, len, s));
}

void test_subscription_full(void) {
    FIXTURE_JSON("sub_full.json");
    UsageSnapshot s = fresh();
    TEST_ASSERT_TRUE(parse::subscription(j, len, s));
    TEST_ASSERT_TRUE(s.subPresent);
    TEST_ASSERT_EQUAL_STRING("goat", s.plan);
    TEST_ASSERT_EQUAL_STRING("2026-09-01T00:00:00Z", s.periodEndIso);
    // ISO "2026-09-01T00:00:00Z" -> 1788220800 (epoch form feeds the MONTHLY bar)
    TEST_ASSERT_EQUAL_UINT32(1788220800, s.periodEndEpoch);
}

void test_subscription_numeric_period_end(void) {
    // epoch seconds pass through; raw periodEndIso stays empty (string member
    // only) so consumers keep distinguishing "captured text" from "derived"
    UsageSnapshot s = fresh();
    const char j[] =
        "{\"data\":{\"planId\":\"goat\",\"currentPeriodEnd\":1788307200}}";
    TEST_ASSERT_TRUE(parse::subscription(j, sizeof j - 1, s));
    TEST_ASSERT_TRUE(s.subPresent);
    TEST_ASSERT_EQUAL_STRING("goat", s.plan);
    TEST_ASSERT_EQUAL_STRING("", s.periodEndIso);
    TEST_ASSERT_EQUAL_UINT32(1788307200, s.periodEndEpoch);
}

void test_subscription_epoch_millis_period_end(void) {
    // >= 1e12 => millis -> seconds (same rule as credits windowLimits.resetAt)
    UsageSnapshot s = fresh();
    const char j[] =
        "{\"data\":{\"planId\":\"goat\",\"currentPeriodEnd\":1788220800000}}";
    TEST_ASSERT_TRUE(parse::subscription(j, sizeof j - 1, s));
    TEST_ASSERT_EQUAL_UINT32(1788220800, s.periodEndEpoch);
}

void test_subscription_garbage_period_end(void) {
    // A non-ISO string keeps periodEndIso verbatim (reference parity: any
    // string member counts as "present") but normalizes to epoch 0 = unknown,
    // so the MONTHLY bar shows no reset chip instead of a wrong one.
    UsageSnapshot s = fresh();
    const char j[] = "{\"data\":{\"status\":\"active\",\"currentPeriodEnd\":\"soon\"}}";
    TEST_ASSERT_TRUE(parse::subscription(j, sizeof j - 1, s));
    TEST_ASSERT_EQUAL_STRING("soon", s.periodEndIso);
    TEST_ASSERT_EQUAL_UINT32(0, s.periodEndEpoch);
    TEST_ASSERT_EQUAL_STRING("", s.plan);

    // Date-only ISO is parseable by the lenient sscanf path -> real epoch
    s = fresh();
    const char j2[] = "{\"data\":{\"planId\":\"goat\",\"currentPeriodEnd\":\"2026-09-01\"}}";
    TEST_ASSERT_TRUE(parse::subscription(j2, sizeof j2 - 1, s));
    TEST_ASSERT_EQUAL_UINT32(1788220800, s.periodEndEpoch);
    TEST_ASSERT_EQUAL_STRING("2026-09-01", s.periodEndIso);  // raw text kept
}

void test_monthly_window_derivation(void) {
    UsageSnapshot s = fresh();
    // No summary/credits yet -> absent, and percent() must be 0, never fake
    TEST_ASSERT_FALSE(monthlyWindow(s).present);

    const std::string cr = fixture("credits_full.json");
    const std::string su = fixture("summary_alt_tokens.json");
    const std::string sub = fixture("sub_full.json");
    TEST_ASSERT_TRUE(parse::credits(cr.c_str(), cr.size(), s));
    TEST_ASSERT_TRUE(parse::summary(su.c_str(), su.size(), s));
    WindowLimit m = monthlyWindow(s);
    TEST_ASSERT_TRUE(m.present);
    // cap = spend + what's left: 4.21 / (4.21 + 75.99) -> ~5.2 %
    TEST_ASSERT_FLOAT_WITHIN(0.1, 4.21f / (4.21f + 75.99f) * 100.f, m.percent());
    TEST_ASSERT_EQUAL_UINT32(0, m.resetAtEpoch);  // no subscription parsed yet

    TEST_ASSERT_TRUE(parse::subscription(sub.c_str(), sub.size(), s));
    m = monthlyWindow(s);
    TEST_ASSERT_EQUAL_UINT32(1788220800, m.resetAtEpoch);

    // late-cycle heavy spend (the 268% account state of 2026-08-29: spend
    // ~51, balance 19.05) must read <= 100, not the old spend/balance ratio
    s.totalCost = 51.05f;
    s.remainingCredits = 19.05f;
    m = monthlyWindow(s);
    TEST_ASSERT_TRUE(m.present);
    TEST_ASSERT_FLOAT_WITHIN(0.1, 51.05f / 70.1f * 100.f, m.percent());
    TEST_ASSERT_TRUE(m.percent() <= 100.f);

    // zero allowance AND zero spend -> absent (not a divide-by-zero "0 %" bar)
    s.remainingCredits = 0.f;
    s.totalCost = 0.f;
    TEST_ASSERT_FALSE(monthlyWindow(s).present);
}

void test_subscription_no_identifiers(void) {
    FIXTURE_JSON("sub_no_plan.json");
    UsageSnapshot s = fresh();
    TEST_ASSERT_FALSE(parse::subscription(j, len, s));
}

void test_summary_alt_tokens_key(void) {
    FIXTURE_JSON("summary_alt_tokens.json");
    UsageSnapshot s = fresh();
    TEST_ASSERT_TRUE(parse::summary(j, len, s));
    TEST_ASSERT_TRUE(s.summaryPresent);
    TEST_ASSERT_FLOAT_WITHIN(0.01, 4.21, s.totalCost);
    TEST_ASSERT_EQUAL_UINT32(873, s.totalCount);
    TEST_ASSERT_TRUE(s.hasTokens);
    TEST_ASSERT_EQUAL_UINT32(1234567, s.totalTokens);
}

// --- resetText: relative ladder Xm / Xh Xm / Xd Xh under 7 d ---------------
static std::string fmtAt(const WindowLimit& w, uint32_t now) {
    char buf[24];
    cc::resetText(w, now, buf, sizeof buf);
    return buf;
}

void test_reset_text_formats(void) {
    const uint32_t now = 1786800000;  // arbitrary fixed "now"
    WindowLimit w;
    w.present = true;

    // < 1 h -> minutes
    w.resetAtEpoch = now + 30;                 // sub-minute floors to 0m
    TEST_ASSERT_EQUAL_STRING("Resets in 0m", fmtAt(w, now).c_str());
    w.resetAtEpoch = now + 42 * 60;
    TEST_ASSERT_EQUAL_STRING("Resets in 42m", fmtAt(w, now).c_str());
    w.resetAtEpoch = now + 3599;               // top of the minutes band
    TEST_ASSERT_EQUAL_STRING("Resets in 59m", fmtAt(w, now).c_str());

    // < 1 d -> "Xh Xm" (unpadded, space-separated)
    w.resetAtEpoch = now + 3600;               // 1 h boundary
    TEST_ASSERT_EQUAL_STRING("Resets in 1h 0m", fmtAt(w, now).c_str());
    w.resetAtEpoch = now + 3 * 3600 + 41 * 60;
    TEST_ASSERT_EQUAL_STRING("Resets in 3h 41m", fmtAt(w, now).c_str());
    w.resetAtEpoch = now + 86399;              // 23h59m59s
    TEST_ASSERT_EQUAL_STRING("Resets in 23h 59m", fmtAt(w, now).c_str());

    // < 7 d -> "Xd Xh"
    w.resetAtEpoch = now + 86400;              // exactly 1 d boundary
    TEST_ASSERT_EQUAL_STRING("Resets in 1d 0h", fmtAt(w, now).c_str());
    w.resetAtEpoch = now + 90060;              // 25h01m -> still day form
    TEST_ASSERT_EQUAL_STRING("Resets in 1d 1h", fmtAt(w, now).c_str());
    w.resetAtEpoch = now + 6 * 86400 + 23 * 3600;
    TEST_ASSERT_EQUAL_STRING("Resets in 6d 23h", fmtAt(w, now).c_str());
    w.resetAtEpoch = now + 7 * 86400 - 1;      // top of the day band
    TEST_ASSERT_EQUAL_STRING("Resets in 6d 23h", fmtAt(w, now).c_str());

    // >= 7 days: absolute UTC date (unchanged by v2)
    w.resetAtEpoch = 1788307200;               // 2026-09-02T00:00Z
    TEST_ASSERT_EQUAL_STRING("Resets on Sep 2",
                             fmtAt(w, 1788307200 - 8 * 86400).c_str());
    w.resetAtEpoch = now + 7 * 86400;          // exactly 7 d -> first date tick
    TEST_ASSERT_EQUAL_STRING("Resets on Aug 22", fmtAt(w, now).c_str());

    // Sentinels (unchanged by v2)
    w.resetAtEpoch = now;                      // left == 0 boundary
    TEST_ASSERT_EQUAL_STRING("Resets now", fmtAt(w, now).c_str());
    w.resetAtEpoch = now - 1;                  // past
    TEST_ASSERT_EQUAL_STRING("Resets now", fmtAt(w, now).c_str());

    WindowLimit absent;                        // present=false
    TEST_ASSERT_EQUAL_STRING("n/a", fmtAt(absent, now).c_str());
    w.present = true;
    w.resetAtEpoch = 0;                        // unknown reset -> empty
    TEST_ASSERT_EQUAL_STRING("", fmtAt(w, now).c_str());
}

void test_not_json(void) {
    FIXTURE_JSON("not_json.html");
    UsageSnapshot s = fresh();
    TEST_ASSERT_FALSE(parse::whoami(j, len, s));
    TEST_ASSERT_FALSE(parse::credits(j, len, s));
    TEST_ASSERT_FALSE(parse::summary(j, len, s));
}

int main(int, char**) {
    UNITY_BEGIN();
    RUN_TEST(test_whoami_full);
    RUN_TEST(test_whoami_user_only);
    RUN_TEST(test_credits_full);
    RUN_TEST(test_credits_epoch_millis_and_zero_sentinel);
    RUN_TEST(test_credits_missing_all_sources);
    RUN_TEST(test_credits_wrong_types);
    RUN_TEST(test_subscription_full);
    RUN_TEST(test_subscription_numeric_period_end);
    RUN_TEST(test_subscription_epoch_millis_period_end);
    RUN_TEST(test_subscription_garbage_period_end);
    RUN_TEST(test_monthly_window_derivation);
    RUN_TEST(test_reset_text_formats);
    RUN_TEST(test_subscription_no_identifiers);
    RUN_TEST(test_summary_alt_tokens_key);
    RUN_TEST(test_not_json);
    return UNITY_END();
}
