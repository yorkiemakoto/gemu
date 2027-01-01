export const targets = {
  ptx:     { name: 'NVIDIA PTX',   file: 'examples/compute/shared.ptx',         lanes: 32 },
  gfx900:  { name: 'AMD GCN',      file: 'examples/compute/shared-gfx900.elf',  lanes: 64 },
  gfx1030: { name: 'AMD RDNA 2',   file: 'examples/compute/shared-gfx1030.elf', lanes: 32 },
  v3d:     { name: 'Broadcom V3D', file: 'examples/v3d/kernels.v3d',           lanes: 16 },
};

export function argumentsFor({backend, entry, size}) {
  if (!Object.hasOwn(targets, backend) || !['pair_add', 'pair_mul'].includes(entry) ||
      !Number.isInteger(size) || size < 1 || size > 1024) {
    throw new Error('Invalid launch settings');
  }
  return ['run', targets[backend].file, '--backend', backend, '--entry', entry,
    '--local', '128', '--size', String(size), '--check', entry === 'pair_add' ? 'fadd' : 'fmul'];
}

// Numeric results, lane participation, addresses and PCs come from the CLI trace.
// This also detects missing rows, mixed-up groups and changes in the trace format.
const memory = /^group=(\d+) wave=(\d+) pc=(\d+) lane=(\d+) (load|store) address=(0x[\da-f]+) value=(0x[\da-f]+)$/;
const bits = new DataView(new ArrayBuffer(4));

export function readTrace(job, stats, trace) {
  const n = job.size, width = targets[job.backend].lanes;
  if (stats.backend !== job.backend || stats.n !== n || stats.lanes !== width ||
      stats.local !== 128 || stats.groups !== Math.ceil(n / stats.local) ||
      stats.waves * width !== stats.groups * stats.local || stats.loads !== 2*n ||
      stats.stores !== n || stats.guards !== 21 || stats.cpu_match !== true) {
    throw new Error('Dispatch did not pass the CPU checks');
  }
  const rows = Array.from({length: n}, () => []);
  for (const line of trace) {
    const m = memory.exec(line);
    if (!m) continue;
    const [, group, wave, pc, lane, op, address, value] = m;
    const i = Number(group) * stats.local + Number(wave) * width + Number(lane);
    const row = rows[i];
    if (!row || Number(lane) >= width || Number(wave)*width >= stats.local ||
        (op === 'store' ? row.length !== 2 : row.length >= 2)) {
      throw new Error('Unexpected memory operation');
    }
    bits.setUint32(0, Number(value));
    row.push({pc: Number(pc), address, value, number: bits.getFloat32(0)});
  }
  if (rows.some(row => row.length !== 3)) throw new Error('Incomplete trace');
  return rows;
}
