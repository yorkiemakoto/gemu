import {targets} from './programs.mjs';

const $ = selector => document.querySelector(selector);
const buttons = [...document.querySelectorAll('[data-entry]')];
const cursor = $('#cursor');
const first = 960, last = 1002;

export function explorer(t, send) {
  let running = false, entry = 'pair_add', comparison, replay, series;
  let selected = 5;
  const errors = new Set();
  const pending = mode => errors.has(mode) ? t('Unavailable', '暂不可用') : '…';

  // Each row shows the same 64 threads. Gaps delimit a local warp or wave.
  const rows = Object.entries(targets).map(([key, {name, lanes}]) => {
    const row = document.createElement('div');
    row.className = 'track ' + key;
    row.innerHTML = `<div class="target-name">${name} <small>×${lanes}</small></div>
      <div class="rail" aria-hidden="true"></div><span class="location"></span>`;
    const rail = row.querySelector('.rail');
    const cells = [];
    for (let i = 0; i < 64; i += lanes) {
      const wave = document.createElement('div');
      for (let j = 0; j < lanes; j++) {
        const cell = document.createElement('i');
        cell.dataset.index = first + i + j;
        cells.push(cell);
        wave.append(cell);
      }
      rail.append(wave);
    }
    rail.onclick = e => {
      if (!e.target.dataset.index) return;
      cursor.value = e.target.dataset.index;
      showThread();
    };
    $('#tracks').append(row);
    return {key, cells, lanes, label: row.querySelector('.location')};
  });
  function showThread() {
    const id = cursor.valueAsNumber;
    const i = id - first;
    $('#thread').textContent = id;
    cursor.style.setProperty('--pct', (i / 63 * 100) + '%');
    for (const {cells, lanes, key, label} of rows) {
      const result = comparison?.find(row => row.backend === key);
      const word = result?.stores[i];
      for (const [j, cell] of cells.entries()) {
        cell.classList.toggle('written', !!result?.stores[j]);
        cell.classList.toggle('chosen', j === i);
      }
      const wave = key === 'ptx' ? t('Warp', '线程束') : t('Wave', '波');
      label.textContent = `${wave} ${Math.floor((id % 128) / lanes)} · ${t('Lane', '通道')} ${id % lanes}`;
      label.title = word ? `PC ${word.pc} · ${word.value}` : '';
    }
    $('#compare-result').textContent = !comparison ? pending('compare') :
      id > last ? t('4/4 skipped', '4/4 跳过写入') :
      comparison.every(row => row.stores[i].value === comparison[0].stores[i].value) ?
        `4/4 · z[${id}] = ${comparison[0].stores[i].number}` : t('Mismatch', '结果不一致');
  }
  cursor.oninput = showThread;
  $('#focus-store').onclick = () => {cursor.value = last; showThread();};
  for (const button of buttons) button.onclick = () => {
    if (button.dataset.entry === entry && comparison) return;
    entry = button.dataset.entry;
    for (const b of buttons) {
      b.disabled = true;
      b.setAttribute('aria-pressed', String(b === button));
    }
    comparison = null;
    errors.delete('compare');
    showThread();
    send({mode: 'compare', entry});
  };

  // A 64 × 16 map of words in the recorded output buffer, including guards.
  const buffer = $('#buffer');
  function showReplay() {
    const changed = replay?.flip;
    $('#replay').classList.toggle('changed', !!changed);
    buffer.classList.toggle('verified', !!replay);
    $('#diff-count').textContent = !replay ? pending('replay') : changed ? '1,023 / 1,024' : '1,024 / 1,024';
    $('#expected').textContent = replay?.expected || '—';
    $('#actual').textContent = replay?.actual || '—';
    $('#diff-detail').textContent = !replay ? 'pi.gemutrace' : changed ?
      t('Thread 997 · Wave 6 · Lane 5 · PC 25', '线程 997 · 波 6 · 通道 5 · PC 25') :
      'pi.gemutrace · bitwise=yes';
    $('#flip span').textContent = changed ? t('Restore original', '还原原件') : t('Flip one bit', '翻转一位');
    $('#flip').disabled = !replay;
  }
  $('#flip').onclick = () => {
    const flip = !replay.flip;
    replay = null;
    showReplay();
    send({mode: 'replay', flip});
  };

  function showPoint() {
    if (!series) return;
    const {call, period} = series[selected];
    $('#telemetry').innerHTML = `<div>${t('Sync call', '同步调用')}<b>${call.toFixed(2)} <small>µs</small></b></div>
      <div>${t('Return interval', '返回周期')}<b>${period.toFixed(2)} <small>µs</small></b></div>`;
    for (const [i, button] of [...$('#points').children].entries()) {
      button.setAttribute('aria-pressed', String(i === selected));
    }
    for (const dot of $('#plot').querySelectorAll('circle')) {
      dot.setAttribute('r', Number(dot.dataset.point) === selected ? 5 : 3);
    }
  }
  function plot(data) {
    series = data;
    const graph = $('#plot');
    const x = i => 23 + series[i].wait * .37, y = n => 142 - n * .068;
    for (const key of ['call', 'period']) {
      const pairs = series.map((row, i) => [x(i), y(row[key])]);
      const line = pairs.join(' ');
      graph.innerHTML += `<g class="${key}"><polyline points="${line}"/>${
        pairs.map(([cx, cy], i) => `<circle cx="${cx}" cy="${cy}" data-point="${i}"/>`).join('')}</g>`;
    }
    series.forEach(({wait}, i) => {
      const button = document.createElement('button');
      button.style.left = x(i) / 420 * 100 + '%';
      button.innerHTML = `<span>${wait}</span>`;
      button.onclick = () => {selected = i; showPoint();};
      $('#points').append(button);
    });
    showPoint();
  }
  fetch(new URL('./timing.json', import.meta.url)).then(res => res.json()).then(plot)
    .catch(() => { $('#telemetry').textContent = t('Data unavailable', '数据暂不可用'); });
  function render() {showThread(); showReplay(); showPoint();}
  for (const b of buttons) b.disabled = true;
  return {
    render,
    ready() {
      if (running) return;
      running = true;
      errors.clear();
      send({mode: 'compare', entry});
      send({mode: 'replay', flip: false});
    },
    receive({id, result, error}) {
      if (error) errors.add(id);
      if (id === 'compare') {
        for (const b of buttons) b.disabled = false;
        comparison = result;
        showThread();
      } else {
        replay = result;
        showReplay();
      }
    },
    failed() {
      running = false;
      comparison = replay = null;
      for (const b of buttons) b.disabled = true;
      errors.add('replay');
      errors.add('compare');
      render();
    },
  };
}
