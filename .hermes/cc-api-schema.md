# CommandCode usage API — field-level schema (for Phase 4 parser)

Distilled from patlux/pi-commandcode-provider src/quota.ts (MIT) — the reference
community implementation of the `cmd` CLI `/usage` command. Base: `https://api.commandcode.ai`
Auth: `Authorization: Bearer <API key>` + `accept: application/json`. Same key as Provider API, no cookies.

## Call order & query params

1. `GET /alpha/whoami` — REQUIRED first (401/403 => stop, token invalid).
   Provides `orgId` used as query param for all subsequent calls.
2. `GET /alpha/billing/credits?orgId=<id>`
3. `GET /alpha/billing/subscriptions?orgId=<id>`
4. `GET /alpha/usage/summary?orgId=<id>&since=<currentPeriodStart>` (only if subscription parsed)

## /alpha/whoami
```json
{ "org":  { "login": "...", "id": "..." },
  "user": { "userName": "...", "name": "...", "keyName": "...", "displayName": "..." } }
```
login = org.login ?? user.userName ?? user.name ; orgId = org.id ; keyName = user.keyName ?? user.displayName

## /alpha/billing/credits  (the important one)
```json
{ "credits": { "monthlyCredits": 69.99, "purchasedCredits": 0, "freeCredits": 1 },
  "windowLimits": {
    "fiveHour": { "used": 12.3, "cap": 40.0, "resetAt": 1786800000 },
    "weekly":   { "used": 55.0, "cap": 200.0, "resetAt": "2026-09-02T00:00:00Z" }
  } }
```
Parsing rules (replicate exactly):
- remainingCredits = monthly + purchased + free (treat missing as 0; if ALL THREE missing -> section unavailable, never 0)
- windowLimits.fiveHour / .weekly: need finite used>=0 AND cap>=0; skip window when used==0 && cap==0
- resetAt may be epoch-seconds OR epoch-millis (>=1e12 -> /1000) OR ISO string; invalid -> null
- pct = used/cap*100

## /alpha/billing/subscriptions
```json
{ "data": { "planId": "goat", "status": "active",
            "currentPeriodStart": "2026-08-01T00:00:00Z", "currentPeriodEnd": "..." } }
```
Missing/empty all four fields -> section unavailable.

## /alpha/usage/summary
```json
{ "totalCost": 4.21, "totalCount": 873, "totalTokens": 1234567 }
```
totalTokens may appear as `tokens` instead. Need totalCost AND totalCount finite, else unavailable.

## Error semantics
- 401/403 on ANY endpoint => hard error "token rejected" (show reconfigure badge).
- 429/5xx/network/timeout on credits/subscriptions/summary => that section "n/a", others still render.
- Total failure of credits+subscriptions+summary => error state.
- Timeouts: budget ~15 s overall; on device: 8 s per request, 20 s total cycle.
- Optional header `x-cmd-zdr: 1` (zero data retention) — harmless, skip unless configured.

## Test fixtures for native parser tests
- happy full, missing windows, credits-only, epoch-millis resetAt, ISO resetAt, used0cap0 skip,
  all-sections-missing (=> error), 401 => auth-invalid enum.
Raw TS sources kept at .hermes/ref-quota.ts + .hermes/ref-quota-types.ts.
