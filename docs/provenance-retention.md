# Provenance and retention for live connections

**Decided 28 December 2026.** This is the policy for the
[live connections plan](live-connections-plan.md). Implementation starts
with its first two milestones. Later facilities inherit the rules as they
arrive. Nothing here changes the schedule.

## Three records with different lifetimes

| Record | What it tells you | When it can go |
| --- | --- | --- |
| Provenance | Where an item came from and what relationships were observed | Detail may be compacted or reclaimed under source and metadata policy. Report missing history. |
| Restrictions | Which limits on use still apply to this state | When the last affected state goes away, or to the extent an authorised release changes them. |
| Audit | What happened, under whose authority and with what result | Rotate eligible records within each class's budget. Honour explicit preservation. |

A thousand documents can have a thousand origins and the same restrictions.
An origin alone adds no prompt. Apply current grants, sandbox rules and
workspace walls, including where no additional classification applies.
Neither a history gap nor compaction may widen authority.

## When information becomes accessible

A directory grant gives potential access. Reading one file exposes the
returned bytes. A readable mapping exposes the accessible range even if
the program never loads a byte. A recorded read alone cannot establish
that the input contributed to a particular output. Show observed reads
and verified derivations separately.

Check potential reach when opening a connection. Before a relevant change
can take effect, recheck affected paths, including existing outputs of a
receiver about to gain a new exposure. Cover changes to grants, policy,
classification and topology, and recheck on resume or restore. A cached
decision is valid only while its inputs are unchanged. If a path would
become unauthorised, block that path before exposure or refuse the change
that introduces the exposure. Revocation must always take effect.

1. At send, bind the item's applicable restrictions to the queued item.
   Keep the reference even if the sender exits or the connection closes
   while authorised draining continues. Queue only what the budget covers.
2. Before delivery, check current authority and reserve the state needed
   to record exposure. Make the receiver's updated restrictions effective
   atomically with access, including for one-off sends and mapped buffers.
   A concurrent output must never use a stale decision. If the receiver
   can already inspect a buffer, waiting for dequeue is too late.
3. Drop or replacement before access releases the queue's reference without
   exposing the receiver. After access, disconnect, replacement and sender
   exit cannot undo exposure. Count deliveries and losses separately.

If a required restriction cannot be represented safely, withhold access.
For reliable delivery report the resource limit and retain pending data
within the contract or refuse before acceptance. For observing delivery
count the missed item without blocking the producer. Latest-value delivery
may replace unseen data under its contract. Never silently lose a reliable
item or fall back to unrestricted delivery.

## What survives

Track exposure at the smallest enforceably isolated scope. Start with a
job incarnation. A separate worker can have its own state if isolation
holds. Account for shared memory, saved agent memory and other surviving
state independently. Use the broader scope when isolation is uncertain.

Use immutable, shared sets of equivalent restrictions. Bound both the
number of sets and their complexity, including references and combination
work. Combining cumulative restrictions must be independent of order,
grouping and repetition. Circulating unchanged information around a loop
must stabilise without building a chain of earlier transfers. Preserve
distinct policy identities if they can change independently. A coarser
summary may restrict more, never less. Make loss of precision visible
to authorised inspection. Release unused references.

Copies and derived outputs carry applicable restrictions. If finer
dependencies cannot be established, use the producing task's exposure.
Attach origin links and restrictions to logical object versions. Identical
physical bytes can serve unrelated versions without merging their origins.
An origin link alone never pins the underlying contents. An authorised
release changes only the specified restrictions and preserves the true
origin where retained.

Save required restrictions with persistent state and snapshots. On restore,
apply current grants and switches. Never restore obsolete permissions.
Preserve classification at exposure. Reclassification governs subsequent
access. Existing references to dynamic policies follow their current rules.
Applying a new classification retrospectively to derivatives requires an
explicit operation that reports coverage and uncertainty. Revocation cannot
recall information already disclosed.

## Audit and visibility

Keep bounded transfer summaries by connection and endpoint incarnation.
Separate routine counters, connection lifecycle history, authority changes,
approval and publication receipts, and explicitly preserved evidence.
Give each a separate allocation so traffic cannot evict administrative
history. Charge the responsible graph or principal where practicable.
Reserve space for required durable receipts before committing an action.
Refuse the action if the receipt cannot be guaranteed.

The operator controls storage budgets and optional age limits. Rotate
oldest eligible records within each class and expose gaps in coverage.
There is no universal expiry period. Detailed message history is optional
and off by default. Recording contents requires separate authority and
funding. Follow [discovery's retention and erasure rules](discovery-design.md#13-content-search-and-retention)
for source material and dependent copies. Only explicit authorised
preservation can retain evidence independently.

Check current visibility before revealing records, gaps or refusal reasons.
A job must not learn that another workspace exists through diagnostics.
Authorised inspection can explain a decision even when the caller receives
only a generic refusal, subject to the detail still retained.

## First connection contract and tests

L1 specifies these cases. L2 exercises them with the copied buffer and
bounded boot-local state. Repeat applicable tests for each transport.

- Reuse a job slot and reconnect. Distinguish incarnations and connections.
  Disconnect must leave earlier exposure in a surviving receiver.
- Queue an item, then end its sender. Verify permitted draining preserves
  restrictions. Drop or replace an unseen item and check reference release.
- Change a grant while data waits. Try both orders of connecting a restricted
  input and an existing output. No unauthorised bytes may become accessible.
- Exhaust the exposure budget at delivery. Check for no partial access,
  correct loss or refusal reporting and continued lifecycle notifications.
- Repeat and reorder equivalent inputs under a small budget. Check stable
  restriction storage and accurate bounded counters. Rotate routine history
  without losing enforcement state or protected audit classes.

Exercise actual feedback loops with L3. Persistent catalogues, detailed
message history, advanced compaction and retrospective reclassification
tools can follow separately. Test restore, deduplication and workspace
visibility when those paths support live-connection data.
