const assert = require('node:assert/strict');
const fs = require('node:fs');

function load(path, imports = {}) {
    return new WebAssembly.Instance(new WebAssembly.Module(fs.readFileSync(path)), imports);
}

const math = load('math.wasm').exports;
assert.equal(math.add(19, 23), 42);
assert.equal(math.twice(21), 42);
assert.equal(math.factorial(5), 120);
assert.equal(math.answer(), 42);
assert.equal(math.price(), 2.5);
assert.equal(math.noop(), undefined);
assert.equal(math.at(1), 42);
assert.throws(() => math.at(2), WebAssembly.RuntimeError);
assert.throws(() => math.at(-1), WebAssembly.RuntimeError);
assert.equal(math.helper, undefined);
assert.equal(math._start, undefined);
assert.throws(() => math.divide(1, 0), WebAssembly.RuntimeError);
assert.equal(load('wide.wasm').exports.factorial(20n), 2432902008176640000n);
console.log('Wasm exports OK');

if (fs.existsSync('main.wasm')) {
    const { WASI } = require('node:wasi');
    const wasi = new WASI({ version: 'preview1', returnOnExit: true });
    assert.equal(wasi.start(load('main.wasm', { wasi_snapshot_preview1: wasi.wasiImport })), 0);
}
