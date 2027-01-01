// Node runs the same WebAssembly module as the browser worker.
import assert from 'node:assert/strict';
import {spawnSync} from 'node:child_process';
import {resolve} from 'node:path';
import {pathToFileURL} from 'node:url';
import {argumentsFor, readTrace, targets} from './public/programs.mjs';

const [, , path, native] = process.argv;
if (!path) throw new Error('Usage: node site/check.mjs PUBLIC [NATIVE_GEMU]');
const {createEngine} = await import(pathToFileURL(resolve(path, 'engine.mjs')));
const run = await createEngine();
let tests = 0;
for (const backend of Object.keys(targets)) {
  for (const entry of ['pair_add', 'pair_mul']) {
    for (const size of [1, 15, 16, 17, 31, 32, 33, 63, 64, 65, 127, 128, 129, 1003, 1024]) {
      const job = {backend, entry, size};
      const {stats, rows, trace} = run(job);
      assert.equal(rows.length, size);
      rows.forEach(([x, y, z], i) => {
        const a = ((i % 61) - 30) / 4;
        const b = ((i * 13) % 47 - 23) / 8;
        assert.equal(x.number, a);
        assert.equal(y.number, b);
        assert.equal(z.number, entry === 'pair_add' ? a + b : a * b);
      });
      if (native) {
        const ref = spawnSync(native, [...argumentsFor(job), '--trace', '--json'],
          {encoding: 'utf8', maxBuffer: 2 ** 21});
        assert.equal(ref.status, 0,
          JSON.stringify(job) + ': ' + (ref.error?.message || ref.stderr.slice(-200)));
        assert.deepEqual(stats, JSON.parse(ref.stdout));
        assert.ok(trace === ref.stderr, `Trace mismatch for ${JSON.stringify(job)}`);
      }
      if (size === 1) {
        assert.throws(() => readTrace(job, stats, []));
        assert.throws(() => readTrace(job, {...stats, cpu_match: false}, trace.split('\n')));
      }
      tests++;
    }
  }
}
for (const size of [0, 1.5, 1025]) {
  assert.throws(() => argumentsFor({backend: 'ptx', entry: 'pair_add', size}));
}
console.log(`PASS: ${tests} WebAssembly dispatches${native ? ', native JSON and traces match' : ''}`);

for (const flip of [false, true, false]) {
  const res = run({mode: 'replay', flip});
  assert.equal(res.actual, '0x41560000');
  assert.equal(res.expected, flip ? '0x41560001' : res.actual);
  if (native) {
    const {stdout, stderr, status} = spawnSync('python3', ['-B', 'examples/p2/verify.py', native], {encoding:'utf8'});
    assert.equal(status, 0, stderr);
    assert.ok(stdout.includes(res.lines), 'Pi replay differs from native');
  }
}
for (const entry of ['pair_add', 'pair_mul']) {
  const result = run({mode: 'compare', entry});
  assert.equal(result.length, 4);
  for (const row of result) {
    assert.equal(row.stores.length, 43);
    assert.deepEqual(row.stores.map(s => s.value), result[0].stores.map(s => s.value));
  }
}
console.log('PASS: Pi 5 replay, single-bit mismatch, unchanged original and four-target comparison');
