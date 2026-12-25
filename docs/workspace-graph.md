# The workspace graph

[What Eidolon is for](purpose.md) · [Future systems plan](future-systems-plan.md) · [The Eidolon protocol](eidolon-protocol.md) · [Home sandboxes](sandbox-homes.md)

**Status: proposal, 25 December 2026. Nothing here is implemented.** It
revises Earnest's workspace architecture proposal. He settled what a desktop
is ([below](#a-desktop-is-something-you-build)) and three
[decisions](#decided). Everything else is Claude's recommendation. Facts
about the code are from `main` at `5ef8a30`, read and not run.

## In one paragraph

A workspace is a live graph of running programs, what they may touch, and
the connections between them. Connections are typed, visible, limited by
policy and changeable while the programs run. People and agents use the same
graph with different authority. There is no desktop on one side and command
line on the other: a shell, a text dashboard and a desktop are all views,
each in a pane, and a desktop is one that somebody built.

## A desktop is something you build

- **A pane** shows one view. Closing it does not stop the job behind it.
- **A view** is one way of presenting a job, a component or the graph:
  lines, a grid of character cells, pixels, or records for an agent.
- **A desktop is a component whose view arranges other views.** It lives in
  a pane like anything else. It can hold a shell, and a shell can start it.
  There can be several, one inside another, or none.
- **No desktop is special.** The screen, a serial line and a remote
  connection are places to attach a view. Whichever view is attached fills
  that place. Detaching it stops nothing.
- **Everything a desktop does has a command,** because both act on the same
  graph. Dragging a wire and typing `connect` are one operation.

Four rules follow.

1. **Arranging is not reading.** A desktop receives an opaque handle to each
   view it places. It can position, size and hide the view. Reading its
   contents is a separate grant. Otherwise every desktop would see
   everything on it.
2. **Keys go to the focused view, not through the desktop.** A desktop may
   move focus among the views it holds. It does not see what is typed into
   them.
3. **Approval prompts belong to the system.** Any pane can draw something
   that looks like one. The resident draws the real prompt and takes its
   answer outside every view, as it already does when a worker asks to
   publish.
4. **A view cannot contain itself,** directly or through others.

## What Ratspace shows

[Ratspace](https://ratspace.io) is the inspiration. Its documentation and
source were read at commit `473d2ad` (24 December 2026).

| Ratspace | For Eidolon |
| --- | --- |
| A graphical program shares the pane and identity of the shell that started it. | Take it. This is "no distinction" in practice. |
| Panes can be tiled, or placed freely on an endless surface. Both show the same panes. | Take it: layout is a property of a view, not of the graph. |
| A component is a separate program that sends a grid of styled cells, changed cells only. | Take it. A desktop made of cells needs no graphics service. |
| Dragging a handle to a component connects it; a command does the same. | Take it. |
| A connection carries the source's **latest value**: up to 8 KiB of JSON, each replacing the last. | Take it as one delivery mode of three. It is not a stream. |
| Only components accept connections. Connections cannot form a cycle. | Allow any program with ports. Restrict cycles less (below). |
| Programs report `working`, `blocked`, `error`, `done` or `idle`, with progress. | Take it. It is what a supervisor wants from every agent. |
| A component lives as long as its inputs, or as long as the workspace. | Take the choice; state it per node. |
| If a rebuilt component fails to build, the old one keeps running. | Take it. |
| Anyone with the API socket can read screens, send input and run commands. Components have the user's full permissions. | **Do not take it.** This is where Eidolon has to differ. |
| Pane IDs last until exit; reattaching is planned. | Eidolon has durable identities and kept jobs to build on. |

So Ratspace supplies the experience. Authority, streams, saved graphs and
history are Eidolon's to add.

## Objects

| Object | What it is |
| --- | --- |
| Job | A running program: identity, lifetime, budgets, grants. |
| Component | A stored program that declares ports or a view. |
| Port | A named, typed input or output of a job. |
| Connection | A live, one-way path from an output to an input, with a policy. |
| View, pane | As above. |
| Graph definition | A saved description: components, connections, policies, layout. |

**The live graph is computed, not stored.** It is read from the jobs and
handles the resident holds, following the
[discovery design](discovery-design.md)'s rule that the graph is a
projection. A definition says what was *intended*. Showing both, and where
they differ, is a feature: a node that failed to start appears as a gap.

**Interaction is just another connection.** Sending commands to a program
means connecting to its command input. Seeing a pane never includes it.

## Ports and messages

The graph uses [the Eidolon protocol](eidolon-protocol.md), not a second
format. Port types are Lub schemas, plus raw bytes. Handles travel as
capabilities, and large buffers move by ownership.

- A program declares the ports it really has. Nothing is mandatory.
- Suggested names, so that tools can find them: `output`, `errors`,
  `status`, `metrics`, `selection`, `document`, `changes`, `commands`.
- Mismatched types are refused. Conversion is a visible node, such as the
  `bytes`, `lines` and `json-lines` codecs in
  [Lub's roadmap](https://github.com/Earnest-Williams/lub/blob/main/docs/roadmap.md).
- `a | b` in the Lub shell makes the same connections. A pipeline is a small
  graph written on one line.

## Delivery

A port says which modes it permits. Each connection uses one.

| Mode | When the receiver is slow | Use | Who pays for the buffer |
| --- | --- | --- | --- |
| **Stream** | The sender waits. Nothing is lost. | Work passing between stages | Sender |
| **Observation** | The sender never waits. The receiver gets a record saying how many messages it missed. | Watching logs, events, media | Receiver |
| **Current value** | Each value replaces the last. The receiver sees the newest and its version. | Selection, status, progress | Receiver |

- **Watching cannot slow or charge the watched,** because the observer pays.
- **One slow stream receiver slows the sender,** and so every other
  receiver of that output. The graph shows which one is holding it up.
- **Order** is kept within a connection. A drain that merges several marks
  each message with its source; it promises no order between sources.
- **Cycles.** A cycle made only of streams can deadlock, so it is refused.
  One with an observation or current-value connection is allowed, and the
  budgets of its jobs limit how fast it can run.
- **Ends.** A closed input is an event with a reason: finished, failed,
  revoked or disconnected.
- **Changing a running graph.** Inserting or replacing a node switches
  between two messages, never inside one. The command says whether messages
  already in the old node are finished or dropped. If the new node fails to
  start, the old connection stays.

## Drains

A drain is a component with many inputs. It shows, filters, summarises or
records them, and may publish an output of its own. Each input keeps its own
mode and filter: everything from a build, only warnings from the tests, only
questions from the agents.

It needs one thing the native interface does not appear to have: **a call
that waits for any of several inputs.**

## Authority

### Each connection

A connection's policy is set by whoever has authority over the source:

- which port and which fields;
- the mode, and the greatest rate;
- when it expires, and whether the receiver may pass it on.

Policies only narrow. Revoking one revokes everything derived from it. Data
already delivered cannot be recalled.

### Along a path

Each connection may be harmless while the path is not. If A reads private
documents, B may use the network, and A feeds B, the documents can leave.

- **Before connecting, the system works out the new reach:** what could now
  flow to where, following connections and grants, including files that one
  node may write and another may read.
- **New reach is shown and needs approval.** "This lets `summary` send what
  `documents` reads to the network."
- **It assumes the worst.** It says what *could* flow, not what did, so it
  will sometimes warn about something harmless. Standing approval can cover
  a shape of graph that Earnest has accepted.

A rule such as "may not be recorded" is enforceable only while the receiver
has nowhere to record. The reach check is how that is known.

### Bad input

The opposite direction matters as much. An agent that reads a web page, a
network stream or another agent's output can be steered by it. **A node that
receives untrusted input and holds strong commands is flagged** when the
graph is made. The usual repair is to split it: one node reads and reports
in a fixed form, another acts.

### Filters

Two things are called filtering, and only one is a guarantee.

| Kind | Examples | Done by | Strength |
| --- | --- | --- | --- |
| Structural | Port, fields, rate, read or command | The system | Enforced |
| By content | "Remove the bank details" | A sandboxed component, chosen by whoever grants access | Only as good as that component |

A content filter receives the raw data, so it should have no other output.
Where possible the source publishes a narrower port instead. A restricted
connection does not close other routes to the same data; the reach check
looks for those too.

### Protected values

- **Redaction:** the receiver learns that a value is there.
- **Scoped fingerprint:** it can tell two values are equal, within one
  scope. It is keyed, because plain hashes of predictable values can be
  guessed.
- **Opaque handle:** it can ask a trusted service to use the value for one
  stated purpose, such as filling one form at one destination, without
  seeing it.

## Crossing sandboxes

[Home sandboxes](sandbox-homes.md) says nothing leaves a sandbox on its own,
and lists four explicit movements. A connection out of one is a standing
exit, so it is a **fifth movement, Connect**, under the same rules:

- only the outer side can open it; code inside may ask, not act;
- it appears in the graph and in a list of the sandbox's open connections;
- it can be revoked at any time and may expire;
- it carries messages, not ownership. Anything that is to become a file
  outside is written by a program out there, or committed down.

Between two project sandboxes, the shell's side opens it, having authority
over both. Connections inside one sandbox need none of this.

## Agents

- **An agent is a job with ports.** It has no private route to the desktop.
- **What it builds is a definition.** Today, ending a program ends its
  children, so a graph an agent started directly would end with it. Instead
  it submits a definition, and the graph service launches it as its own jobs.
- **By default Earnest approves a graph that outlives its maker.** A switch,
  off by default, allows it for one sandbox. It inherits and can be
  overridden, like other relaxations.
- **Building a graph grants nothing.** A definition can ask only for what
  its submitter could delegate, or what Earnest adds when approving it.
- **It should be able to leave.** If ordinary nodes suffice, no agent stays
  running, and no model is paid for.

## Any language

Anything that can read and write ports can be a node: Lub, Luau, a compiled
program, another language's runtime inside a personality, or an agent. A
small adapter connects a runtime to its ports and reports its failures.

A transformation often starts at a prompt: connect an input, look at the
values, write a function, test it, connect the output. Saving it makes a
component with declared ports and only the grants it used. The saved
component is what runs from then on, not the prompt session.

## Saving, restarting and history

- **A definition holds no live handles and no secrets,** only what each node
  needs. [Kept jobs](native-launch-contract.md#kept-jobs) already work this
  way: they save a recipe, then check the program and its grants again at
  each boot.
- **Opening one starts new jobs.** It does not resume old ones, and it does
  not restore authority that has expired.
- **A saved graph can be a node** in another, showing only the ports it
  exports. It pins the versions of its components.
- **History obeys today's policy.** Looking at an old graph shows nothing
  the viewer may not see now.
- **Replay.** If a recording holds every message a job received, that job
  can be replayed alone. Replaying a whole graph together needs more:
  [replay](native-replay.md) does not yet cover child programs or threads.
  Recordings contain what was delivered, so they are as sensitive as it was.

## What exists and what is missing

| Needed | Today |
| --- | --- |
| Jobs with grants and budgets | Yes |
| Recipes checked again at boot | Kept jobs, at most 8 a volume, without write grants |
| Revoking a live grant | File and directory grants |
| Program-to-program data | None found. Output goes to the console, printable ASCII only |
| Waiting on several inputs | None found |
| Typed messages and capability passing | Designed: protocol EP1 to EP5 |
| Cell views | Text console on the framebuffer; no program can draw a grid |
| Pixel views | Need shared mappings and the [graphics service](future-systems-plan.md#10-real-graphics-output-l) |

## Order

It follows [the workbench](workbench.md): one combined image (U1), then
program input and output (U5). Each step ends with something Earnest can use.

1. **WG0, contract.** Ports, the three modes, who pays, reach, and changing
   a running graph. *Done when* Earnest has approved it.
2. **WG1, one connection.** `connect`, `disconnect` and `connections` at the
   console join two jobs, as a stream or an observation, using the
   protocol's message header. *Done when* a full buffer, a receiver that
   dies, a revocation and a refused cycle all behave as WG0 says.
3. **WG2, a drain.** Waiting on several inputs; status reports; several jobs
   into one view with a filter on each. *Done when* Earnest can watch
   several jobs in one place, and a stuck drain that only observes them
   does not slow them.
4. **WG3, a desktop made of cells.** Views as character grids, panes, focus,
   and a desktop component that runs over serial and on the framebuffer.
   *Done when* a shell runs inside the desktop, the desktop was started from
   a shell, and it cannot read a view it only arranges.
5. **WG4, saved graphs.** Definitions, the graph service, approval of graphs
   that agents submit, and the reach check. *Done when* a graph survives a
   reboot, one with a changed component is refused, and new reach is shown.
6. **WG5, transformations.** Lub nodes made at the prompt and saved, after
   Lub is the shell. Graphs as nodes.
7. **WG6, sensitive sources.** Content filters, fingerprints and opaque
   handles, with tests that try to get round them.
8. **WG7, pixels.** Graphical programs in panes, and free placement with
   zoom, on the graphics service.

Connections stay inside one sandbox until WG4, because crossing one needs
the reach check. Home sandboxes themselves are not built yet either.

## Decided

By Earnest, 25 December 2026:

1. A connection may cross sandboxes, but only when opened from outside.
2. An agent may not start a graph that outlives it without asking, unless a
   per-sandbox switch allows it.
3. There is no distinction between desktop and command line. A desktop is a
   visual representation that you build, and it exists in a pane.

## Still open

- Where the graph service runs: in the resident, or as an ordinary program
  holding narrow rights. Recommended: the resident enforces connections; an
  ordinary program handles definitions, layout and approval requests.
- Whether WG1 waits for the protocol's local rings (EP4), or starts with a
  simple copied buffer behind the same interface. Recommended: the simple
  buffer, so that use comes first.
- How the reach check describes a large graph in a few words.
- How components with changed ports are versioned.
