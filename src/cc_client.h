/**
 * cc_client.h — CommandCode usage fetcher (background task, core 1).
 *
 * Poll cycle: whoami -> (credits | subscriptions) -> summary, with orgId
 * threading. Per-section failures degrade to Partial; 401/403 anywhere sets
 * AuthInvalid for the whole snapshot. Backoff: config refresh on success,
 * 30 s -> 300 s exponential on transient errors, 600 s on AuthInvalid.
 */
#pragma once

#include <Arduino.h>

#include "cc_schema.h"

namespace cc {

/** Spawn the fetch task (needs WiFi up; task idles until then). */
void begin();

/** Thread-safe copy for the UI / /api/state. */
UsageSnapshot latest();

/** "42 s ago" style, relative to now. Returns "never" if unsynced. */
String lastSyncText();

/** 0..1 progress through the current refresh cycle (dashboard top bar).
 *  1 = never synced / overdue; clamped callers may see > 1 when overdue. */
float syncProgress();

Status lastStatus();

/** Force the next poll immediately (touch 'refresh' button / web action). */
void requestRefresh();

/**
 * Synchronous one-shot check for the web 'Test token' button: whoami with
 * the provided (possibly unsaved) token. Returns AuthInvalid/Unreachable/Ok.
 * Serializes against the background task via a mutex (TLS handshake is the
 * only heavy bit; both run on core 1's network stack safely).
 */
Status testToken(const String& token);

}  // namespace cc
