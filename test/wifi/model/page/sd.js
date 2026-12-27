
// ---- "Your SD card": the folders, and what can be done with what is in them
const TRASH = '/.Transmit Trash', SLASH = '\u29f8';
const sd = {dir: '/', list: [], picked: new Set(), shown: 0, load: 0, moving: null, changed: false};
const order = new Intl.Collator(undefined, {numeric: true, sensitivity: 'base'}).compare;
const join = (dir, name) => (dir === '/' ? '' : dir) + '/' + name;
const place = dir => dir === '/' ? 'the top of the card' : dir.slice(1);
const things = list => {
  const d = list.filter(x => x.folder).length, f = list.length - d;
  return [f && count(f, 'file'), d && count(d, 'folder')].filter(Boolean).join(' and ');
};

// two small pictures, drawn in squares like the parrot
function icon(kind) {
  const s = document.createElementNS('http://www.w3.org/2000/svg', 'svg'), p = document.createElementNS('http://www.w3.org/2000/svg', 'path');
  s.setAttribute('viewBox', '0 0 12 12');
  s.setAttribute('class', 'icon');
  s.setAttribute('aria-hidden', 'true');
  s.setAttribute('shape-rendering', 'crispEdges');
  p.setAttribute('d', kind === 'folder' ? 'M0 2h5v1h7v1H0zM0 5h12v5H0z' : 'M4 1h4v1H4zM3 2h2v3H3zM7 2h2v3H7zM2 5h8v6H2z');
  s.append(p);
  return s;
}

// why something has no box to tick
function whyKept(x) {
  const top = (join(x.dir, x.name) + '/').split('/')[1].toLowerCase();
  if (top === 'fujinet') return 'FujiNet keeps its settings here.';
  if (x.folder) return top === 'plugins' ? 'Your cart needs this folder. You can change the plugins in it.' : 'Your plugins look for their files in this folder, so it stays as it is. You can change what is in it.';
  return /\.uf2$/i.test(x.name) ? 'This is firmware for your cart.' : /\.cvp$/i.test(x.name) ? 'This is Transmit Files itself.' : 'Your cart keeps its settings in this file.';
}

// the box in the middle: resolves with the button's value ('' when it is closed)
function box(head, body, buttons) {
  const b = $('box'), row = $('boxrow');
  $('boxhead').textContent = head;
  $('boxbody').textContent = '';
  for (const x of body) if (x) $('boxbody').append(typeof x === 'string' ? make('p', x) : x);
  row.textContent = '';
  row.hidden = !buttons.length;
  return new Promise(done => {
    const end = v => { b.oncancel = null; if (b.open) b.close(); done(v); };
    for (const [v, text, cls] of buttons) {
      const x = make('button', text, cls);
      x.onclick = () => end(v);
      row.append(x);
    }
    b.oncancel = e => { e.preventDefault(); if (buttons.length) end(''); };
    if (!b.open) b.showModal();
    $('boxhead').focus();
    if (!buttons.length) done('');
  });
}
const shut = () => { if ($('box').open) $('box').close(); };

function sdLost(e, retry) {
  shut();
  if (e.kind === 'key') {
    resume = () => { show('sd'); retry(); };
    show('code');
    $('codebad').textContent = 'Type the code on the TV again to go on.';
    return;
  }
  if (e.kind === 'stop') return retry();
  show('sd');
  $('sdbad').textContent = e.kind === 'card' ? "The cart couldn't read or write the SD card. Check that it isn't locked." :
    "We can't reach the cart. Check that Transmit Files is still open on the TV.";
  $('sdretrybox').hidden = false;
  $('sdretry').onclick = () => { $('sdretrybox').hidden = true; $('sdbad').textContent = ''; retry(); };
}

// a folder's list, a part at a time (id: the name, and where the cart found it)
async function readFolder(dir, each) {
  for (;;) {
    let out = [], from = 0, gen = 0;
    for (;;) {
      const r = await ask('ls', dir, from, gen);
      if (r[0] === 'again') break;                    // it changed meanwhile: from the start
      if (r[0] === 'gone' || r[0] === 'no') return null;
      if (r[0] !== 'ok') throw new Trouble('card');
      gen = r[1]; from = +r[2];
      for (const line of r.slice(3)) {
        const [kind, bytes, name, at] = line.split('\t');
        if (name) out.push({dir, name, id: name + '\t' + at, folder: kind[0] === 'd', kept: kind[1] === 'k', size: +bytes});
      }
      if (each && !each(out)) return null;
      if (!from) return out;
    }
  }
}

async function go_(dir) {
  const me = ++sd.load, stay = dir === sd.dir;
  sd.dir = dir;
  sd.picked.clear();
  sd.list = [];
  sd.shown = 100;
  $('sdfind').value = '';
  $('sdbad').textContent = '';
  $('sdretrybox').hidden = true;
  sdDraw(true);
  if (!stay) { $('sdhead').focus({preventScroll: true}); scrollTo(0, 0); }
  try {
    let list;
    if (dir === TRASH) {
      list = [];
      for (const b of await readFolder(TRASH, () => me === sd.load) || []) {
        const from = b.name.split(SLASH).join('/') || '/', some = await readFolder(join(TRASH, b.name), () => me === sd.load);
        for (const x of some || []) list.push({...x, from});
      }
    } else {
      list = await readFolder(dir, some => {
        if (me === sd.load) $('sdnote').textContent = 'Reading the folder... ' + (some.length > 100 ? some.length.toLocaleString() + ' so far' : '');
        return me === sd.load;
      });
    }
    if (me !== sd.load) return;
    if (!list) return go_(dir.slice(0, dir.lastIndexOf('/')) || '/');     // it isn't there any more
    list.sort((a, b) => (a.from ? order(a.from, b.from) : 0) || b.folder - a.folder || order(a.name, b.name));
    sd.list = list;
    sdDraw(false);
    const r = await ask('space');
    if (me === sd.load && r[0] === 'ok') $('sdspace').textContent = size(+r[1]) + ' free of ' + size(+r[2]);
    if (dir === TRASH && list.length) {
      const c = await ask('count', TRASH);
      if (me === sd.load && c[0] === 'ok') $('sdnote').textContent = 'The Trash holds ' + size(+c[3]) + (c[4] === '1' ? ' or more' : '') + '. It takes up space on your SD card until you empty it.';
    }
  } catch (e) { if (me === sd.load) sdLost(e, () => go_(dir)); }
}

const sdMatches = () => {
  const q = $('sdfind').value.trim().toLowerCase();
  return sd.list.filter(x => (!sd.moving || x.folder) && (!q || x.name.toLowerCase().includes(q)));
};

function sdDraw(reading) {
  const trash = sd.dir === TRASH, moving = sd.moving, list = sdMatches();
  $('sdhead').textContent = trash ? 'Trash' : 'Your SD card';
  $('sdmove').hidden = !moving;
  if (moving) {
    const here = moving.every(x => x.dir === sd.dir);
    $('sdmovetext').textContent = 'Moving ' + (moving.length === 1 ? moving[0].name : things(moving)) + '. Open the folder ' + (moving.length === 1 ? 'it goes' : 'they go') + ' in, then press Move here.';
    $('movehere').disabled = here;
  }
  const path = $('sdpath'), parts = trash ? [] : sd.dir.split('/').filter(Boolean);
  path.textContent = '';
  path.hidden = !trash && !parts.length;
  const crumb = (text, dir, last) => {
    if (path.firstChild) path.append(make('i', '\u203a'));
    if (last) return path.append(make('b', text));
    const b = make('button', text);
    b.onclick = () => go_(dir);
    path.append(b);
  };
  crumb('SD card', '/', !trash && !parts.length);
  parts.forEach((p, i) => crumb(p, '/' + parts.slice(0, i + 1).join('/'), i === parts.length - 1));
  if (trash) crumb('Trash', TRASH, true);
  $('sdnew').hidden = trash;
  $('sdtrash').hidden = !!moving;
  $('sdtrash').textContent = trash ? 'Empty the Trash' : 'Trash';
  $('sdtrash').className = trash ? 'red' : '';
  $('sdtrash').disabled = trash && !sd.list.length;
  $('sdfindbox').hidden = reading || sd.list.length < 30;
  $('sdallbox').hidden = reading || moving || list.filter(x => !x.kept).length < 2;
  const ul = $('sdlist');
  ul.textContent = '';
  let from = null;
  for (const x of list.slice(0, sd.shown)) {
    if (trash && x.from !== from) {
      from = x.from;
      const h = make('li', null, 'h');
      h.append(make('h3', 'From ' + place(from)));
      ul.append(h);
    }
    ul.append(sdRow(x, trash, moving));
  }
  $('sdnote').textContent = reading ? 'Reading the folder...' : list.length ? (trash ? 'Deleted files take up space on your SD card until you empty the Trash.' : '') : moving ? 'No folders in here.' : sd.list.length ? 'Nothing has that name.' : trash ? 'The Trash is empty.' : 'This folder is empty.';
  $('sdmorebox').hidden = list.length <= sd.shown;
  $('sdmore').textContent = 'Show more (' + (list.length - sd.shown).toLocaleString() + ' left)';
  sdBar();
}

function sdRow(x, trash, moving) {
  const li = make('li'), pick = !x.kept && !moving;
  const tick = make('input');
  tick.type = 'checkbox';
  tick.checked = sd.picked.has(x);
  tick.onchange = () => { tick.checked ? sd.picked.add(x) : sd.picked.delete(x); sdBar(); };
  if (!pick && !moving) {
    const w = make('button', null, 'why');
    w.append(icon('lock'));
    w.setAttribute('aria-label', 'Why ' + x.name + " can't be changed");
    w.setAttribute('aria-expanded', 'false');
    w.onclick = () => {
      const old = li.querySelector('.says');
      if (old) old.remove(); else { const s = make('p', whyKept(x), 'says'); s.setAttribute('role', 'status'); li.append(s); }
      w.setAttribute('aria-expanded', String(!old));
    };
    li.append(w);
  }
  if (x.folder && !trash) {
    if (pick) {
      const l = make('label', null, 'tick');
      tick.setAttribute('aria-label', 'Select the folder ' + x.name);
      l.append(tick);
      li.append(l);
    }
    const b = make('button', null, 'open');
    b.append(icon('folder'), make('span', x.name));
    b.setAttribute('aria-label', 'Open the folder ' + x.name);
    const into = join(sd.dir, x.name);
    if (moving && moving.some(m => m.folder && join(m.dir, m.name) === into)) b.disabled = true;
    b.onclick = () => go_(into);
    li.append(b);
  } else {
    const l = make(pick ? 'label' : 'div', null, pick ? '' : 'n');
    if (pick) l.append(tick);
    if (x.folder) l.append(icon('folder'));
    l.append(make('span', x.name, 'n'));
    li.append(l, make('span', x.folder ? '' : size(x.size), 's'));
  }
  return li;
}

function sdBar() {
  const bar = $('sdbar'), list = [...sd.picked], trash = sd.dir === TRASH;
  const can = sdMatches().filter(x => !x.kept);
  $('sdall').checked = can.length > 0 && can.every(x => sd.picked.has(x));
  bar.hidden = !list.length || !!sd.moving;
  bar.textContent = '';
  if (bar.hidden) return;
  const bytes = list.reduce((n, x) => n + x.size, 0);
  bar.append(make('p', things(list) + ' selected' + (bytes && !list.some(x => x.folder) ? ', ' + size(bytes) : '')));
  const add = (text, f, cls) => { const b = make('button', text, cls); b.onclick = f; bar.append(b); };
  if (trash) return add('Put back', () => putBack(list), 'go');
  if (!list.some(x => x.folder)) add('Download', () => download(list), 'go');
  add('Move', () => { sd.moving = list; sd.picked.clear(); sdDraw(false); scrollTo(0, 0); say('Open the folder to move to'); });
  if (list.length === 1) add('Rename', () => rename(list[0]));
  add('Delete', () => trashThem(list), 'red');
  bar.classList.toggle('four', bar.querySelectorAll('button').length === 4);
}

// ---- one question for each thing, with the box to say how far it is
const REFUSED = {gone: "It isn't there any more.", full: 'The card is full.', card: "The cart couldn't write to the card."};
let quit = false;
async function eachOf(list, head, word, one) {
  const now = make('p', '', 'dim'), bar = make('div', null, 'bar'), fill = make('div'), bad = [], there = [];
  let done = 0, full = false;
  now.setAttribute('role', 'status');
  bar.append(fill);
  quit = false;
  await ask('tell', word, list.length, list.every(x => !x.folder) ? 'file' : list.every(x => x.folder) ? 'folder' : 'thing');
  await box(head, [now, list.length > 1 && bar], []);
  if (list.length > 1) {
    const stop = make('button', 'Stop');
    stop.onclick = () => { quit = true; stop.disabled = true; };
    $('boxrow').append(stop);
    $('boxrow').hidden = false;
  }
  for (const [i, x] of list.entries()) {
    if (quit) break;
    now.textContent = x.name + (list.length > 1 ? '  (' + (i + 1) + ' of ' + list.length + ')' : '');
    fill.style.width = i / list.length * 100 + '%';
    let r = await one(x);
    while (r[0] === 'wait') {
      now.textContent = 'Another device is sending a file. We go on when it has come.';
      await sleep(700);
      if (quit) break;
      r = await one(x);
    }
    if (r[0] === 'ok' || r[0] === 'gone' && again) done++;       // (gone: the first answer was lost on the way)
    else if (r[0] === 'there') there.push(x);
    else if (r[0] === 'full') { full = true; bad.push([x, REFUSED.full]); break; }
    else if (r[0] !== 'wait') bad.push([x, r[0] === 'no' ? r[1] : REFUSED[r[0]] || REFUSED.card]);
    sd.changed = true;
    if (r[0] === 'card') break;
  }
  await ask('told');
  shut();
  return {done, bad, there, full, rest: list.slice(done + bad.length + there.length)};
}

function badList(bad) {
  const ul = make('ul');
  for (const [x, why] of bad.slice(0, 50)) {
    const li = make('li'), s = make('span', x.name + '  ');
    s.append(make('span', why, 'bad'));
    li.append(s);
    ul.append(li);
  }
  return ul;
}
const sorry = bad => bad.length ? box(bad.length === 1 ? 'One thing was left' : bad.length + ' things were left', [badList(bad)], [['', 'OK', 'go']]) : null;

// moved or put back: what has the name of something there already is asked about
async function withNames(list, head, word, one) {
  let r = await eachOf(list, head, word, x => one(x, 'new'));
  const bad = r.bad;
  if (r.there.length) {
    const n = r.there.length, ul = make('ul');
    for (const x of r.there.slice(0, 12)) ul.append(make('li', x.name));
    const v = await box(n === 1 ? 'That name is taken' : n + ' names are taken', [
      'There is already something with ' + (n === 1 ? 'this name' : 'these names') + ' there. Keep both adds a number to the new name.', ul],
    [['both', 'Keep both', 'go'], ['', n === 1 ? 'Leave it' : 'Leave them']]);
    if (v) { r = await eachOf(r.there, head, word, x => one(x, 'both')); bad.push(...r.bad); }
  }
  await sorry(bad);
}

const doing = f => async (...a) => {
  const at = sd.dir;
  try { await f(...a); } catch (e) { return sdLost(e, () => go_(sd.dir)); }
  go_(sd.dir === at ? at : sd.dir);
};

const trashThem = doing(async list => {
  const saves = list.filter(x => !x.folder && SAVES.test(x.name)).length, plugs = list.filter(x => !x.folder && /\.cvp$/i.test(x.name)).length;
  const what = list.length === 1 ? list[0].name : things(list);
  const v = await box('Delete ' + (list.length === 1 ? (list[0].folder ? 'this folder' : 'this file') : what) + '?', [
    list.length === 1 && make('p', what, 'big'),
    list.some(x => x.folder) && 'Everything in ' + (list.filter(x => x.folder).length === 1 ? 'the folder' : 'the folders') + ' goes too.',
    saves && make('p', list.length === 1 ? 'This is a save. The progress in that game goes with it.' : count(saves, 'save') + (saves === 1 ? ' is' : ' are') + ' among them. Your progress goes with ' + (saves === 1 ? 'it.' : 'them.'), 'warn'),
    plugs && make('p', list.length === 1 ? "This is a plugin. Without it, your cart can't open its games." : count(plugs, 'plugin') + (plugs === 1 ? ' is' : ' are') + " among them. Without " + (plugs === 1 ? 'it' : 'them') + ", your cart can't open those games.", 'warn'),
    'You can put ' + (list.length === 1 ? 'it' : 'them') + ' back from the Trash.',
  ], [['yes', 'Move to the Trash', 'red'], ['', 'Cancel']]);
  if (!v) return;
  const r = await eachOf(list, 'Moving to the Trash', 'trash', x => ask('trash', x.dir, x.id));
  if (!r.full) return sorry(r.bad);
  const rest = [...r.bad.map(b => b[0]), ...r.rest].filter(x => !x.folder);
  if (!rest.length) return box('The card is full', ["There's no room for the Trash. Open the folder and delete some of its files first."], [['', 'OK', 'go']]);
  const w = await box('The card is full', ["There's no room left for the Trash. Delete " + things(rest) + " for good? This can't be undone."], [['yes', 'Delete for good', 'red'], ['', 'Cancel']]);
  if (w) sorry((await eachOf(rest, 'Deleting', 'gone', x => ask('gone', x.dir, x.id))).bad);
});

// ---- from the card to this device: files in pieces, more than one of them in a zip
const DOWN_MAX = 200e6, PIECE = 131072;
const le = (...v) => { const b = []; for (const [n, x] of v) for (let i = 0; i < n; i++) b.push(Math.floor(x / 2 ** (8 * i)) & 255); return new Uint8Array(b); };

// one file: its pieces and their sum, or words why not
async function fetchFile(x, step) {
  let tries = 0;
  for (;;) {
    const r = await ask('get', x.dir, x.id);
    if (r[0] !== 'ok') return r[0] === 'no' ? r[1] : REFUSED[r[0]] || REFUSED.card;
    const total = +r[1], parts = [];
    let at = 0, crc = 0;
    while (at < total && !quit) {
      let p;
      try { p = await call('POST', 'get', ['piece', x.dir, x.id, r[2], at, PIECE].join('\n'), 60000, true); } catch (e) {
        if (e.kind === 'key' || ++tries > 5) throw e.kind === 'key' ? e : new Trouble('card');
        await sleep(300 << tries);
        await ask('space');                               // (waits until the cart is there again)
        continue;
      }
      if (!p.bytes) { if (++tries > 5 || p.text !== 'again') return REFUSED[p.text] || REFUSED.card; break; }
      parts.push(new Blob([p.bytes]));                    // (a blob needn't stay in memory)
      crc = crc32(p.bytes, crc);
      at += p.bytes.length;
      step(at);
    }
    if (quit) return '';
    if (at >= total) return {parts, crc, size: at};
  }
}

function zipped(files) {
  const out = [], list = [], d = new Date();
  const when = [[2, d.getHours() << 11 | d.getMinutes() << 5 | d.getSeconds() >> 1], [2, d.getFullYear() - 1980 << 9 | d.getMonth() + 1 << 5 | d.getDate()]];
  let at = 0, dir = 0;
  for (const f of files) {
    const name = new TextEncoder().encode(f.name), same = [[2, 20], [2, 2048], [2, 0], ...when, [4, f.crc], [4, f.size], [4, f.size], [2, name.length], [2, 0]];
    const head = le([4, 0x04034b50], ...same), entry = le([4, 0x02014b50], [2, 20], ...same, [2, 0], [2, 0], [2, 0], [4, 0], [4, at]);
    out.push(head, name, ...f.parts);
    list.push(entry, name);
    at += head.length + name.length + f.size;
    dir += entry.length + name.length;
  }
  return new Blob([...out, ...list, le([4, 0x06054b50], [2, 0], [2, 0], [2, files.length], [2, files.length], [4, dir], [4, at], [2, 0])], {type: 'application/zip'});
}

let saved = null;
async function download(list) {
  const all = list.reduce((n, x) => n + x.size, 0), one = list.length === 1;
  let got = [], bad = [], before = 0;
  try {
    if (all > DOWN_MAX) return await box('Too big for here', [(one ? 'This file is ' : 'These files are ') + size(all) + '. Up to ' + size(DOWN_MAX) + ' at once can be downloaded. For more, put your SD card in a computer.'], [['', 'OK', 'go']]);
    const now = make('p', '', 'dim'), bar = make('div', null, 'bar'), fill = make('div'), stop = make('button', 'Stop');
    now.setAttribute('role', 'status');
    bar.append(fill);
    quit = false;
    stop.onclick = () => { quit = true; stop.disabled = true; };
    await ask('tell', 'get', list.length, 'file');
    await box('Downloading', [now, bar], []);
    $('boxrow').append(stop);
    $('boxrow').hidden = false;
    for (const [i, x] of list.entries()) {
      now.textContent = x.name + (one ? '' : '  (' + (i + 1) + ' of ' + list.length + ')');
      const r = await fetchFile(x, at => { fill.style.width = Math.min(100, (before + at) / (all || 1) * 100) + '%'; });
      if (quit) break;
      if (typeof r === 'string') bad.push([x, r === REFUSED.card ? "The cart couldn't read it." : r]);
      else got.push({name: x.name, ...r});
      before += x.size;
    }
    await ask('told');
    shut();
    if (quit) return;
    if (got.length) {
      const a = make('a', 'Save it again'), t = new Date(), two = n => String(n).padStart(2, '0');
      a.download = one ? list[0].name : 'SD card ' + t.getFullYear() + '-' + two(t.getMonth() + 1) + '-' + two(t.getDate()) + '.zip';
      if (saved) URL.revokeObjectURL(saved);
      a.href = saved = URL.createObjectURL(one ? new Blob(got[0].parts, {type: 'application/octet-stream'}) : zipped(got));
      a.click();
      const how = make('p', "It's in your downloads. Your browser may ask if you want to keep it, because the page isn't encrypted. If it isn't there, press ");
      how.append(a, '.');
      await box('Downloaded', [make('p', a.download, 'big'), !one && 'Your files are together in a zip file. Open it to get them out.', how, bad.length > 0 && make('p', bad.length === 1 ? 'One file was left:' : bad.length + ' files were left:'), bad.length > 0 && badList(bad)], [['', 'OK', 'go']]);
      sd.picked.clear();
      sdDraw(false);
    } else await sorry(bad);
  } catch (e) { sdLost(e, () => go_(sd.dir)); }
}

const putBack = doing(list => withNames(list, 'Putting back', 'back', (x, how) => ask('back', x.dir, x.id, how)));

const rename = doing(async x => {
  const input = make('input'), dot = x.folder ? -1 : x.name.lastIndexOf('.');
  input.type = 'text';
  input.value = x.name;
  input.maxLength = 250;
  input.autocapitalize = 'off';
  input.setAttribute('aria-label', 'New name');
  let why = null;
  for (;;) {
    const wait = box('Rename', [input, why && make('p', why, 'bad')], [['yes', 'Rename', 'go'], ['', 'Cancel']]);
    input.focus();
    input.setSelectionRange(0, dot > 0 ? dot : input.value.length);
    input.onkeydown = e => { if (e.key === 'Enter') { e.preventDefault(); $('boxrow').firstChild.click(); } };
    if (!await wait) return;
    const to = input.value.normalize('NFC').trim();
    if (to === x.name) return;
    if (!to || /[\u0000-\u001f\u007f\\/:*?"<>|]/.test(to) || /^\.|\.$/.test(to)) { why = to ? 'Names can\'t have \\ / : * ? " < > | in them, or start or end with a dot.' : 'It needs a name.'; continue; }
    const ext = extOf(x.name);
    if (!x.folder && ext && extOf(to) !== ext && !await box('Change what kind of file it is?', ['It ends in .' + ext + ' now. With another ending, your cart may not open it.'], [['yes', 'Change it', 'go'], ['', 'Go back']])) { why = null; continue; }
    const r = await ask('rename', x.dir, x.id, to);
    sd.changed = true;
    if (r[0] === 'ok' || r[0] === 'gone' && again) return;
    why = r[0] === 'no' ? r[1] : {there: 'Something has that name already.', wait: 'Another device is sending a file. Try again in a moment.'}[r[0]] || REFUSED[r[0]] || REFUSED.card;
  }
});

const newFolder = doing(async () => {
  const input = make('input');
  input.type = 'text';
  input.maxLength = 60;
  input.setAttribute('aria-label', 'Name of the new folder');
  let why = null;
  for (;;) {
    const wait = box('New folder', [input, why && make('p', why, 'bad')], [['yes', 'Make it', 'go'], ['', 'Cancel']]);
    input.focus();
    input.onkeydown = e => { if (e.key === 'Enter') { e.preventDefault(); $('boxrow').firstChild.click(); } };
    if (!await wait) return;
    const to = input.value.normalize('NFC').trim();
    if (!to || /[\u0000-\u001f\u007f\\/:*?"<>|]/.test(to) || /^\.|\.$/.test(to)) { why = to ? 'Names can\'t have \\ / : * ? " < > | in them, or start or end with a dot.' : 'It needs a name.'; continue; }
    const r = await ask('mkdir', sd.dir, to);
    sd.changed = true;
    if (r[0] === 'ok' || r[0] === 'there' && again) return;
    why = r[0] === 'no' ? r[1] : {there: 'Something has that name already.', wait: 'Another device is sending a file. Try again in a moment.'}[r[0]] || REFUSED[r[0]] || REFUSED.card;
  }
});

const emptyTrash = doing(async () => {
  const c = await ask('count', TRASH);
  if (c[0] !== 'ok') throw new Trouble('card');
  const n = +c[1], d = make('p', (n ? count(n, 'file') + ', ' + size(+c[3]) : 'Only folders') + (c[4] === '1' ? ' and more' : ''), 'big');
  if (!await box('Empty the Trash?', [d, "They are deleted for good. This can't be undone."], [['yes', 'Empty the Trash', 'red'], ['', 'Cancel']])) return;
  const now = make('p', '', 'dim');
  now.setAttribute('role', 'status');
  await ask('tell', 'empty', n, 'file');
  await box('Emptying the Trash', [now], []);
  let r = await ask('empty', 'start');
  while (r[0] === 'wait' || r[0] === 'ok' && r[1] === 'more') {
    now.textContent = r[0] === 'wait' ? 'Another device is sending a file. We go on when it has come.' : count(+r[2], 'file') + ' of ' + n.toLocaleString();
    if (r[0] === 'wait') await sleep(700);
    r = await ask('empty', 'more');
  }
  await ask('told');
  shut();
  if (r[0] !== 'ok') throw new Trouble('card');
});

$('movehere').onclick = doing(async () => {
  const list = sd.moving, to = sd.dir;
  sd.moving = null;
  await withNames(list.filter(x => x.dir !== to), 'Moving', 'move', (x, how) => ask('move', x.dir, x.id, to, how));
});
$('movenot').onclick = () => { const to = sd.moving[0].dir; sd.moving = null; go_(to); };
$('sdnew').onclick = () => newFolder();
$('sdtrash').onclick = () => sd.dir === TRASH ? emptyTrash() : go_(TRASH);
$('sdmore').onclick = () => { sd.shown += 200; sdDraw(false); };
$('sdfind').oninput = () => { sd.shown = 100; sdDraw(false); };
$('sdall').onchange = () => { for (const x of sdMatches()) if (!x.kept) $('sdall').checked ? sd.picked.add(x) : sd.picked.delete(x); sdDraw(false); };

$('tabsd').onclick = () => { stopped = false; show('sd'); go_(sd.dir); };
$('tabsend').onclick = async () => {
  sd.load++;
  sd.moving = null;
  try {
    if (sd.changed) { await ask('fresh'); await readCard(); sd.changed = false; }     // new folders, plugins that moved
  } catch (e) { return sdLost(e, () => $('tabsend').onclick()); }
  if (!items.length) return home();
  for (const [g, to] of groupTo) if (to && !card.homes.some(h => h.to === to) && !to.toUpperCase().startsWith('/PLUGINS')) groupTo.set(g, null);
  show('pick', 'list');
  draw();
};
