/**
 * cc_parse.cpp — defensive JSON -> UsageSnapshot parsing.
 *
 * Rules (from the reference community implementation of `cmd /usage`):
 *  - numeric fields must be finite and >= 0 to count
 *  - credits: all three sources missing -> section absent (NEVER assume 0);
 *    remainingCredits is derived (monthly + purchased + free)
 *  - windowLimits.fiveHour/.weekly: need used AND cap; used==0&&cap==0 -> skip
 *  - resetAt: number (sec or ms — >=1e12 => /1000) or numeric-string or
 *    ISO-8601; unparseable -> 0/unknown
 *  - subscription lives under .data; summary needs totalCost AND totalCount;
 *    tokens may be under totalTokens or tokens
 *  - subscriptions.currentPeriodEnd is kept twice: the raw string as
 *    periodEndIso (asserted by tests + shown by the provisioning UI) and a
 *    normalized epoch-seconds periodEndEpoch (feeds the derived MONTHLY bar)
 */
#include "cc_schema.h"

#include <ArduinoJson.h>

#include <cmath>
#include <cstdio>
#include <cstring>
#include <ctime>

namespace cc {
namespace parse {
namespace {

template <size_t N>
void copyStr(const char* src, char (&dst)[N]) {
    if (!src) { dst[0] = '\0'; return; }
    strncpy(dst, src, N - 1);
    dst[N - 1] = '\0';
}

// JSON string member -> const char* or nullptr (never a JsonVariant->bool
// conversion, which silently happens with `v.is<char*>() ? v : nullptr`).
const char* strOf(const JsonVariantConst& v) {
    return v.is<const char*>() ? v.as<const char*>() : nullptr;
}

bool getNum(const JsonVariantConst& v, double& out) {
    if (!v.is<double>()) return false;
    const double d = v.as<double>();
    if (!std::isfinite(d) || d < 0) return false;
    out = d;
    return true;
}

uint32_t parseIso8601(const char* s) {
    // "2026-09-02T00:00:00Z" (+tolerate fractional/offset tails)
    int y, mo, d, h = 0, mi = 0, se = 0;
    if (sscanf(s, "%4d-%2d-%2dT%2d:%2d:%2d", &y, &mo, &d, &h, &mi, &se) < 3)
        return 0;
    // days-from-civil (Howard Hinnant) -> epoch seconds, UTC
    const int64_t era = (y >= 0 ? y : y - 399) / 400;
    const unsigned yoe = static_cast<unsigned>(y - era * 400);
    const unsigned doy = (153u * (mo + (mo > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    const unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    int64_t secs = era * 146097 + static_cast<int64_t>(doe) - 719468;
    secs = secs * 86400 + h * 3600 + mi * 60 + se;
    return secs > 0 ? static_cast<uint32_t>(secs) : 0;
}

uint32_t normalizeResetAt(const JsonVariantConst& v) {
    double num = 0;
    if (getNum(v, num)) {
        if (num >= 1e12) num /= 1000.0;  // epoch millis -> seconds
        return num > 0 ? static_cast<uint32_t>(num) : 0;
    }
    if (v.is<const char*>()) {
        const char* s = v.as<const char*>();
        // all-digits string = epoch
        const size_t l = strlen(s);
        bool allDigits = l > 0;
        for (size_t i = 0; i < l; ++i) allDigits = allDigits && s[i] >= '0' && s[i] <= '9';
        if (allDigits) {
            double d = strtod(s, nullptr);
            if (d >= 1e12) d /= 1000.0;
            return d > 0 ? static_cast<uint32_t>(d) : 0;
        }
        return parseIso8601(s);
    }
    return 0;
}

void parseWindow(const JsonObjectConst& o, WindowLimit& w) {
    if (o.isNull()) return;
    double used = 0, cap = 0;
    if (!getNum(o["used"], used) || !getNum(o["cap"], cap)) return;
    if (used == 0 && cap == 0) return;  // sentinel = not applicable
    w.used = static_cast<float>(used);
    w.cap = static_cast<float>(cap);
    w.resetAtEpoch = normalizeResetAt(o["resetAt"]);
    w.present = true;
}

JsonDocument doc;  // static: native + on-target heap friendly, reused serially

bool loadJson(const char* json, size_t len) {
    doc.clear();
    return !deserializeJson(doc, json, len);  // DeserializationError falsy on OK
}

}  // namespace

bool whoami(const char* json, size_t len, UsageSnapshot& s) {
    if (!loadJson(json, len) || !doc.is<JsonObject>()) return false;
    JsonObjectConst org = doc["org"].as<JsonObjectConst>();
    JsonObjectConst usr = doc["user"].as<JsonObjectConst>();
    const char* login = strOf(org["login"]);
    if (!login) login = strOf(usr["userName"]);
    if (!login) login = strOf(usr["name"]);
    if (!login) return false;
    copyStr(login, s.login);
    copyStr(strOf(org["id"]), s.orgId);
    const char* kn = strOf(usr["keyName"]);
    if (!kn) kn = strOf(usr["displayName"]);
    copyStr(kn, s.keyName);
    s.accountPresent = true;
    return true;
}

bool credits(const char* json, size_t len, UsageSnapshot& s) {
    if (!loadJson(json, len) || !doc.is<JsonObject>()) return false;
    JsonObjectConst c = doc["credits"].as<JsonObjectConst>();
    if (c.isNull()) return false;
    double v = 0;
    const bool hasM = getNum(c["monthlyCredits"], v);   const float m  = hasM ? (float)v : 0;
    const bool hasP = getNum(c["purchasedCredits"], v); const float bp = hasP ? (float)v : 0;
    const bool hasF = getNum(c["freeCredits"], v);      const float f  = hasF ? (float)v : 0;
    if (!hasM && !hasP && !hasF) return false;  // section absent, not zero
    s.monthlyCredits = m; s.purchasedCredits = bp; s.freeCredits = f;
    s.remainingCredits = m + bp + f;
    if (JsonObjectConst wl = doc["windowLimits"].as<JsonObjectConst>(); !wl.isNull()) {
        parseWindow(wl["fiveHour"].as<JsonObjectConst>(), s.fiveHour);
        parseWindow(wl["weekly"].as<JsonObjectConst>(), s.weekly);
    }
    s.creditsPresent = true;
    return true;
}

bool subscription(const char* json, size_t len, UsageSnapshot& s) {
    if (!loadJson(json, len) || !doc.is<JsonObject>()) return false;
    JsonObjectConst d = doc["data"].as<JsonObjectConst>();
    if (d.isNull()) return false;
    const char* plan = strOf(d["planId"]);
    copyStr(plan, s.plan);
    const JsonVariantConst end = d["currentPeriodEnd"];
    copyStr(strOf(end), s.periodEndIso);       // raw string only (see cc_schema.h)
    s.periodEndEpoch = normalizeResetAt(end);  // epoch s/ms or ISO-8601 -> 0 if junk
    if (!plan && s.periodEndIso[0] == '\0' && !s.periodEndEpoch) return false;
    s.subPresent = true;
    return true;
}

bool summary(const char* json, size_t len, UsageSnapshot& s) {
    if (!loadJson(json, len) || !doc.is<JsonObject>()) return false;
    double cost = 0, count = 0;
    if (!getNum(doc["totalCost"], cost) || !getNum(doc["totalCount"], count)) return false;
    s.totalCost = static_cast<float>(cost);
    s.totalCount = static_cast<uint32_t>(count);
    double tok = 0;
    if (getNum(doc["totalTokens"], tok) || getNum(doc["tokens"], tok)) {
        s.totalTokens = static_cast<uint32_t>(tok);
        s.hasTokens = true;
    }
    s.summaryPresent = true;
    return true;
}

}  // namespace parse

const char* statusName(Status st) {
    switch (st) {
        case Status::Ok:          return "OK";
        case Status::Partial:     return "PARTIAL";
        case Status::AuthInvalid: return "TOKEN INVALID";
        case Status::Unreachable: return "OFFLINE";
        case Status::Timeout:     return "TIMEOUT";
        case Status::ParseFail:   return "API CHANGED";
    }
    return "?";
}

}  // namespace cc
