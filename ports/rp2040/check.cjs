'use strict';
/* Load the deliverable (not the ELF) and exercise the RP2040 execution path. */
const assert = require('node:assert/strict');
const fs = require('node:fs');
const { RP2040, ConsoleLogger, LogLevel } = require(process.argv[3] || 'rp2040js');
const START = 0x20000000, TOP = 0x20042000;
const TIMERAWL = 0x40054028;
const input = fs.readFileSync(process.argv[2]);
const romPath = process.argv[4];
const rom = romPath && fs.readFileSync(romPath);
if (rom) assert.equal(rom.length, 16384);

function load(uf2, sram) {
    sram.fill(0xa5); // ensure startup really zeroes .bss
    assert(uf2.length && uf2.length % 512 === 0);
    const pages = uf2.length / 512;
    assert(pages * 256 <= TOP - START - 8192);
    for (let i = 0; i < pages; i++) {
        const at = i * 512;
        const u32 = (n) => uf2.readUInt32LE(at + n);
        assert.deepEqual([u32(0), u32(4), u32(8), u32(16), u32(20),
                          u32(24), u32(28), u32(508)],
                         [0x0a324655, 0x9e5d5157, 0x2000, 256, i,
                          pages, 0xe48bff56, 0x0ab16f30]);
        assert.equal(u32(12), START + i * 256);
        sram.set(uf2.subarray(at + 32, at + 288), i * 256);
    }
    const view = new DataView(sram.buffer);
    assert.equal(view.getUint32(256, true), TOP);
    assert.equal(view.getUint32(260, true), START + 1);
}

function run(mode) {
    const mcu = new RP2040();
    mcu.logger = new ConsoleLogger(LogLevel.Error);
    load(input, mcu.sram);
    const before = Buffer.from(mcu.flash);
    let uart = '', entered = false;
    const edges = [];
    mcu.uart[0].onByte = (b) => { uart += String.fromCharCode(b); };
    if (rom && mode === 'normal') {
        // Simulate the post-transfer state. ROM executes its real direct-boot
        // watchdog path; USB mass storage transfer itself is not emulated.
        mcu.loadBootrom(Uint32Array.from({length: 4096}, (_, i) => rom.readUInt32LE(i * 4)));
        mcu.writeUint32(0x4005801c, 0xb007c0d3);
        mcu.writeUint32(0x40058020, (0x4ff83f2d ^ (START + 1)) >>> 0);
        mcu.writeUint32(0x40058024, TOP);
        mcu.writeUint32(0x40058028, START + 1);
    } else {
        mcu.core.PC = START;
        mcu.core.SP = TOP;
    }
    if (mode !== 'normal' || rom) {
        const read = mcu.readUint32.bind(mcu);
        mcu.readUint32 = (address) => {
            // This peripheral is unmodeled; normal reset has no rescue request.
            if (rom && address === 0x40064008) return 0;
            if (mode === 'stalled timer' && address === TIMERAWL) return 123;
            if (mode === 'wrong chip' && address === 0x40000000) return 0x10003927;
            return read(address);
        };
    }
    let prev = false;
    for (let n = 0; n < 50_000_000; ++n) {
        if (mcu.core.PC === START) entered = true;
        const cycles = mcu.core.executeInstruction();
        mcu.clock.tick(cycles * 1e9 / mcu.clkSys);
        const next = mcu.gpio[25].outputEnable && mcu.gpio[25].outputValue;
        if (next !== prev) {
            edges.push([next, mcu.clock.nanos]);
            prev = next;
        }
        if (edges.length === 3 || mcu.core.waiting) break;
    }
    assert(entered, 'never reached SRAM entry');
    assert.equal(mcu.core.VTOR, START + 256, 'did not set VTOR');
    assert(Buffer.from(mcu.flash).equals(before), 'flash contents unexpectedly changed');
    assert.match(uart, /^eidolon: rp2040 SRAM entry\r\n/);
    if (mode === 'normal') {
        assert.match(uart, /chip=0x10002927/);
        assert.match(uart, /startup memory and shared SHA-256 OK/);
        assert.match(uart, /RP2040 boot OK/);
        assert.equal(mcu.gpio[0].functionSelect, 2);
        assert.equal(mcu.gpio[25].functionSelect, 5);
        assert.equal(mcu.clkSys, 12000000);
        assert.equal(mcu.clkPeri, 12000000);
        assert.deepEqual(edges.map(([level]) => level), [true, false, true]);
        for (let i = 1; i < edges.length; i++) {
            const ms = (edges[i][1] - edges[i - 1][1]) / 1e6;
            assert(ms >= 249.99 && ms < 250.01, `unexpected pulse width: ${ms} ms`);
        }
        if (rom) assert.equal(mcu.readUint32(0x4005801c), 0, 'ROM did not consume watchdog marker');
        console.log((rom ? 'RP2040 B1 ROM watchdog handoff: PASS\n' : 'Direct SRAM handoff: PASS\n') + uart.trim() + '\nGPIO25 heartbeat: high / low / high, ~250 ms between edges');
    } else {
        assert.match(uart, mode === 'wrong chip' ? /unsupported chip/ : /timer stalled/);
        assert.doesNotMatch(uart, /RP2040 boot OK/);
        assert.deepEqual(edges, []);
        assert(mcu.core.waiting);
        console.log(`${mode}: refused before boot success or heartbeat`);
    }
}

const malformed = Buffer.from(input);
malformed.writeUInt32LE(0x10000000, 12);
assert.throws(() => load(malformed, new Uint8Array(TOP - START)), assert.AssertionError);
console.log('UF2: rejects flash destination');
run('normal');
run('wrong chip');
run('stalled timer');
