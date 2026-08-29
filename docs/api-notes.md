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
  **local derivation** (`cc::monthlyWindow()` in `cc_schema.h`):
  percent = usage-summary `totalCost` / total credit allowance
  (`remainingCredits` = monthly + purchased + free), reset = subscription
  `currentPeriodEnd` (parsed to `UsageSnapshot::periodEndEpoch`). Absent
  either side -> "n/a", never a fake zero.
- `subscriptions.currentPeriodEnd` is kept twice: raw text as `periodEndIso`
  (asserted by tests; may be a non-ISO string) and normalized epoch seconds
  as `periodEndEpoch` (epoch s/ms or ISO-8601; unparseable -> 0).

## Etiquette

Default refresh 60 s; client-side minimum floor 15 s. Backoff 30 s → 5 min on
401/429/5xx.
