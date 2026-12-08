# M62: Broker budgets and failure containment

M62 updates the existing resident storage broker fixtures. It does not
change EidolonFS, the package format, or who can publish a transaction.

## Runtime changes

- The scheduler carries the local APIC countdown in and out of each
  ring-3 entry. A client receives one 8,000,000-tick allowance per
  accepted console input. The service receives a separate allowance per
  request or candidate probe. Returning through a syscall does not
  reload the original allowance. These are local APIC ticks, not a
  portable wall-time promise.
- Client trap and serial-output budgets are also per input and per lane:
  256 entries and 4,096 output bytes. Switching console lanes does not
  renew a lane's allowance. Accepting a line or explicitly restarting
  the lane does. Service operations retain their existing three-entry
  protocol cap.
- In the multi-client fixture, an unrecognized client call follows the
  same lane-local stop path as other abnormal exits. The supervisor
  revokes the lane's handles, preserves the peer, and stays available
  for the existing restart command. The single-client fixtures still
  stop on a client fault.
- If the active broker fails and its replacement cannot be verified,
  the supervisor stays up and storage requests fail closed. Only a
  successful candidate probe and epoch switch can reopen that route.
  Receipt lookup on an unresolved filesystem still fails closed.

## Verification

- [Counter and scoped-file broker](../../evidence/m62-broker/qemu-broker.txt):
  both Q35 NVMe sector sizes; existing broker restart, before/after
  publication handling, and cold replay.
- [Multi-client broker](../../evidence/m62-broker/qemu-broker-multi.txt):
  both sector sizes; existing per-lane capabilities and restart tests,
  plus 96 ordinary inputs per lane, alternating lanes and checking
  the backing image was unchanged.
- [Native Luau](../../evidence/m62-broker/qemu-native-source.txt):
  both sector sizes; compiler and REPL, publication, and cold runs.

```sh
make OUT=build MACHINE=pc-q35-7.2 check-guest-broker check-guest-broker-files \
    check-guest-broker-multi check-guest-native-source
```

These checks exercise normal cumulative use over separate console inputs
and existing restart cases. They do not independently demonstrate APIC
expiry across multiple traps, the unexpected-call stop path, or failure
of both the active broker and its replacement. Native Luau still does
not use the restartable broker as its storage service. Controller reset
after an uncertain NVMe command and cold receipt resolution after a
failed flush remain open. No physical-machine testing was run.
