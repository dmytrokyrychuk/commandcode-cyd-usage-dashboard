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

## Etiquette

Default refresh 60 s; client-side minimum floor 15 s. Backoff 30 s → 5 min on
401/429/5xx.
