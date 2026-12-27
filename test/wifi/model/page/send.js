'use strict';
const $ = id => document.getElementById(id);
const screens = ['code', 'pick', 'list', 'there', 'busy', 'done', 'sd'];
let key = '', items = [], card = null, stopped = false, mode = 'new', resume = null;

const show = (...names) => {
  for (const s of screens) $(s).hidden = !names.includes(s);
  $('tabs').hidden = !card || !card.manage || ['code', 'there', 'busy'].includes(names[0]);
  for (const [t, on] of [['tabsd', names[0] === 'sd'], ['tabsend', names[0] !== 'sd']]) on ? $(t).setAttribute('aria-current', 'page') : $(t).removeAttribute('aria-current');
  const h = $(names[0]).querySelector('h2');
  if (h) h.focus({preventScroll: true});
  scrollTo(0, 0);
};
const say = text => { $('live').textContent = text; };
const count = (n, one, many) => n.toLocaleString() + ' ' + (n === 1 ? one : many || one + 's');
const size = n => n < 1000 ? count(n, 'byte') : n < 1e6 ? Math.round(n / 1e3) + ' KB' : n < 1e9 ? (n / 1e6).toFixed(n < 1e7 ? 1 : 0) + ' MB' : (n / 1e9).toFixed(1) + ' GB';
const sleep = ms => new Promise(r => setTimeout(r, ms));
const make = (tag, text, cls) => {
  const e = document.createElement(tag);
  if (text != null) e.textContent = text;
  if (cls) e.className = cls;
  return e;
};

// ---- talking to the cart
class Trouble extends Error { constructor(kind) { super(kind); this.kind = kind; } }

async function call(method, path, body, ms, file) {
  const quit = new AbortController(), t = setTimeout(() => quit.abort(), ms || 40000);
  try {
    const r = await fetch('/api/' + path, {method, body, headers: {'X-Parrot-Key': key || 'none'}, signal: quit.signal, cache: 'no-store'});
    if (file && r.ok && /^application/.test(r.headers.get('Content-Type'))) return {ok: true, bytes: new Uint8Array(await r.arrayBuffer())};
    const text = await r.text();
    if (r.status === 401) throw new Trouble('key');
    if (r.status === 503 || r.status === 504) throw new Trouble('later');
    return {ok: r.ok, text};
  } catch (e) {
    throw e instanceof Trouble ? e : new Trouble('net');
  } finally {
    clearTimeout(t);
  }
}

// again and again for a while: Wi-Fi drops, phones doze
let again = false;                       // the last question was asked more than once
async function steady(method, path, body, ms) {
  const t0 = Date.now();
  again = false;
  for (let k = 0; ; k++) {
    try {
      const r = await call(method, path, body, ms);
      $('trouble').textContent = '';
      return r;
    } catch (e) {
      if (stopped) throw new Trouble('stop');
      again = true;
      if (e.kind === 'key' || Date.now() - t0 > 90000) throw e;
      if (k) $('trouble').textContent = 'Lost touch with the cart. Trying again...';
      await sleep(Math.min(5000, 300 << k));
      if (stopped) throw new Trouble('stop');
    }
  }
}
const ask = async (...lines) => (await steady('POST', 'ask', lines.join('\n'))).text.split('\n');

// ---- the code
async function open(code) {
  $('codebad').textContent = '';
  try {
    const r = await call('POST', 'open', code, 15000);
    if (r.ok) {
      key = r.text.split('\n')[1];
      await readCard();
      if (resume) { const go = resume; resume = null; go(); }
      else home();
      return;
    }
    $('codebad').textContent = {
      wrong: "That isn't the code. Check the TV and try again.",
      new: 'Too many tries. There is a new code on the TV.',
      locked: 'Too many tries. Press fire on the cart for a new code.',
    }[r.text] || "That didn't work. Reload this page and try again.";
  } catch (e) {
    $('codebad').textContent = "We can't reach the cart. Is Transmit Files still open on the TV?";
  }
  show('code');
  $('num').value = '';
  $('num').focus();
}
$('codeform').onsubmit = e => {
  e.preventDefault();
  const v = $('num').value.trim();
  if (/^\d{4}$/.test(v)) open(v);
  else $('codebad').textContent = 'The code has 4 numbers.';
};
$('num').oninput = () => { const v = $('num').value.replace(/\D/g, ''); if (v !== $('num').value) $('num').value = v; if (v.length === 4) open(v); };

// ---- what the card has: its folders, plugins and the files the plugins need
async function readCard() {
  const r = await steady('GET', 'card');
  card = {max: Infinity, manage: false, homes: [], plugs: new Map(), needs: new Map()};
  for (const line of r.text.split('\n')) {
    const [what, a, b, c] = line.split('\t');
    if (what === 'max') card.max = +a;
    else if (what === 'manage') card.manage = true;
    else if (what === 'home') {
      const h = card.homes.find(x => x.to.toLowerCase() === a.toLowerCase());
      if (h) { if (!h.name.split(', ').includes(b)) h.name += ', ' + b; h.exts.push(...c.split(' ').filter(Boolean)); }
      else card.homes.push({to: a, name: b, exts: c.split(' ').filter(Boolean)});
    } else if (what === 'plug') card.plugs.set(a.toLowerCase(), b);
    else if (what === 'need') card.needs.set(a.slice(a.lastIndexOf('/') + 1).toLowerCase(), a.slice(0, a.lastIndexOf('/')));
  }
  card.homes.sort((x, y) => x.name.toLowerCase() < y.name.toLowerCase() ? -1 : 1);
}

// ---- the list
const SAVES = /\.(sav|state|nv|dip|ngf|pst|srm|sta|hi|s\d\d)$/i;
const JUNK = /^(\.|thumbs\.db$|desktop\.ini$|icon\r$)/i;
const FAT = s => s.normalize('NFC').replace(/[\u0000-\u001f\u007f\\/:*?"<>|]/g, '_').replace(/[. ]+$/, '');
// folder names on the card: plain letters
const plain = s => FAT(s.normalize('NFKD').replace(/[\u0300-\u036f]/g, '')).replace(/[^ -~]/g, '_').trim();
const extOf = n => n.lastIndexOf('.') > 0 ? n.slice(n.lastIndexOf('.') + 1).toLowerCase() : '';
const homeFor = ext => card.homes.filter(h => h.exts.includes(ext));

// a ColecoVision cartridge or movie, by its first bytes or its last 16 KB's
async function coleco(f) {
  if (f.size < 8192) return '';
  const at = f.size <= 32768 ? 0 : (Math.ceil(f.size / 16384) - 1) * 16384;
  const b = new Uint8Array(await new Response(f.slice(at, at + 64)).arrayBuffer());
  if (!(b[0] === 0x55 && b[1] === 0xaa || b[0] === 0xaa && b[1] === 0x55)) return '';
  return f.size > 32768 && String.fromCharCode(...b.slice(0x24, 0x2b)) === 'MEGA AV' ? 'movie' : 'game';
}

// games that are a whole folder: SCUMM's and Sierra's
const WHOLE = ['000', 'lfl', '0', 'map'];

async function add(list) {
  $('pickbad').textContent = '';
  const wholes = new Map();
  for (const x of list) {
    const e = extOf(x.name);
    if (x.dirs.length && WHOLE.includes(e)) {
      const h = homeFor(e)[0], d = x.dirs.join('/');
      if (h && (e !== 'map' || list.some(y => y.dirs.join('/') === d && /\.0$/.test(y.name)))) wholes.set(d, h.to);
    }
  }
  for (const x of list) {
    if (JUNK.test(x.name) || x.dirs.some(d => d[0] === '.' || d === '__MACOSX')) continue;
    const it = {f: x.f, name: FAT(x.name) || '_', dirs: x.dirs.map(plain), own: null, state: 'wait', why: ''};
    const e = extOf(it.name), low = it.name.toLowerCase();
    let to = null, group;
    // the folder that is a game, or is in one
    let w = x.dirs.length;
    while (w && !wholes.has(x.dirs.slice(0, w).join('/'))) w--;
    if (SAVES.test(low)) group = 'saves';
    else if (e === 'uf2' || low === 'cart.txt') group = 'firmware';
    else if (w) { to = wholes.get(x.dirs.slice(0, w).join('/')); it.dirs = it.dirs.slice(w - 1); it.whole = true; }
    else if (e === 'cvp') { to = card.plugs.get(low) || '/PLUGINS'; it.dirs = []; }
    else if (card.needs.has(low)) { to = card.needs.get(low); it.dirs = []; }
    else {
      const kind = e === 'rom' || e === 'col' ? await coleco(x.f) : '';
      const h = kind ? card.homes.filter(y => y.exts.includes('coleco-' + kind)) : homeFor(e);
      if (h.length === 1 || kind && h.length) to = h[0].to;
      it.dirs = it.dirs.slice(1);
    }
    // a kind that nothing on the card opens is left out, till someone picks a folder for it
    const known = homeFor(e).length || e === 'rom' || e === 'col';
    it.group = group || (to ? 'to ' + to : (known ? 'ask ' : 'none ') + e);
    if (to) while (it.dirs.length && !it.whole && '/' + it.dirs[0].toLowerCase() === to.toLowerCase()) it.dirs.shift();
    if (group) { it.state = 'no'; }
    else if (it.f.size > card.max) { it.state = 'no'; it.group = 'big'; }
    const old = items.findIndex(y => y.name === it.name && y.dirs.join('/') === it.dirs.join('/') && y.group === it.group);
    if (old >= 0) items[old] = it; else items.push(it);
    groupTo.has(it.group) || groupTo.set(it.group, to);
  }
  if (!items.length) $('pickbad').textContent = "There's nothing to send in there.";
  draw();
}
const groupTo = new Map();
const target = it => it.own || groupTo.get(it.group);
const folderOf = it => target(it) + ($('keep').checked || it.whole ? it.dirs : []).map(d => '/' + d).join('');

const NO = {
  saves: ["Save files", "We leave these out, so the saves on your card stay safe."],
  firmware: ["Firmware files", "New cart firmware comes through Online Updater, so we leave these out."],
  big: ["Too big for this card", "Your card can take files up to " ],
};

function choices(first, now) {
  const s = make('select');
  const opt = (v, t, into) => { const o = make('option', t); o.value = v; if (v === now) o.selected = true; (into || s).append(o); };
  if (first) opt('', first);
  return [s, opt];
}
function chooser(ext, now, first) {
  const [s, opt] = choices(first, now);
  const likely = homeFor(ext), rest = card.homes.filter(h => !likely.includes(h));
  const label = h => h.name === h.to.slice(1) ? h.name : h.name + '  (' + h.to.slice(1) + ')';
  let into = s;
  if (likely.length) { into = make('optgroup'); into.label = 'Can open .' + ext; s.append(into); }
  for (const h of likely) opt(h.to, label(h), into);
  if (likely.length) { into = make('optgroup'); into.label = 'Other folders'; s.append(into); }
  for (const h of rest) opt(h.to, label(h), into);
  if (now && !card.homes.some(h => h.to === now)) opt(now, now.slice(1), into);
  return s;
}

const open_ = new Set();
function draw() {
  const box = $('groups');
  box.textContent = '';
  const groups = new Map();
  for (const it of items) groups.has(it.group) ? groups.get(it.group).push(it) : groups.set(it.group, [it]);
  const rank = ([g, l]) => g.startsWith('ask') ? 0 : g.startsWith('none') || l[0].state === 'no' ? 2 : 1;
  const order = [...groups].sort((a, b) => rank(a) - rank(b));
  for (const [g, list] of order) {
    const d = make('div', null, 'group'), h = make('h3'), to = groupTo.get(g), ext = extOf(list[0].name);
    const total = list.reduce((n, it) => n + it.f.size, 0);
    if (NO[g]) {
      h.textContent = NO[g][0] + ' ';
      h.append(make('span', count(list.length, 'file')));
      d.append(h, make('p', NO[g][1] + (g === 'big' ? size(card.max) + '.' : '')));
    } else {
      const home = card.homes.find(x => x.to === to), what = /^(ask|none)/.test(g) ? (ext ? '.' + ext + ' files' : 'Other files') : home ? home.name : to.slice(1);
      h.textContent = what + ' ';
      h.append(make('span', count(list.length, 'file') + ', ' + size(total)));
      d.append(h);
      const out = !to && g.startsWith('none');
      if (out) d.append(make('p', 'No plugin on your SD card opens ' + (ext ? '.' + ext + ' files' : 'these files') + ", so we leave them out. Pick a folder to send them anyway."));
      const l = make('label', null, 'to');
      l.append(make('span', to || out ? 'Goes in' : 'Where do these go?'));
      const plug = to && to.toUpperCase().startsWith('/PLUGINS');
      if (plug) l.append(make('b', to.slice(1)));
      else {
        const s = chooser(ext, to, g.startsWith('none') ? 'Leave out' : to ? '' : 'Pick a folder');
        s.onchange = () => { groupTo.set(g, s.value || null); draw(); };
        l.append(s);
      }
      if (!to && !out) d.classList.add('ask');
      d.append(l);
    }
    const det = make('details'), ul = make('ul');
    det.open = open_.has(g);
    det.append(make('summary', list.length === 1 ? 'Show the file' : 'Show the files'), ul);
    const fill = () => {
      ul.textContent = '';
      for (const it of list.slice(0, 200)) {
        const li = make('li');
        li.append(make('span', [...($('keep').checked || it.whole ? it.dirs : []), it.name].join('/')));
        if (it.state !== 'no' && ext !== 'cvp' && !it.whole && list.length > 1) {
          const s = chooser(extOf(it.name), it.own, 'Same folder');
          s.setAttribute('aria-label', 'Folder for ' + it.name);
          s.onchange = () => { it.own = s.value || null; draw(); };
          li.append(s);
        }
        const x = make('button', '\u00d7');
        x.setAttribute('aria-label', 'Leave out ' + it.name);
        x.onclick = () => { items = items.filter(y => y !== it); draw(); };
        li.append(x);
        ul.append(li);
      }
      if (list.length > 200) ul.append(make('li', 'And ' + count(list.length - 200, 'more file') + '.'));
    };
    det.ontoggle = () => { if (det.open) { open_.add(g); fill(); } else open_.delete(g); };
    if (det.open) fill();
    d.append(det);
    box.append(d);
  }
  const ready = items.filter(it => it.state !== 'no' && target(it)), undone = items.filter(it => it.state !== 'no' && !target(it) && !it.group.startsWith('none')).length;
  $('keepbox').hidden = !items.some(it => it.dirs.length && !it.whole && it.state !== 'no');
  $('send').disabled = !ready.length;
  $('send').textContent = !ready.length ? 'Pick a folder first' : 'Send ' + count(ready.length, 'file') + (undone ? ' (' + undone + ' still need' + (undone === 1 ? 's' : '') + ' a folder)' : '');
  for (const s of screens) $(s).hidden = s !== 'pick' && !(s === 'list' && items.length);
}
$('keep').onchange = draw;
$('clear').onclick = () => { home(); };
function home() {
  items = []; groupTo.clear(); open_.clear();
  $('files').value = $('folder').value = '';
  show('pick');
}

const fromInput = list => [...list].map(f => ({f, name: f.name, dirs: (f.webkitRelativePath || '').split('/').slice(0, -1)}));
$('files').onchange = e => { add(fromInput(e.target.files)); };
$('folder').onchange = e => { add(fromInput(e.target.files)); };
const phone = /iPhone|iPad|iPod/.test(navigator.userAgent) || navigator.maxTouchPoints > 1 && /Mac/.test(navigator.platform);
$('folderpick').hidden = phone || !('webkitdirectory' in $('folder'));
$('drophint').hidden = !matchMedia('(hover:hover) and (pointer:fine)').matches;

async function walk(entry, dirs, out) {
  if (entry.isFile) {
    const f = await new Promise((y, n) => entry.file(y, n)).catch(() => null);
    if (f) out.push({f, name: f.name, dirs});
  } else if (entry.isDirectory) {
    const r = entry.createReader();
    for (;;) {
      const some = await new Promise((y, n) => r.readEntries(y, n)).catch(() => []);
      if (!some.length) break;
      for (const e of some) await walk(e, [...dirs, entry.name], out);
    }
  }
}
const over = on => $('drop').classList.toggle('over', on);
addEventListener('dragover', e => { e.preventDefault(); over(true); });
addEventListener('dragleave', e => { if (!e.relatedTarget) over(false); });
addEventListener('drop', async e => {
  e.preventDefault();
  over(false);
  if ($('pick').hidden) return;
  const entries = [...e.dataTransfer.items].map(i => i.webkitGetAsEntry && i.webkitGetAsEntry()).filter(Boolean), out = [];
  if (entries.length) for (const x of entries) await walk(x, [], out);
  else out.push(...fromInput(e.dataTransfer.files));
  add(out);
});

// ---- sending
const TABLE = new Uint32Array(256).map((_, n) => { for (let k = 0; k < 8; k++) n = n & 1 ? 0xedb88320 ^ n >>> 1 : n >>> 1; return n; });
const crc32 = (b, c) => { c = ~c; for (let i = 0; i < b.length; i++) c = TABLE[(c ^ b[i]) & 255] ^ c >>> 8; return ~c >>> 0; };
const hex = n => n.toString(16).padStart(8, '0');

let sent = 0, total = 0, began = 0, base = 0, finished = 0, all = 0;
function progress(extra) {
  const done = sent + extra, pc = total ? Math.min(100, Math.floor(done / total * 100)) : 100;
  $('bar').firstElementChild.style.width = pc + '%';
  $('bar').setAttribute('aria-valuenow', pc);
  const t = (Date.now() - began) / 1000, rate = (done - base) / t;
  let left = '';
  if (t > 4 && rate > 0 && done < total) {
    const s = (total - done) / rate;
    left = s < 50 ? 'Less than a minute left' : s < 3300 ? 'About ' + count(Math.ceil(s / 60), 'minute') + ' left' : 'About ' + count(Math.round(s / 3600), 'hour') + ' left';
  }
  $('left').textContent = left;
}

$('send').onclick = async () => {
  const ready = items.filter(it => it.state !== 'no' && target(it));
  $('send').disabled = true;
  stopped = false;
  $('trouble').textContent = '';
  try {
    // which names are on the card already, some at a time
    const by = new Map();
    for (const it of ready) { it.state = 'wait'; it.taken = false; const f = folderOf(it); by.has(f) ? by.get(f).push(it) : by.set(f, [it]); }
    say('Looking at the card');
    for (const [folder, list] of by)
      for (let i = 0; i < list.length;) {
        const some = [];
        let n = folder.length * 3 + 8;
        while (i < list.length && some.length < 100 && (!some.length || n + list[i].name.length * 3 < 960)) { n += list[i].name.length * 3 + 1; some.push(list[i++]); }
        const r = await ask('have', folder, ...some.map(it => it.name));
        if (r[0] !== 'ok') continue;
        some.forEach((it, k) => { it.taken = r[1][k] === '1'; });
      }
  } catch (e) { return lost(e, () => $('send').onclick()); }
  const taken = ready.filter(it => it.taken);
  mode = 'new';
  if (!taken.length) return sendAll(ready);
  $('therehead').textContent = taken.length === 1 ? '1 file is already on the card' : count(taken.length, 'file') + ' are already on the card';
  $('therelist').textContent = '';
  for (const it of taken.slice(0, 12)) $('therelist').append(make('li', folderOf(it).slice(1) + '/' + it.name));
  if (taken.length > 12) $('therelist').append(make('li', 'And ' + (taken.length - 12) + ' more.'));
  const one = taken.length === 1;
  $('skip').textContent = one ? 'Skip it' : 'Skip them';
  $('replace').textContent = one ? 'Replace it' : 'Replace them';
  $('skip').onclick = () => { taken.forEach(it => { it.state = 'skip'; }); sendAll(ready); };
  $('replace').onclick = () => { mode = 'replace'; sendAll(ready); };
  $('both').onclick = () => { mode = 'both'; sendAll(ready); };
  show('there');
};
$('back').onclick = () => draw();
$('stop').onclick = () => { stopped = true; $('stop').disabled = true; };

function lost(e, again) {
  if (e.kind === 'key') {
    resume = () => { show('busy'); again(); };
    show('code');
    $('codebad').textContent = 'Type the code on the TV again to go on.';
    return;
  }
  show('busy');
  $('trouble').textContent = "We can't reach the cart. Check that Transmit Files is still open on the TV.";
  $('goon').hidden = false;
  $('goon').onclick = () => { $('goon').hidden = true; $('trouble').textContent = ''; again(); };
}

const WHY = {
  full: 'The card is full.',
  big: "It's too big for this card.",
  card: "The cart couldn't write to the card. Check that it isn't locked.",
  read: "This device couldn't read the file.",
  there: "It's already on the card.",
};

async function sendAll(list) {
  const todo = list.filter(it => it.state === 'wait');
  all = todo.length; finished = 0; sent = 0;
  total = todo.reduce((n, it) => n + it.f.size, 0);
  $('busyhead').textContent = 'Sending ' + count(all, 'file');
  $('stop').disabled = false;
  $('goon').hidden = true;
  show('busy');
  await go(list, todo);
}

async function go(list, todo) {
  began = Date.now(); base = sent;
  stopped = false;
  $('stop').disabled = false;
  let full = false;
  try {
    if (todo.length) await ask('start', all, total, finished, sent);
    for (const it of todo) {
      if (it.state !== 'wait') continue;
      if (full && it.f.size) { it.state = 'fail'; it.why = WHY.full; sent += it.f.size; continue; }
      if (stopped) throw new Trouble('stop');
      $('now').textContent = it.name + (all > 1 ? '  (' + (finished + 1) + ' of ' + all + ')' : '');
      progress(0);
      const why = await sendOne(it);
      it.state = why ? 'fail' : 'done';
      it.why = why || '';
      if (why === WHY.full) full = true;
      sent += it.f.size;
      finished++;
      progress(0);
    }
    const ok = list.filter(it => it.state === 'done').length;
    if (todo.length) await ask('done', ok, all - ok);
  } catch (e) {
    if (e.kind !== 'stop') return lost(e, () => go(list, todo));
    stopped = false;
    call('POST', 'ask', 'drop', 5000).catch(() => {});
  }
  finish(list);
}

let piece = 65536;
async function sendOne(it) {
  let folder = folderOf(it), tries = 0;
  for (;;) {
    let r = await ask('open', folder, it.name, it.f.size, mode);
    if (r[0] === 'wait') {                  // another phone's or computer's file is on its way
      $('trouble').textContent = 'Waiting for another device to finish its file.';
      await sleep(700);
      if (stopped) throw new Trouble('stop');
      continue;
    }
    if (r[0] !== 'ok') return r[0] === 'no' ? r[1] : WHY[r[0]] || WHY.card;
    let at = 0, crc = 0;
    const from = +r[1];
    // what the cart has of it already: only its sum is needed
    let again = false;
    while (at < it.f.size) {
      const n = Math.min(at < from ? Math.min(from - at, 262144) : piece, it.f.size - at);
      let b;
      try { b = new Uint8Array(await new Response(it.f.slice(at, at + n)).arrayBuffer()); } catch (e) { b = []; }
      if (b.length !== n) { await ask('drop'); return WHY.read; }
      if (at < from) { crc = crc32(b, crc); at += n; continue; }
      const t = Date.now();
      r = (await steady('PUT', 'part/' + at + '/' + hex(crc32(b, 0)), b, 150000)).text.split('\n');
      const ms = Date.now() - t;
      if (r[0] === 'ok' && +r[1] === at + n) {
        crc = crc32(b, crc);
        at += n;
        piece = ms < 900 ? Math.min(262144, piece * 2) : ms > 4000 ? Math.max(16384, piece >> 1) : piece;
        progress(at);
      } else if (r[0] === 'again' && ++tries < 20) {
        piece = Math.max(16384, piece >> 1);
      } else if (r[0] === 'lost' || r[0] === 'ok') {
        again = true;
        break;
      } else return WHY[r[0]] || WHY.card;
      if (stopped) throw new Trouble('stop');
    }
    if (!again) {
      r = await ask('close', it.f.size, hex(crc));
      if (r[0] === 'ok') { it.as = r[1]; return ''; }
      if (r[0] !== 'lost' && r[0] !== 'again') return r[0] === 'no' ? r[1] : WHY[r[0]] || WHY.card;
    }
    if (++tries > 5) return "It didn't arrive whole. Try it again.";
  }
}

function finish(list) {
  const ok = list.filter(it => it.state === 'done'), bad = list.filter(it => it.state === 'fail'), left = list.filter(it => it.state === 'wait'), skip = list.filter(it => it.state === 'skip');
  $('donehead').textContent = ok.length || !left.length ? (bad.length || left.length ? 'Sent ' : 'Done, ') + count(ok.length, 'file') : 'Stopped';
  const parts = [];
  if (skip.length) parts.push(count(skip.length, 'file') + (skip.length === 1 ? ' was' : ' were') + ' already on the card.');
  if (bad.length) parts.push(count(bad.length, 'file') + " didn't go:");
  if (left.length) parts.push('You stopped before ' + count(left.length, 'file') + '.');
  if (ok.length && !bad.length && !left.length) parts.push('Go back to the menu on your cart to play.');
  $('donetext').textContent = parts.join(' ');
  $('faillist').textContent = '';
  for (const it of bad.slice(0, 50)) { const li = make('li'), s = make('span', it.name + '  '); s.append(make('span', it.why, 'bad')); li.append(s); $('faillist').append(li); }
  const again = [...bad, ...left];
  $('retry').hidden = !again.length;
  $('retry').textContent = bad.length ? 'Try ' + (again.length === 1 ? 'it' : 'those') + ' again' : 'Send the rest';
  $('retry').onclick = () => { again.forEach(it => { it.state = 'wait'; }); sendAll(again); };
  show('done');
}
$('more').onclick = home;

// ---- the start: the TV's QR code has the code after a #
{
  const m = /^#(\d{4})$/.exec(location.hash);
  history.replaceState(null, '', '/');
  if (m) open(m[1]); else { show('code'); $('num').focus(); }
}
