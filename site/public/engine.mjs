import createGemu from './gemu.mjs';
import { argumentsFor, readTrace, targets } from './programs.mjs';

export async function createEngine() {
  const output = [], trace = [];
  const cli = await createGemu({
    print: line => output.push(line),
    printErr: line => trace.push(line),
  });
  function dispatch(job) {
    trace.length = 0;
    output.length = 0;
    const status = cli.callMain([...argumentsFor(job), '--trace', '--json']);
    if (status !== 0 || output.length !== 1) {
      throw new Error(trace.at(-1) || 'GEMU returned no summary');
    }
    const stats = JSON.parse(output[0]);
    const rows = readTrace(job, stats, trace);
    return {stats, rows, trace: trace.join('\n') + '\n'};
  }

  // The Pi capture stays in MEMFS. Change a fresh copy of its expected
  // output only, just as examples/p2/verify.py does for the native CLI.
  function replay(flip) {
    const path = 'examples/p2/pi.gemutrace';
    const changed = '/changed.gemutrace';
    const dump = '/actual.bin';
    const bytes = cli.FS.readFile(path);
    const words = 1024;
    if (flip) {
      bytes[bytes.length - (words - 997) * 4] ^= 1;
      cli.FS.writeFile(changed, bytes);
    }
    output.length = trace.length = 0;
    const status = cli.callMain(['diff', flip ? changed : path, '--dump', dump]);
    const lines = [...output, ...trace].join('\n');
    if (status !== (flip ? 2 : 0) || !(flip ? lines.includes('mismatch bo=2 index=997 ') &&
        lines.includes('thread=997 group=7 wave=6 lane=5 pc=25') :
        lines.includes('output_words=1024 bitwise=yes'))) throw Error('Unexpected Pi 5 replay result');
    const actual = cli.FS.readFile(dump);
    cli.FS.unlink(dump);
    if (flip) cli.FS.unlink(changed);
    const expected = bytes.slice(-words * 4);
    if (actual.length !== expected.length) throw Error('Incomplete replay');
    const offsets = [];
    for (let i = 0; i < actual.length; i++) if (expected[i] !== actual[i]) offsets.push(i);
    if (flip ? offsets.length !== 1 || offsets[0] !== 997 * 4 : offsets.length) {
      throw Error('Unexpected replay bytes');
    }
    const at997 = array => '0x' + new DataView(array.buffer, array.byteOffset).getUint32(997 * 4, true).toString(16);
    return {flip, expected: at997(expected), actual: at997(actual), lines};
  }

  return job => {
    if (job.mode === 'replay') return replay(job.flip);
    if (job.mode !== 'compare') return dispatch(job);
    return Object.keys(targets).map(backend => {
      const {stats, rows} = dispatch({backend, entry: job.entry, size: 1003});
      return {backend, steps: stats.steps, stores: rows.slice(960).map(row => row[2])};
    });
  };
}
