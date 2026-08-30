# CommandCode API Notes

Schemas and behaviors captured from the unofficial CommandCode usage endpoints.
Firmware parses defensively: a missing or renamed field renders as "n/a", never 0.

## Endpoints

All four are polled once per refresh cycle by `cc::runCycle()` in
`src/cc_client.cpp`, in order: whoami first (its `org.id` becomes
`?orgId=` for the other three), then credits, subscriptions, summary. Schemas
below are as captured from live responses and pinned by the fixtures in
`test/fixtures/`; the parser rules are in `src/cc_parse.cpp`.

### GET /alpha/whoami

No query params. Observed shape:

```json
{ "org":  { "login": "acme-labs", "id": "org_9f8e7d" },
  "user": { "userName": "dmytro", "keyName": "workstation" } }
```

Login falls back `org.login` -> `user.userName` -> `user.name`; key name falls
back `keyName` -> `displayName` (`test/fixtures/whoami_user_only.json`).

### GET /alpha/billing/credits?orgId=

```json
{ "credits": { "monthlyCredits": 69.99, "purchasedCredits": 5.0, "freeCredits": 1.0 },
  "windowLimits": {
    "fiveHour": { "used": 12.5, "cap": 50.0, "resetAt": 1786800000 },
    "weekly":   { "used": 120.0, "cap": 200.0, "resetAt": "2026-09-02T00:00:00Z" } } }
```

- `remainingCredits` is **not** in the response — derived as
  monthly + purchased + free. All three absent -> section treated as missing
  (renders "n/a", never 0).
- `resetAt` is accepted as epoch seconds, epoch millis (`>= 1e12` -> /1000),
  a numeric string, or ISO-8601 (`test/fixtures/credits_epochmillis.json`).
- `used == 0 && cap == 0` is a sentinel meaning "window not applicable" -> skipped.

### GET /alpha/billing/subscriptions?orgId=

```json
{ "data": { "planId": "goat", "status": "active",
            "currentPeriodStart": "2026-08-01T00:00:00Z",
            "currentPeriodEnd": "2026-09-01T00:00:00Z" } }
```

Only `.data.planId` and `.data.currentPeriodEnd` are read; either one alone
keeps the section present (`test/fixtures/sub_no_plan.json` has neither
planId nor periodEnd -> parse miss).

### GET /alpha/usage/summary?orgId=

```json
{ "totalCost": 4.21, "totalCount": 873, "tokens": 1234567 }
```

Requires both `totalCost` and `totalCount`; token count appears as either
`totalTokens` or `tokens` (`test/fixtures/summary_alt_tokens.json`). Note the
client requests **without** `since` (see the spend-invariant-denominator
assumption below).

## Auth

`Authorization: Bearer <API key>` — the same `user_...` key used by the
CommandCode CLI / Provider API. No cookies.

## Fallbacks

Not implemented: the `/internal/billing/credits` and `/internal/usage/summary`
paths floated as fallbacks in the original plan were never wired into
`cc_client.cpp` — the client only ever calls `/alpha/*`. Kept here as a
starting point should `/alpha/*` disappear.

## Dashboard conventions

- The official usage widget shows three bars (5-Hour / Weekly / Monthly) but
  the API's `windowLimits` only expose `fiveHour` and `weekly`. MONTHLY is a
  **local derivation** (`cc::monthlyWindow()` in `cc_schema.h`): percent =
  usage-summary `totalCost` / derived start-of-period allowance
  (`totalCost + remainingCredits`, where `remainingCredits` = monthly +
  purchased + free), reset = subscription `currentPeriodEnd` (parsed to
  `UsageSnapshot::periodEndEpoch`). Absent either side -> "n/a", never a fake
  zero.
- **Assumption (spend-invariant denominator).** `/alpha/billing/credits`
  exposes only the *current* balance — no granted/used pair or
  start-of-period allowance — so the allowance is reconstructed as
  "spend + what is left". This holds when the `/alpha/usage/summary` window
  covers the same period as the balance (the `cmd` CLI reference passes
  `since=currentPeriodStart`; our client requests without `since`, so on a
  fresh cycle boundary the numerator may still show previous-period spend
  until the upstream window rolls). The old formula
  `percent = totalCost / remainingCredits` divided by the shrinking balance
  and inflated past 100% by construction (observed 268% on 2026-08-29).
- **Display guard.** Any window whose percent exceeds 100 (stale cap,
  mid-period top-up skew) renders the label as "100%+" in the red hot color —
  never the raw inflated number, and never clamped to a fake "0%"/"100%"
  that hides the over-cap state. The 24-segment bar still silently saturates
  at full in that case (>= 90% is already a full/hot bar by design).
- `subscriptions.currentPeriodEnd` is kept twice: raw text as `periodEndIso`
  (asserted by tests; may be a non-ISO string) and normalized epoch seconds
  as `periodEndEpoch` (epoch s/ms or ISO-8601; unparseable -> 0).

## Etiquette

Default refresh 60 s; client-side minimum floor 15 s. Backoff 30 s → 5 min on
401/429/5xx.
