# Native build: independent Debian hosts

2026-11-28. Pass: byte-identical native ELF and EFI on a GitHub-hosted
Debian trixie container and a separately provisioned Debian 13.7 build
host. Each built a fresh source archive and output tree. Both used GCC
14.2.0-19 and LLVM/LLD 19.1.7. Toolchain provenance fingerprints differed;
the resulting artifact hashes did not.

- Tested Git commit (the synthetic PR #5 merge, not its head):
  `7a002ce6419ef272c8f0349109280897a7a341a8`.
- Build-input SHA-256 on both hosts:
  `d36923ac1924093d78053079114ab3ea225482de4600c39070e43cd9d6686ba3`.
- Hosted evidence: [Native build hashes job](https://github.com/Earnest-Williams/eidolon/actions/runs/46186101940/job/141106231995).
  The run published the `native-build-hashes` JSON and printed both digests.

| Artifact | SHA-256 (same on both hosts) |
| --- | --- |
| `build/guest/native-source.elf` | `8e9aa61ba28579ba1f33b68d04dedcdfdd126804037b2fb22a7d1bfdee556ae3` |
| `build/guest-native-source/BOOTX64.EFI` | `0003351c48fe2bd49c67e7e4d33c1dd32167c8ec6f7f53b9feb74479f7fba989` |

The comparator validated the receipt schemas, Git commits, identical
input digests, and both binary hashes. This documentation commit changes
no build inputs. The comparison is for the reference Debian setup; it is
not evidence for Fedora, different compiler versions, the compatibility
Luau guest, or every Eidolon EFI profile.
