# Eidolon — Live Workspace Graph Architecture

**Status:** Architectural proposal, revised 25 December 2026  
**Scope:** Workspaces, composition of programs, application interoperability, human and agent interaction, execution budgets, authority and observability  
**Sources:** The original Ratspace discussion, three adversarial workspace-graph reviews, an independent-context review of Revision 3, and Earnest's subsequent architectural decisions.
**Revision:** 4.1 — Revision 4 architectural baseline, with an editorial clarification of its relationship to the existing roadmap. Amended 26 December 2026: *workspace* and *graph* now mean different things, and authority follows Earnest's switch rules.

This is an architectural proposal, not an implementation specification or a claim that the features already exist. Part I identifies intended architectural principles; Part II illustrates their consequences; Part III records candidate implementation choices, recommended defaults and open questions separately. Ratspace is an inspiration, not a limit.

### Relationship to the existing roadmap

This proposal defines a long-term architectural direction. It does not supersede Eidolon's purpose, existing implementation roadmap or proof-of-concept milestones. Existing development should continue, with the architectural principles informing interface and infrastructure decisions where relevant. Functionality specific to this plan should be introduced when its dependencies are sufficiently mature and its implementation serves an independently useful purpose.

## Decisions explicitly made by Earnest

- A desktop is a visual representation that a person or program builds; it lives in a pane. Desktop and command line share the same underlying environment.
- Streams, discrete data and other supported objects may move between panes. Ratspace is inspiration, not a limit.
- Connections may cross sandboxes only when opened by an authorised party outside; an inside job may request an opening only through an explicitly created, initially narrow, non-default request trigger. This condition follows the effect of the request, irrespective of request type: any request to extend authority outside a sandbox requires an expressly granted trigger covering that effect.
- An agent may not create a graph that outlives it without approval, unless an explicit per-sandbox relaxation permits this.
- Circular graphs are permitted from the start; bound their lifetime, resource consumption and explosive growth rather than prohibiting their topology.
- **The operating system and its fundamental workspace facilities must work without agents. An agent is an optional tool, not an intrinsic constituent of any facility.**
- Every chain of graph ownership terminates at an accountable human principal. Owner loss suspends dependent graphs where their continuing authority is no longer valid, pending authorised adoption.
- Executable provenance is enforced at mediated execution/promotion boundaries; arbitrary evaluation of received data inside an already-running program is constrained by that program's capabilities and cooperating runtime, not by an assumed universal code/data distinction.
- Unclassified information does not acquire unrestricted machine-wide or external access. Origin, domain and existing authority continue to govern it.
- Suspension and provenance retention are bounded; connection neighbours must be informed of relevant lifecycle changes and follow their declared contracts.
- Recognise computational, authority/ownership and presentation topologies as distinct relationships, with a historical dimension across them; their different invariants must not be conflated.
- One job may participate in several graphs without becoming multiply owned or implicitly subject to every graph's lifecycle controls.
- Graph reconfiguration must never make an unauthorised intermediate topology operative.
- **A workspace is a layer between the login and the terminals or panes** (26 December 2026). A user logs in once and may have any number of workspaces. Each can have its own environment and holds everything open in it, a desktop included. It is like a virtual desktop that covers the terminals and everything else, not only the screen. Workspaces are walled off from each other like the two sides of a "Chinese wall". A **meta workspace** sits above them: it sees them all, and nothing in it leaks down.
- **Everything is a switch** (26 December 2026). The main agent starts very restricted and gains authority as Earnest comes to trust it, but nothing may prevent giving it full authority on day one. Being able to act and having to ask first are separate: an agent with nearly complete power may still have a switch that requires permission to act.
- **Anything done to the system can be undone** (26 December 2026). What has already been sent outside it cannot be called back.

The agreed starting policy for exhausted budgets is suspension and notification where supported, followed by bounded retention and explicit expiry, rather than indefinite resource retention. Specific retention periods, mechanisms and actions are implementation choices; see Part III.

Other principles in Part I are proposed architectural consequences of the discussion. Recommended defaults and engineering approaches in Part III are not individually approved decisions unless explicitly identified as such.

# Part I — Architectural principles

## 1. Vision

Eidolon is an environment in which humans, programs and agents can dynamically compose functionality, control how that functionality is observed and manipulated, and preserve the resulting arrangements as reusable parts of the operating system.

A graph is a persistent, live, programmable set of connected jobs, services, applications, components, data and agents. It describes the topology of computation, information and authority. A [workspace](#workspaces) is the place a person or agent works in; it may hold several graphs, or none.

The graphical desktop is one possible view of that graph. A shell, textual dashboard, remote interface and agent-facing representation are other views. No graphical desktop is fundamental to the environment, and no distinction between desktop and command line requires a separate underlying architecture.

The intended experience combines Scratch-style visual composition, Unix-style interoperability, ComfyUI-style node graphs and arbitrary supported programming languages. Agents may also participate, but are optional.

### Agent independence

All fundamental facilities — graph creation, inspection and editing; job control; data transfer and transformation; presentation, observation, interaction and security; requests and approvals; resource accounting; persistence, recovery and replay — must be usable and enforceable without any AI or model service. A human, ordinary program, script or deterministic service can operate the underlying interfaces. No resident agent, model inference, AI-generated classification or AI judgment is necessary to boot, administer, secure or operate the system. The user must have a direct non-AI path for every fundamental operation.

A particular user-created workflow may deliberately depend on an agent or model; failure or absence of that optional node affects that workflow according to its declared failure policy, not the availability of the underlying operating-system facilities. An agent has no inherent authority merely because it is an agent.

Eidolon may be designed to support a persistent personal agent as an important use case without depending on one. A resident agent may exercise control delegated by a human, but does not constitute the system's authority or a necessary infrastructure component. Distinguish purpose (enabling humans and persistent AI colleagues to work together), architecture (a fully functional agent-independent operating system) and deployment (a specific installation may routinely delegate extensive authority to a resident agent). This distinction preserves the original vision without making it a correctness or availability dependency. It should also govern the project's purpose and other architecture documents; this proposal does not amend those documents.

**Application composition is an operating-system primitive.**

## 2. Fundamental objects

| Object | Responsibility |
|---|---|
| Job | Running computation: identity, execution, lifetime, state, budgets and authority. |
| Component | A reusable processing, interaction or presentation unit; it may be instantiated as a job. |
| Port | A named, discoverable endpoint with a declared data or operation contract. |
| Connection | A live, individually authorised relationship between endpoints, with transfer, delivery and policy semantics. |
| View | A graphical, textual or agent-facing representation of an object or graph. |
| Pane | A placement or presentation of a view; not necessarily the owner of the underlying computation. |
| Graph | A set of connected jobs, with configuration, presentation and history. |
| Workspace | One of several places a user works in under one login: a base environment and everything open in it. |
| Graph definition | A portable description of intended components, relationships, policies and views. |
| Owner | An accountable principal with explicit authority over the graph's lifecycle, policy and funding; not necessarily its creator or a running job. Every ownership chain terminates at a human principal. |
| Execution envelope | A bounded, attributable grant of resources and lifetime for a job, graph or supported subordinate activity. |

Logical object identities must be distinguishable from the particular instances presently executing. A job may have multiple views and independent observers.

Distinguish three related representations:

- **Intended graph:** what the user wants to exist, including failed, absent or inactive nodes.
- **Live graph:** what actually exists and is authorised now.
- **Historical graph:** previous relationships, events and execution records, insofar as recording is permitted.

They must not be conflated. The exact storage and projection model remains an implementation choice.

### Workspaces

A user logs in once and may have one workspace or many. A workspace has a base environment and holds everything open there: terminals, running programs, graphs, panes, and a desktop or none. For example, an "Eidolon" workspace might hold a desktop, three terminals and a running build, while "writing" holds one terminal.

- **Leaving is not closing.** Jobs in a workspace continue, within their budgets, when the user switches to another. The user can return to it, from another machine too.
- **A workspace is not a grant.** What a job may do comes from its sandbox, its grants and the switches that apply to it. The wall below can only take reach away.
- **Agents have workspaces too.** An authorised user can look into them.

#### The wall between workspaces

Workspaces are walled off from each other as the two sides of an information barrier (a "Chinese wall") are in a law firm: what one side knows does not reach the other, while someone above both can see each. The user is above the wall, in the [meta workspace](#the-meta-workspace). Everything running inside a workspace is on one side of it.

That the wall exists is Earnest's decision, and so are the meta workspace and the rule for opening a project in two workspaces. The rest are proposed consequences. Each is a default, and each has a [switch](#authority-is-set-by-switches):

| What | By default | To open it |
|---|---|---|
| Seeing the other side | A job cannot list, find or read anything in another workspace, or learn from a search or an error that it exists. | The user can look into and search all of them. |
| Jobs and graphs | Each belongs to one workspace. | The user, being outside both, opens a connection or makes a one-off send across. |
| Base environment | Each workspace has its own [home sandbox](sandbox-homes.md) as its base. Tools may be lent to several without lending the files made with them. | The user lets two workspaces share a base, which removes the wall for everything in it. |
| Projects | A project folder belongs to the workspace it was set up in, even while closed, because files written by one side and later read by the other would pass through the wall. | The user deliberately opens the project in a second workspace, or moves it there. The system first checks that they realise it is already in use in the other one. The wall is then open for that project only. |
| Clipboard | Each workspace has its own. | The user picks an item from the [meta clipboard](#the-meta-workspace) and pastes it; this counts as a one-off send of that item. |
| System services | A service such as storage or a model may serve both sides, but must not carry one side's information to the other. | Not applicable: this is a requirement on the service. |
| Agents | An agent works in one workspace at a time and keeps a separate memory and model context for each. This is the default Claude proposed, not a decision of Earnest's. | The user puts the agent in the meta workspace. |

That check is for the person, not for the programs around them. It is a system-owned prompt, naming the other workspace, that nothing in either workspace can read, imitate or answer. A program that tries to open the project itself is told only that it is not available, exactly as if it did not exist.

Every opening is recorded and can be closed again. Closing one does not recall what has already crossed. The wall covers what the system mediates; it does not claim to hide timing or load on shared hardware.

#### The meta workspace

The meta workspace is the place above the wall (Earnest, 26 December 2026). It sees every workspace, and nothing in it leaks down into one. His example is a *meta clipboard*: a key combination such as Ctrl+Shift+Alt+P opens a view of everything on all the clipboards, sorted into categories. The keys are only an example.

These are its proposed consequences:

- **Looking down is silent.** A program in a workspace cannot tell that it is being looked at, or learn from the meta workspace that another workspace exists.
- **Carrying something down is a deliberate act.** Picking an item from the meta clipboard and pasting it into a workspace carries that one item across, and is recorded. Nothing else goes with it.
- **The system owns the way in.** No program in a workspace can receive, block or imitate the key combination or the view it opens, as with approval prompts.
- **Few things run there.** Anything in the meta workspace can see everything, so it holds the system's own views and only what the user puts there.
- **Seeing and handing down are separate switches.** An agent placed there can see across workspaces. Handing something down to one of them, including in the instructions it gives a job there, needs its own permission.

*Workspace* in the existing storage documents and commands is something else: a private [copy-on-write view of a directory](history/native-workspaces-m105.md).

### Distinct graph topologies

A graph brings together different kinds of relationships over potentially shared identities. Their invariants are not interchangeable:

| Topology | Relationships | Architectural constraint |
|---|---|---|
| Computational | Jobs, ports, channels, transforms, feedback and participation | Arbitrary supported topology, including cycles, subject to authority and execution budgets. |
| Authority and ownership | Principals, lifecycle responsibility, capability delegation, funding and resource obligations | Ownership chains terminate at an accountable human; delegation cannot manufacture authority or evade funding limits. |
| Presentation | Views, panes, layouts, containment and focus | Visual containment cannot recursively contain itself; presentation does not imply observation or interaction rights. |
| Historical | Recorded or reconstructable changes to objects, connections, authority, exposure and presentation | Subject to retention, current access authority, provenance and replay limitations. |

These are conceptual topologies, not a requirement for separate databases, graph engines or security models. They may share identities, be projected from existing authoritative objects and appear together in an authorised graph inspector. Intended, live and historical state are distinct temporal/state representations; the first three topologies may each have intended and live projections and a recorded history.

### Shared job participation

A running job or service may participate in multiple graphs simultaneously. Participation is not ownership, control, unrestricted observation or an independent allowance to consume resources. A graph may contain references to shared services and views of jobs that it neither owns nor may suspend. A graph's connection and membership grants must be independently scoped, and resource expenditure must remain attributable without multiplying underlying execution, budgets or authority. The authoritative job identity and ownership remain distinct from all references to it. The system must support ordinary independent use of shared services without requiring one copy of the service per graph.

## 3. A desktop is something you build

A desktop is a component whose view arranges other views. It lives in a pane like other components. A shell can launch a desktop, a desktop can contain a shell, and desktops may be nested or absent entirely.

A graphical desktop, terminal, serial display or remote display is not a separate source of authority. Presentation endpoints attach views subject to applicable capabilities. A view can be hidden, detached or closed without necessarily stopping the underlying job; its lifetime is separately governed.

Every substantive graph operation available through graphical manipulation must also have an equivalent non-graphical operation. Dragging a connection and issuing a command express the same underlying action.

Presentation authority is not observation authority. An ordinary compositor or desktop component may have permission to place, size, hide or focus views without receiving their contents. Arranging is not reading.

Input authority is distinct: input delivered to a focused view need not be routed through or observable by the arranging component. Focus changes, placement, overlays and synthetic input have security consequences and must be governed separately. Privileged approval prompts and their responses require a trusted system-owned presentation/input path; an ordinary component must not be able to impersonate or intercept a privileged confirmation. This guarantee applies locally and remotely: a remote supervisory endpoint must authenticate the authority, bind the response to the actual request and protect its trusted presentation and response path. Ordinary remote desktop or terminal transport alone does not establish approval authority. Local and remote supervision must work directly without an agent.

A view hierarchy must not recursively contain itself. This is a containment invariant, not a restriction on circular computational or dataflow graphs.

## 4. Universal application interoperability

Traditional desktops standardise operations such as closing, moving and resizing windows. Eidolon should extend the common vocabulary to connecting, observing, transforming, filtering, recording, triggering, interacting, replaying and forking where supported.

Applications and system services may publish conventional ports alongside application-specific ones. Illustrative conventions:

| Port | Meaning |
|---|---|
| output / errors | Ordinary process output and diagnostics |
| status / metrics | Operational state and resource measurements |
| view | Visible/rendered content |
| selection | Selected content |
| document | Underlying document state |
| changes / events | Incremental mutations and application events |
| input / commands | Incoming data and declared supported actions |

No application must pretend to expose a port it cannot support. Port availability, data type, semantics and authority must be discoverable subject to access policy. Foreign or legacy applications may expose system-observable representations or use adapters; native instrumentation is not a prerequisite for all composition.

Any pane can act as a source or destination to the extent that its underlying interfaces and the user's authority permit it. The user can connect, disconnect, insert or replace processing components while jobs run, where the endpoint contracts support live reconfiguration. Type mismatches require a compatible adapter or explicit conversion, visible in the graph; conversions must not silently change meaning, ownership or authority.

The graph and its visual representation must express ordinary pipelines as well as fan-in, fan-out, nested compositions and feedback.

## 5. Data and transfer semantics

Connections are not limited to terminal text or even continuous streams. They can carry:

- Streams such as events, logs, audio or video.
- Changing values such as selection, progress and measurements.
- Individual messages, paragraphs, images or other objects.
- Files, structured records and large buffers.
- Authorised live handles and capabilities.
- Commands and interaction requests.

Distinguish **Send**, a one-off transfer, from **Connect**, a standing channel that remains until disconnected, expired, revoked or otherwise ended.

Copying, sharing, moving ownership and delegating authority are separate operations. Each must be explicit, typed where applicable and independently authorised; creation of a channel does not automatically grant all transfer modes. This applies particularly at sandbox and machine trust boundaries. Authority to receive or store information is not, by itself, authority to execute it under a different or more privileged identity.

The interchange layer must accommodate text, raw bytes, typed records, events, capability references and efficient large-buffer transfers. It must not force high-bandwidth data through a textual representation or require all programming languages to share one runtime. Choice of wire format and zero-copy techniques belongs in the implementation design.

## 6. Collectors and programmable channels

*Collector* is a working term for what earlier revisions called a drain; Earnest has not chosen the final word.

A collector accepts one or more inputs and presents, filters, transforms, summarises, records or forwards their contents. Every input can have independent delivery and filtering policies.

Ten jobs might send data to one collector. A user can see all compiler output, only test warnings, periodic metrics and only agent questions requiring intervention. Source identity and any loss of data must remain intelligible.

A collector need not be an end point: its outputs can feed other components, logs, agents, dashboards or alarm conditions. A graph may keep operating while its views are hidden or collapsed, according to its authority and lifetime budgets.

Delivery behaviours are policies, not fixed limitations on the topology. A channel contract should express buffering and bounds, backpressure, loss and coalescing, ordering, sampling, retention, rates, transfer ownership, failure and endpoint closure. Merging unrelated streams need not imply a globally ordered history.

Useful presets include reliable functional streams, non-blocking observational streams and latest-value subscriptions. These do not exhaust the possible combinations: a receiver might keep a bounded recent history, sample routine messages, preserve priority events or generate periodic summaries.

Observation must not impose backpressure on the observed process. Observation-specific work should be accounted to the observer wherever practicable, with explicitly bounded resource consumption. Physical contention for CPU, GPU, memory bandwidth or other shared resources cannot be promised away. Budget exhaustion may reduce observation fidelity, report losses or suspend the subscription rather than stall the source.

Live graph edits must have explicit semantics for messages already in flight, errors, old and replacement nodes, and partial failure. The system must not silently duplicate, reorder or lose data in violation of the chosen contract.

Graph reconfiguration must not expose an unauthorised intermediate topology to execution or information transfer. Where a change requires several coordinated mutations, their effective activation must be all-or-nothing or proceed through independently authorised safe intermediate states; validation must account for relevant concurrent changes, outstanding grants, reach and in-flight work. A partially failed reconfiguration must remain in an authorised state. This is a safety requirement, not a mandate for a particular transaction mechanism or globally atomic distributed update; if coordinated activation cannot be guaranteed, the operation must be refused, staged safely or explicitly decomposed into authorised steps.

### Connection lifecycle and neighbouring graphs

Managed channels must make relevant endpoint lifecycle changes visible to authorised peers, including suspension, resumption, termination, revocation, exhaustion and remote unavailability. Notification and state inspection must remain available when ordinary data delivery is blocked, subject to security and resource bounds. A neighbouring graph follows its own declared contract — for example waiting, bounded buffering, authorised dropping or disconnecting. Suspension of a graph is not an implicit instruction to suspend all connected graphs. Graph lifecycle operations must distinguish owned jobs, shared job references, graph-specific subscriptions and connections, and the graph's own scheduling and expenditure authority. Suspension, closure or expiry of one graph affects only resources and operations within its authorised lifecycle scope; it must not automatically suspend or terminate a shared service used by another graph, or revoke another graph's independently granted rights. Outstanding work attributable to the suspended graph follows its declared contract, including bounded retention, cancellation or completion where already authorised. Any impact on shared jobs beyond that scope requires independent lifecycle authority. A reliable blocking connection may deliberately cause a peer to wait, but that consequence must be visible and bounded; data must not be silently discarded to avoid backpressure. Resumption must revalidate applicable authority and delivery state.

## 7. Circular graphs and budgeted execution

**Circular computational and dataflow graphs are legitimate from the first graph implementation.** They are not prohibited merely because their topology contains a cycle.

Feedback supports iterative solvers, adaptive control, simulations, automated debugging, self-refining agent workflows and many other useful computations. It may also produce deadlock, livelock, rapid recursion or explosive growth. Eidolon constrains the consequences of execution rather than excluding useful forms of computation.

Jobs, connections, graphs and nested graphs operate within enforceable, bounded execution envelopes. Applicable budgets may include:

| Budget | Bounded quantity |
|---|---|
| Lifetime | Elapsed execution time or authorised execution lease |
| Activation count | Node invocations, iterations or other charged scheduling units |
| Message count | Transmitted, queued or processed messages, as defined by the contract |
| Data volume | Cumulative bytes and data amplification |
| Buffer capacity | Outstanding messages and retained channel data |
| Memory | Resident, shared and retained resources |
| Compute | CPU, GPU, inference and other charged computation |
| Graph growth | Node, connection, child-job and nested-graph creation |
| Financial expenditure | External model/API costs where incurred and enforceably measurable |

A graph must not escape its limits by delegating to child jobs, creating more nodes, nesting graphs, moving work between runtimes or repeatedly replacing itself. Derived activity must remain charged to the appropriate enclosing budget unless separate authority explicitly grants additional resources. Even the earliest graph implementation must provide a finite aggregate execution envelope; individual job limits alone do not ensure bounded graph growth. Shared, remote or cross-sandbox work requires explicit accounting and authority, not implicit budget multiplication.

### Resource attribution and reservation

Separate the physical consumption of resources from their attribution to an authorised budget. Shared services have owners and may consume resources simply by existing; separately, work performed in response to a request must be attributable to its authorised requester or other explicitly designated funding principal. Request-specific costs, pooled costs and service overhead must have intelligible attribution contracts. A shared resource is not free because it belongs to another graph, and accounting should not unintentionally double-charge physical resources.

A hard expenditure bound requires admission and reservation of sufficiently bounded costs before committing to work, including costs already reserved for outstanding requests. Distinguish spent, reserved and remaining allowance, and reconcile actual consumption when known. If a provider cannot supply or enforce an upper bound, the system must not promise a guaranteed hard cap on that expenditure. Metered units such as iterations or activations must have explicitly defined measurable events, rather than assuming arbitrary programs expose semantic rounds.

The same rules apply to ordinary services and AI services; inference is merely one optional resource.

The system must distinguish resource exhaustion from lack of progress, ordinary idle or waiting states, detectable deadlock and suspected livelock. It must report circular waiting dependencies and deadlocks detectable through its managed channels, while distinguishing those from waits that could be satisfied by an external input, timer or authorised event. It cannot promise to detect arbitrary semantic non-progress inside foreign code. A configured progress condition, deadline or inactivity policy may govern execution independently of compute consumption. Limiting compute alone does not guarantee eventual completion.

When a bound is reached, the chosen policy may suspend the graph, stop a node or connection, reduce fidelity, discard data where authorised, request an extension or terminate execution. A child or node cannot silently renew its own authority or increase its enclosing allowance. Exhaustion handling must itself be bounded. Suspension is not an unlimited right to retain memory, buffers, leases or other resources: suspended execution remains subject to an authorised retention envelope, with configurable finite retention, explicit expiry and recovery or disposal semantics. Any advance warning or request for extension must itself be bounded; expiry must be enforceable even when the owner is unavailable. Before relinquishing resources, preserve the authorised definition, already saved artifacts and a truthful termination report where the applicable policy permits. Optional execution snapshots require separate support, storage authority and budgets. State held only in volatile memory may be lost at expiry; no universal preservation guarantee is implied. The agreed starting default is suspension and notification where safe and supported, not indefinite memory retention; exact retention durations and expiry actions belong to policy design.

Long-running services can operate under separately authorised renewable finite execution envelopes; perpetual permission to run is not permission for unbounded instantaneous growth or expenditure.

The exact scheduling algorithm, accounting units, queue implementation, default thresholds, renewal policy and progress detection mechanisms remain implementation choices. The architectural guarantee is that cycles are allowed, while their effects are bounded and governed.

## 8. Polyglot programmable panes

Lub is the native language for graph inspection, orchestration, typed transformations and reusable system components. It must not be the only language available.

Any supported runtime, REPL or compiled program can participate through a suitable port contract or adapter: Lub, JavaScript, Python, a shell, SQL, a native executable or an agent.

A user can connect a live input to a REPL, inspect incoming values, write a function, test it and send the output to another node. The interface may then be hidden while the job remains active. A runtime adapter must define how inputs, outputs, callbacks and failures are handled; an arbitrary unmodified REPL is not necessarily a ready-made event processor.

The visual graph is the composition language; individual nodes can use arbitrary supported textual programming languages. This creates a continuous path from puzzle-piece programming through exploratory scripting to full systems development.

Retain three distinct forms of persistence:

- **Recipe/component:** saved code and configuration, launched afresh.
- **Kept session:** the existing running REPL or component, retaining its current live state while its lifetime permits.
- **Supported execution snapshot:** a recoverable representation of state, where the runtime and system actually support capture and restoration.

Exporting a transformation as a reusable component is useful, not compulsory. Persistent prompt sessions must remain first-class graph participants.

## 9. Graph ownership, ordinary automation and optional agents

Every running graph has an accountable owner from inception. Ownership, lifecycle authority, resource funding and delegation are explicit and may be distinct from the creator. A graph may be owned by a human, an authorised service or a program principal according to policy, but every chain of ownership must terminate at an accountable human principal. Ownership relationships are not circular: circular computation is legitimate, circular delegation without an accountable root is not. A designated, authorised fallback owner or successor may be established in advance. If an intermediate owner disappears or loses its authority, suspend dependent graphs whose authority or funding is no longer valid, notify the accountable human or designated successor and allow authorised adoption or bounded expiry. Passing responsibility to that human does not automatically broaden the graph's authority or renew its budget. Termination of a creator must not silently grant the graph independence; continued execution requires an authorised owner, lifetime policy and funding envelope. Where supported and explicitly authorised, an existing graph may be adopted or transferred to another owner without necessarily being relaunched; otherwise a saved definition can start a separately owned execution. Adoption must preserve or revalidate applicable authority, provenance, resource charges and outstanding obligations.

Humans and ordinary programs can construct, inspect, edit and operate graphs directly. Scripts and deterministic services may automate these operations through the same controlled interfaces. An agent is one optional kind of job with ports and capabilities, not a privileged entity with a secret desktop path. It may observe, analyse, transform, generate output and interact using specifically granted mechanisms. Ring 3A (Usermode) and Ring 3B (Agentmode) may consume the same graph through different interfaces and authority; the existence of Agentmode does not require an AI process to be running.

A human may construct or alter a graph manually, programmatically or by asking an optional agent to use existing components, insert code in another language and expose its resulting functionality for inspection and reuse. Every such operation must have a non-agent route.

The product of an agent's work may be persistent functionality rather than a completed task. Where ordinary nodes suffice, the agent should be able to leave without itself remaining active or generating inference costs.

By default, an agent must obtain approval before creating a graph that outlives it. An explicit per-sandbox relaxation can permit this; it is not automatically conferred by graph construction. The general rule applies to any program whose creator-bound authority does not include independently lasting work. Persistence authorisation identifies the responsible owner, lifecycle authority and resource funding. A human can establish and approve lasting graphs directly without an agent.

Building a graph grants nothing by itself. A definition can request only authority already delegable by its maker or explicitly granted by an authorised party. All graphs, however constructed, must remain inspectable and editable by the authorised user.

### Authority is set by switches

Restricted is a default, not a ceiling. Every limit in this plan that applies to an agent or another program, including budgets, request rules and approval rules, is a switch that a person with authority over it can change, one at a time or all at once, from the first day.

- **Power and permission are separate switches.** One says whether a program is able to do something; the other says whether it must ask first. An agent may be able to do nearly everything and still have to ask before some or all of it.
- **Only a person's explicit act, or a principal that person has explicitly delegated it to, changes a switch.** An agent may suggest a change and point to its record. Being approved many times never changes a switch by itself.
- **Exposure is a record, not a veto.** Where a person has let a program send information out without asking, what it has read before does not cause a prompt. The record shows afterwards what went where. The [wall between workspaces](#the-wall-between-workspaces) is the exception: permission to send does not open it, and crossing it has its own switch.
- **Authority can be inspected and withdrawn** at any level, including full authority.

Where another section calls something narrow, bounded or refused, that is how the switch starts, unless Earnest has decided otherwise for that rule.

## 10. Filterable and securitised observability

Capabilities govern connections, representations and interaction mechanisms, not just access to an application as a whole.

For example, one agent observing a game may receive live video; another screenshots at a fixed interval; another performance metrics, authorised structured application state or separately permitted memory observations. Each sees only the representation granted to it.

Observation and interaction are independently controlled. Authorised application commands, keyboard or mouse input and privileged memory modification are distinct mechanisms with distinct authority. Read access is not permission to control a process.

A connection policy must express applicable elements of:

- Source scope: objects, fields, memory regions, events or representations.
- Representation: raw, filtered, sampled, aggregated, redacted, pseudonymous or opaque.
- Frequency, rate and resource limits.
- Permitted interactions and their mechanisms.
- Destination and allowed external recipients.
- Delegation, onward disclosure and recording.
- Lifetime, expiry, revocation and handling of existing subscriptions.
- Retention, history and replay access.

Capabilities and derived grants may narrow, not silently widen. Revocation prevents future unauthorised use and invalidates derived capabilities within the revoked scope. It cannot recall information that has already been delivered.

## 11. Information exposure and reach analysis

The security topology must account for complete information paths, not only individually authorised edges. Record provenance at mediated transfer boundaries from the earliest communication implementation, subject to metadata sensitivity and retention policy; do not require a human or model to remember to mark every source before any provenance is tracked. Record the exposure necessary for enforcement without indiscriminately recording message contents or secrets. Distinguish provenance (where information came from), classification (restrictions and trust properties) and approval policy (whether a proposed action requires further authority). Tracking an exposure does not itself imply prompting the user.

A document reader and a network publisher may each have legitimate grants, yet connecting them can create a new path from private documents to the network. The system must account for new permitted reach when graph or capability changes create such a path, show the consequences to the relevant authority and obtain any additional necessary approval. Standing approval may cover one accepted pattern, a class of actions or everything, as the person granting it [chooses](#authority-is-set-by-switches); it covers no more than was explicitly chosen.

Classification may reflect source and domain policies, explicit user labels and trusted structural information. Confidentiality and integrity/trustworthiness are separate dimensions: public data may be untrusted as instructions. A label supplied by arbitrary code or an AI model is not automatically trusted. Standing, narrowly scoped approval and isolated task-specific execution can reduce approval fatigue without erasing real information exposure. The exact label taxonomy, metadata format, granularity and trusted-release mechanism are implementation choices.

Unclassified information means information without an additional explicit classification; it is neither automatically public nor automatically confidential. Existing restrictions inherited from its origin, ownership, trust and execution domain continue to apply. An intra-domain transfer may proceed through existing authorised interfaces; cross-sandbox, cross-project or other trust-boundary transfers require the relevant independent authority, even on the same machine. A previously unauthorised external destination needs authorisation; use of an already authorised destination follows its existing grant. Absence of a label does not override any boundary, destination or execution rule.

Reach is not confined to current connections. A job that previously received information may retain it in memory, files, model context or generated artifacts. Disconnecting or revoking the source does not erase this exposure. Security analysis must consider historical information exposure as well as present connectivity.

Alternative routes include shared files, memory, rendered content, accessibility data, page source, clipboards, saved artifacts, snapshots, logs, recordings, external services and downstream delegation. A restricted connection is ineffective as a confidentiality guarantee if the same recipient has another unrestricted route.

Potential downstream disclosure and untrusted-input-to-powerful-action paths must be considered. Receiving a web page or another agent's result does not itself authorise commands described by that content. Separating interpretation from action and requiring narrow command capabilities can mitigate confused-deputy and prompt-injection risks; a fixed-form intermediary does not prove semantic trustworthiness.

Provenance and exposure records are themselves bounded resources. Distinguish detailed historical audit records, aggregated exposure summaries and the security-relevant state needed for ongoing enforcement. Retention and compaction may reduce historical detail according to policy but must never silently erase the restrictive effect of a previously relevant exposure. A coarser conservative summary may replace finer records; if information necessary to establish an operation's authority is unavailable, the system must not treat that absence as permission. Metadata, compaction, retention and any loss of precision must be intelligible to authorised inspection. The storage format and granularity (for example one aggregate record per source/receiver pair rather than one entry per message) are implementation choices.

Conservative inference may overestimate potential reach, but approval or metadata alone is not enforcement. Strong claims require enforceable isolation or information-flow controls. Exposure/provenance metadata must survive mediated transformations, copies and derived objects where the applicable policy requires it; a verified trusted release may deliberately change the applicable restrictions without falsely claiming a different original source. Receiving information does not automatically confer authority to interpret it as instructions or to execute resulting code in a broader domain. A process that already knows unrestricted raw information may need constrained destinations, separately mediated outputs or a deliberately authorised release. The system must not claim perfect dataflow tracking across arbitrary code or unmodelled channels.

## 12. Trusted filtering and protected values

Source-side structured representations should be narrower wherever possible. Filtering must occur before restricted information reaches an unauthorised observer, intermediate runtime, model context or record.

Two distinct kinds of filtering must remain distinguishable:

| Filter | Security property |
|---|---|
| Structural: exclude a field, port, region or operation | Enforceable within the declared trusted interface |
| Content-dependent: detect and obscure sensitive values in unrestricted text or images | Dependent on filter accuracy and isolation |

A content filter that receives raw information occupies a trusted position for that information. Its own outputs and other grants must be restricted. Instructing an agent not to look at or disclose information that it has already received is not a security boundary.

Three useful protected representations:

- **Redaction:** know that a protected value exists, without knowing it.
- **Scoped keyed fingerprint:** recognise equivalence within an authorised scope, without receiving the original value or a predictable unkeyed hash.
- **Opaque capability:** ask a trusted service to use an underlying value for a specifically authorised purpose without reading it.

For a browser assistant, the user might expose general page content, exclude bank details, supply a scoped fingerprint to recognise a particular payment identity, and allow submission through a purpose- and destination-bound opaque handle. The trusted service resolves and uses the data, enforcing the authorised operation; the agent never receives the actual secret.

Fingerprints do not substitute for the original value in form filling. Opaque handles must be appropriately scoped, revocable and governed by use policy. Recording preserves the authorised representation or protected reference, not the underlying secret.

## 13. Sandbox boundaries

Connections may cross sandboxes, but only when opened by an authorised party outside the sandbox with the required authority over the endpoints. By default, code inside a sandbox cannot even request an extension of authority beyond that sandbox. The rule follows the requested effect rather than the request's nominal type. External file or device access, remote services, execution outside the sandbox, external connection opening and acquisition or delegation of outside capabilities all require an explicitly granted request trigger covering the relevant effect, in addition to the authority needed to approve and perform the operation.

A sandbox may make such an outward-reaching request only through an explicitly created **request trigger** granted from outside, for that sandbox and the specific permitted request class/effect. The trigger is opt-in, narrow initially, not automatically inherited or enabled by a saved graph or an agent, and subject to bounded requests and lifetime. Widening it requires explicit authority. The outer side makes the decision and performs or authorises the requested operation; repeated approvals cannot silently turn a request capability into an operational capability.

Requests must be bounded and attributable to the originating sandbox. The system, rather than ordinary pane content, presents what authority and information path the request would create; approval comes from an appropriate trusted authority. The common request mechanism below governs these requests as well as other authority extensions. The exact schema, prompts, rate limits and approval delegation mechanism are implementation choices.

One-off sends across a boundary require equivalent scrutiny. Cross-sandbox transport may carry data, copies, shared objects, ownership transfers or delegated handles only to the extent that the particular mode and authority explicitly permit it. A channel does not itself grant filesystem commits, ownership transfer or general capability delegation.

Crossing a sandbox boundary must not itself promote the executable authority of the information crossing it. Data produced in a sandbox and received, copied, transformed or written outside it does not thereby acquire approval for system-mediated execution with outside privileges. Promotion into executable functionality with greater authority requires the appropriate explicit commit-down or equivalent authorised promotion under the sandbox model; mere transport, saving bytes or relabelling a file is not that operation.

The enforceable boundary must be stated precisely:

| Execution case | Enforcement scope |
|---|---|
| Mediated program launch | The operating system checks applicable origin, authority and promotion policy. |
| Mediated launch of scripts, generated artifacts, saved graph definitions and composite components | The operating system and cooperating runtimes enforce the declared launch/promotion policy. |
| Ordinary data processing or evaluation inside an already-running program, including a foreign interpreter | Constrained by the receiver's own permissions and any cooperating runtime restrictions; the operating system cannot universally distinguish executable intent from ordinary data. |

A receiver must not gain additional authority merely by interpreting incoming data. However, an existing program may exercise authority it already holds while processing that data. Consequently the decision to expose a connection to a powerful receiver, and its information exposure and interaction capabilities, must be mediated independently. No claim is made that provenance alone prevents arbitrary in-process evaluation or that a generic foreign interpreter enforces the operating system's launch checks on every expression.

Derived artifacts retain appropriate provenance and restrictions across mediated transformations, including compilation. Where the system cannot establish finer dependencies, conservative task-level exposure may apply to all resulting artifacts. Isolating compilation and similar work in fresh, narrowly scoped task jobs is a good candidate practice to avoid needlessly contaminating a long-lived coordinating service's other results; the particular tracking and isolation mechanism is an implementation choice.

Connections within a sandbox remain subject to normal endpoint, transfer, budget and interaction policies. Sharing a sandbox is not permission to connect protected information to arbitrary network or command destinations.

### Universal authority-request mechanism

Any extension of an existing capability or resource envelope should use a common typed, mediated request primitive. Examples include a new connection, increased CPU time or memory, a larger buffer, additional file access, stronger application interaction, persistent execution beyond a creator's lifetime, or authority to delegate. This primitive is available to ordinary jobs and humans as well as optional agents.

Request authority is distinct from approval authority and from the requested operational capability. A requester must have permission to make that class of request; it cannot grant the request to itself by submitting it. Requests must identify the principal, target, requested change, relevant scope, expiry, budget impact and any new information reach. The trusted system is responsible for presenting and enforcing the actual request; untrusted explanations are not authority. Bounded queue capacity, request rates, cancellation, expiry, refusal and auditing must prevent requests from becoming an unbounded resource or approval-pressure channel.

Approval may come directly from an authorised human without any AI, from a standing rule as narrow or broad as that human made it, or from an explicitly delegated principal (which could be a deterministic service or, optionally, an agent). Delegation must remain limited, revocable and auditable. This general mechanism must not weaken the special default-deny sandbox request-trigger rule: a sandbox without an expressly granted trigger covering the effect cannot cause an approval request for any outward-reaching authority extension, regardless of type or whether the common request mechanism itself is present. Requests made through delegated or intermediary services must not bypass that boundary.

### Distributed graphs and remote trust boundaries

A graph is not inherently confined to one machine. Remote jobs, services and views may participate through authenticated endpoints, explicitly granted cross-machine authority and declared delivery, trust and resource-accounting contracts. Remote connections receive at least the relevant scrutiny of cross-sandbox connections, adjusted for endpoint ownership, policy and trust domain. A remote participant must not acquire local authority merely by joining the graph, and a local graph must not exceed its envelope by offloading work.

Connection failure, loss of a remote host and reconnect are explicit states. Contracts must specify whether work suspends, continues independently, uses bounded buffering, drops observations, retries or reports failure, and how duplicate delivery, revocation and outstanding resource reservations are handled. Reconnection revalidates current authority, not merely the previous session. Distributed security guarantees require cooperating trusted enforcement or appropriately constrained remote interfaces; a remote host outside the threat model cannot be presumed to enforce local policies.

Remote administration and approval must remain possible through authenticated, trusted non-AI interfaces; the desktop is not the security authority.

## 14. Persistence, reusable graphs and history

A graph can be saved as a reusable composite component exposing only selected ports to its parent graph. Composition must preserve capability boundaries and budget accounting across nesting.

Definitions describe intended components, versions, connections, policies, budgets and layout. Portable definitions must not contain unrestricted bearer capabilities or secrets. Opening a definition checks its dependencies and authority against the current environment; it must not silently restore expired grants. Stable logical identities let a failed component remain visible even if no live job exists.

Saving a definition, keeping running jobs and snapshotting execution are distinct operations. A saved graph need not capture a running process, and closing its view need not stop it.

EFS snapshots, kept jobs and Eidolon's replay infrastructure provide foundations for inspecting earlier state, comparing before/after an agent's intervention, forking experimental graphs and recovering supported configurations or executions. Historical records must remain accessible under applicable current authority, not just the permissions that existed when the recording was made. Recording and restoring must not bypass capability revocation, redaction or information-flow policy.

Exact deterministic replay or restoration of arbitrary live processes, external devices and networks, foreign runtimes and interacting graphs is not assumed. Supported replay requires adequate recorded inputs, scheduling/state information and mediated external effects; replay must not silently repeat live side effects. Coverage and limitations must be explicit.

# Part II — Representative workflows

These examples illustrate intended behaviour, not prescribed applications or service implementations.

## 15. Multi-job control room

Build, test, emulator and agent jobs connect to a common collector. Each edge has its own policy: full diagnostics, errors only, sampled resource use or questions requiring human intervention. Logs and alerts fork from the collector. A collapsed graph continues under its existing job and connection budgets.

## 16. Network diagnostics

A permitted network monitor exposes a selected UDP stream. A packet-inspection component feeds a regular-expression or other formatting node. A log and condition monitor receive the result. The user hides the graph and receives alerts for specified conditions. Observation, retention and any interaction remain deliberately authorised.

## 17. Document authoring

A word processor publishes either its visible content or authorised document-change events. A Markdown component maintains a derivative document. One or more agents observe the derivative, producing formatting, indexing or continuity suggestions. The original remains independently editable, and modifications to it require explicit authority.

## 18. Polyglot composition and agent-assisted construction

A user connects a source to JavaScript or Python, develops a thirty-line transformation against live input, and connects its output to another application. The REPL remains active or is saved as a reusable recipe. Alternatively, the user asks an agent to assemble the graph, inspect its live behaviour and write missing transformations. Once approved, ordinary nodes may continue without the agent.

An invoice workflow might combine a downloads watcher, document recogniser, extraction component, filing component and spreadsheet updater. Approved capabilities determine which files and destinations each component may use.

## 19. Selective observation and protected interaction

A game observer may receive video and performance metrics but no control, while another specifically authorised observer has a different view or interaction mechanism. A browsing assistant comments on allowed content; bank fields are excluded or replaced with scoped representations and any permitted protected-value use goes through a trusted service.

## 20. Budgeted feedback

An implementation agent and a reviewer form a circular graph until the reviewer accepts the result, the user intervenes or its budget is exhausted. An illustrative envelope could allow 20 rounds, 30 minutes and £2 of measured inference expenditure. Those figures are user choices, not architectural defaults. No recursive invocation or replacement node may reset the enclosing budget. A round must be defined by an explicit metered event (for example one accepted review-result message), and expenditure must be reserved against a bounded request before dispatch. The same feedback structure can be built entirely from deterministic build and test programs without an agent.

A persistent control system may operate under authorised renewable leases with bounded computation, buffering and data growth. It need not be converted into an acyclic graph to be legitimate.

# Part III — Implementation considerations (non-normative)

The following are candidate engineering choices for later design and testing. They are deliberately separate from the architectural principles and are not approved implementation decisions merely because they appear here. Current repository readiness has not been independently audited as part of this proposal.

## 21. Candidate design directions

| Area | Candidate | Still to decide |
|---|---|---|
| Graph ownership and topology | Project the live graph from resident-held jobs, handles and connections; maintain definitions separately. Expose computational, authority, presentation and historical relationships without duplicating underlying authority. | Stable logical identity, shared membership, scoped lifecycle and funding, ownership/adoption, human root and fallback identity, owner-loss recovery, historical event storage and consistency. |
| Graph reconfiguration | Use staged mutations or transactions where several changes must take effect together; revalidate authority and reach at activation. | Concurrency, failure, in-flight work and distributed coordination; no unauthorised intermediate state may become operative. |
| Enforcement vs orchestration | Resident/system authority mediates sensitive capabilities and budgets; ordinary graph services handle definitions and presentation. | Exact service placement, trusted computing base and approval mediation. |
| Protocol | Use the existing Eidolon protocol and Lub schemas where viable rather than inventing a parallel wire format. | Reconcile with actual protocol contracts, foreign runtime adapters and versioning. |
| Delivery | Offer stream, observation and latest-value presets over explicit delivery policies. | Which policy dimensions are independently configurable; ordering, retention, fan-out, endpoint lifecycle notifications, suspended neighbours and accounting rules. |
| Transport | Start with bounded copied buffers behind interfaces that can later support shared memory and ownership transfer. | Queue/ring mechanism, zero-copy conditions, wakeups and wait-for-many. |
| Circular execution | Start with finite aggregate resource envelopes and explicit exhaustion outcomes; include self-loops and multi-node cycles in initial tests. | Scheduling, charging units, wait-for-many, lease renewal, progress detection, priority and fairness. |
| Shared and remote resource attribution | Separate service residency/overhead from request-specific cost; reserve bounded expenses before dispatch. | Shared batching, pooled budgets, reservations, reconciliation, failure and charging across machines. |
| Information-flow enforcement | Record provenance at initial IPC boundaries; conservatively analyse potential reach and consider process-level historical exposure labels with explicit trusted release. Bounded source/receiver aggregates and fresh compilation/task jobs are possible mechanisms. | Classification and provenance granularity, audit compaction and retention, completeness of mediated paths, executable promotion and cooperating-runtime limits, shared objects, declassification, trust in content filters. |
| Presentation | Begin with textual/character-cell views and trusted approval/input handling; add graphical composition later. | Compositing, focus arbitration, trusted overlays, remote endpoints and content isolation. |
| Persistence | Save recipes without live bearer authority and offer kept sessions; pin or validate component versions. | Port schema compatibility, dependency versions, recovery, supported runtime snapshots. |
| Universal authority requests | Use common typed request, approval, refusal and expiry machinery; a narrow sandbox trigger might initially allow one named source, destination and one-item request at a time, with finite duration. | Request schema, exact defaults, throttling, trusted local/remote approval mechanism and explicitly delegated authorities. |
| Distributed graphs | Authenticated connections with bounded delivery and revalidation on reconnect. | Remote identity, trust domains, failure detection, delivery guarantees and resource reservation. |
| Agent independence | Implement direct shell/API and trusted approval paths first; optional agent adapters use those paths without being needed by them. | User-interface ergonomics and optional automation integration. |

The transport must not rely on circular-graph rejection as a resource-safety mechanism. The design may report blocked cycles and restrict particular unauthorised transfers, but it must support legitimate bounded feedback from its first usable connection model.

## 22. Proposed implementation sequence

This is a suggested ordering, not a roadmap commitment or a change to the existing workbench plan.

1. **Contracts:** Define jobs, ports, transfer types, connection authority, delivery and endpoint lifecycle properties, graph identity, accountable ownership, resource envelopes, bounded provenance and sandbox boundaries. Establish direct trusted human approval before exposing any operation that requires new authority. Until mediated request capabilities exist, unauthorised program operations are refused; the user may make separately authorised changes directly, without an agent.
2. **Headless connections and bounded feedback:** (2a) Implement Send, Connect, Disconnect and inspection between ordinary jobs with bounded queues, provenance/exposure recording and basic reach enforcement from the beginning. (2b) Add wait-for-many, fan-in/fan-out and a minimal aggregate graph envelope; demonstrate ordinary pipelines and legitimate budgeted circular graphs, including full queues, failures, detectable circular waits, revocation and exhausted resources. The first cycle implementation must be usable without an agent and must already have enforceable aggregate bounds; richer accounting can follow later.
3. **Collectors and live transformations:** Add status, multi-input collectors and per-input filters. Demonstrate a native Lub or small supported REPL transformation against a live graph early, before substantial desktop work. Use ordinary programs and manually constructed graphs as baseline tests.
4. **Views and composition:** Implement a minimal character-cell or other textual view system with panes and a desktop that is itself an ordinary component. Validate distinct placement, content, focus, input and trusted-approval authorities.
5. **Saved and nested graphs:** Add definitions, persistent job lifetimes, composite components, version checks, accountable ownership/adoption and owner-loss recovery, explicit budget inheritance, richer shared-service accounting and persistence approval through direct trusted human interfaces. Program-initiated authority extensions remain refused until the required request mechanism is in place. Optional agent-assisted construction can be added independently.
6. **Expanded authority mediation:** Develop the common bounded request mechanism for resource and authority extensions, trusted approval and delegation, and expand existing provenance/reach analysis to historical exposures and other mediated paths, including bounded aggregation. Add cross-sandbox external opening, effect-based opt-in request triggers for all outward-reaching authority extensions, independent transfer grants, and explicit executable promotion/commit-down enforcement at mediated execution boundaries. Do not expose cross-sandbox operations before relevant safeguards are in place.
7. **Protected representations:** Add trusted structural mediation, scoped fingerprints, opaque handles and appropriately isolated content filters before sensitive observation or protected-value operations are enabled.
8. **Broader runtime, graphical and distributed support:** Expand polyglot adapters, graphical panes, efficient media transport, graphical wiring and presentation; implement authenticated remote connections, trusted remote approval, failure/reconnect semantics and accounting across machines before exposing those features. Remote operation, graphical composition and basic transform workflows must not require agents.
9. **History and replay:** Integrate protected graph records, snapshots and replay incrementally, distinguishing supported replay from unrecordable external activity.

The order may change to fit Eidolon's existing dependencies. Each increment should produce an independently usable capability; security controls needed by an exposed operation must exist before that operation is usable. All fundamental increments must have agent-free acceptance tests. The existing workbench development direction need not be redirected to implement the entire proposal immediately.

A useful early demonstration is two ordinary native programs feeding a programmable collector, with a console view and condition alarm, followed by a separately bounded feedback test. Inspect, connect, transform, observe, disconnect and deliberately exhaust a budget through direct interfaces. No graphical compositor, network, completed Lub VM or resident agent is required; supported current runtimes or compiled Lub programs may be used. This is an illustrative demonstration, not a new roadmap commitment.

### Agreed starting policy and candidate defaults (not architectural invariants)

- **Agreed starting policy:** When an execution budget is exhausted, suspend and notify rather than automatically destroy work, where safe and supported. Use a configured finite retention envelope, issue advance warning where practicable, then release resources at expiry even if no human responds; retain authorised saved files, definition and termination report. Memory-only state may be lost unless an authorised supported snapshot exists. Exact duration and recovery/expiry mechanism remain policy decisions.
- Track mediated provenance generally, apply restrictions through classification and authority (including automatic source/domain classification and user labels), and avoid prompting for already-authorised flows. Do not default to tracking only manually marked inputs. Unclassified data retains origin/domain restrictions: do not default to allowing all movement within the physical machine. Bound provenance records using appropriate aggregation and conservative exposure summaries.
- Initially provide direct human approval with no model dependency, refusing unauthorised program operations until the relevant request capabilities exist. Add explicitly scoped standing rules and delegated approval only with appropriate enforcement, revocation and auditing. A deterministic service may be a delegate; an agent is never required.
- Start with a small number of useful delivery presets, explicit meter definitions, bounded buffers and simple graph envelopes. These defaults may evolve without changing the architectural commitment to legitimate circular graphs.

## 23. Acceptance properties to test when implementing

- With no AI agent or model service installed, loaded or available, a human or ordinary program can create, inspect, edit, connect, execute, authorise, suspend, persist and recover supported graphs through direct interfaces. Security enforcement and resource budgets are identical in the absence of an agent.
- One job can have several independent views without multiplying its execution, and can participate in several graphs under independently scoped membership, connections and budgets. Suspending, removing or expiring one graph must not automatically stop a shared service or revoke another graph's independent grants; it affects only the authorised lifecycle scope of the operation.
- Computational cycles are accepted under budgets; ownership cycles without an accountable human root and recursive presentation containment are rejected. The graph inspector distinguishes the relationship types and their recorded history.
- A desktop can arrange a view without being authorised to read its contents or receive its keys; ordinary views cannot impersonate trusted approval.
- A blocked observing collector does not impose backpressure on its source, and observation resources remain bounded and accounted.
- A reliable functional stream exhibits its declared backpressure and error behaviour; fan-in identifies sources and ordering limitations. On suspension, authorised neighbours receive an observable lifecycle state even if the data channel is blocked; they follow their own wait, buffer, drop or disconnect policy without silent contract violation.
- A live graph reconfiguration handles in-flight data according to its contract and preserves the previous arrangement if replacement fails where promised. Coordinated changes, concurrent mutations and partial failure cannot make an unauthorised intermediate information or control path operative.
- Cyclic graphs run under finite authorised aggregate budgets from the first graph implementation; exhaustion, repeated spawning, amplification, blocked cycles and nested graphs cannot evade limits. Managed circular waits are reported; ordinary exterior-event waiting is not falsely classified as deadlock. Suspended graphs remain bounded; expiry releases resources even if the owner is away, retaining authorised saved artifacts, definition and termination report, and reporting any unsupported or lost volatile state.
- An agent can be given full authority in one explicit step on a new system, and can separately be required to ask before acting. With permission to send without asking, earlier exposure within the same workspace causes no prompt but is recorded. No number of approvals changes a switch.
- Leaving a workspace does not stop its jobs, and returning shows them as they are. A job in one workspace cannot read, find or detect anything in another by any mediated route, including files, search, errors, the clipboard, shared services, an agent's memory and the meta workspace, until the user opens that route. Pasting one item from the meta clipboard carries that item and no other. Opening one project in two workspaces takes a deliberate confirmation by the user, which no program can see or give, and opens nothing else.
- Shared-service work is charged to an explicit authorised principal; authorised hard expenditure cannot be exceeded by outstanding unreserved work. Metering identifies the exact charged events.
- Closing a view, saving a recipe, keeping a session and restoring a supported snapshot have distinct lifetime semantics.
- A graph created by an agent or another creator-bound program cannot acquire new grants or outlive its maker without the required authorisation, accountable owner and funding. Any supported live adoption revalidates authority and preserves outstanding obligations. Ownership chains cannot cycle or lack an accountable human root. Loss of intermediate owner authority suspends affected graphs pending authorised succession, without increasing privileges or renewing funding.
- A sandbox cannot initiate an outward-reaching request of any type without a trigger covering its effect, including requests for external files, devices, services, connections or capabilities. Independently authorised outer-side operations remain possible. An intermediary or relabelling of the request cannot weaken the boundary.
- System-mediated launch of sandbox-originated programs, scripts and saved graphs respects executable provenance and requires applicable promotion. A cooperating runtime enforces its declared contract. Tests of arbitrary evaluation within an already-running foreign interpreter establish its receiver capability limits, not an impossible guarantee that all incoming data evaluation is prevented. Derived executable artifacts retain applicable provenance across mediated transformations.
- The common request mechanism bounds and authenticates authority extensions, including persistence and budget increases; absence of an agent does not prevent approval/refusal. Before it exists, the trusted human approval path works directly and unauthorised program operations are refused.
- Authenticated remote connections enforce their declared trust, resource and failure contracts, including bounded buffers, revocation and revalidation on reconnect. Remote approval cannot be supplied by an ordinary untrusted view.
- Adding a new path reveals required reach approval, including where a recipient retains previously delivered information. Unclassified information does not gain access outside its authority domain merely through lack of a label. Bounded provenance aggregation must preserve relevant conservative exposure restrictions; compaction must not silently authorise previously restricted disclosure.
- Revocation invalidates applicable derived authority but does not falsely claim to erase already delivered data.
- Alternate views and interfaces cannot bypass an enforced protected representation under the stated threat model; tests distinguish enforceable structural controls from probabilistic content filtering.
- A scoped protected handle can be used only for the authorised operation and destination without releasing its raw value to the observer.
- Saved graphs and histories do not silently restore expired permissions or replay unauthorised external effects.

## 24. Outstanding questions

- Where should connection enforcement, graph definition management, scheduling, presentation and approval mediation reside?
- What is the canonical protocol/type contract, including compatibility and visible conversions?
- How are resource charges, shared work, cross-graph and remote budgets, reservations, deadlock detection, endpoint suspension notifications, suspended-state retention and renewal expressed and enforced?
- How are historical information exposure and current reach combined, especially across foreign runtimes, shared state, mediated executable promotion and trusted release? What bounded provenance aggregation and classification can retain enforcement-relevant state without exposing sensitive data?
- What are the precise universal request contracts, effect-based request-trigger defaults, transfer modes, remote approval and approval delegation rules?
- How are graph ownership, accountable human roots, fallback adoption, funding, owner-loss suspension and creator-independent lifetime represented? Which remote endpoints and failure semantics are supportable?
- How are component versions, stable identities, multi-graph membership, composite interfaces and authority-safe live changes represented, including scoped suspension of work using shared services? How are the different relationship types projected from authoritative objects?
- Which runtime state and graph executions can actually be snapshotted or replayed, and how are external effects mediated?

These are implementation and policy-design questions. They do not reopen the commitment to a polyglot, live, composable environment, legitimate budgeted cyclic graphs, independently controlled observation and interaction, a desktop that is itself a view-producing component, or the independence of all fundamental facilities from AI agents.

---

**Architectural conclusion:** The graph describes both computation and authority. A pane is where a view is placed, a pipe is a programmable capability-controlled connection, a REPL is a potential processing node, and an agent is an optional participant rather than an automatic authority or an intrinsic dependency. Eidolon constrains the consequences of computation, not unnecessarily its form. Every form of authority, resource consumption, ownership and persistence has an explicit, accountable boundary.
