# Serial Luau roguelike

Use **Actions → QEMU Luau roguelike → Run workflow** once this workflow is
on the default branch. The workflow never runs on pushes, pull requests,
or a schedule. Locally, run `make check-guest-roguelike` with QEMU and OVMF
installed; it builds the normal brokered native-source image.

The job starts each virtual disk with an empty `/work`. It enters the
[hand-written Luau source](../tools/fixtures/serial-roguelike.luau) through
the same serial console commands an operator uses, seals the draft, and
publishes it only with a separate controller commit. It independently
checks the file bytes, cold-boots, and runs the stored game using the
guest's Luau compiler and interpreter. QEMU has no display. The game has
a headless play mode that returns only its turn trace and final state.

The 512-byte and 4 KiB NVMe cases check walls, a locked exit, a key,
combat, a trap, victory, defeat, and a turn on the ASCII map. They also
check that the game doesn't write to the disk and that its worker returns
its frames. The workflow uploads the run log and guest serial transcripts.

## Play by hand

At `eidolon>`, enter `eid`. At `luau>`, enter `:paste roguelike.luau`,
paste the fixture, and enter `:end` then `:quit`. At the controller, enter
`commit`. Enter `eid` again, then:

```text
:run roguelike.luau
dungeon = rogue.new(0)
print(rogue.draw(dungeon))
rogue.turn(dungeon, "e")
```

Use `n`, `s`, `e`, and `w` to take turns. Find the key (`k`) and reach
the stairs (`>`); watch for the goblin (`g`) and trap (`^`). For a
non-rendering run from a fresh seed, use
`rogue.play(0, "wssneesswwse", true)`.
