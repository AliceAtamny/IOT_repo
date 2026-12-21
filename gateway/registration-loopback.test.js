import {test} from 'node:test'
import assert from 'node:assert/strict'
import {spawn} from 'node:child_process'
import {once} from 'node:events'
import {fileURLToPath} from 'node:url'
import {createCipheriv,createDecipheriv,randomBytes} from 'node:crypto'
import WebSocket,{WebSocketServer} from 'ws'

// Substitute only the cloud boundary in a child process. Exercise the actual
// HTTP session, WebSocket routing, registration, encrypted frames and start path.
test('admin scan -> register -> local ACK -> tap to start', {timeout:12000}, async t=>{
  const device=new WebSocketServer({host:'127.0.0.1',port:0})
  await once(device,'listening')
  const origin='https://example.test', port=43000+Math.floor(Math.random()*8000)
  const key=randomBytes(16)
  const service=`
    export const directory=async()=>Object.values(records).filter(v=>v?.role)
    const records={bridge:{key:'${randomBytes(16).toString('hex')}',channel:'${key.toString('hex')}'}}
    export const db={ref:path=>({
      orderByKey(){return this},startAfter(){return this},limitToFirst(){return this},
      async get(){return {val:()=>Object.fromEntries(Object.entries(records)
        .filter(([k])=>k.startsWith(path+'/')).map(([k,v])=>[k.split('/').at(-1),v]))}},
      async remove(){delete records[path]}
    })}
    export const actor=async()=>({role:'Admin',id:'operator',active:true})
    export const read=async path=>records[path]
    export const commit=async(by,op,key,updates)=>Object.assign(records,updates)
    export const identity=async()=>({idToken:'test'})
    export const reserve=async()=>42
    export const bootstrap=null,execute=null
  `
  const loader=`
    import {registerHooks} from 'node:module'
    registerHooks({resolve(name,ctx,next){
      if(name==='./service.js')return {url:${JSON.stringify('data:text/javascript,'+encodeURIComponent(service))},shortCircuit:true}
      return next(name,ctx)
    }})
    await import('./server.js')
  `
  const connected=once(device,'connection')
  const proc=spawn(process.execPath,['--input-type=module','-e',loader],{
    cwd:fileURLToPath(new URL('.',import.meta.url)),windowsHide:true,
    env:{...process.env,ORIGIN:origin,PORT:String(port),CONSOLE_WS:'ws://127.0.0.1:'+device.address().port+'/ws'}
  })
  t.after(()=>{proc.kill();for(const c of device.clients)c.terminate();device.close()})
  proc.stderr.on('data',m=>t.diagnostic(String(m)))
  const [link]=await connected
  const frames=[]
  link.on('message',raw=>{
    const d=createDecipheriv('aes-128-gcm',key,raw.subarray(0,12))
    d.setAuthTag(raw.subarray(-16))
    frames.push(JSON.parse(Buffer.concat([d.update(raw.subarray(12,-16)),d.final()])))
  })
  let seq=Date.now()*1000
  function emit(m) {
    const iv=Buffer.alloc(12)
    iv.writeBigUInt64BE(BigInt(++seq),4)
    const c=createCipheriv('aes-128-gcm',key,iv)
    link.send(Buffer.concat([iv,c.update(JSON.stringify(m)),c.final(),c.getAuthTag()]))
  }
  async function find(items,predicate) {
    for(let i=0;i<150;i++){
      const msg=items.find(predicate)
      if(msg)return msg
      await new Promise(done=>setTimeout(done,20))
    }
    assert.fail('Missing frame: '+JSON.stringify(items))
  }
  emit({type:'state',state:'IDLE',firebaseConnected:true})
  const response=await fetch('http://127.0.0.1:'+port+'/api/login',{
    method:'POST',headers:{origin,'content-type':'application/json'},body:JSON.stringify({email:'test',password:'test'})
  })
  assert.equal(response.status,200)
  const socket=new WebSocket('ws://127.0.0.1:'+port+'/ws',{
    origin,headers:{cookie:response.headers.get('set-cookie').split(';')[0]}
  })
  t.after(()=>socket.terminate())
  const events=[]
  socket.on('message',raw=>events.push(JSON.parse(raw)))
  await once(socket,'open')
  socket.send(JSON.stringify({type:'command',cmd:'SCAN_CARD'}))
  const {request}=await find(frames,m=>m.cmd==='SCAN_CARD')
  const uid='0189ABCD'
  emit({type:'event',event:'CARD_SCANNED',uid,request})
  assert.equal((await find(events,m=>m.event==='CARD_SCANNED')).uid,uid)
  socket.send(JSON.stringify({type:'command',cmd:'SAVE_PLAYER',request,name:'Test Player',startingLevel:3,sessionMode:'automatic'}))
  const cache=await find(frames,m=>m.op==='playerCache')
  assert.equal(cache.profile.card,uid)
  emit({type:'event',event:'PLAYER_CACHE',key:cache.key,revision:cache.revision,ok:true})
  assert.equal((await find(events,m=>m.event==='PLAYER_CACHE')).ok,true)
  emit({type:'scan',card:uid})
  const match=await find(frames,m=>m.op==='identify')
  assert.equal(match.player,cache.key)
  assert.equal(match.level,3)
  assert.equal(match.number,42)
  frames.length=events.length=0
  socket.send(JSON.stringify({type:'command',cmd:'SCAN_CARD'}))
  const duplicate=await find(frames,m=>m.cmd==='SCAN_CARD')
  emit({type:'event',event:'CARD_SCANNED',uid,request:duplicate.request})
  assert.equal((await find(events,m=>m.event==='SCAN_ERROR')).reason,'Card already assigned.')
  assert.ok(!events.some(m=>m.event==='CARD_SCANNED'))
  frames.length=events.length=0
  socket.send(JSON.stringify({type:'command',cmd:'SCAN_CARD'}))
  const supervised=await find(frames,m=>m.cmd==='SCAN_CARD')
  emit({type:'event',event:'CARD_SCANNED',uid:'04ABCD01',request:supervised.request})
  await find(events,m=>m.event==='CARD_SCANNED')
  socket.send(JSON.stringify({type:'command',cmd:'SAVE_PLAYER',request:supervised.request,
    name:'Second Player',startingLevel:2,sessionMode:'supervised'}))
  await find(events,m=>m.event==='PLAYER_SAVED')
  emit({type:'scan',card:'04ABCD01'})
  const wait=await find(frames,m=>m.op==='identify')
  assert.equal(wait.level,2)
  assert.equal(wait.number,0)
})
