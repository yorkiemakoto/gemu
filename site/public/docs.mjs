const $ = selector => document.querySelector(selector);
const t = (en, cn) => document.documentElement.lang === 'zh-CN' ? cn : en;
const menu = $('.chapters details');
const small = matchMedia('(max-width: 880px)');
function menuLayout() {
  menu.open = !small.matches;
  if (!small.matches) {
    const active = $('.doc-menu a[aria-current]');
    const sidebar = $('.chapters');
    const y = active.getBoundingClientRect().top - sidebar.getBoundingClientRect().top;
    if (y > sidebar.clientHeight - 72) sidebar.scrollTop += y - sidebar.clientHeight / 2;
  }
}
menuLayout();
small.addEventListener('change', menuLayout);
document.addEventListener('click', event => {
  if (small.matches && !menu.contains(event.target)) menu.open = false;
  if (event.target.closest('.mobile-toc a')) $('.mobile-toc').open = false;
});

const language = $('#language');
const peers = JSON.parse(language.dataset.peers);
const outline = [...document.querySelectorAll('.outline a')];
const headings = [...document.querySelectorAll('article :is(h2,h3,h4,h5,h6)')];
let active;
function section() {
  const end = scrollY + innerHeight >= document.documentElement.scrollHeight - 2;
  const index = end ? headings.length - 1 : headings.findLastIndex(el => el.getBoundingClientRect().top < 160);
  // A linked section near the bottom can be visible without reaching the top.
  // Prefer that explicit target while its heading is still in view.
  const linked = document.querySelector('article :target');
  const y = linked?.getBoundingClientRect().top;
  const id = y >= 55 && y < innerHeight ? linked.id : headings[index]?.id;
  language.hash = peers[id] || '';
  if (index === active) return;
  active = index;
  outline.forEach((a, i) => {
    if (i === index) a.setAttribute('aria-current', 'location');
    else a.removeAttribute('aria-current');
  });
  const a = outline[index];
  if (a && a.offsetParent) {
    const list = $('.outline');
    const y = a.getBoundingClientRect().top - list.getBoundingClientRect().top;
    if (y < 16 || y + a.offsetHeight > list.clientHeight - 16) list.scrollTop += y - list.clientHeight / 2;
  }

}
section();
addEventListener('scroll', section, {passive:true});
addEventListener('hashchange', section);
addEventListener('resize', section);
addEventListener('load', section);
for (const button of document.querySelectorAll('[data-copy]')) {
  const label = button.querySelector('span');
  const original = label.textContent;
  let timer;
  button.onclick = async () => {
    const code = button.closest('.code-frame').querySelector('code');
    try {
      await navigator.clipboard.writeText(code.textContent);
      label.textContent = t('Copied', '已复制');
    } catch {
      const range = document.createRange();
      range.selectNodeContents(code);
      getSelection().removeAllRanges();
      getSelection().addRange(range);
      label.textContent = t('Selected', '已选中');
    }
    clearTimeout(timer);
    timer = setTimeout(() => {label.textContent = original;}, 1800);
  };
}

// Fetch the current language only, on the first search. Keep queries in this tab.
const dialog = $('#search');
const query = $('#query');
const info = $('#search-info');
const results = $('#results');
const openSearch = $('#open-search');
const base = dialog.dataset.path;
let index, current = 0;
function select(i, scroll = false) {
  const links = results.children;
  if (!links.length) return;
  links[current]?.removeAttribute('aria-current');
  current = (i + links.length) % links.length;
  links[current].setAttribute('aria-current', 'true');
  if (scroll) links[current].scrollIntoView({block: 'nearest'});
}
function showMatches() {
  if (!index) return;
  const terms = query.value.toLowerCase().trim().split(/\s+/).filter(Boolean);
  const matches = [];
  for (const row of index) {
    const {title, heading, body} = row;
    const h = heading.toLowerCase(), name = title.toLowerCase(), text = body.toLowerCase();
    if (!terms.length && row.path.includes('#')) continue;
    if (!terms.every(term => h.includes(term) || name.includes(term) || text.includes(term))) continue;
    const score = terms.reduce((n, term) =>
      n + (h === term ? 12 : h.includes(term) ? 6 : name.includes(term) ? 3 : 1), 0);
    matches.push({...row, score});
  }
  results.replaceChildren();
  current = 0;
  info.textContent = !terms.length ? t('Browse pages', '浏览文档') : matches.length ?
    t(`${matches.length} matching sections`, `找到 ${matches.length} 个章节`) :
    t('No matches. Try a command or backend name.', '没有匹配结果，请尝试命令或后端名。');
  for (const [i, row] of matches.sort((a, b) => b.score - a.score).entries()) {
    const a = document.createElement('a');
    a.href = base + row.path;
    const meta = document.createElement('small');
    meta.textContent = row.title;
    const title = document.createElement('strong');
    title.textContent = row.heading;
    a.append(meta, title);
    const text = row.body.toLowerCase();
    const term = terms.find(word => text.includes(word));
    if (term) {
      const at = text.indexOf(term);
      const snippet = document.createElement('p');
      const mark = document.createElement('mark');
      mark.textContent = row.body.slice(at, at + term.length);
      snippet.append((at > 36 ? '…' : '') + row.body.slice(Math.max(0, at-36), at), mark,
        row.body.slice(at + term.length, at + term.length + 80) + (at + term.length + 80 < text.length ? '…' : ''));
      a.append(snippet);
    }
    a.onpointermove = () => select(i);
    a.onfocus = () => select(i);
    a.onclick = () => dialog.close();
    results.append(a);
  }
  results.scrollTop = 0;
  select(0);
}
async function search() {
  if (small.matches) menu.open = false;
  dialog.showModal();
  query.select();
  if (!index) {
    info.textContent = t('Loading…', '正在加载…');
    try {
      const response = await fetch(base + 'search.json');
      if (!response.ok) throw Error(response.status);
      index = await response.json();
    } catch {
      info.textContent = t('Could not load search. Reopen to retry.', '搜索加载失败，请重新打开重试。');
      return;
    }
  }
  showMatches();
}
openSearch.hidden = false;
openSearch.onclick = search;
if (!/Mac|iPhone|iPad/.test(navigator.platform)) $('kbd').textContent = 'Ctrl K';
$('#close-search').onclick = () => dialog.close();
dialog.onclick = e => { if (e.target === dialog) dialog.close(); };
query.oninput = showMatches;
document.addEventListener('keydown', e => {
  if (e.isComposing) return;
  if (((e.metaKey || e.ctrlKey) && e.key.toLowerCase() === 'k') ||
      (e.key === '/' && !dialog.open && !e.altKey && !e.metaKey && !e.ctrlKey)) {
    e.preventDefault();
    if (dialog.open) dialog.close();
    else search();
  } else if (dialog.open && e.key === 'Escape') {
    e.preventDefault();
    dialog.close();
  } else if (dialog.open && e.target === query) {
    if (['ArrowDown','ArrowUp'].includes(e.key)) {
      e.preventDefault();
      select(current + (e.key === 'ArrowDown' ? 1 : -1), true);
    }
    if (e.key === 'Enter') results.children[current]?.click();
  } else if (small.matches && e.key === 'Escape') {
    menu.open = false;
  }
});
