import test from 'node:test'
import assert from 'node:assert/strict'
import {spawn} from 'node:child_process'
import {setTimeout as wait} from 'node:timers/promises'
import {fileURLToPath} from 'node:url'
import WebSocket from 'ws'
import {once} from 'node:events'

test('loopback gateway serves UI and denies unauthenticated HTTP and WebSocket requests',async t=>{
  const port=32000+Math.floor(Math.random()*10000)
  const origin='https://example.test'
  const proc=spawn(process.execPath,['server.js'],{
    cwd:fileURLToPath(new URL('.',import.meta.url)),windowsHide:true,
    env:{...process.env,ORIGIN:origin,PORT:String(port),CONSOLE_WS:'ws://127.0.0.1:1/ws',
      DATABASE_URL:'https://demo-escape.firebaseio.com',DEVICE_UID:'test-device',FIREBASE_API_KEY:'test',
      FIREBASE_DATABASE_EMULATOR_HOST:'127.0.0.1:1',GCLOUD_PROJECT:'demo-escape'}
  })
  t.after(()=>proc.kill())
  let stderr=''
  proc.stderr.on('data',data=>{stderr+=data})
  const base='http://127.0.0.1:'+port
  let page
  for(let i=0;i<60 && proc.exitCode===null;i++) {
    try {page=await fetch(base+'/settings.html');break} catch {await wait(100)}
  }
  assert.equal(page?.status,200,stderr)
  assert.match(await page.text(),/Account &amp; (Admin|settings)/)
  for(const from of [origin,'https://wrong.test']){
    const r=await fetch(base+'/api/panel',{method:'POST',headers:{'content-type':'application/json',origin:from},body:'{}'})
    assert.equal(r.status,403)
  }
  const ws=new WebSocket('ws://127.0.0.1:'+port+'/ws',{origin})
  assert.equal((await once(ws,'close'))[0],1008)
})
