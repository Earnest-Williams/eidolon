# Paired boot trials

Eidolon should be able to try a new kernel and its matching state together
without risking the last confirmed pair. The low-level selector, not the
agent, owns the decision. The selection policy in `src/trial.c` is linked into the separate
`trial-selector` EFI image and also tested on the host.

A pair contains an image digest, state generation, and immutable state
manifest digest. These are identities, not just A/B labels. The selector verifies the image and payload before launch. After firmware
handoff, the running kernel rereads and verifies the selected payload with
its native VirtIO driver before recording health. The fixture has no agent
or user processes; the production boot path must keep these records out of
reach of ordinary agent scripts.

| Durable selection at boot | Decision |
| --- | --- |
| Confirmed only | Boot the confirmed pair. |
| Trial pending | Durably mark its attempt spent, then start that exact pair. If persistence fails or is uncertain, boot the confirmed pair instead. |
| Trial spent, no matching health | Boot the confirmed pair. Clear the candidate if possible without lowering the attempt counter. |
| Trial spent, matching health | Durably promote the exact pair before treating it as confirmed. If the commit is not acknowledged, boot the old confirmed pair on this invocation; the next boot uses whichever complete record is durable. |

Every journal write the selector cannot make is reported before the
fallback, as `EIDOLON_TRIAL_COMMIT_FAILED reason=io|readonly|sequence`, so a
fallback to the confirmed pair is distinguishable from an ordinary confirmed
boot. The status line is still `EIDOLON_TRIAL_CONFIRMED`, because that is
the pair that runs.

A new stage increments the attempt high-water mark even when retrying the
same pair. Staging must itself be durable before consumption. Pending
ignores health; spent considers health only when all three pair fields
and the current attempt match. The confirmed pair stays intact through
the whole trial. A consumed attempt is never rearmed by recovery. Selection
persistence is serialized and must not replay an older valid attempt
counter after it has acknowledged a newer one. This is a requirement on
the eventual disk journal, not a guarantee of the policy by itself.

## QEMU proof

The fixture uses one stable selector, two distinct kernel binaries, and
two immutable state payloads. The test verifies the running build marker
and the independently read state bytes after firmware handoff. With the
same raw disk across boots, it checks:

1. Boot the confirmed pair, then start a trial and force a restart before
   health is persisted. Reboot must run the original image and state.
2. Stage the same candidate again. Leave the prior attempt's otherwise
   valid health record present. It must not promote the retry.
3. Fail the durable consume operation before handoff. The trial binary
   must not execute even if the write reached the backing file but the
   acknowledgment did not. The same pending record on a read-only journal
   boots the confirmed pair, reports `reason=readonly` and leaves the disk
   unchanged.
4. Accept matching health, promote, and reboot again without depending on
   the health record. Both boots must run the newly confirmed pair.

The temporary raw disk uses 512-byte sectors: label at 0, host fixture
configuration at 1, alternating CRC32C-protected journal records at 32/33,
health at 34, and per-slot state at 40/41. PE bytes are stored at sectors
64 and 192, with at most 64 KiB per image. The previous journal entry is
preserved across each write and flush. A noninitial journal with a damaged,
missing, or nonconsecutive peer is degraded and cannot launch or promote.
The harness seeds the installation and trial request; there is no in-OS
installer or agent-driven trial staging. Health in this fixture means
reaching the post-firmware kernel and validating one state sector, not a
full system health assessment.

A harness-induced restart does not prove watchdog recovery or physical
power-loss behavior. SHA-256 checks fixture identities, not signer trust:
the metadata and binaries here are not signed. No real disk is touched.
The normal discovery image does not include a trial selector or write.
The design does not cover arbitrary loss/replay of both journal sectors.

ABI references: [UEFI boot services](https://github.com/UEFI/UEFI-Specification-Release/blob/main/source/07_Services_Boot_Services.rst)
and [UEFI Block I/O](https://uefi.org/specs/UEFI/2.10/13_Protocols_Media_Access.html#block-i-o-protocol).
