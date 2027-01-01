import {explorer} from './explore.mjs';
import {argumentsFor, targets} from './programs.mjs';

const $ = selector => document.querySelector(selector);
const all = selector => Array.from(document.querySelectorAll(selector));
const requested = new URL(location.href).searchParams.get('lang');
let zh = requested ? requested === 'zh' : navigator.language.startsWith('zh');
const t = (en, cn) => zh ? cn : en;
const buttons = all('[data-backend]');
const map = $('#map');
const fields = ['steps', 'loads', 'stores', 'guards'];
const job = {backend: 'ptx', entry: 'pair_add', size: 1003};
let result, group, selected, worker, workerReady, failure, timer;
let generation = 0;
const format = n => n.toLocaleString('en-US');
const waveName = () => job.backend === 'ptx' ? t('Warp', '线程束') : t('Wave', '波');
const texts = all('[data-zh]').map(el => [el, el.textContent]);
const labels = all('[data-label]').map(el => [el, el.getAttribute('aria-label')]);
const explore = explorer(t, job => worker.postMessage({job, id: job.mode}));

function localize() {
  document.documentElement.lang = t('en', 'zh-CN');
  document.title = t('GEMU — Run GPU kernels on your CPU', 'GEMU — 用 CPU 运行 GPU 内核');
  for (const [el, english] of texts) el.textContent = t(english, el.dataset.zh);
  for (const [el, english] of labels) el.setAttribute('aria-label', t(english, el.dataset.label));
  for (const el of all('[data-doc]')) el.href = t('docs/', 'docs/zh/') + el.dataset.doc;
  explore.render();
  $('#language').setAttribute('aria-label', t('切换至简体中文', 'EN · Switch to English'));
  $('#language span').textContent = t('中文', 'EN');
  render();
}

$('#language').onclick = () => {
  zh = !zh;
  const url = new URL(location.href);
  url.searchParams.set('lang', t('en', 'zh'));
  history.replaceState(null, '', url);
  localize();
};

function toggleMenu(open) {
  $('#nav').classList.toggle('open', open);
  $('#menu').setAttribute('aria-expanded', String(open));
  if (open) $('#nav a').focus();
}

$('#menu').onclick = () => toggleMenu(!$('#nav').classList.contains('open'));
document.addEventListener('click', e => {
  if (!e.target.closest('#menu')) toggleMenu(false);
});
document.addEventListener('keydown', e => {
  if (e.key === 'Escape' && $('#nav').classList.contains('open')) {
    toggleMenu(false);
    $('#menu').focus();
  }
});

const anchors = all('nav a[href^="#"]');
function activeSection() {
  const atEnd = scrollY + innerHeight >= document.documentElement.scrollHeight - 5;
  const active = atEnd ? anchors.at(-1) :
    anchors.findLast(a => $(a.hash).getBoundingClientRect().top < innerHeight * .32);
  for (const a of anchors) {
    if (a === active) a.setAttribute('aria-current', 'location');
    else a.removeAttribute('aria-current');
  }
}
window.addEventListener('scroll', activeSection, {passive: true});
window.addEventListener('resize', activeSection);

// Each change invalidates results already in flight. Only the latest job can
// paint a CPU match, even if the worker is still starting or the slider moves.
function startWorker() {
  worker?.terminate();
  workerReady = false;
  try {
    worker = new Worker(new URL('./worker.mjs', import.meta.url), {type: 'module'});
    worker.onmessage = ({data}) => {
      if (data.ready) {
        workerReady = true;
        launch();
      } else if (typeof data.id === 'string') {
        explore.receive(data);
      } else if (data.id === undefined || data.id === generation) {
        if (data.error) return failed(data.error);
        result = data.result;
        group = result.stats.groups - 1;
        selected = job.size - 1;
        render(true);
        explore.ready();
      }
    };
    worker.onerror = e => failed(e.message);
  } catch (err) {
    failed(err.message);
  }
}

function failed(message) {
  worker?.terminate();
  worker = undefined;
  explore.failed();
  workerReady = false;
  result = null;
  failure = message || 'WebAssembly';
  render();
}

function launch(delay = 0) {
  clearTimeout(timer);
  generation++;
  result = failure = null;
  render();
  if (!worker) startWorker();
  if (workerReady) {
    timer = setTimeout(() => worker.postMessage({job, id: generation}), delay);
  }
}

function render(animate = false) {
  const width = targets[job.backend].lanes;
  for (const b of buttons) b.setAttribute('aria-pressed', String(b.dataset.backend === job.backend));
  $('#op').textContent = job.entry === 'pair_add' ? '+' : '*';
  $('#range').style.setProperty('--pct', `${(job.size - 1) * 100 / 1023}%`);
  renderCommands();
  document.body.classList.toggle('ready', Boolean(result));
  $('#state').textContent = failure ? t('Offline', '加载失败') :
    result ? t('Local WebAssembly', '本地 WebAssembly') : t('Loading…', '运行中…');
  $('#error').hidden = !failure;
  $('#error').textContent = failure ? t('Run failed. Retry with Run kernel. ', '执行失败，请点击运行内核重试。') + failure : '';
  $('#show').disabled = !result;
  $('#prev').disabled = !result || !group;
  $('#next').disabled = !result || group === result.stats.groups - 1;
  $('#match').innerHTML = result ? '<svg class="icon" aria-hidden="true"><use href="#check"/></svg>' +
    t('CPU match', 'CPU 校验通过') : '—';
  for (const field of fields) $('#' + field).textContent = result ? format(result.stats[field]) : '—';
  map.classList.remove('play');
  map.replaceChildren();
  const waves = $('#waves');
  waves.replaceChildren();
  if (!result) {
    for (const id of ['group', 'writes', 'skips', 'lane', 'math']) $('#' + id).textContent = '—';
    return;
  }

  const from = group * result.stats.local;
  $('#group').textContent = t(`Group ${group}`, `组 ${group}`);
  for (let i = 0; i < result.stats.local / width; i++) {
    const label = document.createElement('span');
    label.textContent = 'W' + i;
    label.style.gridRow = 'span ' + width / 16;
    waves.append(label);
  }
  let writes = 0;
  for (let i = 0; i < result.stats.local; i++) {
    const index = from + i, row = result.rows[index];
    const cell = document.createElement('button');
    cell.className = 'cell';
    if (row) {
      cell.classList.add('written');
      writes++;
    }
    cell.style.setProperty('--delay', `${Math.floor(i / width) * 45}ms`);
    cell.setAttribute('aria-label', `${t('Thread', '线程')} ${index} · ${waveName()} ${Math.floor(i / width)} · ${t('Lane', '通道')} ${i % width} · ${row ? row[2].number : t('Skipped', '跳过')}`);
    cell.onclick = () => select(index);
    cell.onpointerenter = e => {
      if (e.pointerType === 'mouse' && !map.matches(':focus-within')) select(index);
    };
    map.append(cell);
  }
  $('#writes').textContent = writes;
  $('#skips').textContent = result.stats.local - writes;
  select(selected);
  if (animate) map.classList.add('play');
}

function select(index) {
  selected = index;
  const {local, lanes} = result.stats;
  const inGroup = index % local;
  const wave = Math.floor(inGroup / lanes);
  const row = result.rows[index];
  all('#waves span').forEach((label, i) => label.classList.toggle('current', i === wave));
  Array.from(map.children).forEach((cell, i) => {
    cell.tabIndex = i === inGroup ? 0 : -1;
    cell.classList.toggle('hot', Math.floor(i / lanes) === wave);
    cell.setAttribute('aria-pressed', String(i === inGroup));
  });
  $('#lane').textContent = `#${index} · ${waveName()} ${wave} · ${t('Lane', '通道')} ${inGroup % lanes}`;
  if (row) {
    const [x, y, z] = row;
    const number = n => Object.is(n, -0) ? '−0' : String(n);
    const rhs = y.number < 0 ? `(${y.number})` : number(y.number);
    $('#math').textContent = `${number(x.number)} ${job.entry === 'pair_add' ? '+' : '×'} ${rhs} = ${number(z.number)}  →  ${z.address}`;
  } else {
    $('#math').textContent = t('i ≥ n · no store', 'i ≥ n · 跳过写入');
  }
}

map.onkeydown = event => {
  const step = {ArrowRight: 1, ArrowLeft: -1, ArrowUp: -16, ArrowDown: 16}[event.key];
  if (!step || !result) return;
  event.preventDefault();
  const next = selected + step;
  if (Math.floor(next / result.stats.local) === group) {
    select(next);
    map.children[next % result.stats.local].focus();
  }
};
for (const [id, step] of [['#prev', -1], ['#next', 1]]) {
  $(id).onclick = () => {
    group += step;
    selected = Math.min((group + 1) * result.stats.local, job.size) - 1;
    render();
  };
}
for (const b of buttons) {
  b.onclick = () => {
    job.backend = b.dataset.backend;
    launch();
  };
}
$('#kernel').onchange = event => {
  job.entry = event.target.value;
  launch();
};
function setSize(value, delay) {
  const size = Number.isInteger(value) ? Math.min(1024, Math.max(1, value)) : job.size;
  $('#n').value = $('#range').value = size;
  if (size === job.size) return;
  job.size = size;
  launch(delay);
}
$('#range').oninput = event => setSize(event.target.valueAsNumber, 85);
$('#n').oninput = e => {
  if (e.target.validity.valid && e.target.value) setSize(e.target.valueAsNumber, 160);
};
$('#n').onblur = e => setSize(e.target.valueAsNumber, 0);
$('#n').onkeydown = e => { if (e.key === 'Enter') e.target.blur(); };
$('#run').onclick = () => launch();

// Show the selected wave, preserving the exact bytes for a full download.
const dialog = $('#trace-dialog');
$('#show').onclick = () => {
  const {stats, trace} = result;
  const wave = Math.floor((selected % stats.local) / stats.lanes);
  const prefix = `group=${group} wave=${wave} `;
  const lane = ` lane=${selected % stats.lanes} `;
  $('#trace-title').textContent = `${targets[job.backend].name} · ${t('Group', '组')} ${group} · ${waveName()} ${wave}`;
  const log = $('#log');
  log.replaceChildren();
  for (const line of trace.split('\n')) {
    if (!line.startsWith(prefix)) continue;
    const el = document.createElement(line.includes(lane) ? 'mark' : 'span');
    el.textContent = line;
    log.append(el, '\n');
  }
  const link = $('#download-trace');
  link.download = `gemu-${job.backend}-${job.entry}-${job.size}.trace`;
  link.href = URL.createObjectURL(new Blob([trace], {type: 'text/plain'}));
  dialog.showModal();
  log.scrollTo(0, 0);
  log.querySelector('mark')?.scrollIntoView({block: 'center', behavior: 'instant'});
};
$('#dismiss').onclick = () => dialog.close();
dialog.onclick = e => { if (e.target === dialog) dialog.close(); };
dialog.onclose = () => URL.revokeObjectURL($('#download-trace').href);

const commands = $('#commands');
const build = $('#build-lines').textContent.split('\n');
const narrow = matchMedia('(max-width: 480px)');
narrow.addEventListener('change', renderCommands);
function renderCommands() {
  const args = argumentsFor(job);
  const lines = [...build, `./build/gemu ${args.slice(0, 2).join(' ')} \\`,
    `  ${args.slice(2, 6).join(' ')} \\`, `  ${args.slice(6).join(' ')}`];
  if (narrow.matches) {
    // Wrap at argument boundaries. The copied shell script stays executable.
    const continued = ' \\\n  ';
    for (const [i, line] of lines.entries()) {
      lines[i] = line.replace(/ (?=https:|cmake -S|examples\/|--check)/, continued);
    }
  }
  $('#command-title').textContent = `Shell · ${targets[job.backend].name}`;
  commands.replaceChildren();
  for (const [i, line] of lines.entries()) {
    if (i) commands.append('\n');
    const b = document.createElement('b');
    b.textContent = line.split(' ')[0];
    commands.append(b, line.slice(b.textContent.length));
  }
}
let copied;
$('#copy').onclick = async () => {
  try {
    await navigator.clipboard.writeText(commands.textContent);
    $('#copy span').textContent = t('Copied', '已复制');
  } catch {
    const range = document.createRange();
    range.selectNodeContents(commands);
    window.getSelection().removeAllRanges();
    window.getSelection().addRange(range);
    $('#copy span').textContent = t('Select & copy', '请手动复制');
  }
  clearTimeout(copied);
  copied = setTimeout(() => { $('#copy span').textContent = t('Copy', '复制'); }, 1800);
};

localize();
activeSection();
startWorker();
