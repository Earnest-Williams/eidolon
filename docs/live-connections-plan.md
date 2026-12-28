# Live connections, workspaces and panes

[Project status](../PROJECT-STATUS.md) · [Build steps](future-systems-plan.md#15-live-connections-panes-and-desktops-l) · [Background](workspace-graph-plan.md)

**Status: design direction. Nothing here is built.** This is the short
plan, written on 27 December 2026. The
[background document](workspace-graph-plan.md) keeps the longer reasoning
from revision 4.1. Where the two differ, this one wins.

Entries marked **decided** are Earnest's. Everything else is a proposal,
except the [derived points](workspace-graph-plan.md#other-points-recorded-in-revision-41)
in the background document, which follow from his decisions.

## What it is for

You start a build and a test run. You connect both to a small program that
keeps only the errors, and connect that to a pane on your screen. While
everything runs, you change the filter to show warnings too. You close the
pane and the jobs carry on. You save the arrangement and open it again
tomorrow.

Today no two running programs in Eidolon can exchange data. This plan adds
that, and the views and workspaces built on it. It doesn't change
[Eidolon's purpose](purpose.md) or reorder the roadmap.

## Words

| Word | Meaning |
| --- | --- |
| **Job** | A program that is running. |
| **Connection** | A standing link from one job to another. It lasts until it is disconnected, expires or is revoked. |
| **Send** | Moving one thing once, leaving nothing connected. |
| **Graph** | A set of connected jobs. It may contain loops. |
| **Collector** | A job that takes several inputs, filters or combines them, and shows the result or passes it on. |
| **View** | What is shown: text, a picture, a list. |
| **Pane** | The place where a view is put. |
| **Desktop** | A program whose view arranges other views. It lives in a pane, and there may be several or none. |
| **Workspace** | A place you work in, with a base environment and everything open in it. One login may have many. |
| **Meta workspace** | The place above all the workspaces, which sees them all. |
| **Home sandbox** | The sandbox an object belongs to, such as a project folder's ([design](sandbox-homes.md)). |
| **Budget** | A limit on time, memory, processor use, messages or money. |
| **Permission to ask** | A grant that lets code in a sandbox ask for something outside it. |
| **Reach** | Where data could end up through all the connections together. |

## Connections

- **Anything can move between panes** (decided): a stream, a changing value,
  one item, a file, or a live handle.
- **Three ways to deliver.** *Reliable:* the sender waits when the receiver
  is full. *Observing:* the sender never waits, and the receiver is told how
  much it missed. *Latest value:* only the newest value matters.
- **Watching never slows what is watched.**
- **Loops are allowed from the first version** (decided). Budgets bound them,
  and the system reports a loop in which every job is waiting on another.
- **A graph has one budget for all of it.** Starting or replacing jobs does
  not reset it.
- **A graph that runs out of budget is suspended and reported** where that is
  safe (decided). It is kept for a limited time, then released. Its
  definition and saved files stay.
- **Every graph has an owner, and every chain of owners ends at a person**
  (decided).
- **An agent needs approval to start a graph that outlives it,** unless a
  switch on its sandbox allows it (decided).
- **Closing a view doesn't stop the job.**
- **A saved graph holds no live authority.** Opening it checks every grant
  again.

### Crossing a sandbox

- **A connection across home sandboxes is opened only from outside**
  (decided). Code inside cannot even ask unless it has been given permission
  to ask, which is never a default and starts very narrow (decided).
- **What crosses is not trusted to run.** A file made from what a sandbox
  sent may be read outside, but not launched there until it is
  [committed down](sandbox-homes.md#commit-down).
- **Check reach at open and when relevant conditions change.** Two harmless connections
  can together let private files out. The system shows any new reach before
  the connection opens, unless a switch already allows it.

## Views, panes and desktops

- **There is no separate desktop world** (decided). A desktop is something
  you build, in a pane. Anything it can do with a mouse can also be done with
  a command.
- **Arranging is not reading.** A desktop can place a view without seeing
  what is in it or what is typed into it.
- **Approval prompts belong to the system.** No program can draw, read or
  answer one.

## Workspaces

A workspace sits between the login and the terminals or panes (decided). It
is like a virtual desktop that covers the terminals, the environment and
everything running, not only the screen. An "Eidolon" workspace might hold a
desktop, three terminals and a running build, while "writing" holds one
terminal.

- **Leaving is not closing.** Jobs carry on, within their budgets, when you
  switch away. You can come back from another machine.
- **A workspace grants nothing.** What a job may do comes from its sandbox,
  its grants and its switches.
- **Agents have workspaces too,** and you can look into them.

### The wall between workspaces

Workspaces are walled off from each other, like the two sides of a "Chinese
wall" in a law firm (decided). What one side knows doesn't reach the other.
You are above the wall.

| What | By default | How you open it |
| --- | --- | --- |
| Seeing the other side | A job can't read, search or detect anything in another workspace. | You can look into all of them. |
| Connections | Each graph stays in one workspace. | You open a connection, or send one thing. |
| Base environment | Each workspace has its own. Tools can be shared, but not the files made with them. | You let two workspaces share one, which removes the wall for everything in it. |
| Projects | A project belongs to the workspace it was set up in. | You open it in a second one, deliberately (decided; see below). |
| Clipboard | Each workspace has its own. | You paste an item from the meta clipboard. |
| Your main agent | It works in one workspace at a time, with a separate memory for each (decided). | You let it into the meta workspace. |

**Opening a project in two workspaces** has to be deliberate, and the system
first checks that you realise it is already open in the other one (decided).
Only you see that check. A program that tries to open the project is told
only that it isn't available.

A service that works for several workspaces, such as storage or a model, must
not carry anything between them. Every opening is recorded and can be closed
again, but closing it doesn't recall what has crossed. The wall doesn't claim
to hide timing or load on shared hardware.

### The meta workspace

The meta workspace sees every workspace and leaks nothing down (decided).
Earnest's example is a meta clipboard: a key combination opens everything on
all the clipboards, sorted into categories.

- **Programs below can't tell that they are being looked at,** and can't
  receive or imitate the way in.
- **Pasting carries down the one item you chose,** and is recorded.
- **Little runs there:** the system's own views, and what you put there.

**Looking and acting below are separate switches, and acting starts off**
(decided). A rule against
*sending* would not be enough. An agent that has read something can retype
it, reword it or let it shape what it does, and no filter can reliably
recognise that. So the switch covers every way of affecting a workspace:
sending, typing, running a command, editing a file, changing a setting,
starting or stopping a program, and giving another agent instructions.

- **With it off,** the agent can look, and talk to you, and nothing else.
  Work inside a workspace is done by a separate instance of the agent that
  has only that workspace's memory.
- **With it on,** the agent may use what it knows from elsewhere, and that is
  acceptable, because you have chosen to trust its judgement. The system
  records what it did. It can't record where an idea came from.

These follow from it, and are proposals:

- **It can be set for one workspace or one kind of action,** and can require
  the agent to ask first.
- **Shared things count as below.** A tool every workspace uses, a system
  setting, or a message to the outside that could come back in are all ways
  down.
- **Looking can't be undone.** An agent moved back into a workspace starts as
  a fresh instance. Its memory from above stays above.
- **Your approval can carry a hint.** A request you approve may reveal
  something by what it asks for. The prompt should say that the agent has
  seen other workspaces.

## Authority is set by switches

Everything is a switch (decided). The main agent starts very restricted and
gains authority as you come to trust it, and nothing prevents giving it full
authority on day one (decided). Where this plan says something is limited or
refused, that is how the switch starts.

- **Power and permission are separate** (decided). One switch says whether an
  agent is able to do something, another whether it must ask first.
- **Only you change a switch,** or someone you have given that to. An agent
  can suggest a change. Being approved many times never changes one.
- **What it has read is recorded, not held against it.** Once you allow it to
  send without asking, the record causes no prompt. The wall between
  workspaces is the exception and has its own switch.
- **Anything done to the system can be undone** (decided). What has been sent
  outside can't be called back.
- **You can always look, and take authority back.**
- **Everything works without an agent** (decided).

## First steps

The first useful result is **a build and a test run in one pane, errors
only**. Work that doesn't serve that can wait. It needs the first four
[build steps](future-systems-plan.md#15-live-connections-panes-and-desktops-l):

1. **A contract** for one connection: commands, limits, failures and tests.
2. **One connection** between two ordinary jobs, opened by you at the
   console. It records who received what and checks reach.
3. **Several inputs,** loops, and a budget for the whole graph.
4. **A collector** with a filter for each input, shown on the text console.

Steps 1 and 2 follow the [workbench plan](workbench.md#proposed-sequence)
(decided). The rest are not scheduled. Workspaces come later: returning to
one needs panes, and the wall needs [home sandboxes](sandbox-homes.md).

## Provenance and retention (decided 28 December 2026)

Follow the [retention policy and contract tests](provenance-retention.md).
Record origins separately from restrictions and audit history. Queued
items carry their restrictions. Recheck affected paths before new
exposure, including outputs already open. Keep restrictions with surviving
state even after disconnect or history rotation. Record bounded delivery
summaries without copying message contents by default.

## Local transport (decided 28 December 2026)

The first connection uses a bounded copied buffer. A build and a test run
can send diagnostics to a collector without waiting for EP4. Keep this
implementation as the reference for tests and as a fallback where rings
are unavailable. Choose the transport when opening the connection and
keep it until close.

Both transports carry the same [protocol messages](eidolon-protocol.md#live-connections-between-programs)
with Lub schemas. Ordinary programs see no buffer pointers, offsets or
ring descriptors. The connection enforces grants, reach and delivery
rules. Charge logical messages and bytes independently of how many
copies the transport makes. Account separately for physical resources
such as pinned frames.

Run the same contract tests against each transport with identical inputs
and a controlled schedule. Compare what the jobs and operator observe:

- Check reach before opening, refuse missing grants and record who
  received what.
- Fill the buffer. Check ordered delivery and sender waiting for reliable
  streams, uninterrupted sending and exact loss reports for observers,
  and replacement of stale values for latest-value streams.
- With no data credits left, report suspension, revocation and peer loss.
  Check that revocation prevents further use of the revoked grant.
- Compare logical budget charges and delivery records across transports.

Make EP4 shared-memory rings the local default once they pass these tests,
meet EP4's own exit criteria and show a measured performance advantage
on representative local traffic.

## Later

These stay in the [background document](workspace-graph-plan.md) until
something needs them. The danger this plan guards against first is a
colleague's own mistake, not a hostile stranger.

- Using a secret without seeing it, and recognising one without knowing it.
- Remote machines that can't be trusted to keep the rules.
- Pictures, video and wiring programs together with a mouse.
- Replaying a whole graph.

## Open questions

- May permission to ask cover a connection for a set time or amount, or does
  every item need its own yes at first?
