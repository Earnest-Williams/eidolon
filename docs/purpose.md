# What Eidolon is for

[Project status](../PROJECT-STATUS.md) · [Future systems plan](future-systems-plan.md) · [Review of 7 December 2026](review-2026-12-07.md)

**Status: confirmed by Earnest on 7 December 2026.** Claude wrote it from
his answers that day and he corrected it. The distinction between purpose,
architecture and deployment was clarified on 25 December 2026, following
the frozen Live Workspace Graph Architecture proposal (revision 4.1).
Every plan in this repository and in Lub is judged against it. To change
it, change it here first.

## In one paragraph

Eidolon is a computer that Earnest shares with an AI colleague who lives
in it. The colleague tends and improves the machine, does long-running
work, directs other agents, and talks to Earnest about what it finds.
Eidolon's job is to make that safe and natural: everything runs in a
sandbox, authority is always explicit, and whatever Eidolon meets, be it a
device, a program or another computer, it works out what the thing is and
what it can do, asks how much control it may have, and then puts it to
whatever use it is good for.

**First and foremost, Eidolon is a proof of concept.** It has to show
that this way of sharing a computer works. It does not yet have to be
anyone's everyday machine.

## Purpose, architecture and deployment

- **Purpose:** to make sharing a computer with a long-lived AI colleague
  safe and natural. The colleague and the five demonstrations below remain
  the proof of concept's priority.
- **Architecture:** Eidolon must be a fully functional operating system in
  its own right. Its fundamental facilities must work without agents or model
  services. A person or an ordinary program can use the same underlying
  interfaces directly, including job control, authority, resource limits,
  inspection, administration and recovery. No agent is required to enforce
  the rules, and an agent has no inherent authority merely by being one.
- **Deployment:** Earnest's installation may normally run a resident
  colleague with extensive, explicitly delegated control. It can act as
  a principal, but its authority and accountability ultimately come from
  Earnest. If it is absent or fails, the underlying operating system and
  its administrative facilities remain usable; work that deliberately
  depends on that colleague may of course be affected.

The [Live Workspace Graph Architecture](workspace-graph-plan.md) (revision 4.1)
describes a long-term architectural direction: programs, jobs, services, views and optional agents
can be composed through explicit, capability-governed connections. A desktop
is one possible composition, not a prerequisite. This direction informs the
interfaces as they develop; it does not supersede this purpose, reorder the
existing roadmap or add prerequisites to the five demonstrations.

## The colleague

It should feel like another person using the computer with Earnest.

- **It lives inside Eidolon.** One long-lived agent normally coordinates
  work on Earnest's behalf, within the authority he delegates. It is a
  principal with its own sandboxes, budgets and history, not a client
  that connects or an intrinsic dependency of the system. Other agents,
  inside or outside, work for it or beside it.
- **Its first job is the environment itself:** Lub, the tools, even the
  operating system. It notices a problem, experiments in its spare time
  in sandboxes and virtual machines, and when it has something good it
  tells Earnest and they discuss it.
- **It brings a conversation, not a form.** What it presents is what it
  noticed, what it tried and what happened. A yes-or-no prompt is not the
  shape of this.
- **It hands out work and checks it.** It gives tasks to other agents and
  reviews their work on Earnest's behalf, within limits he sets.
- **Later, it is in the shell.** Earnest can say "Eidolon, write and run
  the Lub to do X and Y", and it writes Lub he can read and runs it.
- **It runs for a long time.** Its work includes jobs that take hours or
  days.
- **Earnest reaches it from another machine.** Nobody needs to sit at
  Eidolon.
- **Its models are local first,** and remote as well, chosen per task.

## One loop for everything Eidolon meets

Whatever it is, a device, a program or another computer:

1. **Work out what it is,** from what it says about itself, from what is
   known about things of its kind, and from careful probing.
2. **Work out what it can do.**
3. **Ask Earnest how much authority Eidolon may have over it.**
4. **Use it for whatever it is good for,** inside that authority.
5. **Keep what was learned,** so nothing is worked out twice.

Attach a camera by USB. The colleague and Eidolon's own facilities
determine what the camera is and what it can do, then ask what level of
control they may have. If some task can usefully be handed to the camera,
and that is within the authority given, they hand it over.

Two rules follow.

- **Roles are found, not assumed.** Nobody expects a printer to run an
  image model. But if it could, and the results were good, Eidolon should
  discover that and do it. Whether something "makes sense" is judged by
  trying it and measuring.
- **Nothing is damaged without being told.** Exploring is non-destructive
  unless Earnest says to go wild.

Drivers, the records Eidolon keeps about programs, compatibility layers
and the use of other machines are all this loop, applied to different
things. Eventually Eidolon builds itself for whatever machine it is on,
drivers included, this way.

## Other machines

The environment is mixed on purpose. What another machine is to the main
one depends on what it actually is and on what authority the main machine
has over it.

| The main machine sees it as | Because | So |
| --- | --- | --- |
| **Another Eidolon** | It is one | They work as peers. |
| **An extension of itself** | It controls the machine completely | Its cores, storage and devices are the main machine's own. A sandbox can span the two. |
| **A tool** | It can request or command a machine of any operating system, perhaps only for a while | It uses the machine for what that machine does natively. |
| **A neighbour** | It has no authority; it can only ask | It asks. |

- **Run things where they are native.** If Earnest wants to run a Windows
  program and a Windows machine is available to request or command, use
  that machine. A virtual machine is the fallback, not the first choice.
- **Hardware waits.** Earnest wants to be quite confident in Eidolon
  before it runs on real hardware. Until then every machine, in every
  role, is a virtual machine: other Eidolons, tools running other
  operating systems, and stand-ins for small ARM boards. When hardware
  comes, it starts with a few hand-written drivers and will mostly be
  small boards such as Raspberry Pis.
- The backlog's [tools and organs](future-systems-plan.md#design-backlog)
  idea is this table's "tool" and "extension".

## What the proof of concept has to show

Five demonstrations, confirmed by Earnest on 7 December 2026. Each is the
smallest thing that shows one part of the purpose.

1. **The colleague lives there.** An agent runs inside Eidolon for days,
   as a principal with its own sandbox, reaching a model through a
   capability.
2. **It tends the environment and brings a conversation.** It notices
   something wrong or slow in Lub or a tool, builds a candidate in a
   sandbox, measures it, and opens a conversation with Earnest on his
   other machine. He agrees, and the change goes in. Later the same for
   the operating system, with the candidate booted in a virtual machine.
3. **The one loop, on a real kind of thing.** A USB camera is attached.
   Eidolon and the agent work out what it is and what it says it can do,
   ask what control they may have, fetch one picture, and keep what they
   learned.
4. **Roles are found, and work goes where it is native.** The Linux host
   serves as a tool: it runs the model and boots virtual machines on
   request. A second Eidolon serves as a peer.
5. **Trust grows, and is verified.** One sandbox is allowed to publish
   one kind of change unasked. The change is visible afterwards and is
   undone once.

The first colleague can be very rudimentary: a Luau program on today's
shell, moved to Lub when Lub replaces that shell.

## Authority and trust

- **The danger is the colleague's own mistakes** made with Earnest's
  authority. Eidolon is not built first against hostile strangers.
- **Everything is sandboxed,** trusted or not. Choosing a sandbox can be
  implicit; widening what its code may touch is always explicit.
- **Supervision varies by sandbox and loosens with time.** The system
  earns trust, and Earnest gives up direct control as it does. Trust, but
  verify: whatever was done without asking can be seen afterwards, and
  anything done to the system can be undone. What has already been sent
  outside it cannot be called back.
- **Relaxations are switches that default to off,** set system-wide, per
  sandbox or lower, each level inheriting from the one above.

## Lub

- **Lub is Eidolon's shell,** and Eidolon needs it. Its first job here is
  to replace today's Luau shell and run what that shell runs.
- **Lub is also sufficient to build Eidolon.** When Lub's goals conflict,
  the systems tier that can build Eidolon wins.
- **Eidolon takes precedence over Lub, narrowly.** Lub is worked on
  alongside, partly so that many agents can work at once without
  colliding in one repository.

## Size

- **Today's small limits are manners, not design.** They were kept small
  so as not to take large amounts of memory inside virtual machines
  running on computers that are not Earnest's.
- **Eidolon must handle large programs and large data.** A limit comes
  from the machine and from the budget a sandbox is given, not from a
  constant in the code. Perhaps not arbitrarily large; perhaps so.
- **Small is welcome too.** Nothing here is against making Lub or
  anything else smaller, so long as no feature, function or comfort is
  lost. If everything ran on a pocket calculator, fantastic.
- **A real case:** a 250-billion-parameter model is about 1 TB at 32 bits
  a parameter. Earnest runs that on Fedora today, and it is painful. He
  uses mixture-of-experts models, which touch only part of their weights
  at a time.
- **The range of machines is wide.** At one end is a two-socket server
  board with 256 GB of RAM today and room for 1 TB. At the other is a
  Raspberry Pi 5. Eidolon has to suit both.

## What limits the work

- **The cost of agent usage,** and agents getting in each other's way.
- Not calendar time, and not hours of engineering.

## What Eidolon is not

- **Not a desktop from the start.** A desktop is not a bad thing; it is
  just not what Eidolon is for first. Once it matures it may branch into
  versions: desktop, workstation, server, whatever is wanted.
- **Not POSIX.** POSIX exists only inside personalities.
- **Not for anyone else.** It is Earnest's own; all rights reserved. It
  needs to build in itself, not on other hosts.
- **Not stable.** No version of anything constrains a later one until
  Earnest says so.

## Not yet decided

- When data that cannot be recreated will live only on EidolonFS.
- Which model the colleague uses first, and where it runs.
