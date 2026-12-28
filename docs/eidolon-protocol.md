# The Eidolon protocol: design and plan

[Future systems plan](future-systems-plan.md) · [Agent interface (section 5)](future-systems-plan.md#5-an-interface-for-agents-l) · [Networking (section 9)](future-systems-plan.md#9-networking-l) · [Namespace design](eidolonfs-namespace-design.md) · [Lub integration](lub-design.md)

**Status: plan.** Nothing here is implemented. It records the decisions
taken on 7 December 2026 and sets out how to build the protocol, in
dependency order. It replaces the 9P adapter that section 5 used to plan.

The Eidolon protocol is the one way principals talk to each other: two
sandboxes on one machine, an agent on the host, or two Eidolon machines
on a network. It carries typed requests to capabilities, returns results
with durable receipts, and moves bulk data without copies the program can
see. It is built for the links that exist now, from a 1 GbE card to RDMA,
and it treats several machines as normal from the start.

## Contents

1. [Decisions](#decisions)
2. [Requirements](#requirements)
3. [Where it starts from](#where-it-starts-from)
4. [Architecture](#architecture)
5. [The message layer](#the-message-layer)
6. [Transports and tiers](#transports-and-tiers)
7. [Memory, zero-copy and isolation](#memory-zero-copy-and-isolation)
8. [Several machines](#several-machines)
9. [Security](#security)
10. [What is borrowed, and from where](#what-is-borrowed-and-from-where)
11. [How it is built](#how-it-is-built)
12. [Milestones](#milestones)
13. [Estimates](#estimates)
14. [Risks](#risks)
15. [Decisions still open](#decisions-still-open)

## Decisions

Agreed by Earnest on 7 December 2026:

1. **No 9P.** Nothing Eidolon must work with speaks it, and an adapter
   would constrain the native protocol for no benefit. Host tools reach
   Eidolon's files through the native protocol (milestone EP9).
2. **One native protocol** for every link, designed for today's physical
   networks rather than a single byte pipe.
3. **It must work on an ordinary 1 GbE card with no offloads.** Being
   usable comes before being fast. Every hardware feature is an optional
   upgrade with a software fallback that behaves the same.
4. **Inside the private network**, a light protocol: a Noise-authenticated
   reliable datagram transport over UDP. **Outside it**, the same messages
   are encapsulated in something more robust (QUIC or equivalent), and
   only at a boundary gateway.
5. **RDMA is in scope** as a per-connection upgrade for bulk data.
   Zero-copy is a system-wide invariant, stated in
   [Memory, zero-copy and isolation](#memory-zero-copy-and-isolation).
   *Left out of the plan for now (Earnest, later on 7 December 2026):*
   it would serve only links to a machine Eidolon treats as an extension
   of itself, and nothing near needs it. The buffer design that allows it
   stays. See [To review later](#to-review-later).
6. **Lub is the schema language from day one.** Messages are written as
   Lub systems-tier `struct`s.
7. **Several machines are core from the start,** not a later extension.
8. **Build order:** an executable reference model in Python, the real
   implementation in C written from the specification and tested against
   the model, and a Lub port later with both as checks.

Agreed by Earnest later on 7 December 2026, settling the plan's first
open decisions:

9. **A sandbox may span machines, and every object has one home
   machine.** A sandbox is a principal with a presence on any number of
   machines, running its code under each machine's core pool and budgets.
   An object stays on its home machine unless explicitly moved or copied.
   Every object reference carries its home.
   *Narrowed (Earnest, later on 7 December 2026):* a sandbox spans
   machines only onto a machine Eidolon treats as an extension of itself,
   one of the four roles in [the purpose page](purpose.md#other-machines).
   With a peer, a tool or a neighbour, a sandbox stays on one machine. See
   [To review later](#to-review-later).
10. **SR-IOV is an optimization, not a requirement.** The IOMMU and the
    network service isolate sandboxes on any card.
11. **After the local rings, virtio-vsock to the host comes first,** so
    agents and the local model stack on the host reach the full message
    layer before any IP stack exists. The reference model covers several
    machines from its first day, so the design does not wait for the
    network.
12. **A minimal UDP/IP stack of Eidolon's own** for the private network:
    Ethernet, ARP, IPv4, UDP, DHCP and basic ICMP, with IPv6 later. Its
    buffers are buffer capabilities. lwIP is ported only if outside
    services need TCP, in its own sandbox, away from the fabric.
13. **Congestion control starts as QUIC's (RFC 9002):** its loss
    detection and congestion window, used as written. A delay-based
    algorithm (Swift-like, as Falcon uses) is an upgrade alongside RDMA.
14. **Cryptography comes from Monocypher,** small and free of dependencies:
    X25519, ChaCha20-Poly1305 and BLAKE2b, so the handshake is
    `Noise_IK_25519_ChaChaPoly_BLAKE2b`. **Audit status (checked 7
    December 2026):** Cure53 audited version 3.1.1 in June 2020, and 3.1.2
    addressed its findings. The current 4.x line came after that audit and
    has not been audited again as a whole. Eidolon therefore uses the
    current 4.x release with three conditions: only the primitives named
    here, which the audit covered; nonces only from Noise's per-message
    counters, never chosen by callers, which removes the audit's
    nonce-misuse finding; and the Wycheproof and Noise test vectors run in
    CI against the exact copy vendored.
15. **Capability release depends on the trust zone.** Inside the private
    network: explicit release with reference counts, and a dead
    connection's imports dropped after a short grace deadline. At the
    gateway: leases that outside holders must renew. Persistent references
    are restored from object IDs either way. Revocation by the owner is
    separate and always possible.
16. **An unencrypted link is a relaxation, off by default.** Like every
    relaxation in Eidolon, it is a switch that defaults to off, settable
    system-wide or lower and inherited downward. Encryption stays on
    unless a specific link is marked trusted. RDMA over RoCEv2, which
    cannot encrypt, runs only on links with that relaxation on or on cards
    with PSP.
17. **Hardware order:** two Q35 machines on Earnest's desktop for EP0 to
    EP10; an Intel i225 or i226 card (the igc family) in each physical
    machine for EP11; a used pair of ConnectX-4 Lx cards with one direct
    cable for EP14. The desktop's onboard chip is a Realtek RTL8125
    2.5GbE (`10ec:8125`, checked 7 December 2026). Realtek does not
    publish full datasheets, so it is not the first real driver. It gets
    its own driver later, written from the open Linux (`r8169`) and BSD
    drivers, because many consumer boards carry it.
    *Set aside (Earnest, later on 7 December 2026):* hardware waits until
    he is quite confident in Eidolon, and will then mostly be small ARM
    boards. Until then every machine in every role is a virtual machine.
    The order above is redone when hardware is near.

## Requirements

**R1. Works on 1 GbE without offloads.** Every feature, including
receipts, capabilities, pipelining, cancellation and chunked transfer,
works on a plain card through the baseline transport.

**R2. Same meaning everywhere.** An operation behaves identically on
every link. Only latency, bandwidth and failure modes differ, and they
are visible as properties, never as different APIs.

**R3. Local calls obey remote rules.** Every call is asynchronous, may
fail partially and ends with a result or a receipt. Code correct on one
machine is then correct across machines, because the local path never
promised more.

**R4. At most once, provably.** Every operation with an effect has a
request ID chosen by the caller. Retrying with the same ID never repeats
the effect, and the receipt proves the outcome. This carries the existing
receipt rules ([M103 lineage](history/eidolonfs-lineage-m103.md)) onto the
network.

**R5. Authority only through capabilities.** A path, a name, an address,
a revision hash or an RDMA key is never authority. Resolution never adds
rights, as the [namespace design](eidolonfs-namespace-design.md) already
requires.

**R6. Programs never copy.** See
[Memory, zero-copy and isolation](#memory-zero-copy-and-isolation).

**R7. Accountable.** Every request is charged to a principal's budgets
(CPU, memory, pinned memory, network, broker operations) and recorded in
its audit trail.

**R8. No compatibility constraints yet.** Like everything else in
Eidolon, the protocol makes no compatibility commitments until Earnest
says so. Versioning exists so that later commitments are possible, not
because any exist now.

## Where it starts from

- **The broker protocol** (`shell/eid_ipc.h`): one request structure,
  `ei_request`, with 35 operations in one numbering, carried in a
  per-lane mailbox to the restartable resident broker. A lane's mailbox
  holds one request and the caller waits for its reply. Paths are a
  fixed 72-byte field (`EI_PATH`) for the whole path, although the
  namespace design allows a single name of 255 bytes.
- **What it already does better than 9P:** scoped capability handles,
  drafts that only the controller publishes, and durable receipts keyed
  by lineage and request ID, so a client whose reply was lost can fetch
  the receipt without a second mutation.
- **Memory groundwork:** the frame pool, the budget tree with delegated
  reservations ([M76](history/frame-delegation-m76.md)), read-only page loans that
  forbid writable maps and DMA pins while a frame is loaned
  ([M77](history/frame-loans-m77.md)), lease-backed NVMe and quarantine before
  reuse. Pin lifetime is an open item on the current roadmap.
- **Already decided elsewhere:** the TCP/IP stack runs in ring 3 as an F2
  program, network access is a capability (section 9), entropy exists
  (M98), and Lub isolates exchange messages and move buffer ownership
  explicitly.
- **Not yet present:** any network driver on x64, any transport, agent
  identity, the IOMMU and more than one CPU running services.

## Architecture

The protocol has three layers. Only the bottom one differs by link.

| Layer | What it does | Same on every link? |
| --- | --- | --- |
| **Messages** | Typed calls to capabilities, results, receipts, cancellation, promise pipelining, capability passing, versioned services | Yes |
| **Data** | Moving buffers by ownership, sharing immutable data, chunked transfer by content | Yes in meaning; zero-copy or one copy depending on the link |
| **Transport** | Delivering messages and data reliably and in the order the message layer requires | No |

**Uniform meaning, visible properties.** Programs see one API. Each
capability can also report the properties of the path behind it: latency
class, failure domain (which machine), trust boundary (private or
outside) and whether zero-copy is available. Ordinary code ignores them;
schedulers, budget policy and careful agents use them. Location is never
hidden, because hiding it is the mistake described in Waldo et al.,
*A Note on Distributed Computing* (1994).

**Where the parts run:**

- The **resident** owns frames, page tables, the IOMMU, pins and
  capability tables. It never parses network packets.
- The **network service** is a ring-3 F2 program holding the network
  device capability. It runs the IP stack, the private transport and the
  RDMA queues. It cannot mint capabilities; it asks the resident.
- The **gateway** is a separate sandbox at the edge of the private
  network. It terminates the outside encapsulation and re-sends requests
  inside, as a membrane (see [Security](#security)).
- **Programs** use a library that turns calls into messages on rings,
  whichever transport is behind them.

## The message layer

### Schemas in Lub

Messages are Lub systems-tier `struct`s, which have a fixed layout:
fields in declaration order, natural alignment, the System V layout rules,
zero-filled padding ([systems types](https://github.com/Earnest-Williams/lub/blob/main/docs/spec/systems-types.md#structs)).
The wire format *is* that layout, little-endian, so a message is never
serialized: it is the buffer.

M1 has no enums or unions, so a message's kind is a `u16` field and each
kind is its own struct. Variable-length data is never a pointer: it is an
`(offset, length)` pair into the message's trailing payload area.
Strings are UTF-8 bytes with a length. An illustrative header, to be
fixed in EP1:

```lua
struct Header
  length: u32        -- whole message, header included
  service: u16       -- which service's numbering `op` belongs to
  op: u16            -- operation within that service
  tag: u64           -- caller's tag, unique among its open requests
  target: u32        -- capability index in the connection's import table
  flags: u32
  request_id: [16]u8 -- idempotency key for operations with effects
  deadline_us: u64   -- remaining time, not a clock reading
end

struct Span
  offset: u32        -- from the start of the payload area
  length: u32
end
```

A small generator reads this subset of Lub syntax and writes the C
structures, the Python model's types and layout assertions for both
(EP1). Lub stays the single source of truth before a Lub compiler can
read it.

### Services and versions

Operations are grouped by service: files, directories, journal,
packages, launch, agents, discovery, and so on. Each service has its own
operation numbers and its own version, agreed when a capability to it is
first used. This replaces the single 35-entry numbering, which mixes
files, journals and packages.

### Capabilities on the wire

Following CapTP and Cap'n Proto, each connection has four tables: the
capabilities each side has exported to the other, those it has imported,
its outstanding questions (calls it made) and their answers. A capability
travels as an index into one of these tables, never as an address or a
secret.

- **Passing on:** a capability can be sent in a message, with the same or
  fewer rights.
- **Persistence:** a capability can be saved as a reference to a
  persistent object ID and restored later, which fits EidolonFS's object
  identity (Cap'n Proto's "SturdyRefs").
- **Three parties:** if A sends B a capability to something on C, B
  connects to C directly instead of relaying through A.
- **Release:** inside the private network, an importer tells the exporter
  when it drops a capability, and the exporter keeps a reference count.
  If a connection or machine fails, its imports are released after a
  short grace deadline (see [Several machines](#several-machines)).
  Capabilities held through the gateway are leases the holder must renew
  (decision 15).
- **Homes:** every object reference names the object's home machine
  (decision 9).

### Calls, pipelining and ordering

- Every call carries a tag. Many calls can be in flight on one
  connection, and answers return in any order.
- **Promise pipelining.** A call can target the *result* of a call still
  in flight. "Open, read, stat" costs one round trip.
- **Ordering.** Calls to the same capability are delivered in the order
  they were sent. When a promise resolves to a capability elsewhere,
  calls already sent through the promise are delivered before new direct
  calls (Cap'n Proto's embargoes).

### Receipts and retries

- An operation with an effect carries a 128-bit request ID chosen by the
  caller. The receipt is keyed by lineage and that ID, as now.
- A retry with the same ID returns the original receipt and never repeats
  the effect, whichever link or connection it arrives on.
- A lost reply, a dropped connection, a migrated address or a restarted
  broker all end the same way: the caller asks for the receipt.

### Cancellation

A caller may cancel a call by tag. The answer is exactly one of:

- **Cancelled:** the operation provably had no effect, because it never
  started or its draft was discarded; or
- **the normal result,** with its receipt, because the effect had already
  happened.

There is no third outcome. A cancelled call's request ID stays reserved,
so a later retry cannot apply it by mistake.

### Deadlines, priority and budgets

- A call carries its **remaining time** in microseconds, not a clock
  reading. Each hop subtracts the time it held the call. No shared clock
  between machines is needed.
- A call has a **priority class**: latency, throughput or background,
  matching the resource policy in section 5.
- **Flow control** is credit-based, per connection and per class, in both
  messages and bytes. Credits come from the sender's sandbox budgets.
  When credits run out, the caller waits or gets a budget refusal; the
  network is never the place where budgets are enforced first.

### Errors

Every failure is a typed result with a reason: refused (no right),
budget, deadline, cancelled, unreachable, version, malformed, or a
service's own error. A malformed message closes the connection; it never
reaches a service.

### Live connections between programs

The [live connections plan](live-connections-plan.md) lets a person or a
program connect one running job's output to another's input. Those
connections use this message layer and Lub's schemas, not a second format.
They ask four things of it beyond calls and replies, to be settled in the
EP0 review:

- **Standing streams.** A connection carries many items until it is closed.
  Three delivery presets are planned: *reliable* (the sender waits when the
  receiver is full), *observing* (the sender never waits, and the receiver
  is told how much it missed) and *latest value*. Credits give the first.
  The other two need a declared drop or replace rule, because an observer
  must never slow what it watches.
- **State when data is blocked.** A suspended, revoked or lost peer is
  reported even if no credits are left for data.
- **Opened by a third party.** Someone holding authority over both ends
  opens the connection; neither program needs to know the other.
- **Rechecked on reconnect.** A remote connection that returns has its
  authority checked again, not assumed from the last session.

The [local transport decision](live-connections-plan.md#local-transport-decided-28-december-2026)
starts with a bounded copied buffer and keeps it for reference tests and
fallback. Choose once at open. EP4 rings become the local default after
contract parity, EP4 validation and a measured performance gain.
Both transports follow the [retention policy](provenance-retention.md).
Record exposure when data first becomes accessible. For a readable ring
this can precede dequeue. Preserve restrictions while items wait and
recheck authority before exposing them.

The table below describes the target architecture.

## Transports and tiers

| Link | Baseline (required) | Upgrade (optional) |
| --- | --- | --- |
| Same machine, between sandboxes | Shared-memory submission and completion rings, one pair per core per sandbox, as in NVMe and io_uring | None needed |
| Host and guest | virtio-vsock carrying the same rings' messages | None needed |
| Private network | The private transport: reliable datagrams over UDP, Noise-authenticated, on any card | RDMA for bulk data (RoCEv2, later UET-class hardware) |
| Outside the private network | QUIC (or equivalent) at the gateway, carrying the same messages | None |

### The private transport

A reliable datagram protocol over UDP, the shape WireGuard runs on:

- Noise handshake and transport encryption (see [Security](#security)).
- Connections survive a change of address, as WireGuard's do.
- Per-message acknowledgement with selective retransmission. Loss of one
  datagram never forces resending the ones after it.
- Message boundaries are preserved. Ordering is per capability, not per
  connection, so unrelated calls never wait for each other's
  retransmissions.
- Congestion control from the start: RFC 9002's loss detection and
  congestion window, used as written (decision 13).
- Path MTU discovery, with 1,280-byte datagrams always safe.

### RDMA as an upgrade

- Two machines that both have RDMA-capable cards negotiate it per
  connection, for bulk data only. Control messages stay on the private
  transport.
- **Control is two-sided, bulk is one-sided.** Every request that carries
  authority is a send the receiving network service sees. One-sided RDMA
  reads and writes happen only inside memory windows bound to one
  connection and one buffer capability.
- An RDMA key is a short-lived handle issued behind a capability and
  invalidated on revocation. It is never authority (R5).
- Software RoCEv2 over virtio-net lets the RDMA path be developed and
  tested on Q35 before any RDMA hardware exists (EP10).

### The gateway

The gateway terminates QUIC from outside and re-originates each request
on the private transport. It is the only place outside traffic enters,
and no outside peer ever reaches RDMA.

## Memory, zero-copy and isolation

### The invariant

> **Programs never copy.** The system copies at most once, inside the
> network service, where a link cannot place data directly in the
> receiver's memory.

A 1 GbE card receives roughly 1,500-byte packets into its own ring, so the
network service copies each payload once into the receiver's buffer. At
about 125 MB/s that costs very little CPU. With RDMA, the copy disappears.
Programs see the same API either way.

### Buffers

1. **Move what is mutable.** A mutable buffer has exactly one owner at a
   time. Sending it moves ownership: locally a page remap, remotely an
   RDMA write into a receive pool the receiver owns, or the network
   service's one copy.
2. **Share only what is immutable.** Sealed drafts and content-addressed
   chunks never change, so they can be shared, sent and deduplicated
   freely. A loaned frame cannot be written or pinned for DMA while
   loaned, as [M77](history/frame-loans-m77.md) already enforces.
3. **One buffer capability.** A buffer capability names frames, rights,
   an owner, and its loan and pin state. The same object covers a CPU
   mapping, a device's DMA and a remote peer's RDMA registration, with
   one set of accounts in the budget tree. A loan never moves the charge;
   a transfer does. A remote peer is one more kind of borrower.
4. **Pinned memory is its own budget.** DMA and RDMA need pinned frames,
   and registering memory with a card is expensive. Each sandbox keeps
   long-lived registered buffer pools under a hard cap, as io_uring's
   registered buffers do. Pinned memory is never lent, as section 5
   already decides.
5. **No pointers on the wire.** Machines exchange object IDs and
   `(buffer capability, offset, length)`, never addresses.
6. **Each sandbox keeps its own address space.** A single address space
   across machines is rejected, as it already was for one machine (the
   IBM i row of the influences table).

### Isolation: four boundaries, one principal

For a sandbox or agent, these are the same principal, created and revoked
together:

| Boundary | Enforced by |
| --- | --- |
| Address space | Its page tables |
| Device access | Its IOMMU domain |
| Remote access | Its RDMA protection domain and memory windows |
| Resources | Its account in the budget tree |

- No sandbox creates RDMA queues or registers memory itself; it asks the
  resident or the network service with a capability.
- Where a card supports SR-IOV, a sandbox can have its own virtual
  function, isolated in hardware, so its data path skips the network
  service without skipping protection. This is an optimization, never a
  requirement (decision 10).
- **Revocation waits for the hardware:** invalidate the memory window,
  unmap and flush the IOMMU, wait for transfers in flight to complete,
  then scrub the frames. The frame model's quarantine step is where this
  happens.
- **The IOMMU comes before any device writes directly into a sandbox's
  memory.** Zero-copy receive and RDMA wait for section 8's IOMMU
  milestones.

## Several machines

- **A machine is a failure domain.** Receipts and lineage already cover
  lost replies. They must also cover a machine vanishing mid-operation:
  receipts are keyed by principal and lineage, never by machine, and a
  caller resolves an unknown outcome by asking for the receipt once the
  machine or its replica answers.
- **No shared memory that stays consistent between machines.** Memory
  moves between machines only by transfer.
- **A sandbox may span machines; each object has one home** (decision 9).
  Core pools stay per machine, and a sandbox's budgets are enforced on
  each machine where it has a presence. Moving or copying an object to
  another machine is an explicit operation with a receipt.
- **Capabilities held across a failure** are released by the exporter
  after a deadline, and the importer sees "unreachable" until it
  reconnects and restores them from persistent references.
- **Identity:** each machine has a long-term Noise key. Principals are
  named independently of machines, so a principal's receipts and grants
  survive moving between machines.

## Security

- **On one machine:** the kernel's isolation is the protection; no
  cryptography is spent on local rings.
- **On the private network:** Noise handshakes with each machine's
  long-term key (`Noise_IK_25519_ChaChaPoly_BLAKE2b`), and transport
  encryption in software from Monocypher (decision 14). At 1 GbE this
  costs little: software ChaCha20-Poly1305 runs well above the link's
  125 MB/s on one core. Turning encryption off for a physically trusted
  link is a relaxation that defaults to off, set per link (decision 16).
- **Encryption on the card** is an upgrade: the Noise handshake installs
  PSP keys on cards that support it (ConnectX-7 and newer in NVIDIA's
  line). PSP prescribes no handshake, which is what makes this fit.
- **RDMA traffic is not encrypted by RoCEv2.** It runs only on links that
  are physically trusted or encrypted by the card.
- **The gateway is a membrane.** Every capability that crosses it is
  reissued with the same or fewer rights, recorded, and revoked when the
  outside session ends. Nothing outside holds an inside capability, and
  nothing outside reaches RDMA.
- **Parsers are hostile-input code.** Every message parser is fuzzed, and
  layout is checked before any field is read.
- **No cryptography written in-house.** Only audited libraries, used
  through their safest interfaces.

## What is borrowed, and from where

| Layer | Borrowed from | What is taken |
| --- | --- | --- |
| Capabilities, pipelining, three parties | Cap'n Proto RPC and CapTP (the E language) | The four tables, promise pipelining, embargoes, persistent references, three-party handoff, its levels as a staging plan |
| Handles in an OS with a schema language | Fuchsia's Zircon channels and FIDL | Rights that shrink as handles are passed on; versioning services separately |
| Private-link identity and encryption | WireGuard and the Noise framework | The handshake, key rotation, surviving address changes |
| Encryption on the card | Google's PSP | Keys derived on the card from a device key; a handshake above it |
| Reliable RDMA transport | Ultra Ethernet Transport (UEC 1.0) and Google's Falcon | Selective retransmission instead of go-back-N; the push and pull split for control and bulk; libfabric as the shape of the API |
| Local queues | NVMe, io_uring, virtio | Paired submission and completion rings per core; registered buffers |
| Chunked transfer | casync, git's pack negotiation, IPFS Bitswap | Agreeing which chunks are missing, then sending only those |
| Simulation testing | FoundationDB | Many machines in one deterministic process, replayable from a seed |

The UEC specification is published under CC BY-ND 4.0. Eidolon's
documents refer to its sections; they do not adapt its text.

## How it is built

### Four artefacts

1. **The specification** (this document, then `docs/protocol/`): messages
   in Lub syntax, state machines, receipt and cancellation rules.
2. **The reference model** in Python, under `tools/protocol/`. It
   implements the message and data layers and a simulated transport, not
   the real network.
3. **The C implementation** in Eidolon: the resident's capability and
   buffer work, the rings, the network service, the private transport and
   drivers.
4. **The Lub port,** later, when Lub can host it.

### The reference model

- **Deterministic simulation.** Many simulated machines in one process,
  with one seeded scheduler that injects loss, reordering, duplication,
  partitions, crashes and restarts. Every failure replays exactly from its
  seed. No `asyncio` and no threads.
- **Property tests** (Hypothesis) on the invariants: at most one effect
  per request ID, provable by receipt; cancellation has exactly two
  outcomes; a capability never gains rights by being passed or by
  crossing the gateway; pipelined calls keep their order; budgets are
  never exceeded.
- **Traces.** The model writes every scenario as a trace of messages and
  outcomes. The C implementation replays the same scenarios, and both
  must agree.
- Typing and style follow the project's Python rules: strict `mypy`, full
  annotations, `black`. The environment uses `sdc` as `AGENTS.md`
  describes.

### State machines

The connection, cancellation, embargo and receipt state machines are
specified in TLA+ and model-checked before the transport and the C
runtime are written (EP2). They are small, and they are where design
errors hide.

### The C implementation

- Written from the specification, not translated from the Python, so a
  misreading shows up as a disagreement instead of being copied.
- Parsers fuzzed from the first commit. Sanitizers in host builds.
- Every C test that has a model counterpart is checked against the
  model's trace.

### The Lub port

Once Lub's systems tier can host it, the protocol is ported to Lub and
checked against both the C and the Python. Neither is retired while the
other is in use: they are independent oracles, as `lub0_model.py` is for
the Lub seed.

### Keeping LLM error rates down

Expect thousands of first-draft bugs, most caught at once; tens to
hundreds that slip past tests; and dozens of design errors in the
specification. The controls, in order of value:

1. Independent oracles and differential tests (the model, its traces).
2. Checking every claim against the real code, not the documents.
3. Separate agents reviewing each other's work against this plan.
4. Model-checked state machines and fuzzed parsers.
5. Audited libraries for all cryptography.

## Milestones

Each milestone names its owner area and what makes it done. "Model" is the
Python reference model; "Q35" means verified in QEMU.

**EP0. Specification review (S).** This plan and the first schemas are
reviewed against the namespace design, the receipt rules and the agent
interface. The decisions EP1 needs (9, 15 and 16) are settled. *Done
when* Earnest has approved the reviewed schemas.

**EP1. Schemas and generator (M).** The header, the error results and the
first services (files and directories, matching today's broker
operations) are written in Lub syntax. A generator writes C structures,
Python types and layout assertions. *Done when* both sides compile, the
assertions pass, and a message built in Python is byte-identical to the
same message built in C. This also removes the 72-byte path limit: names
up to the namespace design's 255 bytes, any number of components.

**EP2. State machines (M).** TLA+ specifications of connections,
cancellation, embargoes, receipts and capability release, model-checked
for the invariants above with at least three machines and message loss.
*Done when* the model checker finds no violation and each invariant has a
deliberately broken variant it does catch.

**EP3. Reference model (L).** The Python model of the message and data
layers over the simulated network, with property tests and trace output.
*Done when* thousands of seeded runs with faults pass every invariant, a
seeded failure replays exactly, and the model reproduces today's broker
behaviour for the file and directory operations.

**EP4. Local rings and buffer capabilities (L).** In the resident:
submission and completion rings per core and sandbox, buffer
capabilities generalizing M77's loans to many frames, pins with
lifetimes, transfer by remap. The broker moves onto rings. *Done when* on
Q35 two sandboxes exchange messages and transfer buffers with no copy,
budgets are charged correctly, revocation waits for outstanding use, and
the model's local traces replay against the C.

**EP5. Message runtime in C (L).** Capability tables, tags, pipelining,
embargoes, cancellation, receipts and release, on the local rings. *Done
when* the model's scenarios for one machine pass against the C,
including cancellation races and broker restarts.

**EP6. virtio-net and the network service (M).** An interrupt-driven
virtio-net driver and a ring-3 network service with IPv4, ARP, DHCP and
UDP, written as Eidolon's own minimal stack (decision 12). *Done
when* two Q35 machines exchange UDP datagrams, and a sandbox without a
network grant is refused.

**EP7. The private transport (L).** Reliable datagrams over UDP with
Noise, selective retransmission, congestion control, credits and path MTU
discovery. *Done when* two Q35 machines run the model's multi-machine
scenarios over it, with loss, reordering and partitions injected between
them, and every outcome matches the model.

**EP8. Several machines (M).** Machine failure, capability release by
deadline, restoring persistent references, three-party handoff. *Done
when* a machine killed mid-operation leaves every caller able to settle
each outcome by receipt, and three machines complete a handoff.

**EP9. Host tools and agents (M).** A small host-side client speaks the
protocol over virtio-vsock. It lists and reads files in a granted
directory; its writes become drafts that only the controller publishes;
anything outside the grant is refused. This replaces section 5's 9P
endpoint. *Done when* those three cases pass from Linux on the host.

**EP10. Chunked transfer (M).** Content-addressed chunks (SHA-256, as in
the [M69 chunking study](history/efs-chunking-study-m69.md)) with a missing-chunk
negotiation. *Done when* syncing a large file after a small edit sends
only the changed chunks, on both transports.

**EP11. A real card (M). Waits for hardware (decision 17).** A driver for an Intel 1 GbE or 2.5 GbE card
(the e1000e or igc families, which have published datasheets). *Done
when* two physical machines pass EP7's and EP8's tests.

**EP12. IOMMU prerequisites (L).** Section 8's VT-d and AMD-Vi
milestones, with DMA mapped per device and per sandbox. *Done when* a
deliberately stray DMA is blocked and revocation flushes before reuse.

**EP13. Software RoCE (M). Parked (decision 5).** RoCEv2 in software over virtio-net, memory
windows tied to buffer capabilities, one-sided transfers for bulk data.
*Done when* bulk transfers between two Q35 machines use RDMA semantics,
and a revoked window refuses access before its frames are scrubbed.

**EP14. RDMA hardware (L). Parked (decision 5).** A ConnectX-4 Lx class driver (mlx5).
*Done when* two physical machines pass EP13's tests on the cards.

**EP15. Gateway (M).** QUIC at the edge, as a membrane. *Done when* an
outside client completes calls through it, receives only reissued
capabilities, loses them all when its session ends, and cannot reach
RDMA.

**EP16. Lub port (L).** When Lub can host it. *Done when* the Lub
implementation agrees with both the C and the model on every trace.

**Order:** EP0 → EP1 → EP2 and EP3 together → EP4 → EP5 → EP9 (host
agents over virtio-vsock, decision 11) → EP6 → EP7 → EP8, with EP10 after
EP7. EP11 can follow EP7 at any point. EP12 must precede EP13 and EP14.
EP15 needs EP7. EP16 waits for Lub.

**Usable baseline:** EP0 to EP11. That is a working multi-machine Eidolon
on ordinary cards.

## Estimates

Hours for one experienced systems engineer, including tests, assuming the
roadmap's groundwork (Lub M1, several CPUs, pin lifetime) exists. They are
deliberately conservative; the upper ends include unknowns.

| Milestones | Hours |
| --- | --- |
| EP0–EP1: specification, schemas, generator | 300–600 |
| EP2–EP3: state machines and reference model | 400–800 |
| EP4: rings and buffer capabilities | 300–600 |
| EP5: message runtime in C | 500–1,000 |
| EP6: virtio-net and network service | 230–550 |
| EP7: private transport, with Noise | 400–800 |
| EP8: several machines | 150–300 |
| EP9–EP10: host tools, chunked transfer | 250–500 |
| EP11: real 1 GbE or 2.5 GbE card | 150–300 |
| Test infrastructure across all of the above | 300–600 |
| **Usable baseline (EP0–EP11)** | **about 3,000–6,000** |
| EP12: IOMMU | 400–800 |
| EP13–EP14: software RoCE and RDMA hardware | 1,100–2,400 |
| EP15: gateway | 300–600 |
| **Everything except the Lub port** | **about 4,800–9,900** |

With agents implementing, calendar time shrinks; review and decisions
then set the pace, at something like 10–20% of these hours.

## Risks

- **The message runtime is the hardest part.** Cap'n Proto's authors
  describe its RPC as surprisingly complicated. Mitigation: EP2's model
  checking and EP3's simulation before any C.
- **Transports look finished long before they are.** Mitigation: fault
  injection from EP7's first day, and the model as judge.
- **Zero-copy without an IOMMU is unsafe.** Mitigation: EP12 gates every
  path where a device writes directly into a sandbox.
- **Design drift between the model and the C.** Mitigation: traces from
  every model scenario are replayed against the C in CI.
- **Hardware drivers are large.** Mitigation: virtio first, then the
  best-documented cards (Intel), and RDMA hardware last.
- **Approval fatigue for agents** (section 5's existing risk) grows with
  remote agents. Mitigation: budgets and drafts limit what an agent can
  do without approval; open decision 1 in section 5.

## Decisions still open

The nine decisions this plan first listed were settled on 7 December
2026; they are [decisions 9 to 17](#decisions). The two checks that
followed are done: Monocypher's audit status is recorded under decision
14, and the desktop's network chip under decision 17. Nothing is open.

New open questions are added here as the work raises them.

### To review later

Earnest set these aside on 7 December 2026 and asked that they be looked
at again, not dropped:

- **A sandbox that spans machines** beyond extensions (decision 9). The
  idea came from wanting a Plan 9-like view in which everything attached
  to the main machine appears as part of it.
- **RDMA** (decision 5, EP13 and EP14), which followed from that idea.
- **The hardware order** (decision 17, EP11), once Eidolon is trusted
  enough to leave virtual machines.

A workload that would bring the first two back: a model too large for one
machine, such as the 1 TB case on [the purpose page](purpose.md#size).

Also open since the [review of 7 December 2026](review-2026-12-07.md):
the protocol has no design for the *tool* and *neighbour* roles, and its
first agent milestone (EP9) comes after the runtime, while the purpose
needs a line from inside Eidolon to a model first.
