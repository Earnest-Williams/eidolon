# Home sandboxes: latent and active sandboxes, phantoms and commits

**Status: design direction, agreed 4 December 2026. Nothing is
implemented.** [Connections](#connections-the-one-standing-path) were added
on 26 December 2026 from Earnest's decisions of 25 December in the
[live connections plan](live-connections-plan.md). The model and the rules in
[The model](#the-model) and [The four movements](#the-four-movements) are
agreed. The items under
[Proposals awaiting a decision](#proposals-awaiting-a-decision) are
recommendations that Earnest has not yet confirmed.

## Goal

On Earnest's Fedora machine a single setup step turns a project folder into
a working environment: entering the folder selects the right environment,
and nothing is installed into the base system. Even the everyday shell runs
in its own environment, and the base environment is never used. That
arrangement gives isolation by convention only.

Eidolon should keep the same ease of use and make the isolation real. Once
a folder is set up as a sandbox, everything made in it belongs to it, the
code that comes from it runs only in it, and nothing leaves it unless the
user explicitly moves it out.

## The model

**The shell's sandbox.** The user's everyday shell runs in a sandbox like
everything else. The system's own sandbox is the equivalent of the unused
base environment: user work does not happen there. Ordinary folders, such
as `Documents`, are part of the shell's sandbox.

A user may have several [workspaces](live-connections-plan.md#workspaces)
under one login, each with its own base environment (Earnest,
26 December 2026). A workspace's base environment is its shell's sandbox, so
there is one for each. Workspaces are
[walled off](live-connections-plan.md#the-wall-between-workspaces) from each
other: by default code in one cannot see another's shell sandbox or its
projects. The user is outside all of them and can open the wall.

**Project sandboxes.** A folder becomes a sandbox only when it is
explicitly set up as one, for example `/proj/eidolonfs/` or `/proj/editor/`.
Setup is a single step.

**Home sandboxes.** Every object has a home sandbox.

1. An object belongs to the sandbox of the program that created it.
   `notepad.exe` is installed in the shell's sandbox, so
   `notepad.exe new_design.txt` runs there and `new_design.txt` belongs to
   the shell's sandbox.
2. **Code runs in its home sandbox.** If `edit.app` was built in
   `/proj/editor/`, then `edit.app revised_edit_design.txt` runs in the
   editor sandbox and the file it creates exists only there.
3. **A file can never be executed outside its home sandbox.** Using it from
   outside (a [phantom](#phantom)) gives a pointer to code that still runs
   in its home sandbox.

**Latent and active.** A sandbox is in one of two states.

- A **latent** sandbox is a labelled region holding objects. It runs
  nothing and has no core allocation. Creating and editing objects in it
  from outside does not activate it: that work runs in the shell's sandbox.
- A sandbox becomes **active** when something whose home is that sandbox
  executes. It then receives a share of core time from its
  [core pool](native-processes-and-core-pools.md) (a quota share, or dedicated cores if its
  pool is configured that way). When nothing in it runs, it returns to
  latent and its idle share is lent to other sandboxes.

**Seeing is not using.** From outside a sandbox, its contents can be listed:
`ls /proj/editor/` shows the names and metadata of its files. Reading,
editing or running them from outside requires one of the explicit
movements below, or a [connection](#connections-the-one-standing-path)
to a program running there.

## The four movements

"Down" is towards the shell's sandbox; "up" is into a project sandbox.
Every movement is explicit, and only the outer side can start one. Code
inside a sandbox can start none of them.

| Movement | What happens | Started by |
| --- | --- | --- |
| [Move in](#move-in) | An object is placed into a sandbox folder and re-homed there. | The user, from outside |
| [Phantom](#phantom) | An inner object is used from outside: a pointer to the original plus a private diff. The original is untouched. | The user, from outside |
| [Commit up](#commit-up) | A phantom's diff is applied to the original, at save time or later. | The user, from outside |
| [Commit down](#commit-down) | An inner object is handed to the shell's sandbox, which then owns its own copy. | The user, from outside |

Handing an object down is never required. An object that stays in its
sandbox can be executed or modified only from within that sandbox, or
through these movements.

### Move in

Placing an object from the shell's sandbox into a sandbox folder, as when
`new_design.txt` is moved from `Documents` to `/proj/eidolonfs/`, re-homes
it into that sandbox. Giving something inward is the safe direction, so no
further confirmation is needed beyond the move itself. (See
[proposal 4](#proposals-awaiting-a-decision).)

### Phantom

Using an inner object from outside creates a **phantom**: a new binding in
the outer namespace that points at the original object by its persistent
ID, together with a private diff.

- A phantom records the **base generation** of the original it points at.
- Saving through a phantom writes only to the phantom's diff. The original,
  and the sandbox it lives in, see nothing.
- A phantom can be inspected (`diff`), kept indefinitely, or discarded.
- A phantom of an executable is still only a pointer: running it runs the
  original in its home sandbox, never outside.

### Commit up

**Commit up** applies a phantom's diff to the original. It can happen:

- **at save time:** an editor offers "save up" beside "save", meaning save
  to the phantom and commit up in one action;
- **later, from the shell:** `commit up FILE`, or `commit up /proj/editor/`
  to review and then commit every pending phantom diff for that sandbox.

Rules:

- **Base generation.** If the original has not changed since the phantom's
  base generation, the diff is applied directly. If it has changed, for
  example because code in the sandbox kept working, the result is a
  three-way merge. Clean merges go through; conflicts are shown to the user
  and never resolved silently.
- **A new generation, not an overwrite.** The previous version stays in the
  object's history, and the commit records a receipt: changed from outside,
  by whom, from which phantom. Inside the sandbox it is always possible to
  tell which edits came from outside.
- **Open files are not changed underneath a program.** A handle opened in
  an active sandbox keeps its generation; the program sees the new version
  when it reopens the file, or through a change notification if it asked
  for one.
- **Afterwards** the phantom's diff is empty, and the phantom is a plain
  pointer pinned to the new generation.

### Commit down

**Commit down** hands an inner object to the shell's sandbox, which then
owns it. Code that is committed down may run in the shell's sandbox from
then on, so committing down an executable is the one way code moves
outward, and it is always a deliberate act.

## Connections: the one standing path

The four movements move objects, once each. A **connection** is different:
it links two running programs and stays open until it is disconnected,
expires or is revoked. A one-off **send** between running programs follows
the same rules. The [live connections plan](live-connections-plan.md#crossing-a-sandbox)
holds the full design; these are its rules at a sandbox boundary.

- **Opened only from outside,** by a party with authority over both ends.
  This keeps the rule that inner code starts nothing.
- **Asking needs permission to ask.** By default inner code cannot even ask
  for a connection, an outside file, a device or anything else beyond its
  sandbox. *Permission to ask* is a grant, made from outside for one named
  sandbox and one kind of request, that lets it ask. It is never a default,
  never inherited, never carried in by a saved graph, and starts very
  narrow. The outside still decides each request, and being approved often
  never widens that permission.
- **Data that crosses is not promoted.** A file saved outside from bytes a
  sandbox sent keeps its origin. It may be read under the receiver's
  grants, but it may not be launched outside until it is
  [committed down](#commit-down). This limits rule 1 of
  [the model](#the-model): the receiver created the file, but not the code
  in it.
- **What this cannot stop.** Eidolon checks launches. It cannot stop an
  interpreter already running outside from evaluating text it receives;
  that program is limited only by its own grants. Connecting a sandbox to
  a powerful receiver is therefore a decision in its own right.

## Security properties

- **Code never runs outward.** Code runs in its home sandbox, or (under
  [proposal 1](#proposals-awaiting-a-decision)) in a sandbox nested inside
  it. It reaches an outer sandbox only by being committed down.
- **Nothing leaves a sandbox on its own.** Inner code cannot start any
  movement or open any connection. Once the outside has opened a
  connection, data flows along it without further approval, within that
  connection's limits, until it ends.
- **Listing is not access.** Seeing names and metadata from outside grants
  nothing. Reading, editing and running each need a movement.
- **Name resolution never adds authority,** as in the
  [namespace design](eidolonfs-namespace-design.md). A phantom is a binding
  to an existing object, not a new right over the sandbox it lives in.

## How it fits what exists

- **EidolonFS** already gives objects persistent IDs independent of their
  names and allows many bindings per file. A phantom is a new binding to a
  copy-on-write object that refers to the original by ID. Generations
  provide the base generation; sub-file deduplication stores a phantom's
  diff as only the changed chunks.
- **Copy-on-write working copies** ([M105](history/native-workspaces-m105.md),
  [checkpoints](native-working-copy-checkpoints.md)) already implement the
  core mechanism of a phantom: a view pinned to a base generation, private
  edits, a sealed batch, explicit publication with a receipt, and refusal
  when the base has changed. Commit up generalises that refusal to a
  three-way merge. The rest of M105's limits (boot-local, bounded edits,
  one working copy at a time) are what this design removes.
- **Drafts and receipts** ([M104](history/native-directory-drafts-m104.md)) are the
  publication mechanism for commit up and commit down, including lineage
  rules.
- **Core pools:** activation is a pool allocation, and latent sandboxes
  hold none.
- **Settings that inherit** ([plan, section 4](future-systems-plan.md#4-settings-that-inherit-m)):
  the "sandbox" level becomes the home sandbox, which gives it the durable
  identity that level has been waiting for.
- **Agents** ([plan, section 5](future-systems-plan.md#5-an-interface-for-agents-l)):
  an agent works in its own sandbox. The user inspects its results through
  phantoms and then commits them up into a project or down into the shell's
  sandbox. This is the existing "the agent proposes, the controller
  publishes" model in this vocabulary.

## Proposals awaiting a decision

1. **Tools are lent inward, never run outward.** Inside `/proj/editor/`,
   tools whose home is the shell's sandbox (`ls`, a compiler, an editor) run
   *in the editor sandbox*, with only that sandbox's authority. Otherwise
   every project file a shell tool touched would become a phantom. Code born
   in the editor sandbox still never runs in the shell's sandbox unless it
   is committed down.
2. **An inner sandbox sees only its own folder,** the tools lent to it and
   whatever was moved in. Using an outer file from inside would also create
   a phantom, so an inner sandbox cannot read the shell's other files.
3. **Phantoms are pinned to a generation,** with an explicit rebase to move
   one onto a newer original, rather than following the original live.
4. **Moving an object inward re-homes it** without further confirmation, as
   described under [Move in](#move-in).
5. **With several workspaces, "the shell's sandbox" means the one the user
   is working in.** Commit down goes to the base environment of the
   workspace where the command is given, and never to another one.
6. **A project sandbox belongs to the workspace it was set up in,** even
   while nobody is using it. The user can deliberately open it in a second
   workspace, once the system has checked that they realise it is already in
   use in the first (Earnest, 26 December 2026). That opens the wall between
   the two for that project only.

## Open questions

- **Setup:** what the single setup step records (the sandbox's identity,
  pool, settings and tool list), and where that record lives.
- **Nesting:** may a project sandbox contain further sandboxes, and do the
  same rules apply at every level?
- **Other authority:** this design covers objects. Network access, devices
  and credentials still need grants; how those attach to a home sandbox is
  open. Asking for one from inside needs a
  [permission to ask](#connections-the-one-standing-path).
- **Origin marks:** which encoding to use for logical version links and
  how a compiler can establish finer dependencies than the
  [task-level fallback](provenance-retention.md#what-survives).
- **Many phantoms:** several phantoms of the same object each keep their own
  diff; committing one up makes the others' base generations stale.
- **Directories:** whether a whole directory can be used as a phantom, and
  how renames and deletions inside it are represented.
- **Removing a sandbox:** what happens to objects that were never committed
  down, and to phantoms that point into it.
