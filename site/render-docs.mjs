// Render both editions directly from the repository. No browser Markdown runtime.
import { readFileSync, writeFileSync, mkdirSync, copyFileSync, statSync, existsSync } from 'node:fs';
import { dirname, resolve, join, posix } from 'node:path';
import { fileURLToPath } from 'node:url';
import { marked } from 'marked';
import GithubSlugger from 'github-slugger';
import { parseHTML } from 'linkedom';
import hljs from 'highlight.js/lib/common';

const root = fileURLToPath(new URL('../', import.meta.url));
const out = resolve(process.argv[2]);
const site = 'https://yorkiemakoto.github.io/gemu/';
const repo = 'https://github.com/yorkiemakoto/gemu';
const read = file => readFileSync(file, 'utf8');
const home = read(join(out, 'index.html'));
const symbols = home.match(/<svg class="symbols"[^]*?<\/svg>/)[0];
const icon = name => `<svg class="icon" aria-hidden="true"><use href="#${name}"/></svg>`;
const esc = text => text.replaceAll('&', '&amp;').replaceAll('<', '&lt;').replaceAll('>', '&gt;').replaceAll('"', '&quot;');
const clean = text => text.replace(/\s+/g, ' ').trim();
const folder = (from, to) => (posix.relative(from, to) || '.') + '/';
function save(path, text) {
  const file = join(out, path);
  mkdirSync(dirname(file), {recursive: true});
  writeFileSync(file, text);
}

// [Public slug, menu label, Chinese label, optional source without extension]
const sections = [
  ['Getting started', '入门', [
    ['', 'Documentation', '文档首页', 'docs/README'],
    ['quickstart', 'Quickstart', '快速开始', 'README'],
    ['compute', 'One kernel, four targets', '同一内核，四种架构'],
    ['architecture', 'Execution model', '执行模型'],
    ['debugging', 'Debugging', '调试与轨迹'],
  ]],
  ['Reference', '参考手册', [
    ['cli', 'CLI commands', '命令行'],
    ['api', 'Library API', '库 API'],
    ['isa', 'GPUEMU-V1 ISA', 'GPUEMU-V1 指令集'],
    ['validation', 'Validation', '验证记录'],
  ]],
  ['Broadcom V3D', 'Broadcom V3D', [
    ['v3d', 'Image format', '镜像格式'],
    ['v3d-p1', 'Compute instructions', '计算指令'],
    ['v3d-p2', 'Device & replay', '设备与回放'],
    ['v3d-p23', 'Groups & atomics', '工作组与原子操作'],
    ['v3d-p24', 'KUDA applications', 'KUDA 应用'],
    ['v3d-p25', 'Differential testing', '差分与性能分析'],
    ['v3d-p3', 'MMIO device', 'MMIO 设备'],
    ['qemu', 'QEMU & EwokOS', 'QEMU 与 EwokOS', 'ports/qemu/README'],
    ['qemu-timing', 'QEMU timing', 'QEMU 时序', 'ports/qemu/timing'],
  ]],
  ['Timing & hardware', '时序与真机', [
    ['v3d-p4', 'Timing model', '时序模型'],
    ['v3d-p41', 'Pi 5 calibration', '树莓派 5 校准'],
    ['p41-board', 'Calibration data', '校准数据采集', 'examples/p41/board/README'],
    ['v3d-p42', 'Pi 5 activity', '树莓派 5 状态采样'],
    ['p42-board', 'Board measurements', '真机测量方法', 'examples/p42/board/README'],
    ['p42-loop', 'Driver replay', '驱动回放', 'examples/p42/loop/README'],
  ]],
  ['Project', '参与项目', [
    ['contributing', 'Contributing', '参与贡献', 'CONTRIBUTING'],
    ['agents', 'AI contributions', 'AI 贡献指南', 'AGENTS'],
    ['website', 'Website & WebAssembly', '官网与 WebAssembly', 'site/README'],
  ]],
];

const pages = new Map();
const editions = [false, true].map(zh => {
  const t = (en, cn) => zh ? cn : en;
  const base = t('docs/', 'docs/zh/');
  const groups = sections.map(([en, cn, items]) => ({
    label: t(en, cn),
    items: items.map(([slug, a, b, source = 'docs/' + slug]) => {
      const file = source + t('.md', '.zh-CN.md');
      const url = base + (slug ? slug + '/' : '');
      const page = {file, url, slug, label: t(a, b), group: t(en, cn)};
      pages.set(file, page);
      return page;
    }),
  }));
  return {t, base, groups, items: groups.flatMap(g => g.items), index: []};
});

function translateLink(page, href) {
  if (href.startsWith(site)) return folder(page.url, '.') + href.slice(site.length);
  if (/^(?:https?:|mailto:|#)/.test(href)) return href;
  const [, path, suffix] = /^([^?#]*)(.*)$/.exec(href);
  const file = posix.join(posix.dirname(page.file), decodeURIComponent(path));
  if (file.startsWith('../')) throw Error(`Unexpected link in ${page.file}: ${href}`);
  if (pages.has(file)) return folder(page.url, pages.get(file).url) + suffix;
  if (file.endsWith('.md')) throw Error(`Missing page: ${file}`);
  const src = join(root, file);
  if (file.endsWith('.svg')) {
    const target = 'docs/media/' + file;
    mkdirSync(dirname(join(out, target)), {recursive: true});
    copyFileSync(src, join(out, target));
    return posix.relative(page.url, target) + suffix;
  }
  const type = statSync(src).isDirectory() ? 'tree' : 'blob';
  return `${repo}/${type}/main/${file}${suffix}`;
}

function renderSource(page, edition) {
  const {t, index} = edition;
  const markdown = read(join(root, page.file));
  const {document} = parseHTML(`<html><body><article>${marked.parse(markdown)}</article></body></html>`);
  const article = document.querySelector('article');
  const slugger = new GithubSlugger();
  const title = article.querySelector('h1');
  page.title = clean(title.textContent);
  // The site header and sidebar replace GitHub's language and navigation row.
  for (const p of article.querySelectorAll('p')) {
    if (p.querySelector('a') && [...p.querySelectorAll('a')].some(a =>
        /^(English|简体中文|中文)$/.test(a.textContent.trim())) && p.textContent.includes('·')) {
      p.remove();
      break;
    }
  }
  for (const link of article.querySelectorAll('a[href],img[src]')) {
    const attr = link.localName === 'a' ? 'href' : 'src';
    link.setAttribute(attr, translateLink(page, link.getAttribute(attr)));
  }
  for (const alias of article.querySelectorAll('a[name]')) alias.id = alias.getAttribute('name');
  const headings = [...article.querySelectorAll('h1,h2,h3,h4,h5,h6')];
  page.toc = [];
  for (const h of headings) {
    const heading = clean(h.textContent);
    h.id = slugger.slug(heading);
    if (h !== title) page.toc.push({id: h.id, heading, depth: h.localName});
    let body = '';
    for (let el = h.nextElementSibling; el && !/^h[1-6]$/.test(el.localName); el = el.nextElementSibling) {
      body += clean(el.textContent) + ' ';
    }
    index.push({path: (page.slug ? page.slug + '/' : './') + (h === title ? '' : '#' + h.id),
      title: page.label, heading, body: body.trim()});
    if (h !== title) {
      const a = document.createElement('a');
      a.className = 'permalink';
      a.setAttribute('href', '#' + h.id);
      a.setAttribute('aria-label', t('Link to ', '链接到') + heading);
      a.textContent = '#';
      h.append(a);
    }
  }
  page.ids = [...article.querySelectorAll('[id]')].map(h => h.id);
  for (const table of article.querySelectorAll('table')) {
    const wrap = document.createElement('div');
    wrap.className = 'table-scroll';
    wrap.setAttribute('tabindex', '0');
    wrap.setAttribute('role', 'region');
    wrap.setAttribute('aria-label', clean(table.querySelector('tr').textContent));
    table.replaceWith(wrap);
    wrap.append(table);
  }
  for (const code of article.querySelectorAll('pre > code')) {
    const lang = code.className.replace(/^language-/, '') || 'text';
    const raw = code.textContent;
    if (hljs.getLanguage(lang)) code.innerHTML = hljs.highlight(raw, {language: lang}).value;
    if (code.textContent !== raw) throw Error(`Code changed in ${page.file}`);
    const pre = code.parentElement;
    pre.setAttribute('tabindex', '0');
    const frame = document.createElement('div');
    frame.className = 'code-frame';
    pre.replaceWith(frame);
    frame.innerHTML = `<div class="code-head"><span>${esc(lang)}</span><button data-copy>${icon('copy-icon')}<span>${t('Copy', '复制')}</span></button></div>`;
    frame.append(pre);
  }
  page.html = article.innerHTML;
}

function renderPage(edition, i, peer) {
  const {t, groups, base, items} = edition;
  const {file, url, title, toc, ids, label, group, html, slug} = items[i];
  const up = folder(url, '.');
  const docs = folder(url, base);
  const lang = t('en', 'zh-CN');
  const homepage = up + '?lang=' + t('en', 'zh');
  const here = esc(label);
  const menu = groups.map(section => `<div class="menu-section">
    <strong>${section.label}</strong>
    ${section.items.map(p => `<a ${p.file === file ? 'aria-current="page"' : ''} href="${folder(url, p.url)}">${esc(p.label)}</a>`).join('')}
  </div>`).join('');
  const links = toc.map(({id, heading, depth}) =>
    `<a href="#${esc(id)}" class="level-${depth}">${esc(heading)}</a>`).join('');
  const adjacent = (p, back) => p ? `<a href="${folder(url, p.url)}" rel="${back ? 'prev' : 'next'}">
    <small>${back ? t('Previous', '上一篇') : t('Next', '下一篇')}</small>
    <span>${icon('arrow')}${esc(p.label)}</span></a>` : '';
  const paths = slug ? '' : `<div class="start-links">
    <a href="quickstart/">${icon('play')}${t('Quickstart', '快速开始')}${icon('arrow')}</a>
    <a href="cli/">${icon('terminal')}${t('CLI commands', '命令行')}${icon('arrow')}</a>
    <a href="api/">${icon('brackets')}${t('Library API', '库 API')}${icon('arrow')}</a>
  </div>`;
  const body = slug ? html : html.replace('</h1>', '</h1>' + paths);
  const pageTitle = `${esc(title)} · ${t('GEMU Docs', 'GEMU 文档')}`;
  const onThisPage = t('On this page', '本页目录');
  if (ids.length !== peer.ids.length) throw Error('Unpaired sections in ' + file);
  const counterparts = esc(JSON.stringify(Object.fromEntries(ids.map((id, k) => [id, peer.ids[k]]))));
  const tocLabel = t('Documentation menu', '文档目录');
  const search = t('Search docs', '搜索文档');
  save(url + 'index.html', `<!doctype html>
<html lang="${lang}">
<head>
  <meta charset="utf-8">
  <meta name="viewport" content="width=device-width, initial-scale=1">
  <meta name="theme-color" content="#060a0f">
  <meta name="color-scheme" content="dark">
  <title>${pageTitle}</title>
  <link rel="canonical" href="${site + url}">
  <link rel="alternate" hreflang="${lang}" href="${site + url}">
  <link rel="alternate" hreflang="${t('zh-CN', 'en')}" href="${site + peer.url}">
  <link rel="icon" type="image/svg+xml" href="${up}assets/mark.svg">
  <link rel="stylesheet" href="${up}style.css">
  <link rel="stylesheet" href="${up}docs.css">
  <script type="module" src="${up}docs.mjs"></script>
</head>
<body class="docs-page">
  ${symbols}
  <a href="#content" class="skip">${t('Skip to content', '跳到正文')}</a>
  <header><div class="bar">
    <a class="brand" href="${homepage}" aria-label="GEMU">
      <img src="${up}assets/mark.svg" alt="" width="31" height="31">
      <svg aria-hidden="true"><use href="#wordmark"/></svg>
    </a>
    <a class="doc-name" href="${docs}">${t('Docs', '文档')}</a>
    <button id="open-search" aria-keyshortcuts="Control+K Meta+K /" aria-haspopup="dialog" hidden>${icon('find')}<span>${search}</span><kbd aria-hidden="true">⌘ K</kbd></button>
    <div class="tools">
      <a class="lab-link" href="${homepage}#playground">${icon('play')}${t('Playground', '在线演示')}</a>
      <a id="language" hreflang="${t('zh-CN', 'en')}" href="${folder(url, peer.url)}" data-peers="${counterparts}">${icon('globe')}${t('中文', 'EN')}</a>
      <a href="${repo}" aria-label="GitHub">${icon('github')}</a>
    </div>
  </div></header>
  <div class="reading">
    <aside class="chapters" aria-label="${tocLabel}">
      <details><summary>${icon('menu-icon')}<span>${here}</span>${icon('chevron')}</summary>
      <div class="doc-menu">${menu}</div></details>
    </aside>
    <main id="content">
      <div class="crumb"><a href="${docs}">${t('Docs', '文档')}</a>${icon('chevron')}${group}</div>
      ${links ? `<details class="mobile-toc"><summary>${onThisPage} ${icon('chevron')}</summary>${links}</details>` : ''}
      <article class="${slug || 'docs-home'}">${body}</article>
      <a class="source" href="${repo}/blob/main/${file}">${icon('github')} ${t('View source on GitHub', '在 GitHub 查看原文')} ${icon('external')}</a>
      <div class="pagination">${adjacent(items[i-1], true)}${adjacent(items[i+1], false)}</div>
    </main>
    <aside class="outline" aria-label="${onThisPage}">${links ? `<strong>${onThisPage}</strong>${links}` : ''}</aside>
  </div>
  <dialog id="search" aria-label="${search}" data-path="${docs}">
    <div class="search-box">${icon('find')}<input id="query" aria-label="${search}" placeholder="${search}…" autocomplete="off" type="search" autofocus>
    <button aria-label="${t('Close', '关闭')}" id="close-search">${icon('close')}</button></div>
    <div id="search-info" role="status"></div>
    <div id="results"></div>
  </dialog>
</body></html>
`);
}

for (const edition of editions) {
  for (const page of edition.items) renderSource(page, edition);
  save(edition.base + 'search.json', JSON.stringify(edition.index));
}
editions.forEach((edition, k) => edition.items.forEach((p, i) =>
  renderPage(edition, i, editions[1-k].items[i])));

// The home chart uses the published probe-on columns in both editions.
function measurements(edition) {
  const {html} = edition.items.find(p => p.slug === 'v3d-p42');
  const {document} = parseHTML(html);
  const rows = [...document.querySelector('table').querySelectorAll('tbody tr')];
  return rows.map(tr => {
    const [wait,, call,, period] = [...tr.querySelectorAll('td')].map(td => Number(td.textContent));
    if (![wait, call, period].every(Number.isFinite) || period > 2000 || call > period) {
      throw Error('Unexpected Pi 5 interval table');
    }
    return {wait, call, period};
  });
}
const series = measurements(editions[0]);
if (series.map(p => p.wait).join() !== '0,100,250,400,600,750,1000' ||
    JSON.stringify(series) !== JSON.stringify(measurements(editions[1]))) {
  throw Error('Check both Pi 5 interval tables');
}
save('timing.json', JSON.stringify(series));

// Catch broken deep links and asset paths before publishing under /gemu/.
const ids = new Map();
const requests = [];
for (const path of ['', ...Array.from(pages.values(), p => p.url)]) {
  const {document} = parseHTML(read(join(out, path, 'index.html')));
  const names = [...document.querySelectorAll('[id]')].map(node => node.id);
  if (names.length !== new Set(names).size) throw Error('Duplicate heading or element ID: ' + path);
  ids.set(path, new Set(names));
  for (const node of document.querySelectorAll('a[href],link[href],use[href],[src]')) {
    const href = node.getAttribute('href') ?? node.getAttribute('src');
    if (!/^(https?:|mailto:)/.test(href)) requests.push([path, href]);
  }
}
for (const [from, href] of requests) {
  const link = new URL(href, site + from);
  const target = decodeURIComponent(link.pathname.slice(new URL(site).pathname.length));
  if (!link.href.startsWith(site) || !existsSync(join(out, target)) ||
      (target.endsWith('/') && !ids.has(target)) ||
      (link.hash && !ids.get(target)?.has(decodeURIComponent(link.hash.slice(1))))) {
    throw Error(`Broken link in ${from}: ${href}`);
  }
}
console.log(`PASS: ${pages.size} documentation pages, ${requests.length} internal links and resources`);
