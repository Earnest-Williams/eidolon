# Luau roguelike at the console

Use **Actions → QEMU Luau roguelike → Run workflow** once this workflow is
on the default branch. Choose which device types the session: `all` (the
default), `serial`, `ps2` or `usb`. The workflow never runs on pushes, pull
requests, or a schedule. Locally, run `make check-guest-roguelike` with QEMU
and OVMF installed, optionally with `ROGUELIKE_INPUT=ps2`; it builds the
normal brokered native-source image.

The job starts each virtual disk with an empty `/work`. It enters the
[hand-written Luau source](../tools/fixtures/serial-roguelike.luau) through
the same console commands an operator uses and seals the draft. Every
keystroke of a case goes through one device: the serial line, QEMU's PS/2
keyboard, or a USB boot keyboard on xHCI with the i8042 disabled. The
keyboard cases type the source one key at a time on the US layout; the
guest's replies are read from the serial log. The USB case types about 90
key events a second, under the rate at which the guest reads the keyboard;
it takes under three minutes. In both keyboard cases the program holds raw
keys while the console asks whether to publish: the answer still reaches
the console, and the capture comes back when the draft is kept.

Each case runs the sealed draft from the same shell before anything is
published, then asks to publish with `:commit`. The console declines once
and then approves its own prompt, and the shell carries on. The test
independently checks the file bytes, cold-boots, and runs the stored game
using the guest's Luau compiler and interpreter. QEMU has no display. The
game has a headless play mode that returns only its turn trace and final
state.

Serial runs at 512-byte and 4 KiB sectors, PS/2 at 512 bytes and USB at
4 KiB. Each case checks walls, a locked exit, a key, combat, a trap,
victory, defeat, and a turn on the ASCII map. It also checks that the game
doesn't write to the disk and that its worker returns its frames. The
workflow uploads the run log and guest serial transcripts.

## Play by hand

At `eidolon>`, enter `eid`. At `luau>`, enter `:paste roguelike.luau`,
paste the fixture, and enter `:end`. The game is now a sealed draft that
this shell can already run; `:commit` publishes it when you are ready.
The console, not the shell, asks `publish? [y/N]`. Then:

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
