/* Account & settings. The HTTPS gateway verifies the session and the caller's
 * current access on every request. Credentials never enter browser storage. */
'use strict';
(function () {
  const $ = id => document.getElementById(id);
  const tabs = [...document.querySelectorAll('[data-tab]')];
  const secure = location.protocol === 'https:';
  // Firebase Hosting: Firebase directly (cloud.js), facilitator + Admin button.
  const cloud = window.EscapeCloud || null;
  const channel = secure && 'BroadcastChannel' in window ? new BroadcastChannel('escape-access') : null;
  let user, section, busy = false, verifying = false;
  let directory, accounts, settings, scan, scanTimer, wifiTimer, networkTimer;
  const can = permission => user.role === 'admin' ||
    (user.role === 'facilitator' && user.permissions.includes(permission));

  function message(id, text = '', tone = '') {
    $(id).textContent = text;
    $(id).dataset.tone = tone;
  }
  const notice = (text, tone) => message('notice', text, tone);
  const error = e => notice(e.message, 'err');
  function clearFields() {
    for (const input of document.querySelectorAll('input')) input.value = '';
  }
  function leave() {
    clearFields();
    document.body.replaceChildren();
    location.replace('settings.html');
  }
  if (channel) channel.onmessage = leave;
  window.addEventListener('pageshow', e => { if (e.persisted) leave(); });
  window.addEventListener('pagehide', clearFields);

  // Cloud mode: the same requests, answered by Firebase instead of the gateway.
  async function cloudPost(path, data) {
    try {
      if (path === 'login') return await cloud.signIn(data.email, data.password);
      if (path === 'logout') { await cloud.signOut(); return { ok: true }; }
      if (path === 'reset') { await cloud.sendResetLink(data.email).catch(() => {}); return { ok: true }; }
      if (path === 'action') return await cloud.run(data);
      throw new Error('Unknown request');
    } catch (e) {
      if (e.status === 401 && user) leave();
      throw e;
    }
  }
  async function post(path, data) {
    if (cloud) return cloudPost(path, data);
    if (!secure) throw new Error('Open the HTTPS site to sign in.');
    const res = await fetch('/api/' + path, {
      method: 'POST', mode: 'same-origin', credentials: 'same-origin', redirect: 'error',
      cache: 'no-store', headers: { 'Content-Type': 'application/json' }, body: JSON.stringify(data)
    });
    if (res.status === 401 && user) leave();
    const body = await res.json();
    if (!res.ok) throw Object.assign(new Error(body.error || 'Request declined. Refresh and try again.'), { reauth: !!body.reauth });
    return body;
  }
  // Sensitive admin changes need the password entered in the last 5 minutes.
  function askPassword(title = 'Confirm with your password') {
    const dialog = $('reauthDialog'), input = $('reauthPassword');
    $('reauthTitle').textContent = title;
    return new Promise(resolve => {
      input.value = '';
      dialog.returnValue = '';
      dialog.addEventListener('close', () => {
        const value = dialog.returnValue === 'ok' ? input.value : '';
        input.value = '';
        resolve(value);
      }, { once: true });
      dialog.showModal();
    });
  }
  async function api(op, fields = {}) {
    try { return await post('action', { ...fields, op }); }
    catch (e) {
      if (!e.reauth) throw e;
      const password = await askPassword();
      if (!password) throw new Error('Not changed: password not confirmed.');
      await post('reauth', { password });
      return post('action', { ...fields, op });
    }
  }
  const change = (op, fields) => api(op, { ...fields, confirm: true });
  const validName = name => /^[a-zA-Z0-9 ._'-]{1,18}$/.test(name) && /[a-zA-Z0-9]/.test(name);
  const nameHint = 'Use 1–18 characters, including a letter or digit. Spaces, apostrophes, periods, underscores and hyphens are allowed.';

  async function sendLink(email) {
    await post('reset', { email });
    return 'If the account exists, check its inbox for a password link.';
  }
  async function authenticate(e) {
    e.preventDefault();
    if (cloud) $('email').value = e.target === $('adminLogin') ? cloud.adminEmail : cloud.facilitatorEmail;
    if (!$('email').reportValidity()) return;
    $('login').inert = true;
    message('loginMsg', 'Please wait…');
    try {
      const email = $('email').value.trim();
      if (e.target === $('reset')) {
        $('password').value = '';
        message('loginMsg', await sendLink(email), 'ok');
      } else {
        const pending = post('login', { email, password: $('password').value });
        $('password').value = '';
        const account = await pending;
        channel?.postMessage('changed');
        enter(account);
      }
    } catch (e) { message('loginMsg', e.message, 'err'); }
    finally { $('login').inert = false; }
  }
  $('login').onsubmit = authenticate;
  $('reset').onclick = authenticate;
  // Admin: uses the password in the box, or asks for the admin password.
  $('adminLogin').onclick = async e => {
    if (!$('password').value) {
      const password = await askPassword('Admin password');
      if (!password) return;
      $('password').value = password;
    }
    authenticate(e);
  };
  // Facilitator -> admin without signing out first: asks for the admin password.
  $('switchAdmin').onclick = async () => {
    const password = await askPassword('Admin password');
    if (!password) return;
    task(async () => {
      const account = await post('login', { email: cloud.adminEmail, password });
      channel?.postMessage('changed');
      enter(account);
      return 'Admin mode. It stays on in this browser until you sign out.';
    });
  };
  $('resetFacilitator').onclick = () => task(() => sendLink(cloud.facilitatorEmail));
  $('resetAdmin').onclick = () => task(() => sendLink(cloud.adminEmail));
  $('logout').onclick = async () => {
    $('account').hidden = true;
    clearFields();
    try {
      await post('logout', {});
      channel?.postMessage('changed');
      leave();
    } catch {
      $('logout').textContent = 'Sign out failed · Retry';
    }
  };

  function enter(account) {
    user = account;
    const admin = user.role === 'admin', player = user.role === 'player';
    $('lock').hidden = true;
    $('account').hidden = $('logout').hidden = false;
    $('dashboard').hidden = !can('sessions');
    $('title').textContent = admin ? 'Admin panel' : player ? 'My account' : 'Facilitator panel';
    $('switchAdmin').hidden = !cloud || admin;
    $('cloudAccounts').hidden = !cloud || !admin;
    $('identity').textContent = user.name || user.email || user.uid;
    $('playersTitle').textContent = player ? 'My profile' : admin ? 'Players' : 'Assigned players';
    $('historyLabel').hidden = player;
    const access = {
      players: player || can('players'), users: admin && !cloud, history: player || can('sessions'),
      game: admin, wifi: admin, audit: admin
    };
    for (const button of tabs) {
      button.hidden = !access[button.dataset.tab];
      button.onclick = () => open(button.dataset.tab);
      if (button.dataset.tab === 'players' && player) button.textContent = 'My profile';
    }
    const first = tabs.find(t => !t.hidden);
    $('refresh').hidden = !first;
    if (first) open(first.dataset.tab);
    else notice('Ask an administrator for player or session permissions.');
    setInterval(verify, 30000);
  }
  async function verify() {
    if (verifying || !user) return;
    verifying = true;
    try {
      const current = await api('me');
      // Role or assignment changes invalidate all previously rendered information.
      const fields = ['uid', 'role', 'permissions', 'assigned', 'playerId'];
      if (fields.some(k => JSON.stringify(current[k]) !== JSON.stringify(user[k]))) leave();
    } catch { leave(); }
    finally { verifying = false; }
  }
  document.addEventListener('visibilitychange', () => { if (!document.hidden) verify(); });

  // Serialize edits and view changes. A stale version must be explicitly refreshed.
  async function task(fn) {
    if (busy) return;
    busy = $('account').inert = true;
    notice('Working…');
    try {
      const result = await fn();
      notice(result || '', result ? 'ok' : '');
    } catch (e) { error(e); }
    finally { busy = $('account').inert = false; }
  }
  function open(tab) {
    task(async () => {
      clearTimeout(wifiTimer);
      clearTimeout(networkTimer);
      $('wifiPassword').value = '';
      if (scan) await stopScan();
      section = tab;
      for (const t of tabs) {
        t.setAttribute('aria-pressed', String(t.dataset.tab === tab));
        $(t.dataset.tab).hidden = true;
      }
      const loaders = { players: loadPlayers, users: loadUsers, history: loadHistory, audit: loadAudit, game: loadSettings, wifi: loadWifi };
      const summary = await loaders[tab]();
      $(tab).hidden = false;
      return summary;
    });
  }
  $('refresh').onclick = () => open(section);

  // NFC scan results remain on the server. No card number enters the browser.
  const action = key => document.querySelector('[data-player="' + key + '"]');
  const current = () => directory.players.find(p => p.id === $('profile').value);
  const label = p => p.name + ' · ' + p.id.slice(-6) + (p.active ? '' : ' · inactive');
  function renderPlayer() {
    const p = current();
    const admin = user.role === 'admin', editable = can('players') && (admin || !!p);
    $('profileLabel').hidden = user.role === 'player' || !directory.players.length;
    $('profileName').value = p?.name || '';
    $('difficulty').value = p?.level || 1;
    $('profileName').disabled = $('difficulty').disabled = !editable;
    $('profile').disabled = !!scan;
    $('playerActions').hidden = !editable;
    $('cardState').textContent = p
      ? [p.id, p.active ? 'Active' : 'Inactive', p.assigned ? 'Card assigned' : 'No card'].join(' · ')
      : admin ? 'Enter a name, then scan a card, or create the player without one. Without a card, add a Player account in Users: the player logs in on the console with name and password.' : 'No player profile available.';
    action('scan').textContent = p?.assigned ? 'Replace card' : 'Scan card';
    action('scan').hidden = !!scan;
    action('nocard').hidden = !admin || !!p || !!scan;
    action('cancel').hidden = !scan;
    action('save').disabled = scan ? !scan.captured : !p;
    action('toggle').textContent = p?.active ? 'Deactivate' : 'Activate';
    action('toggle').hidden = !p || !!scan;
    action('delete').hidden = !admin || !p || !!scan;
    action('revoke').hidden = !p?.assigned || !!scan;
  }
  async function loadPlayers(id = '') {
    directory = await api('players');
    const sel = $('profile');
    sel.replaceChildren();
    if (user.role === 'admin') sel.add(new Option('New player', ''));
    for (const p of directory.players) sel.add(new Option(label(p), p.id));
    if (directory.players.some(p => p.id === id)) sel.value = id;
    renderPlayer();
  }
  $('profile').onchange = () => { renderPlayer(); notice(); };

  async function stopScan() {
    clearTimeout(scanTimer);
    await change('cancelScan');
    scan = null;
    $('profile').disabled = false;
  }
  function monitorScan(session) {
    scanTimer = setTimeout(async () => {
      if (scan !== session) return;
      try {
        const status = await api('scanStatus');
        if (scan !== session) return;
        if (status.captured) {
          session.captured = true;
          action('save').disabled = false;
          notice('Card captured. Confirm to save.', 'ok');
        } else {
          if (status.duplicate) notice('This card is already assigned. Tap another card.', 'warn');
          monitorScan(session);
        }
      } catch (e) { if (scan === session) error(e); }
    }, 1000);
  }
  $('playerActions').onclick = event => {
    let op = event.target.dataset.player;
    if (!op) return;
    const p = current(), id = p?.id || '', name = $('profileName').value.trim();
    if (op === 'toggle') op = p.active ? 'disable' : 'enable';
    const noCard = op === 'nocard';
    if (noCard || (op === 'save' && !p)) op = 'create';
    if (['scan', 'create', 'save'].includes(op) && !validName(name)) return notice(nameHint, 'err');
    const prompts = {
      revoke: 'Revoke this card?', disable: 'Deactivate this player?', delete: 'Delete this profile? Game history will be kept.',
      save: scan && p?.assigned ? 'Replace the existing card and save changes?' : null
    };
    if (prompts[op] && !confirm(p.name + ' · ' + prompts[op])) return;
    task(async () => {
      if (op === 'scan') {
        await change(op, { id });
        scan = { captured: false };
        $('profile').disabled = action('save').disabled = true;
        for (const k of ['scan', 'nocard', 'revoke', 'toggle', 'delete']) action(k).hidden = true;
        action('cancel').hidden = false;
        monitorScan(scan);
        return 'Tap the NFC card on the console.';
      }
      if (op === 'cancel') {
        await stopScan();
        renderPlayer();
        return 'Scan cancelled.';
      }
      await change(op, { id, name, level: Number($('difficulty').value), version: directory.version, useScan: !!scan, ...(noCard && { noCard }) });
      scan = null;
      await loadPlayers(id);
      return op === 'delete' ? 'Profile deleted. History retained.' : 'Player saved. The console will sync automatically.';
    });
  };

  // User accounts and card profiles have independent lifetimes.
  const selectedUser = () => accounts.users.find(a => a.uid === $('user').value);
  const checked = id => [...$(id).querySelectorAll('input:checked')].map(input => input.value);
  function renderRole() {
    const role = $('role').value;
    $('linkLabel').hidden = role !== 'player';
    $('link').required = role === 'player';
    $('permissions').hidden = $('assignments').hidden = role !== 'facilitator';
    $('roleHint').textContent = {
      admin: 'Admins can manage all accounts, profiles, game settings, Wi-Fi and history.',
      facilitator: 'Choose permissions and assign the profiles this facilitator may manage.',
      player: 'Players can see their own profile and results. Register the profile under Players first.'
    }[role];
  }
  function renderUser() {
    const a = selectedUser();
    $('userName').value = a?.name || '';
    $('userEmail').value = a?.email || '';
    $('role').value = a?.role || 'player';
    $('link').replaceChildren(new Option('Choose a player', ''));
    $('assigned').replaceChildren();
    for (const p of directory.players) {
      const linked = accounts.users.some(other => other.playerId === p.id && other.uid !== a?.uid);
      if ((p.active && !linked) || p.id === a?.playerId) $('link').add(new Option(label(p), p.id));
      const row = document.createElement('label'), check = document.createElement('input');
      check.type = 'checkbox';
      check.value = p.id;
      check.checked = !!a?.assigned?.includes(p.id);
      row.append(check, ' ' + label(p));
      $('assigned').append(row);
    }
    if (!directory.players.length) $('assigned').textContent = 'Register a player first.';
    $('link').value = a?.playerId || '';
    for (const input of $('permissions').querySelectorAll('input')) input.checked = !!a?.permissions?.includes(input.value);
    $('saveUser').textContent = a ? 'Save account' : 'Create account';
    $('toggleUser').hidden = $('deleteUser').hidden = $('invite').hidden = !a;
    $('toggleUser').textContent = a?.active ? 'Deactivate' : 'Activate';
    renderRole();
  }
  async function loadUsers(uid = '', email = '') {
    [accounts, directory] = await Promise.all([api('users'), api('players')]);
    const list = $('user');
    list.replaceChildren(new Option('New account', ''));
    for (const a of accounts.users)
      list.add(new Option(a.name + ' · ' + a.email + ' · ' + a.role + (a.active ? '' : ' · inactive'), a.uid));
    list.value = accounts.users.find(a => a.uid === uid || a.email === email.toLowerCase())?.uid || '';
    renderUser();
  }
  $('role').onchange = renderRole;
  $('user').onchange = () => { renderUser(); notice(); };
  $('invite').onclick = () => task(() => sendLink(selectedUser().email));
  function userChange(op) {
    const a = selectedUser(), creating = !a, toggle = op === 'toggle', deleting = op === 'userDelete';
    const role = $('role').value;
    const fields = toggle ? {
      name: a.name, email: a.email, role: a.role, active: !a.active,
      assigned: a.assigned || [], permissions: a.permissions || [], playerId: a.playerId || ''
    } : {
      name: $('userName').value.trim(), email: $('userEmail').value.trim(), role, active: a?.active ?? true,
      assigned: role === 'facilitator' ? checked('assigned') : [],
      permissions: role === 'facilitator' ? checked('permissions') : [],
      playerId: role === 'player' ? $('link').value : ''
    };
    if (!deleting && !validName(fields.name)) return notice(nameHint, 'err');
    const unlink = a?.playerId && (deleting || fields.playerId !== a.playerId);
    const emailChange = !deleting && a && fields.email.toLowerCase() !== a.email;
    const warning = unlink ? ' The linked profile will be deactivated and its card revoked.'
      : a?.playerId && !fields.active ? ' The linked profile will be deactivated.' : '';
    const verb = deleting ? 'Delete' : toggle ? fields.active ? 'Activate' : 'Deactivate' : creating ? 'Create' : 'Update';
    const target = deleting ? a.email + '? History will be kept.' : fields.email + ' as ' + fields.role + '?';
    const details = emailChange ? ' Changing email resets the password. Send a new link after saving.' : '';
    if (!confirm(verb + ' ' + target + warning + details)) return;
    task(async () => {
      await change(deleting ? 'userDelete' : creating ? 'userCreate' : 'userSave', {
        version: accounts.version, ...(creating ? {} : { uid: a.uid }), ...(deleting ? {} : fields)
      });
      if (a?.uid === user.uid) return leave();
      await loadUsers(deleting ? '' : a?.uid, deleting ? '' : fields.email);
      if (creating) return 'Account created. Select Send password link to invite the user.';
      if (emailChange) return 'Account updated. Send a password link to the new address.' + warning;
      if (deleting) return 'Account deleted. Game history retained.';
      return 'Account saved.' + (toggle && a.playerId && fields.active ? ' Check the linked profile is active under Players.' : warning);
    });
  }
  $('userForm').onsubmit = e => { e.preventDefault(); userChange('save'); };
  $('toggleUser').onclick = () => userChange('toggle');
  $('deleteUser').onclick = () => userChange('userDelete');

  // Server-filtered records. Render untrusted data as plain text.
  const time = at => at ? new Date(at).toLocaleString() : 'Time unavailable';
  function record(list, title, lines) {
    const row = document.createElement('li'), info = document.createElement('div');
    const name = document.createElement('strong');
    name.textContent = title;
    info.append(name);
    for (const line of lines) {
      const detail = document.createElement('p');
      detail.className = 'note';
      detail.textContent = line;
      info.append(detail);
    }
    row.append(info);
    $(list).append(row);
    return row;
  }
  /* ----- Game history & player progress (real data from Firebase /sessions,
   * read through the gateway's history / historyStats operations) ----- */
  let filters, cursor, olderLoaded = false, historyTimer;
  const mmss = sec => Number.isFinite(sec) ? Math.floor(sec / 60) + ':' + String(Math.round(sec % 60)).padStart(2, '0') : '—';
  const day = at => at ? new Date(at).toLocaleDateString() : 'no date';
  const gameType = s => [s.puzzle === 'maze' ? 'Maze' : s.puzzle, s.mode === 'movement' ? 'movement' : s.mode, 'level ' + s.level]
    .filter(Boolean).join(' · ');
  const dateMs = (value, endOfDay) => {
    if (!value) return undefined;
    const [y, m, d] = value.split('-').map(Number);
    return endOfDay ? new Date(y, m - 1, d, 23, 59, 59, 999).getTime() : new Date(y, m - 1, d).getTime();
  };
  function readFilters() {
    const f = {};
    const playerId = $('historyPlayer').value;
    if (playerId && user.role !== 'player') f.playerId = playerId;
    if ($('result').value) f.result = $('result').value;
    const from = dateMs($('historyFrom').value, false), to = dateMs($('historyTo').value, true);
    if (from !== undefined) f.from = from;
    if (to !== undefined) f.to = to;
    if (f.from !== undefined && f.to !== undefined && f.from > f.to) throw new Error('The From date must be before the To date.');
    return f;
  }

  function tile(label, value, detail) {
    const box = document.createElement('div');
    const dt = document.createElement('dt'); dt.textContent = label;
    const dd = document.createElement('dd'); dd.textContent = value;
    if (detail) { const small = document.createElement('small'); small.textContent = detail; dd.append(small); }
    box.append(dt, dd);
    return box;
  }
  function renderStats(st) {
    const best = st.bestTime;
    $('historyStats').replaceChildren(
      tile('Total games', String(st.totalGames), st.totalGames ? st.successes + ' finished in time' : 'No games match'),
      tile('Success rate', st.successRate === null ? '—' : Math.round(st.successRate * 100) + '%',
        st.totalGames ? st.successes + ' of ' + st.totalGames + ' games' : ''),
      tile('Best completion time', best ? mmss(best.durationSec) : '—', best ? best.playerName + ' · ' + day(best.endedAt) : 'No finished game yet'),
      tile('Average per game', st.averageMoves === null ? '—' : st.averageMoves + ' moves',
        st.averageWallHits === null ? '' : st.averageWallHits + ' wall hits' + (st.averageSuccessSec === null ? '' : ' · ' + mmss(st.averageSuccessSec) + ' when finished')));
    $('historyNote').textContent = (st.truncated ? 'Only the newest 5000 sessions are counted. ' : '') +
      'Saved games from Firebase. Games played offline appear here once the console has uploaded them; this view refreshes every 30 seconds.';
    const rows = st.players.length > 1 && user.role !== 'player' ? st.players : [];
    $('playerProgress').hidden = !rows.length;
    $('playerRows').replaceChildren(...rows.map(p => {
      const tr = document.createElement('tr');
      for (const v of [p.playerName, String(p.games), Math.round(100 * p.successes / p.games) + '%', mmss(p.bestTimeSec)]) {
        const td = document.createElement('td'); td.textContent = v; tr.append(td);
      }
      return tr;
    }));
    const games = st.series;
    lineChart($('timeChart'), games, [{ name: 'Time', css: 'var(--series-1)', value: g => g.durationSec, text: mmss }],
      g => g.result === 'SUCCESS', 'Completion time');
    lineChart($('countChart'), games, [
      { name: 'Moves', css: 'var(--series-1)', value: g => g.moves, text: String },
      { name: 'Wall hits', css: 'var(--series-2)', value: g => g.wallHits, text: String }], () => true, 'Moves and wall hits');
  }

  /* Small SVG line chart (no library: the site works without a CDN). Thin 2 px
   * lines, 8 px markers (hollow = time ran out), recessive grid, one y axis,
   * crosshair + tooltip on hover and with the arrow keys. */
  const SVGNS = 'http://www.w3.org/2000/svg';
  const el = (name, attrs, parent) => {
    const n = document.createElementNS(SVGNS, name);
    for (const [k, v] of Object.entries(attrs)) n.setAttribute(k, v);
    if (parent) parent.append(n);
    return n;
  };
  const niceMax = v => { const p = 10 ** Math.floor(Math.log10(Math.max(v, 1))); return [1, 2, 2.5, 5, 10].map(m => m * p).find(x => x >= v); };
  function lineChart(fig, games, series, filled, title) {
    const plot = fig.querySelector('.plot');
    plot.replaceChildren();
    fig.querySelector('.chart-key').hidden = !games.length;
    if (!games.length) { const p = document.createElement('p'); p.className = 'note'; p.textContent = 'No games to show.'; plot.append(p); return; }
    const W = 640, H = 220, L = 44, R = series.length > 1 ? 70 : 16, T = 10, B = 30;
    const yMax = niceMax(Math.max(...series.flatMap(s => games.map(s.value))));
    const x = i => games.length === 1 ? L + (W - L - R) / 2 : L + i * (W - L - R) / (games.length - 1);
    const y = v => T + (H - T - B) * (1 - v / yMax);
    const svg = el('svg', { viewBox: `0 0 ${W} ${H}`, role: 'img', tabindex: '0',
      'aria-label': `${title}, ${games.length} games from ${day(games[0].endedAt)} to ${day(games.at(-1).endedAt)}. Use the arrow keys to read each game; the list below has every value.` }, plot);
    for (let k = 0; k <= 4; k++) {
      const v = yMax * k / 4;
      el('line', { class: 'grid', x1: L, x2: W - R, y1: y(v), y2: y(v) }, svg);
      el('text', { class: 'axis-label', x: L - 6, y: y(v) + 4, 'text-anchor': 'end' }, svg).textContent = series[0].text(v);
    }
    const xl = (i, anchor) => { el('text', { class: 'axis-label', x: x(i), y: H - 8, 'text-anchor': anchor }, svg).textContent = day(games[i].endedAt); };
    xl(0, games.length === 1 ? 'middle' : 'start');
    if (games.length > 1) xl(games.length - 1, 'end');
    for (const s of series) {
      if (games.length > 1)
        el('path', { class: 'series', stroke: s.css, d: games.map((g, i) => (i ? 'L' : 'M') + x(i).toFixed(1) + ' ' + y(s.value(g)).toFixed(1)).join('') }, svg);
      if (games.length <= 60)                                   // markers only while they stay readable
        games.forEach((g, i) => {
          const hollow = !filled(g);
          el('circle', { cx: x(i), cy: y(s.value(g)), r: 4, fill: hollow ? 'var(--chart-surface)' : s.css,
            stroke: hollow ? s.css : 'var(--chart-surface)', 'stroke-width': 2 }, svg);
        });
      if (series.length > 1)                                    // direct label at the line end, in text ink
        el('text', { class: 'end-label', x: x(games.length - 1) + 8, y: y(s.value(games.at(-1))) + 4 }, svg).textContent = s.name;
    }
    const hair = el('line', { class: 'crosshair', y1: T, y2: H - B, visibility: 'hidden' }, svg);
    const tip = document.createElement('div');
    tip.className = 'tip'; tip.hidden = true; tip.setAttribute('role', 'status');
    plot.append(tip);
    let at = -1;
    function show(i) {
      at = Math.max(0, Math.min(games.length - 1, i));
      const g = games[at];
      hair.setAttribute('x1', x(at)); hair.setAttribute('x2', x(at)); hair.setAttribute('visibility', 'visible');
      tip.replaceChildren();
      const head = document.createElement('div');
      head.textContent = `${g.sessionId} · ${g.playerName} · ${day(g.endedAt)}`;
      tip.append(head);
      for (const s of series) {
        const line = document.createElement('div');
        const strong = document.createElement('strong'); strong.textContent = s.text(s.value(g));
        line.append(strong, ' ' + s.name.toLowerCase());
        tip.append(line);
      }
      const result = document.createElement('div');
      result.textContent = g.result === 'SUCCESS' ? 'Finished in time' : 'Time ran out';
      tip.append(result);
      tip.hidden = false;
      const box = svg.getBoundingClientRect(), px = x(at) / W * box.width;
      tip.style.left = Math.min(Math.max(0, px + 12), Math.max(0, box.width - tip.offsetWidth)) + 'px';
      tip.style.top = '8px';
    }
    function hide() { tip.hidden = true; hair.setAttribute('visibility', 'hidden'); }
    svg.addEventListener('pointermove', e => {
      const box = svg.getBoundingClientRect(), vx = (e.clientX - box.left) / box.width * W;
      show(games.length === 1 ? 0 : Math.round((vx - L) / ((W - L - R) / (games.length - 1))));
    });
    svg.addEventListener('pointerleave', hide);
    svg.addEventListener('blur', hide);
    svg.addEventListener('keydown', e => {
      if (e.key === 'ArrowRight' || e.key === 'ArrowLeft') { e.preventDefault(); show(at < 0 ? games.length - 1 : at + (e.key === 'ArrowRight' ? 1 : -1)); }
      if (e.key === 'Escape') hide();
    });
  }

  async function historyPage(append) {
    if (!append) {
      filters = readFilters();
      cursor = null; olderLoaded = false;
      const stats = api('historyStats', filters);
      $('sessions').replaceChildren();
      renderStats(await stats);
    } else olderLoaded = true;
    $('more').hidden = true;
    const d = await api('history', { ...filters, ...(cursor ? {cursor} : {}) });
    cursor = d.cursor;
    $('more').hidden = !cursor;
    for (const s of d.sessions) {
      const row = record('sessions', [s.sessionId, s.playerName, s.result === 'SUCCESS' ? 'Success' : 'Time out'].join(' · '), [
        [time(s.endedAt), gameType(s), s.playerId].join(' · '),
        [mmss(s.durationSec) + ' (' + s.durationSec + ' s)', s.moves + ' moves', s.wallHits + ' wall hits', s.pauses + ' pauses'].join(' · ')
      ]);
      if (user.role === 'admin') {
        const button = document.createElement('button');
        button.className = 'btn btn-reset';
        button.textContent = 'Delete';
        button.setAttribute('aria-label', 'Delete ' + s.sessionId);
        button.onclick = () => {
          if (!confirm('Permanently delete session ' + s.sessionId + ' for ' + s.playerName + '?')) return;
          task(async () => {
            await change('historyDelete', { sessionId: s.sessionId });
            await historyPage(false);
            return 'Session deleted.';
          });
        };
        row.append(button);
      }
    }
    if (!$('sessions').children.length) return cursor ? 'No matches on this page. Load older sessions.' : 'No matching sessions.';
  }
  async function loadHistory() {
    if (user.role !== 'player') {
      const d = await api('players');
      const keep = $('historyPlayer').value;
      $('historyPlayer').replaceChildren(new Option('All players', ''),
        ...d.players.map(p => new Option(p.name + (p.active ? '' : ' (inactive)'), p.id)));
      $('historyPlayer').value = d.players.some(p => p.id === keep) ? keep : '';
    }
    clearInterval(historyTimer);
    historyTimer = setInterval(() => {           // offline games appear once the console has uploaded them
      if (section !== 'history' || document.hidden || busy || olderLoaded) return;
      historyPage(false).catch(() => {});
    }, 30000);
    return historyPage(false);
  }
  $('filters').onsubmit = e => { e.preventDefault(); task(() => historyPage(false)); };
  $('more').onclick = () => task(() => historyPage(true));

  let auditBefore;
  async function loadAudit(more = false) {
    const d = await api('audit', more && auditBefore ? { before: auditBefore } : {});
    if (!more) $('entries').replaceChildren();
    for (const a of d.entries) record('entries', [a.op, a.target].filter(Boolean).join(' · '), [
      [time(a.at), a.status, a.reason, a.source].filter(Boolean).join(' · '),
      'By ' + a.uid + (a.eventAt ? ' · happened ' + time(a.eventAt) : '')]);
    auditBefore = d.before;
    $('olderAudit').hidden = !d.before;
    if (!more && !d.entries.length) return 'No actions logged yet.';
  }
  $('olderAudit').onclick = () => task(() => loadAudit(true));
  const levels = ['standard', 'advanced', 'expert'];
  async function loadSettings() {
    settings = await api('settings');
    for (const key of levels) $(key).value = settings[key];
  }
  $('timers').onsubmit = e => {
    e.preventDefault();
    if (!confirm('Update the time limits for future sessions?')) return;
    task(async () => {
      const fields = { version: settings.version };
      for (const key of levels) fields[key] = Number($(key).value);
      await change('settingsSave', fields);
      await loadSettings();
      return 'Time limits saved.';
    });
  };

  // Poll only while the Wi-Fi panel is open. The console may temporarily lose
  // its upstream link while testing a new network, so refresh after failures.
  function bars(rssi) {
    const n = rssi >= -55 ? 4 : rssi >= -67 ? 3 : rssi >= -78 ? 2 : 1;
    return '▮'.repeat(n) + '▯'.repeat(4 - n) + ` ${rssi} dBm`;
  }
  async function pollWifi() {
    try {
      const st = await api('wifiStatus');
      if (section !== 'wifi') return;
      $('stState').textContent = st.state || (st.connected ? 'Connected' : 'Offline');
      $('stSsid').textContent = st.ssid || '—';
      $('stIp').textContent = st.ip || '—';
      $('stRssi').textContent = st.connected && st.rssi ? bars(st.rssi) : '—';
      $('stChannel').textContent = st.channel || '—';
      $('stHotspot').textContent = st.hotspot ? 'On' : 'Off';
      $('hsBtn').disabled = false;
      $('hsBtn').textContent = st.hotspot ? 'Stop hotspot' : 'Start hotspot';
      $('hsBtn').dataset.on = st.hotspot ? '1' : '0';
      const changes = {
        trying: 'Testing the new network…', success: 'Saved the new network.',
        failed: 'Could not connect. Check the password and try again.'
      };
      message('stMsg', st.networkError || changes[st.change] || '', st.networkError || st.change === 'failed' ? 'warn' : '');
    } catch (e) {
      $('hsBtn').disabled = true;
      $('stState').textContent = 'Unavailable';
      message('stMsg', e.message + ' Retrying…', 'warn');
    } finally {
      if (section === 'wifi') wifiTimer = setTimeout(pollWifi, 4000);
    }
  }
  function loadWifi() {
    $('nets').replaceChildren();
    message('scanMsg');
    $('connectForm').hidden = true;
    return pollWifi();
  }
  function showForm(ssid, fixed, secure) {
    $('connectForm').hidden = false;
    $('ssid').value = ssid; $('ssid').readOnly = fixed;
    $('wifiPassword').value = '';
    $('wifiPassword').placeholder = secure === false ? 'open network: no password' : '';
    (fixed ? $('wifiPassword') : $('ssid')).focus();
  }
  function renderNets(list) {
    const ul = $('nets');
    ul.replaceChildren();
    message('scanMsg', list.length ? 'Choose a network.' : 'No networks found. Try a hidden network or scan again.');
    list.forEach(n => {
      const li = document.createElement('li');
      const b = document.createElement('button');
      b.setAttribute('aria-pressed', 'false');
      const name = document.createElement('span'); name.textContent = n.ssid + (n.secure ? '  🔒' : '  (open)');
      const sig = document.createElement('span'); sig.className = 'bars'; sig.textContent = bars(n.rssi);
      b.append(name, sig);
      b.onclick = () => {
        ul.querySelectorAll('button').forEach(x => x.setAttribute('aria-pressed', 'false'));
        b.setAttribute('aria-pressed', 'true');
        showForm(n.ssid, true, n.secure);
      };
      li.append(b); ul.append(li);
    });
  }
  $('scanBtn').onclick = () => task(async () => {
    clearTimeout(networkTimer);
    await change('wifiScan');
    message('scanMsg', 'Scanning…');
    const asked = Date.now();
    const poll = async () => {
      if (section !== 'wifi') return;
      try {
        const r = await api('wifiNetworks');
        if (Date.now() - asked > 25000) throw new Error('Scan timed out. Try again.');
        if (r.scanning || r.scanAgeMs === null || r.scanAgeMs > Date.now() - asked + 1000 || r.ageSec === null ||
            r.ageSec * 1000 > Date.now() - asked + 1000) networkTimer = setTimeout(poll, 1000);
        else renderNets(r.networks);
      } catch (e) { message('scanMsg', e.message, 'err'); }
    };
    networkTimer = setTimeout(poll, 1000);
  });
  $('hiddenBtn').onclick = () => showForm('', false, true);
  $('connectForm').onsubmit = e => {
    e.preventDefault();
    const ssid = $('ssid').value;
    if (!confirm('Switch the console to “' + ssid + '”? It may briefly go offline.')) return;
    task(async () => {
      const pending = change('wifiConnect', { ssid, password: $('wifiPassword').value });
      $('wifiPassword').value = '';
      await pending;
      return 'Connecting…';
    });
  };
  $('cancelBtn').onclick = () => task(async () => {
    $('wifiPassword').value = '';
    await change('wifiCancel');
    return 'Attempt cancelled.';
  });
  $('hsBtn').onclick = () => {
    const on = $('hsBtn').dataset.on !== '1';
    if (!confirm((on ? 'Start' : 'Stop') + ' the setup hotspot?')) return;
    task(async () => {
      await change('wifiHotspot', { on });
      return on ? 'Starting hotspot.' : 'Stopping hotspot.';
    });
  };
  $('forgetBtn').onclick = () => {
    if (!confirm('Forget the saved network? This will disconnect the console and may require physical recovery.')) return;
    task(async () => {
      await change('wifiForget');
      return 'Saved network forgotten.';
    });
  };

  if (cloud) {                                     // Firebase Hosting
    $('emailField').hidden = true;
    $('email').required = false;
    $('reset').hidden = true;
    $('adminLogin').hidden = false;
    $('cloudForgot').hidden = false;
    // Sends Firebase's "set a new password" email to that account's address.
    const forgot = email => async () => {
      message('loginMsg', 'Please wait…');
      try { message('loginMsg', await sendLink(email), 'ok'); }
      catch (e) { message('loginMsg', e.message, 'err'); }
    };
    $('forgotAdmin').onclick = forgot(cloud.adminEmail);
    $('forgotFacilitator').onclick = forgot(cloud.facilitatorEmail);
    $('login').querySelector('.btn-start').textContent = 'Facilitator sign-in';
    $('loginTitle').textContent = 'Sign in';
    $('login').querySelector('.note').textContent = 'Facilitators: enter the facilitator password. Admins: enter the admin password and select Admin.';
    cloud.ready().then(() => api('me')).then(enter).catch(() => {
      $('login').hidden = false;
      message('loginMsg');
      $('password').focus();
    });
  } else if (!secure) {
    message('loginMsg', 'Open the secure HTTPS gateway to access your account. Sign-in is unavailable on this page.', 'warn');
  } else {
    api('me').then(enter).catch(() => {
      $('login').hidden = false;
      message('loginMsg');
      $('email').focus();
    });
  }
})();
