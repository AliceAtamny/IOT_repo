'use strict'
const playerRegistration = (() => {
  const section = document.getElementById('registration')
  const form = document.getElementById('addPlayer')
  const scan = document.getElementById('scanCard')
  const save = document.getElementById('savePlayer')
  const cancel = document.getElementById('cancelScan')
  const status = document.getElementById('cardStatus')
  let socket, timer, request, saving, saved

  function finish(message) {
    clearTimeout(timer)
    const old = socket
    socket = request = null
    if (old?.readyState === WebSocket.OPEN && !saving && !saved)
      old.send(JSON.stringify({type:'command',cmd:'CANCEL_SCAN'}))
    old?.close()
    save.disabled = true
    scan.disabled = cancel.disabled = false
    saving = saved = false
    status.textContent = message
  }
  function deadline(ms, message) {
    clearTimeout(timer)
    timer = setTimeout(() => finish(message),ms)
  }
  function stop() {
    finish(saved ? 'Saved in Firebase. Local sync pending.' :
      saving ? 'Save unconfirmed. Check People before retrying.' : 'Scan cancelled.')
  }
  scan.onclick = () => {
    scan.disabled = true
    status.textContent = 'Connecting to reader…'
    try {
      const ws = socket = new WebSocket('wss://' + location.host + '/ws')
      deadline(10000,'Could not connect. Check the console.')
      ws.onopen = () => {
        if (ws !== socket) return
        ws.send(JSON.stringify({type:'command',cmd:'SCAN_CARD'}))
        status.textContent = 'Please scan your card within 30 seconds.'
        deadline(32000,'Scan timed out. Try again.')
      }
      ws.onmessage = e => {
        if (ws !== socket) return
        const m = JSON.parse(e.data)
        if (m.type !== 'event') return
        if (m.event === 'SCAN_ERROR') finish(m.reason)
        if (m.event === 'CARD_SCANNED') {
          request = m.request
          status.textContent = 'UID ' + m.uid + ' · Remove card and save within 60 seconds.'
          save.disabled = false
          deadline(60000,'Scan expired. Scan again.')
        }
        if (m.event === 'PLAYER_SAVED') {
          saved = m.player
          window.dispatchEvent(new Event('player-saved'))
          form.reset()
          status.textContent = 'Saved in Firebase. Syncing with console…'
          deadline(15000,'Saved in Firebase. Console sync pending. Do not register again.')
        }
        if (m.event === 'PLAYER_CACHE' && saved === m.player)
          finish(m.ok ? 'Player saved on the console and in Firebase. Scan again to play.' :
            'Saved in Firebase. Console storage failed. Check NVS space. Sync will retry.')
      }
      ws.onclose = () => {
        if (socket === ws) finish(saved ? 'Saved in Firebase. Console sync pending.' :
          saving ? 'Save unconfirmed. Check People before retrying.' : 'Reader disconnected. Refresh and try again.')
      }
    } catch { finish('Reader unavailable.') }
  }
  form.onsubmit = e => {
    e.preventDefault()
    if (!request || saving || socket?.readyState !== WebSocket.OPEN) return
    const name = form.elements.playerName.value.trim()
    if (!name) { status.textContent = 'Enter a player name.'; return }
    saving = save.disabled = cancel.disabled = true
    status.textContent = 'Saving player…'
    deadline(20000,'Save unconfirmed. Check People before retrying.')
    socket.send(JSON.stringify({type:'command',cmd:'SAVE_PLAYER',request,name,
      startingLevel:Number(form.elements.startingLevel.value),sessionMode:form.elements.sessionMode.value}))
  }
  cancel.onclick = () => { stop(); form.reset() }
  section.ontoggle = () => { if (!section.open && socket) stop() }
  window.addEventListener('pagehide',stop)
  return {visible(show) {
    if (!show) {
      stop()
      section.open = false
      form.reset()
      status.textContent = 'Use a new card with the console idle.'
    }
    section.hidden = !show
  }}
})()
