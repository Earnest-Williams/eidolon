# Linux host tools

The Q35 resident image can request a named host tool on private COM2. The
operator opts in twice: the Linux adapter exposes explicitly pinned jobs,
and the Eidolon operator grants one tool to a stored resident at launch.
A model reply, a conversation entry and a tool transcript are data, not
authorization. There is no remote shell, arbitrary argument or host path
in the request.

## Configure a host

Run the adapter unprivileged on a dedicated Linux worker with Bubblewrap,
private COM2 pipes and the normal toolchain (Git, Python 3, binutils,
Clang/LLD, Make, QEMU and OVMF). The worker needs working unprivileged user,
PID and network namespaces. Use service-level CPU, memory and process
limits for aggregate resource control; this is not a hardened multi-tenant
executor. Keep trusted repositories and host secrets out of system
toolchain directories. Never run the adapter as root or attach the pipes
to an untrusted outside service.

Example operator-owned configuration:

```json
{
  "host": "linux-test",
  "tools": {
    "lub-test": {
      "repo": "/srv/git/lub",
      "pin": "7e7b376f68527b22e85da66da6e87ab5dcc8ed39",
      "profiles": ["fixed-point", "differential"],
      "max_seconds": 90
    },
    "boot": {
      "repo": "/srv/git/eidolon",
      "pin": "ea29c18c9d4ebcaba942ad89f46bce67dfe32ef1",
      "profiles": ["q35-seed"],
      "max_seconds": 120
    }
  }
}
```

Keep the exact commit objects locally; requests never fetch from the
network. `lub-test` runs the named real Lub gate. `boot` builds the
ordinary x64 seed and boots it under QEMU/TCG with the fixed Q35 profile.
It returns the serial transcript and the outcome, including early QEMU
exit or completion at the kernel/PCI markers. Both accept an optional
patch of at most 64 KiB.

Generate the operator-visible inventory with
`python3 tools/tool_host.py host.json > machines.json` and add
`--file /system/machines=machines.json` to the operator's
[`tools/mkefs.py`](../tools/mkefs.py) image build. It lists the host,
profiles, pins and authority, but not local paths. Regenerate it when
the configuration changes. This inventory is a record, not a grant;
the adapter enforces its own config regardless of what the disk says.
Start [the COM2 adapter](host-model-capability.md) with the additional
`--tools host.json` option. Start a new adapter with each VM boot and
new private pipes. No tools are offered if the option is omitted. The
adapter outlives a guest `reboot` inside the same VM. Request IDs count
up from a random per-boot base, and an ID that falls back or leaps marks a
new guest session: the adapter answers it and cancels any job left from
the previous session without sending its result.

Each job runs against a fresh Git archive in private, size-bounded
temporary filesystems, with a read-only host toolchain but no repository,
home, network, host devices or inherited credentials. A missing sandbox
is a refusal, not a fallback to executing directly on Linux. No job
writes into the operator's checkout. Host jobs are for testing, not
publishing.

## Guest ABI

In the resident image, `start --resident --grant tool:lub-test
/work/PATH` and `tool:boot` grant distinct authority. They are not
inherited by other programs. The startup capability has kind 4096 and
handle 1 (`lub-test`) or 2 (`boot`).

Use `en_tool_submit`, `en_tool_read` and `en_tool_close` from
[`guest/native_user.h`](../guest/native_user.h). Call 43 begins, appends
and submits the request in mailbox-sized pieces. The header is tool ID
(u8), profile length (u8), time limit in seconds (little-endian u32),
40 ASCII hex characters of the pin, then the named profile; patch bytes
are appended separately. Call 44 polls the request and returns a status
plus a piece of its bounded transcript (up to 32 KiB total); a completed
read with zero bytes indicates the end. Close the ID to release it or
cancel an in-flight request. The kernel also cancels the request when
its owner ends. Only one exchange is outstanding at a time. COM2 frames
7, 8 and 9 carry request, result and cancel respectively.

A tool without the right grant is logged as denied; a tool or pin the
host does not offer returns `not-offered`. Bad requests, busy, an
unavailable worker, job failure and timeout have distinct statuses. The
guest and host enforce independent deadlines; an operator cap can
shorten the host deadline. Results and assembled but unsent requests
expire after 30 seconds. Polling yields briefly to the console.

`make check-tool-host` checks framing and bounds without QEMU. The
release register uses `make check-guest-host-tool-wire` with a deterministic
wire fixture; the dedicated L4 workflow runs the real Linux jobs.
Run `make check-guest-host-tools LUB_TOOL_REPO=/srv/git/lub` on a
namespace-capable Linux worker to check both Q35 NVMe sector sizes.
The Lub checkout must contain the example pin; the boot pin defaults
to the current Eidolon commit.
