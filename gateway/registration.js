import {check,enabled,id} from './policy.js'

const validCard = card => typeof card==='string' && /^(?:[A-F0-9]{8}|[A-F0-9]{14}|[A-F0-9]{20})$/.test(card)
const admin = me => enabled(me) && me.role==='Admin'
const notify = (socket,event,data={})=>{
  if(socket.readyState===1) socket.send(JSON.stringify({type:'event',event,...data}))
}

// One physical reader. Only its owner may receive the scan or consume it.
export function registration(send,commit,now=Date.now) {
  let scan
  function finish(reason) {
    if(!scan) return
    const {socket,request}=scan
    scan=null
    if(reason) notify(socket,'SCAN_ERROR',{reason})
    try {send({type:'command',cmd:'CANCEL_SCAN',request})} catch { /* local deadline also clears the reader */ }
  }
  function tick() {
    if(scan && (scan.until<=now() || scan.socket.readyState!==1 ||
       scan.socket.session.expires<=now())) finish('Scan expired. Try again.')
  }
  async function command(socket,q,me,users,state) {
    check(admin(me) && q.type==='command')
    tick()
    if(q.cmd==='SCAN_CARD') {
      if(scan || state?.state!=='IDLE' || !state.firebaseConnected)
        return notify(socket,'SCAN_ERROR',{reason:'Reader busy or offline. Reset to idle and retry.'})
      scan={socket,request:id(),until:now()+30000}
      send({type:'command',cmd:'SCAN_CARD',request:scan.request})
      return
    }
    if(!scan || scan.socket!==socket) return notify(socket,'SCAN_ERROR',{reason:'No active scan.'})
    if(q.cmd==='CANCEL_SCAN') return finish()
    check(q.cmd==='SAVE_PLAYER' && scan.card && q.request===scan.request)
    if(state?.state!=='IDLE' || !state.firebaseConnected) return finish('Console unavailable.')
    if(users.some(u=>u.card===scan.card)) return finish('Card already assigned.')
    if(typeof q.name!=='string' || !/^[ -~]{1,23}$/.test(q.name.trim()) ||
       ![1,2,3].includes(q.startingLevel) || !['automatic','supervised'].includes(q.sessionMode))
      return finish('Invalid name, level or session mode. Scan again.')
    const key=id()
    const profile={id:key,role:'Player',active:true,version:1,cardOnly:true,
      name:q.name.trim(),startingLevel:q.startingLevel,sessionMode:q.sessionMode,card:scan.card}
    finish()
    try {
      await commit(me.id,'register',key,{
        ['management/users/'+key]:profile,['management/cardSync/'+key]:id()
      })
      socket.awaitingPlayer=key
      notify(socket,'PLAYER_SAVED',{player:key})
    } catch {
      notify(socket,'SCAN_ERROR',{reason:'Save unconfirmed. Check People before retrying.'})
    }
  }
  async function event(m,authorize) {
    tick()
    if(!scan || m.request!==scan.request || scan.card) return
    if(m.event!=='CARD_SCANNED' || !validCard(m.uid)) return finish('Reader unavailable or timed out.')
    const current=scan
    const {me,users}=await authorize(scan.socket)
    tick()
    if(current!==scan)return
    if(!admin(me)) return finish('Access denied.')
    if(users.some(u=>u.card===m.uid)) return finish('Card already assigned.')
    scan.card=m.uid
    scan.until=now()+60000
    notify(scan.socket,'CARD_SCANNED',{uid:m.uid,request:m.request})
  }
  return {command,event,tick,busy:()=>!!scan,disconnect(socket){
    if(scan && (!socket || socket===scan.socket))finish('Reader disconnected.')
  }}
}

// A cache miss never grants access. The live directory determines who may play.
export function cacheMessage(key,revision,p) {
  const active=enabled(p) && p.cardOnly && p.role==='Player' && validCard(p.card)
  return {type:'manage',op:'playerCache',key,revision,profile:active?
    {id:key,name:p.name,card:p.card,startingLevel:p.startingLevel,sessionMode:p.sessionMode}:null}
}
