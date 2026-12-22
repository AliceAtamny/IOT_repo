import {registration,cacheMessage} from './registration.js'
import {channel} from './channel.js'
import express from 'express'
import {randomInt} from 'node:crypto'
import {fileURLToPath} from 'node:url'
import WebSocket,{WebSocketServer} from 'ws'
import {actor,bootstrap,commit,directory,execute,identity,read,reserve,db} from './service.js'
import {check,enabled,id,scope,control} from './policy.js'
import {panel} from './panel.js'
const env=process.env
if(process.argv[2]==='bootstrap') {
  await bootstrap(process.argv[3])
  process.exit(0)
}
check(new URL(env.ORIGIN).protocol==='https:' && new URL(env.CONSOLE_WS).protocol==='ws:')
const app=express(), sessions=new Map()
app.disable('x-powered-by')
app.use((req,res,next)=>{
  res.set('X-Content-Type-Options','nosniff')
  res.set('Content-Security-Policy',"default-src 'self'; frame-ancestors 'none'; base-uri 'none'; form-action 'self'; img-src 'self' data:; style-src 'self' 'unsafe-inline'; connect-src 'self' "+env.ORIGIN.replace('https:','wss:'))
  next()
})
let transport, lastKey
let tail=Promise.resolve(), bridge, state, pairing, screen, pending=0
function serial(fn) {
  if(pending>=32) return Promise.reject(Error('Busy'))
  const started=Date.now()
  pending++
  const job=tail.then(()=>{
    check(Date.now()-started<10000)
    return fn()
  }).finally(()=>pending--)
  tail=job.catch(()=>{})
  return job
}
function send(data) {
  check(bridge?.readyState===1)
  bridge.send(transport.encode(data))
}
const reader=registration(send,commit)
let inFlight, cursor, nextSync=0
// One outstanding write at a time. A lost ACK leaves the durable retry in RTDB.
async function syncCard() {
  if(!state?.firebaseConnected || state.state!=='IDLE' || Date.now()<nextSync)return
  nextSync=Date.now()+6000
  let query=db.ref('management/cardSync').orderByKey()
  if(cursor)query=query.startAfter(cursor)
  const jobs=(await query.limitToFirst(1).get()).val()
  if(!jobs || !Object.keys(jobs).length) {cursor=null;return}
  const [key,revision]=Object.entries(jobs)[0]
  const p=await read('management/users/'+key)
  cursor=key
  inFlight={key,revision}
  send(cacheMessage(key,revision,p))
}
async function cacheResult(m) {
  if(!inFlight || m.key!==inFlight.key || m.revision!==inFlight.revision)return
  inFlight=null
  if(m.ok) {
    const ref=db.ref('management/cardSync/'+m.key)
    if(await read('management/cardSync/'+m.key)!==m.revision)return
    await ref.remove()
    cursor=null
    nextSync=0
  }
  for(const c of ws.clients) if(c.awaitingPlayer===m.key) {
    c.send(JSON.stringify({type:'event',event:'PLAYER_CACHE',ok:m.ok===true,player:m.key}))
    if(m.ok)c.awaitingPlayer=null
  }
}
setInterval(()=>reader.tick(),1000)
function device(q,token) {
  check(bridge?.readyState===1)
  if(q.op==='pair') {
    pairing={code:String(randomInt(10000000,100000000)),token,expires:Date.now()+60000,tries:5}
    return {code:pairing.code}
  }
  check(['IDLE','ENDED'].includes(state?.state))
  send({type:'manage',op:'wifi',ssid:q.ssid,pass:q.pass})
  return {ok:true}
}
function session(token,touch=false) {
  const step=panel(q=>execute(token,q,device),touch)
  let revision
  return {token,expires:Date.now()+(touch?120000:2700000),async step(q){
    check(this.expires>Date.now())
    const users=await directory(), me=await actor(token,users)
    const current=JSON.stringify(users.map(u=>[u.id,u.version]))
    if(q.nonce) check(current===revision)
    if(touch) check(me.role==='Admin')
    revision=current
    const result=await step(q)
    if(result.title==='Saved') revision=JSON.stringify((await directory()).map(u=>[u.id,u.version]))
    return result
  }}
}
function get(req) {
  const key=req.headers.cookie?.match(/(?:^|; *)__Host-box=([a-f0-9]{40})(?:;|$)/)?.[1]
  const s=sessions.get(key)
  check(s?.expires>Date.now())
  return s
}
setInterval(()=>{for(const [k,s] of sessions) if(s.expires<=Date.now()) sessions.delete(k)},60000)
app.use(express.json({limit:'2kb'}))
app.post('/api/:op',async(req,res)=>{
  res.set('Cache-Control','no-store')
  try {
    check(req.headers.origin===env.ORIGIN && req.is('application/json'))
    if(req.params.op==='login') {
      check(typeof req.body.email==='string' && typeof req.body.password==='string')
      const {email,password}=req.body
      const {idToken}=await identity('signInWithPassword',{email,password,returnSecureToken:true})
      await actor(idToken,await directory())
      check(sessions.size<512)
      const key=id()+id()
      sessions.set(key,session(idToken))
      res.cookie('__Host-box',key,{secure:true,httpOnly:true,sameSite:'strict',path:'/'})
      return res.json({})
    }
    const s=get(req)
    if(req.params.op==='logout') {
      res.clearCookie('__Host-box',{secure:true,httpOnly:true,sameSite:'strict',path:'/'})
      s.expires=0
      if(pairing?.token===s.token)pairing=null
      if(screen?.token===s.token)screen=null
      return res.json({})
    }
    check(req.params.op==='panel')
    res.json(await serial(()=>s.step(req.body)))
  } catch { res.status(403).json({error:'Denied or stale. Refresh and verify the change.'}) }
})
app.use(express.static(fileURLToPath(new URL('../Website/',import.meta.url))))
const server=app.listen(Number(env.PORT||8080),'127.0.0.1')
const ws=new WebSocketServer({server,path:'/ws',maxPayload:512})
ws.on('connection',(socket,req)=>{
  try {
    check(req.headers.origin===env.ORIGIN)
    socket.on('error',()=>socket.terminate())
    socket.session=get(req)
    socket.on('close',()=>reader.disconnect(socket))
    check(ws.clients.size<=12)
    socket.on('message',raw=>serial(async()=>{
      const q=JSON.parse(raw), users=await directory(), me=await actor(get(req).token,users)
      check(state && bridge?.readyState===1)
      if(['SCAN_CARD','CANCEL_SCAN','SAVE_PLAYER'].includes(q.cmd)) {
        await reader.command(socket,q,me,users,state)
        if(q.cmd==='SAVE_PLAYER') {nextSync=0;await syncCard()}
        return
      }
      check(!reader.busy())
      const p=users.find(u=>u.id===state?.playerId)
      check(control(me,p) && q.type==='command' && Number.isInteger(q.id) && ['START','RESET','PAUSE','RESUME'].includes(q.cmd))
      if(q.cmd==='START') check(state.state==='IDLE' && enabled(p) && p.role==='Player' && p.card && p.card===selected)
      const number=q.cmd==='START'?await reserve(p.id):0
      await commit(me.id,q.cmd,state.playerId||'console')
      send({type:'command',number,cmd:q.cmd,id:q.id,expected:state.playerId||'',session:state.sessionId||''})
    }).catch(()=>socket.close(1008)))
  } catch {socket.close(1008)}
})
let selected
async function incoming(link,m) {
  if(link!==bridge) return
  if(m.type==='event' && ['CARD_SCANNED','SCAN_ERROR'].includes(m.event)) {
    await reader.event(m,async socket=>{
      const users=await directory()
      return {users,me:await actor(socket.session.token,users)}
    }).catch(()=>reader.disconnect())
    return
  }
  if(m.type==='event' && m.event==='PLAYER_CACHE')return cacheResult(m)
  if(m.type==='touch') {
    try {
      if(!m.nonce) {
        screen=null
        check(pairing?.expires>Date.now() && pairing.tries-- > 0 && pairing.code===m.value)
        screen=session(pairing.token,true)
        pairing=null
      }
      const view=await screen.step(m)
      send({type:'manage',op:'screen',request:m.request,...view})
    } catch {screen=null;send({type:'manage',op:'lock',request:m.request})}
    return
  }
  if(m.type==='scan') {
    if(reader.busy() || state?.state!=='IDLE' || !state.firebaseConnected)return
    check(typeof m.card==='string' && /^[0-9A-F]{8,20}$/.test(m.card))
    const p=(await directory()).find(u=>enabled(u)&&u.role==='Player'&&u.card===m.card)
    const game=await read('management/game') || {seconds:300,level:1}
    const number=p?.sessionMode==='automatic'?await reserve(p.id):0
    if(number)await commit(p.id,'cardStart',p.id)
    if(link!==bridge)return
    selected=m.card
    send({type:'manage',op:'identify',card:m.card,player:p?.id||'',name:p?.name||'',...game,level:p?.startingLevel||game.level,number})
    return
  }
  if(m.type==='state') {state=m;await syncCard()}
  if(!['state','ack','event'].includes(m.type))return
  const clients=[...ws.clients]
  if(!clients.length)return
  const users=await directory()
  await Promise.all(clients.map(async c=>{try {
    check(c.session.expires>Date.now())
    const me=await actor(c.session.token,users)
    const p=users.find(u=>u.id===state?.playerId)
    if(m.type==='state' && (me.role==='Admin'||scope(me,p))) {
      const view={...m,canControl:!!control(me,p)}
      if(me.role!=='Admin' && m.state==='IDLE') view.sessionId=view.result=view.resultSaved=null
      c.send(JSON.stringify(view))
    } else if(me.role==='Admin' || (control(me,p) && m.type==='event' && m.event!=='RESULT_SAVED') || (control(me,p) && m.type==='ack'))
      c.send(JSON.stringify(m))
  } catch {c.close(1008)}}))
}
async function connect() {
  try {
    const {key,channel:secret}=await read('bridge')
    if(lastKey!==secret) {transport=channel(secret);lastKey=secret}
    check(typeof key==='string' && /^[a-f0-9]{32}$/.test(key))
    const link=bridge=new WebSocket(env.CONSOLE_WS,{auth:'gateway:'+key,handshakeTimeout:5000,maxPayload:1024})
    let seen=Date.now()
    const heartbeat=setInterval(()=>{if(Date.now()-seen>12000)link.terminate()},3000)
    link.once('close',()=>clearInterval(heartbeat))
    link.on('error',()=>link.terminate())
    link.on('message',raw=>{
      try {
        const message=transport.decode(raw)
        seen=Date.now()
        serial(()=>incoming(link,message)).catch(()=>link.terminate())
      } catch {link.terminate()}
    })
    link.on('close',()=>{
      reader.disconnect()
      inFlight=cursor=null;nextSync=0
      state=screen=pairing=selected=null
      for(const c of ws.clients)c.close()
      setTimeout(connect,3000)
    })
  } catch {setTimeout(connect,3000)}
}
connect()
