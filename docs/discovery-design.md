# Discovery: a system facility in Lub, with `esk` as its interpreter

**Architectural baseline, revision 3.1 · 5 December 2026**

**Status: approved as the architectural baseline.** The overall design is
frozen at this revision. Remaining questions belong to the subordinate
specifications listed in [section 23](#23-subordinate-specifications),
which may refine details but not the eight invariants or the decisions in
section 22. Foundational work need not wait for every subordinate
specification to be finished.

Revision 3.1 resolves the specification issues raised in the review of
revision 3: transactional boundaries of provenance, observation
semantics, index reconciliation, the learning projection, audit
retention, the evidence model, and reference lifetimes. It adds sections
on agent memory and on what Lub must provide. Revision 3 answered the
architectural review of revision 2. It makes
discovery a first-class Eidolon facility, implemented through ordinary
Lub, with `esk` as its human-facing interpreter and no more privileged
than any script. It is written against the completed Eidolon and Lub;
[section 17](#17-dependencies) lists the milestones each part needs.
Names of libraries and commands are provisional.

## 1. Purpose

A user should not have to remember where something lives, what they
named it, or exactly how they made it. Enough of its associations should
do: "the report from the filesystem tests I ran last week", or "something
I wrote about sandbox scheduling around when I was working on native
Luau". The system finds candidates by every association it can verify,
ranks them by independent evidence, explains each route, and hands back a
reference the user chooses to act on.

When the system struggles to understand how the user expresses those
associations, it proposes improvements to their shared vocabulary. It
never silently changes the language, the filesystem or the user's
authority.

## 2. Invariants

These hold for the whole facility, not only for `esk`.

1. **Learning changes what is written, never what Lub means.** Learned
   rules, aliases and functions change which Lub a phrase produces. The
   meaning of any given Lub chunk depends only on Lub, the library
   revisions it pins, the caller's authority and the data it reads.
2. **`esk` is a Lub program.** All discovery goes through a public Lub
   library, provisionally `find`, with no private interface. `esk` is
   written against it, and every query `esk` runs can be printed as a Lub
   chunk that a person could have written.
3. **Discovery, resolution and authorization are separate.** Discovery
   proposes what the user might mean. Resolution fixes the resource an
   operation will use, by the ordinary deterministic rules. Authorization
   decides whether that operation is permitted. Discovery never feeds
   resolution implicitly: typing `compiler` never launches the
   highest-ranked result of "the compiler I built yesterday".
4. **Search never authorizes.** Names find, capabilities authorize,
   transactions make things durable
   ([namespace design](eidolonfs-namespace-design.md)). A query result,
   a recorded selection, an alias or a replay never grants or restores
   authority.
5. **Observed, asserted and inferred knowledge stay distinguishable**
   everywhere: in storage, in traversal, in ranking and in explanations.
6. **The graph is a projection.** Relationships Eidolon already embodies
   are computed, not copied. Only knowledge that exists nowhere else is
   stored, and indexes are disposable.
7. **No model dependency.** Interpretation works from versioned rules.
   A model may assist interpretation, but its only output is a chunk the
   user can see, and nothing executes because a model said so.
8. **Discovery is never an independent source of truth.** It exposes the
   knowledge that exists about authoritative operations, with its
   provenance, uncertainty, visibility and retention intact. It does not
   decide what happened, and it does not keep what the store has given
   up.

## 3. Discovery, resolution and authorization in practice

| Step | Answers | Mechanism | Deterministic? |
| --- | --- | --- | --- |
| Discovery | What might the user mean? | `find` queries, ranking, `esk ask` | Yes, for a given view and chunk |
| Selection | Which candidate does the user choose? | An explicit action on a row | User decision |
| Resolution | Which resource will the operation use? | Ordinary path, capability and command resolution | Yes, by declared rules |
| Authorization | May the operation proceed? | Capabilities, checked by the broker at use | Yes |

A row's `ref` (section 11) can be passed to open, launch or edit, which
re-enter the ordinary operation and recheck authority. Command lookup in
the shell keeps its declared rules, including the sandbox's own namespace
and launch authority. Search results never extend them.

## 4. The knowledge discovery uses

### 4.1 Three kinds of relationship

| Kind | Source | Example | Claim it makes |
| --- | --- | --- | --- |
| **Observed** | Recorded by Eidolon as a consequence of an operation | Execution E read object version V; transaction T published version W | That the operation happened. Never causation. |
| **Asserted** | Declared by a producer holding the right to assert that type | The compiler built executable X from source S | Causation or meaning, attributed to the producer |
| **Inferred** | Proposed by an agent or analysis | These two documents concern the same topic | A hypothesis, attributed to the inferring principal |

A compiler asserting "built from" and Eidolon observing that the same
execution read the source and published the executable are independent
evidence. Together they are much stronger than either. Neither is
promoted into the other: an observed read never becomes a causal claim,
and an assertion is never presented as an observation.

Inferred relationships are stored separately, never followed unless a
query asks for them, and always ranked as hypotheses (section 9).

### 4.2 Intrinsic relationships are computed

EidolonFS already embodies relationships. The library derives them from
the store instead of recording them again:

- directory membership (bindings) and object identity;
- version lineage across generations and retained roots;
- content identity of decoded bytes;
- publication history and receipts;
- pins, snapshots and their retained roots.

There is therefore one representation of system reality, not a store and
a graph that can drift apart.

### 4.3 What Eidolon observes

Eidolon is the most important producer. It can record, as a consequence of
operations it already performs:

| Operation | Observed record |
| --- | --- |
| Launch | Execution used program version P, under profile Q, launched by principal R |
| Resolve, open, read, map | See the access observations below |
| Publish a draft | Transaction published versions W₁…Wₙ, from execution E |
| Create a sandbox or working copy | Sandbox originated from profile or parent; working copy originated from a snapshot |
| Delegate a capability | Principal delegated rights to principal or sandbox |
| Copy | Object B originated from object A |
| Run a shell pipeline | Executions participated in pipeline P |
| Restore a version | Publication originated from historical version H |

**Access observations claim only what the system saw.** Eidolon records
the strongest of these it actually observed, never what it assumes
happened next:

| Observation | Establishes |
| --- | --- |
| `resolved` | The execution resolved a name to the object |
| `opened` | The execution obtained an authorized handle or lease |
| `read` | Bytes were delivered to the execution through a read |
| `mapped` | The object was mapped into the execution's address space; not that its contents were used |
| `published` | The execution took part in a durable publication |

An object opened but never read is `opened`, not `read`. A mapping of
model weights, an executable image or a large data object is `mapped`;
nothing records individual memory accesses, and nothing claims the
contents were consumed.

**Granularity is configurable and consolidated.** Repeated reads of the
same version by the same execution are one record. Per-read timing is not
kept by default. A profile chooses, per domain, whether reads are observed
at all, at execution or session granularity, and how long observations are
retained.

**Observations are themselves sensitive.** A read record reveals what a
principal looked at. Observation records belong to the domain of the
principal whose activity they describe, are visible by default only to
that principal and whoever it grants, and are covered by the same
retention, redaction and erasure rules as query history (section 14.3).

### 4.4 Assertions

An assertion is a durable claim `(source, type, destination)` with its
producer, the versions it concerns (or the object, when the claim should
survive edits and renames), the time where known, and the generation that
published it. To assert:

- the producer holds the **right to assert that relationship type**,
  granted as `LINK` is for bindings (a test runner may hold `produced` and
  `tested`; a compiler `built-from`; an arbitrary sandbox holds none);
- it holds an assertion right on **both endpoints**;
- the edge records its producer **permanently**. Queries can restrict to
  trusted producers, the default vocabulary trusts only producers the
  user or project approved, and a revoked producer's edges stop being
  followed while remaining inspectable by their owner.

An endpoint in state `reclaimed` or `offline` still has a retained
relationship record. Seeing that record (that a report once existed and
was produced by this run) is governed by the record's visibility; it
grants nothing over the object, whose access is decided only when it is
opened.

Endpoints are durable object identities qualified by their volume. Only
objects with random 128-bit identities can be endpoints, so a restored or
reused identifier never redirects an edge. A copy is a new object, linked
to its original only by an observed or asserted `copied-from` edge.

### 4.5 Where the records live, and when they commit

Observed, asserted and inferred records are **ordinary EidolonFS objects
in catalog domains under explicit grants**. Their transactional
boundaries follow the operations they describe; discovery never forces a
coordinated commit across domains.

- **Executions have stable identities.** Each execution receives a
  durable execution ID when it is launched. Its lifecycle records
  (launched, ended, and how) commit independently, in the observing
  domain, as they happen. A long-running execution's launch record is
  durable at launch, not at exit.
- **Publication provenance commits with the publication** whenever both
  belong to the same transactional domain: the record that execution E
  published versions W₁…Wₙ is in the same root as W₁…Wₙ. An execution
  that publishes many times over hours produces many such records, each
  attributable to it, and none delayed by the others.
- **Across domains, records link by durable identifiers.** When the
  observation belongs to a principal's private domain and the
  publication to a project domain, each side commits in its own domain
  and refers to the other by execution ID and publication receipt.
  After a crash, reconciliation matches them by those identifiers. Until
  it has, discovery reports the association as a known gap in
  `coverage`, never as absent and never as present.

Indexes over the records are disposable projections: rebuildable from
the records, carrying a watermark, and never authoritative.

## 5. The `find` library

### 5.1 A query is an ordinary Lub function

```lua
--!lub
local find = require("find")   -- pinned: find@<revision hash>

-- "the report from the Eidolon filesystem tests I ran in the past week"
-- past week = [2026-11-28T20:05Z, 2026-12-05T20:05Z), bound once
local from = find.instant("2026-11-28T20:05:00Z")
local before = find.instant("2026-12-05T20:05:00Z")

local rows, status = find.run({ mode = "deterministic", max_nodes = 10000 },
  function(s)
    local runs = s:events(s:scope("eidolon"), "test.run")
    local mine = runs:compress(land(land(runs.actor == s:me(),
                                         runs.suite == "filesystem"),
                                    land(runs.observed >= from,
                                         runs.observed < before)))
    local made = s:follow(mine, { relation = "produced",
                                  provenance = { "asserted", "observed" } })
    local reports = made:compress(made.kind == "report")
    -- grade is stable: sort by key, then by time, so ties break by key
    return reports:sort_by("key", "asc"):sort_by("observed", "desc")
  end)
```

- `find.run` fixes a **discovery view** (section 6), enforces the
  library's budgets, and returns the function's result with a terminal
  status.
- **Sources** are methods of the session: `s:names`, `s:history`,
  `s:events`, `s:content`, `s:observations`. Each returns a table with
  documented columns.
- **Everything else is standard table operations** from Lub's [arrays
  specification](https://github.com/Earnest-Williams/lub/blob/main/docs/spec/arrays.md): `compress` with a mask, `key`, `join`, `semi_join`,
  `sort_by`, `take`. There is no embedded SQL, Cypher or predicate
  language. The library may evaluate lazily and fuse, under the arrays
  specification's rule that fusion never changes what a program observes.

### 5.2 One graph primitive

`s:follow(table, spec)` takes one step from each node in `table` and
returns `(origin, edge, node)` rows. `spec` gives:

| Field | Meaning |
| --- | --- |
| `relation` | Relationship type or list of types |
| `direction` | `"outgoing"`, `"incoming"` or `"both"` |
| `provenance` | Any of `"intrinsic"`, `"observed"`, `"asserted"`, `"inferred"`; default excludes `"inferred"` |
| `by` | Producers to trust; default the approved set |
| `unique` | `"object"`, `"object_version"` or `"edge"`: what counts as the same node |

Multi-step traversal is an ordinary library function built on that one
step: `find.walk(s, table, spec, { depth = 3 })` repeats `follow` with
cycle detection on the `unique` key and a depth bound. Nothing here needs
new Lub syntax; a script can write its own traversal from `follow`.

### 5.3 Columns every row carries

| Column | Meaning |
| --- | --- |
| `name` | Visible binding name, or missing if the caller may not see one |
| `ref` | Opaque reference for acting now (section 11) |
| `key` | Stable logical key for ordering and comparison (section 11) |
| `version` | Generation and lineage of the matching state |
| `state` | `current`, `historical`, `unresolved`, `offline` or `reclaimed` |
| `route` | The hops that produced the row, each with its provenance and producer |
| `evidence` | The evidence supporting the row, by clue, role and origin (section 9) |
| `coverage` | What each contributing source covered, and what it could not |

### 5.4 Terminal status

| Status | Meaning |
| --- | --- |
| `complete` | Every authorized source was searched to the end of the view |
| `partial` | At least one source status is not `complete`: an index `behind` the view, a cross-domain `gap`, or a replay input `unavailable` (sections 4.5, 6.2, 6.3) |
| `truncated` | A count budget was reached; the budget is named |
| `deadline` | The interactive time limit was reached |
| `cancelled` | The caller cancelled |
| `stale` | The view became invalid during the query |
| `revoked` | Authority the query depended on was revoked (section 6.4) |
| `refused` | The runtime or broker refused a resource (section 8) |
| `failed` | A read failed; source and stage are named |

Each source also reports a **source status** in `coverage`: `complete`,
`behind` (an index short of the view), `gap` (a known unreconciled
cross-domain association), `unavailable` (an input of a replay that is no
longer retained) or `hidden` (omitted, where the caller may know the
source exists). A query whose sources are not all `complete` ends
`partial`, never `complete`.

A complete empty result is always distinguishable from an incomplete one.
Every ending releases the leases, cursors and pins the query held.

## 6. The discovery view

### 6.1 A view covers every source, not just the filesystem

A pinned filesystem generation does not pin indexes, history or
relationships. `find.run` therefore fixes a composite view:

```text
view = {
  namespace_root          -- generation and lineage of the EidolonFS root
  history_watermark       -- latest generation the change record covers
  relationship_watermark  -- latest generation the relationship indexes cover
  content_revision        -- content index revision and its watermark
  library_revision        -- find and every learned library it uses
  rule_revision           -- only for chunks produced by esk ask (provenance)
  bound_time              -- the instant time expressions were bound to
  authority_context       -- the session and grants used (recorded, never reused)
}
```

The view is returned with every result and recorded in history.

### 6.2 Coherence

Within a transactional domain, records commit with the operations they
describe (section 4.5), so the authoritative data is coherent at
`namespace_root`; cross-domain associations not yet reconciled are
reported as `gap`. **An index is an optimization, never a prerequisite
for correct discovery.** Every index declares which of these it
supports:

| Capability | Meaning |
| --- | --- |
| Historical lookup | Answer as of any generation at or after its oldest retained state |
| Forward delta | Bring a result from its watermark to a later generation, applying invalidations |
| Invalidations | Record deletions, rebinds, superseded versions and withdrawn assertions as tombstones, not just additions |
| Reconstruction | Rebuild from authoritative records alone |

A source uses an index only in ways it supports:

- **Index behind the view:** usable only with forward delta. The delta
  applies every change between the watermark and the view: deletions,
  renames, rebinds, superseded versions and withdrawn assertions, not
  only new matches. An object deleted after the watermark never appears
  as a current result.
- **Index ahead of the view** (a historical query): usable only with
  historical lookup. Otherwise the source answers from the authoritative
  records at the view.
- **No usable index:** the source reads the authoritative records
  directly. Correctness never waits on an index.

The query chooses how to treat a lagging index (`consistency =`):

- **`"scan"`** (the only option in `deterministic` and `replay` modes):
  use the index as far as its capabilities allow and the authoritative
  records for the rest. Coherent and complete, possibly slower.
- **`"wait"`** (`live` mode only): wait for index progress events until
  the index reaches the view or the interactive deadline passes, then
  scan the remainder. It depends on time, so it is never used where
  results must replay.
- **`"report"`**: use what the index has and end `partial`, with the
  source marked `behind` and its watermark named.

### 6.3 Execution modes

| Mode | Inputs | Guarantee |
| --- | --- | --- |
| `live` | Current view, grants and clock | A correct answer now; may differ from any later run |
| `deterministic` | A fixed view and bound time | The same logical result (rows compared by `key`, same order, same status) from the same complete inputs |
| `replay` | A recorded view and chunk | Recreates a recorded query where its inputs are still retained and the caller is still authorized; otherwise reports exactly what is unavailable |
| `audit` | A history record | Shows what the original execution recorded; runs nothing |

**Equivalence with Lub.** In `deterministic` mode, `esk --show` prints the
chunk and the view it ran against. Running that chunk with `lub` in the
same session, with the same grants and view, gives the same logical
result: the same rows by `key`, in the same order, the same columns
other than `ref`, the same status and the same diagnostics. A `ref` is a
session-scoped handle and need only denote the same logical target. CI
tests this equivalence for every acceptance query.

**Reproducibility is logical, not about resources.** The guarantee covers
results that run to completion within their count budgets. A `refused`
status caused by transient resource availability (memory pressure, the
broker's lease capacity) is not part of the logical result; rerunning
when resources are available gives the reproducible answer. Count-budget
truncation is part of the logical result and does reproduce.

**Replay never resurrects authority.** Replay resolves every row under
the caller's current authority. A row the caller can no longer see is
omitted or reported `unresolved`, exactly as for any other query. A
reclaimed input makes replay mark that source `unavailable` and end
`partial`; it never fabricates rows from the recorded result. What
`audit` can still show is governed by section 13.3.

### 6.4 Revocation during a query

The broker checks authority on every access. If a grant the query depends
on is revoked while it runs, the next access through it fails and the
query ends `revoked`, naming the grant, with no rows from that grant.

**Final validation.** A revocation can also land after the last access
but before the result is delivered. `find.run` therefore revalidates,
as its last step, every grant that contributed a row; rows whose grants
no longer hold are removed and the query ends `revoked`. Reopening a
result later is checked again by the ordinary operation.

**What was delivered cannot be recalled.** Rows already streamed have
reached the caller. They are marked provisional (section 7.2), a
revocation notice follows on the stream, and tools that consume streams
must treat provisional rows as unconfirmed. Eidolon does not claim to
retract information a sandbox has already seen.

## 7. Determinism and streaming

### 7.1 Determinism

In `deterministic` and `replay` modes the same chunk and view give the
same logical result. Sources return rows in a documented natural order:
namespace sources in `(parent, name bytes)` order, history in generation
order, relationships in record order within a generation, content matches
in offset order. Table operations keep Lub's rules: `grade` is stable,
and `key` and `unique` keep first-appearance order.

### 7.2 Streaming

`find.stream` yields provisional rows as sources find them. They carry no
order guarantee and may later be dropped by a filter, a limit or a
revocation. The table the query function returns is the result, in the
defined order. A tool that wants the first N results sorts and takes them
in the query.

## 8. Budgets: three layers

The library's budgets make queries predictable. They are not a security
boundary, because a script can call the library repeatedly or do
expensive work with what it gets back. Actual limits are enforced where
the resources live.

| Layer | Limits | Enforced by | On exhaustion |
| --- | --- | --- | --- |
| Query library | Traversal depth, nodes and edges examined, matches, bytes scanned, rows produced | `find.run` | Sources return what they have; status `truncated`, naming the budget |
| Lub runtime | Memory, computational work, table expansion (join output cardinality and byte size are checked before materialising, as the arrays specification requires) | The isolate's runtime budgets | Status `refused` with the runtime's reason; inputs untouched |
| Broker and controller | Open leases, pinned views and generations, outstanding requests, index scans, resources owned by the sandbox | The broker, per sandbox | Status `refused`; the resource is not granted |

Budgets count work, never wall-clock time, so `deterministic` results do
not depend on the machine. An interactive deadline is separate, ends with
`deadline`, and is never reproduced by replay. A join of two 10,000-row
tables that would produce 100 million rows is refused by the runtime
before it is built, whether `esk` or a hand-written script asked for it.

## 9. Associative retrieval and evidence

### 9.1 Converging evidence

A partial memory is several weak clues, none of which need be right:

> Something I wrote about sandbox scheduling, around the time I was
> working on native Luau, possibly connected to that multicore problem.

The query retrieves a candidate set for each clue independently: content
matches for "sandbox scheduling"; objects published by the user during
the interval when their observed activity concerned native Luau; objects
reachable from the multicore issue through asserted or observed edges.
Candidates are ranked by how many clues they are supported on, with
diverse evidence (section 9.2), so any one clue can be wrong without
losing the answer. No embedding model or
language model is needed.

### 9.2 Structural evidence diversity

Counting "independent" routes needs care in both directions. Routes that
share a record are not necessarily redundant: three routes to a report
may all pass through its publication record yet support three different
clues. And routes with disjoint records are not necessarily independent:
two assertions can be separate records copied from one wrong source.
The model is therefore **structural evidence diversity**, not
statistical independence. Every record on a route plays one role:

| Role | Examples | Counts as evidence? |
| --- | --- | --- |
| **Identity** | The target's binding, object record, publication record | No. It establishes what the target is, so routes may share it freely |
| **Evidence** | The content match, the observed launch in the interval, the assertion linking it to the issue | Yes, for the clue it supports |
| **Origin** | The producer record, execution or source an evidence record was derived from | Used to discount: evidence with a common origin is consolidated |

### 9.3 A bounded, deterministic procedure

Finding the largest set of mutually disjoint evidence sets is set packing,
which is hard in general and unnecessary here. The default policy uses a
bounded approximation:

1. Group evidence by the clue it supports.
2. Consolidate duplicate claims: the same assertion reached by several
   routes counts once.
3. Discount evidence whose records share an origin, so repeats of one
   claim do not inflate support.
4. Rank by the number of clues supported, then by relevance and
   reliability (section 9.4), then by match quality and route length.
5. Break remaining ties by `key`.

Each step is ordinary Lub in `find`, bounded by the query's count
budgets, and visible in `esk explain`.

### 9.4 Relevance is not reliability

Two separate dimensions describe each piece of evidence:

- **Reliability:** how well established the record is. An observed read
  is the most reliable evidence that a read occurred; an application's
  unsupported assertion that it occurred is less so.
- **Relevance:** how directly the record bears on the clue. A trusted
  author's description of what a document is about may bear on "about
  sandbox scheduling" far more directly than any observation, however
  reliable.

A ranking policy weighs both, as separate, inspectable criteria. The
goal is to find the thing the user means, not the thing the system is
most certain about. Inferred evidence is the least reliable and, on its
own, never ranks a row above one with observed or asserted support for
the same clues.

### 9.5 Ranking policies

`find.rank(table, policy)` is an ordinary library function. A policy is
a versioned, inspectable value: its criteria in order, its reliability
and relevance weights, and its revision. `esk explain` shows the policy
and each row's breakdown by clue, role and origin.

## 10. Time

- `s:now()` reads the granted clock once per `find.run`. A chunk using it
  is live. `esk ask` writes concrete instants instead, with the original
  phrase as a comment, so its chunks replay exactly.
- "Past week" is the seven days ending at the bound instant. "Last week"
  is the previous calendar week in the profile's time zone, starting on
  the profile's first day of the week. Both settings are recorded in the
  chunk when used.
- Publication time, observed time and object metadata time are separate
  columns. They may be used to rank and to present results ("most
  recent first"). Only generations and lineage establish the
  authoritative order of events within a history; a ranking by time
  never claims that order. Unknown times stay missing. A
  time filter reports in `coverage` how many rows it could not place,
  instead of silently dropping them.

## 11. Result identity, references and keys

- **What a row is.** A row is an object version reached through one
  visible binding. An object with two visible bindings gives two rows,
  with the same object identity in their `key`. `find.by_object(t)`
  aggregates aliases into one row per object, keeping every binding name;
  `find.by_version(t)` does the same per version. A row for a historical
  version with no current binding has a missing `name`.
- **`ref`** is opaque and scoped to the session and authorization
  context (namespace design, principle 5). Its lifetime is the session,
  not the query: the view's pins and leases are released when the query
  ends, and the `ref` survives. Using it obtains a fresh lease and
  revalidates identity, version and authority; it can fail as
  `reclaimed` or `unresolved`. Two sessions may hold different `ref`
  values for the same target.
- **`key`** is the stable logical key: binding name bytes, then version,
  then the object's identity. It is an opaque comparable value: its
  order is stable across sessions and deterministic runs compare rows
  by it, but serializing it never exposes a protected internal
  identity.
- **Selection records.** When history records that the user picked a
  result, it stores the chunk, the view, the row's `key` and an internal
  reference held by the history service, in the user's domain. Reopening
  a selection re-resolves it under current authority, after a restart as
  much as within a session. A selection is never a grant.

## 12. Visibility during traversal

- `follow` moves only through nodes and edges the caller can see. An edge
  is visible when the caller may see the edge record and both endpoints.
- A result reachable only through a hidden node or edge is not a result.
  It is not returned, counted, ranked, or mentioned in `route`,
  `evidence` or `coverage`.
- Coverage mentions an unsearched source only if the caller may know it
  exists (namespace design, principle 6). A missing name and an
  unauthorized one look the same without the enumerate right
  (principle 7).
- Caches, compiled matches and indexes may speed up authorized work. Their
  hits, sizes and timings are never treated as evidence of entitlement.
  Timing and storage-accounting channels are not claimed to be closed.

## 13. Content search and retention

### 13.1 Content search

Content search runs after namespace and metadata narrowing, through
broker-mediated reads, starting with literal matching and offsets.
Regular expressions, structured formats and document extraction are added
later, each separately budgeted; extractors run in their own sandboxes. A
compiled match may be reused for identical decoded bytes under the same
settings, while every authorized binding is still reported separately.

### 13.2 Three kinds of retention

| Kind | Examples | Effect on a source version |
| --- | --- | --- |
| **Authoritative** | Pins, snapshots, retention policies, recovery domains | Keeps it alive, deliberately |
| **Temporary** | A query's leases and pinned view | Keeps it alive while the query runs |
| **Dependent** | Indexes, compiled matches, snippets, projections | **Never keeps it alive.** Exists only while the source is independently retained |

Derived data has dependent retention. When a source version is
reclaimed, logically destroyed under a policy forbidding recovery, or
erased, its dependent data is removed in the same reclamation step; it
cannot hold the version alive, and the version's reclamation cannot wait
on the index. A search index therefore never keeps text the store has
given up, and never extends the life of historical content. Extending
retention for search requires an explicit authoritative retention,
granted like any other. Per-object encryption, when it exists, covers
dependent data with the same key.

### 13.3 History, audit and erasure

For [live connections](provenance-retention.md), discovery can show
retained origins and audit summaries within current visibility. A gap
in those records does not remove restrictions on surviving state.

Query history must never become a shadow archive that defeats the
store's retention and erasure. What a history record keeps after its
sources change depends on what kind of information it is:

| Information in a history or audit record | Retention |
| --- | --- |
| That a query ran, when, under which view and chunk | Independent: kept by the history policy |
| Its terminal status and source statuses | Independent |
| That a particular source contributed a result | Subject to the source's current visibility and the metadata policy |
| Contents copied from a source: excerpts, snippets, matched text | Dependent by default: removed when the source version is reclaimed or erased |
| Evidence explicitly preserved, for example for an investigation | Independent, only with an authoritative retention granted for it |

`audit` therefore shows that a query occurred and how it ended, but
shows excerpts only while their sources are retained, unless they were
explicitly preserved.

## 14. Interpretation and learning

### 14.1 `esk ask`

`esk ask "…"` interprets a phrase, shows the chunk, and runs it if the
interpretation is unambiguous and read-only. Otherwise it offers the
choices that would change the answer, for example two visible projects
called "eidolon". An unsupported qualifier stays in the diagnostic, with
the nearest chunk offered for approval. An alias can select a namespace
the caller can already reach; it cannot grant access.

### 14.2 Interpretation builds syntax trees, not strings

```text
phrase → interpretation and typed argument binding → Lub syntax tree
      → query-subset verification → printable Lub source → ordinary execution
```

Rules and learned functions are templates over Lub's syntax tree with
typed holes. A phrase fills holes only with typed values, such as literals
and instants, never with syntax, so text in a phrase cannot become code.
The verifier checks the tree, and the printed source is generated from the
verified tree.

**The query subset is enforced semantically, not by name.** A tree
passes only if every call it makes is to a function certified read-only
over the session: `find` sources and steps, the table operations, pure
Lub, and learned functions that were themselves verified into the subset,
transitively. A certified function may call only certified functions. A
function that could reach another library, write storage, launch, send or
obtain a grant is not in the subset, whatever its name.

- **Certificates are bound to immutable function revisions.** A chunk
  pins the revisions it calls. Replacing a dependency produces a new
  revision that must be certified on its own; an old certificate never
  covers new behaviour.
- **Dynamic dispatch and callbacks are checked too.** A certified
  function may call a value it was given only if the value's type carries
  the read-only effect; table operations that take callbacks accept only
  certified callbacks inside the subset.
- **Lub should provide this as an effect system** (section 21), so that
  certification is a property the compiler checks for any program, not a
  verifier specific to `esk`.

### 14.3 Query history

History lives in the user's or project's domain, in two forms.

- **The full execution record** holds the phrase (subject to the privacy
  setting), the exact chunk with its literal values, the view, the rule
  revisions, results, diagnostics and explicit signals: a selection, a
  correction, or "this is what I meant". Only its owner and whoever they
  grant may read it.
- **The learning projection** is derived from it for the review agent.
  It contains the shape of the phrase and of the chunk with every literal
  replaced by a typed placeholder, the outcome classification from
  structured diagnostics, and only the correlations the agent is granted
  (for example, "a later attempt in the same task corrected this one").

Redacting the phrase alone is not enough: "find the [document type] for
[person]" reveals little, but `s:content(documents, "termination
letter")` reveals everything. In the projection that chunk is
`s:content($objects, $literal_1)`. Result keys, names, routes and selected
objects are likewise absent or replaced by placeholders. The agent learns
structural patterns without knowing what was searched for. Access to
literal values, results or raw phrases is a separate, explicit grant.

### 14.4 Diagnosing why a search was hard

The review agent runs at idle time, under its own authority, with only
the learning projections and observations it has been granted. It groups attempts by
task or explicitly continued interaction, and counts paraphrases as the
same intent only with confirmation, a selection in the same context, or a
pattern repeated across tasks. Similar wording in unrelated tasks is not
evidence of equivalence.

Its first job is to classify the difficulty, because most of them are not
interpretation problems:

| Observed difficulty | Proposal | Approved by |
| --- | --- | --- |
| Unrecognized terminology | Vocabulary rule | User (or project) |
| A long name specified repeatedly | Alias | User (or project) |
| A recurring complex query | Named Lub function (section 14.5) | User (or project) |
| Missing associations | A relationship assertion | A principal holding the assertion right |
| Poorly ranked results | Ranking-policy preference | User |
| A producer leaving artifacts undescribed | Producer instrumentation change | The producer's maintainer |
| History not retained | Retention-policy change | The domain owner |
| Repeated authority failures | A request for a grant | The grant's owner, through the ordinary grant process |

A missing grant, an expired view or a reclaimed version is never treated
as an interpretation failure. Sometimes the query is understood perfectly
and Eidolon simply lacks the information; the right proposal then is to
record or retain that information in future.

### 14.5 Learning by compression

When several phrasings keep producing similar chunks ("what failed in
the filesystem tests", "which filesystem tests are failing", "show me the
FS failures"), the agent proposes one Lub function instead of several
rules:

```lua
function filesystem.failures(s, project, interval) … end
```

and the phrases become ways of calling it. The function is ordinary Lub
in the user's personal library, verified into the query subset, readable,
editable, shareable and discardable like any code. Over time the user
accumulates a vocabulary of operations specific to how they work,
expressed in the language itself.

### 14.6 Proposals and decisions

A proposal is a versioned record: what it changes, its evidence, the
before-and-after chunks for examples and counterexamples, the rules and
functions it overlaps, and the base revision. Previews run against
fixtures and, with permission, the user's history. They show the change
for every known example and every overlap they detect; they cannot
promise anything about phrases nobody has written yet. Proposals go to the inbox; optional
notification adapters (email, toast, chat, voice, printer) carry only what
each channel is granted. The inbox records the decision. A stable proposal
ID makes retries and repeated approvals converge on one outcome.

| Scope | Approver | Precedence |
| --- | --- | --- |
| Caller's explicit syntax | The caller, per query | 1 (highest) |
| Personal profile | The user | 2 |
| Project | The project's governing principals | 3 |
| Built-in vocabulary | The library revision | 4 |

Conflicts within a scope are refused; across scopes they resolve by
precedence and appear in `esk explain`. Approval publishes an immutable
revision and selects it atomically; a concurrent change forces
revalidation; rollback selects a prior revision; rejected proposals
suppress the same suggestion. The loop measures whether approved changes
reduce reformulation and correction on real tasks. Nothing is applied
without an approval.

```mermaid
flowchart TD
    Q[Phrase] --> I[Interpret to a verified Lub tree]
    I --> S[Show chunk and view]
    S --> E[Run with find]
    E --> R[Rows, routes, evidence, coverage, status]
    I --> L[Record attempt]
    R --> L
    L --> A[Review agent: classify the difficulty]
    A --> P[Proposal of the right kind]
    P --> D{Decision by the right approver}
    D -->|Approve| V[Select new revision]
    D -->|Reject or defer| H[Record disposition]
    V --> I
```

## 15. Actions on results

- **Open, launch and edit** take a `ref` back through the ordinary
  operation, which resolves and authorizes it afresh. A historical row can
  offer the current binding, labelled as such, if the caller may see it.
  Historical bytes are served only while retained and permitted.
- **Rewrites** are ordinary Lub: a plan is a table of
  `(row, version, edit)` built from results and applied by the edit
  library. It checks the expected versions and write grant, stages the
  whole change in one directory draft, and publishes through the
  controller. A stale target or an exhausted draft budget publishes
  nothing. A lost reply is resolved through the receipt, under the lineage
  rules. **A plan must lie within one publication domain**; rewrites
  across domains would need a coordinated commit and are a non-goal.
- Running and rewriting are separate, explicit actions, even when a result
  suggests them.

## 16. Architecture

```text
 shell (command mode) ─ lowering ─┐
 esk ask "…" ─ interpretation ────┤   verified Lub trees → chunks
 native Luau, agents, scripts ────┘
                    │
        find library (Lub, public)      personal and project libraries
  sources · follow · walk · rank         (learned functions, verified)
                    │   capability-checked calls only
        broker services and the Lub runtime (budgets enforced here)
  EidolonFS (bindings, versions, content, publications) ·
  observation, assertion and inference catalogs (EidolonFS objects) ·
  disposable indexes · query history · rule store · inbox
```

## 17. Dependencies

| Part | Needs |
| --- | --- |
| Observations | Launch, publication, sandbox, delegation and copy hooks in the supervisor and broker; consolidated read observation; catalog domains; retention and redaction policy for observations |
| `find` library and `esk` | Lub tables and operations (arrays, P3 and P7); records and shell pipelines (P7); command-mode lowering; function revision hashes for pinning; a certified-read-only marking for library functions |
| Discovery views | Retained read views across operations; index watermarks; generation-consistent catalog publication |
| Namespace source | Scalable binding indexes with ordered `(parent, name)` range scans; expected-version checks on list and open |
| Principals | Ownership and principals (namespace principle 10); a project and governance object |
| Time | Profile time zone and first day of week; a corrected wall clock |
| History | A durable change record with coverage, and its retention policy |
| Assertions | Per-type assertion rights; random-ID-only endpoints; multi-volume identity |
| Content | Content IDs or hashing for ordinary files; dependent retention in reclamation; sandboxed extractors |
| Budgets | Lub runtime budgets for memory, work and table expansion; broker per-sandbox resource accounting |
| Learning | An agent runtime with idle scheduling; inbox and notification adapters; redacted-history grants; the tree verifier |
| Rewrites | Draft budgets sized for real edits; expected-version checks at publication |

## 18. Delivery

Provenance recording starts first, because a relationship the system never
recorded cannot be reconstructed later. Each stage starts when its
dependencies have landed.

| Stage | Deliverable | Gate (in addition to the tests in section 19) |
| --- | --- | --- |
| 1. Native discovery records | Observation records for launches, publications, sandboxes, delegations and copies; catalog domains; retention and visibility rules | Records commit in the same root as the operations they describe. Repeated reads consolidate. An observation never asserts causation. Observations are visible only to their domain. |
| 2. Library, views and namespace | `find.run`, discovery views, `names` and `history` sources, modes, three-layer budgets, `esk --show` | Every acceptance query gives the same logical result from `esk` and from its shown chunk run with `lub`. Hidden siblings contribute nothing. A view never returns `complete` with a lagging source. |
| 3. Relationship projection and traversal | Intrinsic edges, observations and assertions through `follow` and `walk`; assertion rights | A report is found after a rename, with its run and the run's observations in `route`. Untrusted producers' edges are not followed by default. |
| 4. Associative retrieval | Evidence bases, `rank` policies, `explain`, literal content search, dependent retention | A query with one wrong clue of three still finds its target. Redundant routes do not multiply evidence. |
| 5. Restrained interpretation | `esk ask` with typed time, scoped vocabulary, aliases and tree verification; no model dependency | Ambiguity offers choices. Unsupported qualifiers are reported, not dropped. |
| 6. Adaptive learning | Attempt history, idle analysis, classified proposals, inbox, adapters, approval and rollback | Four failed paraphrases and one confirmed interpretation yield a reviewable proposal. Approved changes alter chunks, never a chunk's result. |
| 7. Higher-order automation | Learned Lub functions, named queries and workflows; version-bound rewrites | A learned function verifies into the subset and is editable as source. A refused rewrite publishes nothing. |

### Demo

In an agent workspace on Eidolon, a test runner runs the filesystem suite.
Eidolon observes the launch and the publication of its report; the runner
asserts `produced`. Rename the report and publish another version. Ask
for "the report from the Eidolon filesystem tests I ran in the past week"
and show the chunk, the view, the route with both observed and asserted
evidence, and the coverage. Run the chunk with `lub` and show the same
result. Then ask the associative question from section 9 with one wrong
clue, and show the target found by the other two. Finally show a proposal
that compresses four failed phrasings into one function; approve it, rerun
a rejected phrase, and roll it back.

## 19. Acceptance tests

These are required beyond the stage gates. They are specified here, not
yet run.

| Test | Required outcome |
| --- | --- |
| Relationship index behind the filesystem | `scan` gives a coherent complete result; `report` ends `partial`; never a falsely complete result |
| Authority revoked during traversal | Ends `revoked`, naming the grant; no rows from it |
| Authority revoked before reopening a result | The ordinary operation refuses |
| Large Cartesian join | Refused by the runtime before materialising, from `esk` and from a script |
| Index over an otherwise reclaimable version | The version is reclaimed; the dependent index data is removed with it |
| Execution reads an unrelated object | Recorded as an observed read only; no causal relationship appears |
| Several routes through one event | One evidence set, not several |
| Malicious phrase substituted into a template | Remains a typed value; never becomes syntax |
| Template calls a function outside the subset indirectly | Refused by the verifier |
| Recorded selection after a restart | Re-resolved under current authority |
| Review agent sees a missing grant | Classified as an authority problem; proposes a grant request to its owner, not a rule |
| Historical replay after reclamation | Reports `unavailable` for that input; no fabricated rows; `audit` still shows the record |
| Two unrelated tasks with similar wording | No learned equivalence |
| `esk` and its shown chunk | Same logical result in `deterministic` mode |

### Additional tests in revision 3.1

| Test | Required outcome |
| --- | --- |
| One execution publishes in several generations | Every publication is attributable to it; no commit waits for another or for the execution's end |
| Publication and observation in separate domains | Recovery reconciles them by execution ID and receipt; until then `coverage` reports a `gap`; no atomic cross-domain commit is needed |
| Object opened but never read | Observed as `opened`, never `read` |
| Object mapped | Observed as `mapped`; no claim that its contents were consumed |
| Object deleted after the index watermark | Never appears as a current result |
| Index newer than a historical query's view | The historical result is correct, from historical lookup or authoritative records |
| Several clues share the target's identity record | Each clue's evidence remains counted |
| Several assertions derived from one claim | Counted once |
| Learning record whose chunk contains sensitive literals | The projection replaces them with placeholders |
| Source erased after being searched | Dependent audit excerpts are gone; the record that the query ran remains |
| Revocation after the last access, before delivery | Final validation removes the affected rows; status `revoked` |
| A certified function's dependency is replaced | The old certificate does not cover the new revision |
| A `ref` used after its query released the view | Revalidated: a fresh lease, the version and authority checked again |

### Benchmarks

Eventually, measure: observation storage overhead; publication overhead
with provenance enabled; traversal at increasing graph sizes; index
reconstruction after failure; retrieval quality with wrong or incomplete
clues; and the reduction in reformulations after approved learning. The
facility's usefulness depends as much on the quality of its associations
as on raw speed.

## 20. Agent memory through the same facility

The facility gives an agent most of what persistent, inspectable memory
needs, without a separate memory database:

| Memory function | Eidolon facility |
| --- | --- |
| Episodic | Execution and access observations |
| Semantic | Assertions and intrinsic relationships |
| Associative recall | Traversal and evidence aggregation |
| Temporal recall | Observed time, publication history, generations |
| Procedural | Reusable Lub functions in its library |
| Learning | Versioned, approved proposals |
| Forgetting | Retention and reclamation |
| Source monitoring | Provenance and routes |
| Uncertain recollection | Inferred relationships, marked as such |

An agent resuming work after a week asks discovery queries: what it was
working on, which changes it completed, which tests failed, what the user
rejected, which decisions superseded earlier ones. Answers come from
observations, assertions, accepted proposals and history, each with its
provenance, and some remain explicitly uncertain. The agent does not keep
a prose document that pretends to be its memory, and does not feed its
whole history back into a model.

User and agent recall share one infrastructure, with different grants,
retention policies and retrieval functions. **No separate agent-memory
store is built** until this one has been tried and found insufficient.

## 21. What Lub must provide

These are general language features that discovery needs. None is
specific to `esk`; each belongs in Lub's roadmap.

| Capability | Why discovery needs it |
| --- | --- |
| A structured syntax representation | Safe generation and inspection of queries (section 14.2) |
| Canonical source serialization | Shown chunks that are reproducible and editable |
| Immutable function revisions | Pinning and certification |
| Effect classification | Certified read-only functions, checked by the compiler |
| Runtime work accounting | Deterministic computational limits |
| Table cardinality accounting | Refusing uncontrolled expansion before it happens |
| Opaque comparable values | `ref` and `key` without exposing identities |
| Structured diagnostics | Classifying failures without parsing English messages |
| Resource lifetime management | Releasing cursors, leases and pins on every exit path |

## 22. Decisions to confirm

1. **`esk` is a Lub program over a public library;** equivalence with its
   shown chunk is tested.
2. **Results are Lub tables;** the only graph primitive is `follow`.
3. **Budgets in three layers:** the library for predictability, the Lub
   runtime and the broker for enforcement. Counts, never time, for
   reproducible results.
4. **Observed, asserted and inferred relationships are distinct;**
   assertion needs a per-type right and rights on both endpoints.
5. **Traversal sees only visible nodes and edges.**
6. **Derived data has dependent retention** and never extends the life of
   its source.
7. **Interpretation produces verified Lub syntax trees;** the query subset
   is enforced semantically.
8. **The review agent sees only a capability-filtered learning
   projection by default,** with literals, results and phrases behind
   explicit grants.
9. **Rewrites stay within one publication domain.**
10. **Queries run against a composite discovery view.** Indexes declare
    their capabilities and are never required for correctness; deltas
    apply invalidations; results are revalidated before delivery; source
    statuses report every shortfall.
11. **Discovery, resolution and authorization stay separate;** discovery
    never changes what ordinary resolution selects.
12. **Relationship records are EidolonFS objects** with stable execution
    identities. Lifecycle records commit as they happen; publication
    provenance commits with its publication within a domain; across
    domains, records link by durable identifiers and are reconciled, with
    gaps reported. Indexes are disposable projections.
13. **Discovery is never an independent source of truth** (invariant 8).
14. **Agents use the same facility for memory;** no separate store until
    this one proves insufficient.
15. **The Lub capabilities in section 21** are added to Lub's roadmap as
    general language features.

## 23. Subordinate specifications

The final review of revision 3.1 approved the architecture and assigned
the remaining questions to these specifications. Each entry records the
direction agreed in that review, so the specification starts from it.

### 23.1 Native observation and execution records

- **Execution identity and lifecycle records,** publication attribution
  and the access observation levels of section 4.3.
- **Observation policies for maintenance.** Records are EidolonFS
  objects, so indexing, housekeeping and reading earlier observations
  would otherwise produce a steady stream of observations about
  themselves. Maintenance executions follow explicit policies: activity
  consolidated per maintenance execution, selected internal accesses not
  observed, and only meaningful outcomes recorded. Security auditing, where
  required, has its own policy and is not weakened by these.
- **Decision records** as a standard record type from the start: subject,
  authorizing principal, scope, supporting evidence, disposition, and the
  earlier decision it supersedes. "Which decision is currently
  authoritative?" then becomes a query, not something a model infers from
  chronological prose. The record type serves project governance, agent
  coordination and configuration changes as well as discovery.

- **Connections (added 26 December 2026).** Once programs can be connected
  live ([live connections plan](live-connections-plan.md)), opening, closing
  and sending are observed operations like launch and publish, consolidated
  per connection and not per message. Two boundaries hold. The live graph
  of connections is read from the handles the system holds, as invariant 6
  requires of every projection. And the exposure state that decides whether
  a new connection is allowed belongs to enforcement: it is never read from
  discovery's catalogs or its disposable indexes (invariants 4 and 8).

- **Workspaces (added 26 December 2026).** A query made inside a
  [workspace](live-connections-plan.md#the-wall-between-workspaces) covers
  that workspace only, and does not reveal that a result exists behind the
  wall. A query made in the
  [meta workspace](live-connections-plan.md#the-meta-workspace), above the
  wall, may cover all of them.

### 23.2 Composite discovery views and resource accounting

- **Several domain roots.** Section 6.1's single `namespace_root` becomes
  a map of independently retained domain states, each with its root,
  lineage and index watermarks, plus a reconciliation revision. A view is
  a reproducible composite of those states with its reconciliation gaps
  named, not a globally simultaneous snapshot. This keeps the
  single-domain transaction model.
- **Logical and physical budgets** (amending the first layer of
  section 8). *Logical* budgets (traversal steps, candidate nodes,
  logical rows) are defined over the query's semantics, in the documented
  natural order of each source, and are the only budgets that can make a
  result `truncated`. They count the same whether a source uses an index
  or a scan, so a new or rebuilt index never changes a deterministic
  result, nor where truncation occurs. *Physical* budgets (bytes read,
  memory, runtime work, leases) protect the machine and other sandboxes;
  exhausting one gives `refused`, which is not part of the reproducible
  result. The same rule constrains Lub's lazy evaluation and fusion.
- **Revocation of indirect inputs** (amending section 6.4). An aggregate,
  join, ranking, count, exclusion or negative predicate can depend on
  records that are not returned. The initial contract is: if authority
  over **any input used to compute the result** is revoked before the
  final authorization point, the whole result is aborted as `revoked`.
  Removing only affected rows waits for reliable dependency tracking in
  Lub. The final authorization point is the moment `find.run` returns.
  Eidolon guarantees nothing about authority after it: data delivered to a
  sandbox, streamed or returned, cannot be recalled.

### 23.3 Graph identities, traversal and evidence ranking

- **Endpoints are semantic entities,** not the files describing them:

  | Kind | Example |
  | --- | --- |
  | Object | A document |
  | Object version | One revision of it |
  | Execution | One invocation of a compiler |
  | Principal | A user or agent |
  | Sandbox | A sandbox identity |
  | Transaction | A publication receipt |
  | Activity | A test run or development task |
  | Decision | An approved or rejected proposal (23.1) |

  Each has persistent representation as EidolonFS objects, but its
  identity is not the identity of those records: an execution with several
  lifecycle records is one execution. This is Eidolon's existing
  separation of identity from representation, applied to the graph.
- Structural evidence diversity, the bounded ranking procedure, and
  reliability and relevance as separate criteria (section 9).

### 23.4 Retention, history and learning projections

- Dependent retention, the audit table of section 13.3, and the two forms
  of history in section 14.3.
- **Graduated learning authority.** A fully structural projection cannot
  discover that a user says "the forge" for "the compiler". Learning
  access is therefore graduated:

  | Access | Lets the agent discover |
  | --- | --- |
  | Structural projection (default) | Repeated query shapes and reusable functions |
  | Opaque equality tokens | Repeated use of the same hidden term |
  | Selected vocabulary access | Specific synonyms and phrase patterns |
  | Scoped full history | Context-dependent interpretation improvements |

  Equality tokens are themselves a correlation channel: they are scoped to
  a domain and a period and are not comparable across scopes. With
  tokens, the agent can propose a structural change ("these two terms are
  used interchangeably") whose actual words are bound by an authorized
  service or shown directly to the user, so useful learning does not
  require full history access.

### 23.5 Lub syntax generation and effect certification

The capabilities of section 21, specified in Lub's own roadmap as general
language features: structured syntax and canonical serialization, immutable
function revisions, effect classification for certified read-only
functions, runtime work and cardinality accounting, opaque comparable
values, structured diagnostics and resource lifetimes.

### 23.6 Agent recall and adaptive interpretation

- **Agent recall comes before `esk`.** Agents use direct Lub queries to
  recover activity, decisions and project context. This tests the facility
  without natural-language interpretation in the way.
- Agents keep distinct the kinds of knowledge section 20 lists, so
  observed facts, the user's instructions, the agent's own suspicions,
  approved decisions and working procedures are never merged into one
  undifferentiated context. Recall retrieves the kind a task needs; a
  superseded decision is retrieved as superseded.
- `esk` interpretation, then adaptive learning, follow as in section 18.

### 23.7 Implementation order

This order replaces the stage sequence of section 18 where they differ;
section 18's gates still apply to the corresponding work. The first three
proceed in parallel where their dependencies allow, so Eidolon accumulates
provenance long before the full interface exists.

1. Native activity and observation contracts (23.1).
2. EidolonFS discovery foundations: ordered enumeration, retained domain
   views, version-aware references, dependent retention (23.2, 23.4).
3. Lub capabilities (23.5).
4. The public `find` library: deterministic sources, traversal, evidence
   aggregation, coverage reporting (23.2, 23.3).
5. Native agent recall through direct Lub queries (23.6).
6. `esk` interpretation: restrained vocabulary, temporal expressions,
   canonical query generation.
7. Adaptive learning: the review agent, governed proposals, learned
   functions, notification adapters (23.4).

