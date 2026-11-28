'use strict';
/* Real retro-B5500 CPU, central control, I/O, reader and SPO. The shim
 * supplies browser callbacks and paper/hopper elements, never guest memory. */
const assert = require('node:assert/strict');
const fs = require('node:fs');
const path = require('node:path');
const vm = require('node:vm');
const cp = require('node:child_process');

const [root, deckfile] = process.argv.slice(2);
const pin = 'fe4de5db6de2db5f6bc5761907b44273915ae305';
assert.equal(cp.execFileSync('git', ['-C', root, 'rev-parse', 'HEAD'], {encoding:'utf8'}).trim(), pin);
const modules = ['emulator/B5500CentralControl.js', 'emulator/B5500IOUnit.js',
                 'emulator/B5500Processor.js', 'webUI/B5500CardReader.js',
                 'webUI/B5500SPOUnit.js'];
cp.execFileSync('git', ['-C', root, 'diff', '--quiet', 'HEAD', '--', ...modules]);
const cards = fs.readFileSync(deckfile, 'ascii').trimEnd().split('\n');
assert.equal(cards.length, 2);
assert(cards.every(c => c.length === 160));

function elements() {
    const children = [{nodeValue:''}];
    return {
        childNodes: children, get lastChild() { return children.at(-1); },
        get firstChild() { return children[0]; },
        removeChild(c) { children.splice(children.indexOf(c), 1); },
        appendChild(c) { children.push(c); },
    };
}

function run(lines, expected, computed, stopOnOperator = true) {
    let now = 1, nextId = 0;
    const queue = new Map();
    const env = vm.createContext({
        console, performance:{now:() => now},
        setCallback(_name, owner, delay, fn, arg) {
            assert(Number.isFinite(delay));
            queue.set(++nextId, {time:now + Math.max(.025, delay), owner, fn, arg});
            return nextId;
        },
        clearCallback(id) { queue.delete(id); },
        deck:lines.join('\n') + '\n', elements, stopOnOperator,
    });
    for (const f of modules)
        vm.runInContext(fs.readFileSync(path.join(root, f), 'utf8'), env, {filename:f});
    vm.runInContext(`
    const cc = new B5500CentralControl(globalThis);
    cc.PA = new B5500Processor("A", cc);
    cc.IO1 = new B5500IOUnit("1", cc);
    cc.memMod[0] = new Float64Array(4096);
    cc.poweredUp = 1;
    const ready = (index, value) => {
        cc.unitStatusMask = (value ? cc.bitSet : cc.bitReset).call(cc, cc.unitStatusMask, index);
    };

    const reader = Object.create(B5500CardReader.prototype);
    reader.clear();
    const dummy = {value:null, classList:{add(){}, remove(){}}};
    const doc = {createTextNode:s=>({nodeValue:s}), getElementById:()=>dummy};
    reader.mnemonic = "CRA";
    reader.doc = doc;
    reader.hopperBar = dummy;
    reader.outHopper = elements();
    reader.statusChange = value => ready(24, value);
    let reads = 0;
    reader.read = function (...args) {
        ++reads;
        if (args[2] !== 160 || args[3] !== 1) throw Error("not a binary card read");
        return B5500CardReader.prototype.read.apply(this, args);
    };
    reader.appendDeckText(deck);
    reader.setReaderReady(true);
    cc.unit[24] = reader;

    const spo = Object.create(B5500SPOUnit.prototype);
    Object.assign(spo, {
        doc, mnemonic:"SPO", spoState:spo.spoRemote, charPeriod:100,
        maxScrollLines:100, paper:elements(), printCol:0,
        endOfPaper:{scrollIntoView(){}},
    });
    cc.unit[22] = spo;
    ready(22, 1);
    cc.cardLoadSelect = 1;
    if (cc.load(false) !== 0) throw Error("CARD LOAD SELECT failed");
    cc.P1.US14X = +stopOnOperator; // STOP OPERATOR switch: native ZP1 stops on success or failure
    `, env);
    for (let i = 0; i < 50000 && queue.size; i++) {
        if (vm.runInContext('reads && !cc.LOFF && (!stopOnOperator || !cc.P1.busy) && spo.spoState === spo.spoRemote && spo.paper.lastChild.nodeValue', env))
            break;
        const [id, event] = [...queue.entries()].reduce((a,b)=>a[1].time <= b[1].time ? a : b);
        now = event.time;
        queue.delete(id);
        event.fn.call(event.owner, event.arg);
    }
    const result = vm.runInContext(`({
        line:spo.paper.lastChild.nodeValue, reads, actual:cc.memMod[0][90],
        stopped:!cc.P1.busy, complete:!cc.LOFF, finished:spo.spoState===spo.spoRemote,
        cycles:cc.P1.totalCycles,
    })`, env);
    assert.equal(result.reads, lines.length >= 2 ? 2 : 1);
    assert.equal(result.line, expected, JSON.stringify(result));
    assert.equal(result.actual, computed);
    assert(result.stopped === stopOnOperator && result.complete && result.finished, JSON.stringify(result));
    console.log(`${result.line} [${result.reads} binary card reads, word 90=${result.actual}, ${result.stopped ? "operator stop" : "parked"}]`);
}

run(cards, 'EIDOLON B5500 BOOT OK', 714);
// 714 -> 715, precisely the low BIC character of word 75 on card 2.
const chars = [...cards[1]], at = (75 - 64) * 8 + 7;
assert.equal(chars[at], '#'); // octal equivalent low six bits: 10 decimal
chars[at] = '@';
run([cards[0], chars.join('')], 'EIDOLON FAIL', 714);
run([cards[0]], 'EIDOLON LOAD FAIL', 0);
// Clear the last-word transfer marker without changing either card's length.
const tail = [...cards[1]], marker = (83 - 64) * 8 + 7;
tail[marker] = '0';
run([cards[0], tail.join('')], 'EIDOLON LOAD FAIL', 0);

run(cards, 'EIDOLON B5500 BOOT OK', 714, false);
