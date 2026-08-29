# CommandCode API Notes

Schemas and behaviors captured from the unofficial CommandCode usage endpoints.
Firmware parses defensively: a missing or renamed field renders as "n/a", never 0.

## Endpoints

### GET /alpha/whoami

*(to be captured in Phase 4 with a real token)*

### GET /alpha/billing/credits

*(to be captured in Phase 4)*

### GET /alpha/billing/subscriptions

*(to be captured in Phase 4)*

### GET /alpha/usage/summary

*(to be captured in Phase 4)*

## Auth

`Authorization: Bearer <API key>` — the same `user_...` key used by the
CommandCode CLI / Provider API. No cookies.

## Fallbacks

- `https://api.commandcode.ai/internal/billing/credits`
- `https://api.commandcode.ai/internal/usage/summary`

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
