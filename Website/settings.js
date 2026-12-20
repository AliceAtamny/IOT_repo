'use strict'
const el = id => document.getElementById(id)
let nonce, busy = false
async function request(op, body) {
  const res = await fetch('/api/' + op, {
    method: 'POST', headers: {'Content-Type': 'application/json'}, body: JSON.stringify(body)
  })
  if (!res.ok) throw Error()
  return res.json()
}
async function show(body = {}, op = 'panel', keepRegistration = false) {
  if (busy) return
  busy = true
  if (!keepRegistration) playerRegistration.visible(false)
  el('choices').replaceChildren()
  el('login').hidden = el('entry').hidden = true
  el('status').textContent = 'Checking access…'
  el('heading').textContent = 'Account & Admin'
  try {
    if (op !== 'panel') {
      await request(op, body)
      if (op === 'logout') { location.replace('/settings.html'); return }
      body = {}
    }
    const page = await request('panel', body)
    playerRegistration.visible(page.canRegister === true)
    nonce = page.nonce
    el('heading').textContent = page.title
    el('status').textContent = ''
    if (page.input) {
      const field = el('entry').elements.value
      field.type = page.secret ? 'password' : 'text'
      field.value = ''
      el('entry').hidden = false
      field.focus()
    }
    page.labels?.forEach((label,index) => {
      const button = document.createElement('button')
      button.type = 'button'
      button.textContent = label
      button.className = 'btn ' + (page.title === 'Confirm change' && !index ? 'btn-reset' : 'btn-start')
      button.onclick = () => show({nonce,index})
      el('choices').append(button)
    })
  } catch {
    playerRegistration.visible(false)
    el('login').hidden = false
    el('status').textContent = 'Sign in or refresh. Access, input or version check failed. Verify changes before retrying.'
  } finally { busy = false }
}
el('entry').onsubmit = e => {
  e.preventDefault()
  const value = e.target.elements.value.value
  e.target.reset()
  show({nonce,index:0,value})
}
el('login').onsubmit = e => {
  e.preventDefault()
  const body = Object.fromEntries(new FormData(e.target))
  e.target.reset()
  show(body, 'login')
}
window.addEventListener('player-saved', () => show({}, 'panel', true))
el('home').onclick = () => show()
el('logout').onclick = () => show({}, 'logout')
if (location.protocol === 'https:') show()
else {
  el('home').hidden = el('logout').hidden = true
  el('status').textContent = 'Open the secure HTTPS gateway to sign in.'
}
