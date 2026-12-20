/* =====================================================================
 * IoT Escape Box · Settings page · settings.js (administrators only)
 * Uses the console's /api/wifi/* endpoints (ESP32/wifi_settings_web.h).
 * The admin PIN is kept in memory only (never stored) and sent in the
 * X-Admin-Pin header. Wi-Fi passwords are sent once and never shown back.
 * ===================================================================== */
'use strict';
(function () {
  const $ = (id) => document.getElementById(id);
  let pin = '';
  let pollTimer = null, scanTimer = null;
  let lastChange = 'none';

  function setMsg(el, text, tone) { el.textContent = text || ''; el.dataset.tone = tone || ''; }

  if (location.protocol === 'file:') {
    setMsg($('pinMsg'), 'Open this page from the console (http://<console-ip>/settings.html).', 'warn');
  }

  /** fetch with the PIN. Returns parsed JSON or throws {status, data}. */
  async function api(path, method, form) {
    const opts = { method: method || 'GET', headers: { 'X-Admin-Pin': pin }, cache: 'no-store' };
    if (form) { opts.body = new URLSearchParams(form); }
    let res;
    try { res = await fetch(path, opts); } catch (e) { throw { status: 0, data: {} }; }
    let data = {};
    try { data = await res.json(); } catch (e) { /* not JSON */ }
    if (!res.ok) throw { status: res.status, data };
    return data;
  }

  function handleAuthError(err) {
    if (err.status === 401 || err.status === 429) {
      lock(err.status === 429 || err.data.retryIn ? `Locked after too many wrong PINs. Try again in ${err.data.retryIn} s.`
        : `Wrong PIN (${err.data.triesLeft} tries left).`, 'err');
      return true;
    }
    return false;
  }

  function lock(message, tone) {
    pin = '';
    clearInterval(pollTimer); clearTimeout(scanTimer);
    $('admin').hidden = true; $('lockPanel').hidden = false;
    setMsg($('pinMsg'), message, tone);
    $('pin').value = ''; $('pin').focus();
  }

  $('pinForm').addEventListener('submit', async (e) => {
    e.preventDefault();
    pin = $('pin').value.trim();
    $('pin').value = '';
    setMsg($('pinMsg'), 'Checking…');
    try {
      const st = await api('/api/wifi/status');
      $('lockPanel').hidden = true; $('admin').hidden = false;
      renderStatus(st);
      clearInterval(pollTimer);
      pollTimer = setInterval(refresh, 2000);
    } catch (err) {
      if (!handleAuthError(err)) lock(err.status === 0 ? 'The console does not answer. Is this device on the same network?' : 'Error ' + err.status, 'err');
    }
  });

  async function refresh() {
    try { renderStatus(await api('/api/wifi/status')); }
    catch (err) {
      if (handleAuthError(err)) return;
      setMsg($('stMsg'), 'The console does not answer. If it just moved to another network, join that network and open http://escapebox.local/settings.html', 'warn');
    }
  }

  function bars(rssi) {
    const n = rssi >= -55 ? 4 : rssi >= -67 ? 3 : rssi >= -78 ? 2 : 1;
    return '▮'.repeat(n) + '▯'.repeat(4 - n) + ` ${rssi} dBm`;
  }

  function renderStatus(st) {
    const label = { 'connected': 'Connected', 'connecting': 'Connecting…', 'offline (retrying)': 'Offline', 'no network': 'No network saved' }[st.state] || st.state;
    $('stState').textContent = label;
    $('stSsid').textContent = st.ssid || '—';
    $('stIp').textContent = st.ip || '—';
    $('stRssi').textContent = st.connected ? bars(st.rssi) : '—';
    $('stChannel').textContent = st.channel ? `${st.channel} (the hand module follows automatically)` : '—';
    $('stHotspot').textContent = st.hotspot
      ? `${st.hotspotSsid} on · ${st.hotspotClients} connected · closes in ${Math.floor(st.hotspotSecondsLeft / 60)}:${String(st.hotspotSecondsLeft % 60).padStart(2, '0')}`
      : 'off';
    $('hsBtn').textContent = st.hotspot ? 'Stop hotspot' : 'Start hotspot';
    $('hsBtn').dataset.on = st.hotspot ? '1' : '0';
    $('hostHint').textContent = (st.hostname || 'escapebox') + '.local';
    let note = '';
    if (!st.connected && st.error) note = 'Last error: ' + st.error;
    if (!st.connected && st.quiet) note = 'Reconnecting is paused while a game is running.';
    else if (st.state === 'offline (retrying)' && st.retryInSec) note += (note ? ' · ' : '') + `retry in ${st.retryInSec} s`;
    setMsg($('stMsg'), note, note ? 'warn' : '');

    if (st.change !== lastChange) {
      if (st.change === 'trying') setMsg($('connMsg'), `Connecting to “${st.changeSsid}”… (up to 20 s)`, 'warn');
      if (st.change === 'success') setMsg($('connMsg'), `Connected to “${st.changeSsid}” and saved. New address: ${st.ip}`, 'ok');
      if (st.change === 'failed') setMsg($('connMsg'), `Could not connect to “${st.changeSsid}”: ${st.error}. ${st.savedSsid ? 'The previous network “' + st.savedSsid + '” is kept.' : 'No network is saved; games still work offline.'}`, 'err');
      lastChange = st.change;
    }
  }

  /* ----- scan ----- */
  $('scanBtn').addEventListener('click', async () => {
    try {
      await api('/api/wifi/scan', 'POST', {});
      setMsg($('scanMsg'), 'Scanning… (about 3 seconds)', 'warn');
      const asked = Date.now();
      const poll = async () => {
        try {
          const r = await api('/api/wifi/networks');
          if (r.scanning || r.ageSec === null || r.ageSec * 1000 > Date.now() - asked + 1000) { scanTimer = setTimeout(poll, 700); return; }
          renderNets(r.networks);
        } catch (err) { if (!handleAuthError(err)) setMsg($('scanMsg'), 'Scan failed: the console does not answer.', 'err'); }
      };
      scanTimer = setTimeout(poll, 1500);
    } catch (err) { if (!handleAuthError(err)) setMsg($('scanMsg'), 'Scan failed.', 'err'); }
  });

  function renderNets(list) {
    const ul = $('nets');
    ul.replaceChildren();
    setMsg($('scanMsg'), list.length ? `${list.length} network${list.length > 1 ? 's' : ''} found. Choose one:` : 'No networks found. Use “Hidden network” or scan again.', list.length ? '' : 'warn');
    list.forEach((n) => {
      const li = document.createElement('li');
      const b = document.createElement('button');
      b.type = 'button';
      b.setAttribute('aria-pressed', 'false');
      const name = document.createElement('span'); name.textContent = n.ssid + (n.secure ? '  🔒' : '  (open)');
      const sig = document.createElement('span'); sig.className = 'bars'; sig.textContent = bars(n.rssi);
      b.append(name, sig);
      b.addEventListener('click', () => {
        ul.querySelectorAll('button').forEach((x) => x.setAttribute('aria-pressed', 'false'));
        b.setAttribute('aria-pressed', 'true');
        showForm(n.ssid, true, n.secure);
      });
      li.append(b); ul.append(li);
    });
  }

  function showForm(ssid, fixed, secure) {
    $('connectForm').hidden = false;
    $('ssid').value = ssid; $('ssid').readOnly = fixed;
    $('password').value = '';
    $('password').placeholder = secure === false ? 'open network: no password' : '';
    (fixed ? $('password') : $('ssid')).focus();
  }
  $('hiddenBtn').addEventListener('click', () => showForm('', false, true));
  $('showPw').addEventListener('change', (e) => { $('password').type = e.target.checked ? 'text' : 'password'; });

  $('connectForm').addEventListener('submit', async (e) => {
    e.preventDefault();
    const ssid = $('ssid').value, password = $('password').value;
    if (password.length > 0 && password.length < 8) { setMsg($('connMsg'), 'The password must be 8-63 characters (or empty for an open network).', 'err'); return; }
    try {
      await api('/api/wifi/connect', 'POST', { ssid, password });
      $('password').value = ''; $('showPw').checked = false; $('password').type = 'password';
      lastChange = 'none';
      setMsg($('connMsg'), `Connecting to “${ssid}”… (up to 20 s)`, 'warn');
    } catch (err) { if (!handleAuthError(err)) setMsg($('connMsg'), err.data.error || 'Could not start the connection.', 'err'); }
  });
  $('cancelBtn').addEventListener('click', async () => {
    try { await api('/api/wifi/cancel', 'POST', {}); setMsg($('connMsg'), 'Attempt cancelled: back to the previous network.', 'warn'); }
    catch (err) { handleAuthError(err); }
  });

  /* ----- hotspot, forget, PIN ----- */
  $('hsBtn').addEventListener('click', async () => {
    const on = $('hsBtn').dataset.on !== '1';
    try { await api('/api/wifi/hotspot', 'POST', { on: on ? '1' : '0' }); setMsg($('stMsg'), on ? 'Hotspot starting. The password is on the console screen.' : 'Hotspot stopping.', 'ok'); }
    catch (err) { handleAuthError(err); }
  });
  $('forgetBtn').addEventListener('click', async () => {
    if (!confirm('Forget the saved network? The console goes offline until a new network is set.')) return;
    try { await api('/api/wifi/forget', 'POST', {}); setMsg($('connMsg'), 'Saved network forgotten.', 'ok'); }
    catch (err) { handleAuthError(err); }
  });
  $('newPinForm').addEventListener('submit', async (e) => {
    e.preventDefault();
    const a = $('newPin').value, b = $('newPin2').value;
    if (!/^\d{4,8}$/.test(a)) { setMsg($('newPinMsg'), 'Use 4-8 digits.', 'err'); return; }
    if (a !== b) { setMsg($('newPinMsg'), 'The two PINs are different.', 'err'); return; }
    try { await api('/api/admin/pin', 'POST', { newPin: a }); pin = a; $('newPin').value = $('newPin2').value = ''; setMsg($('newPinMsg'), 'PIN changed (screen and website).', 'ok'); }
    catch (err) { if (!handleAuthError(err)) setMsg($('newPinMsg'), err.data.error || 'Could not change the PIN.', 'err'); }
  });
})();
