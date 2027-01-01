import createGemu from './gemu.mjs';
import { argumentsFor, readTrace } from './programs.mjs';

export async function createEngine() {
  const output = [], trace = [];
  const cli = await createGemu({
    print: line => output.push(line),
    printErr: line => trace.push(line),
  });
  return job => {
    trace.length = 0;
    output.length = 0;
    const status = cli.callMain([...argumentsFor(job), '--trace', '--json']);
    if (status !== 0 || output.length !== 1) {
      throw new Error(trace.at(-1) || 'GEMU returned no summary');
    }
    const stats = JSON.parse(output[0]);
    const rows = readTrace(job, stats, trace);
    return {stats, rows, trace: trace.join('\n') + '\n'};
  };
}
