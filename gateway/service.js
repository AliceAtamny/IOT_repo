import {initializeApp} from 'firebase-admin/app'
import {getAuth} from 'firebase-admin/auth'
import {getDatabase} from 'firebase-admin/database'
import {check,id,enabled,scope,change} from './policy.js'
const env=process.env
check(env.DATABASE_URL && env.DEVICE_UID && env.FIREBASE_API_KEY)
initializeApp({databaseURL:env.DATABASE_URL})
export const auth=getAuth(), db=getDatabase()
let online=false
db.ref('.info/connected').on('value',snap=>{online=snap.val()===true})
export async function read(path) {
  const result=await db.ref(path).get()
  check(online)
  return result.val()
}
export async function reserve(player) {
  const counter=await db.ref('management/sequence').transaction(n=>(n||0)<899999 ? (n||0)+1 : undefined)
  check(counter.committed)
  const number=counter.snapshot.val()
  const key='S-'+String(number).padStart(6,'0')
  check(!await read('sessions/'+key) && !await read('deletedSessions/'+key))
  await db.ref('grants/'+key).set(player)
  return number
}
export async function directory() { return Object.values(await read('management/users') || {}) }
export async function actor(token,users) {
  const {uid}=await auth.verifyIdToken(token,true)
  const me=users.find(u=>u.uid===uid)
  check(enabled(me))
  return me
}
export async function identity(action,body) {
  const response=await fetch('https://identitytoolkit.googleapis.com/v1/accounts:'+action+'?key='+env.FIREBASE_API_KEY,
    {method:'POST',headers:{'Content-Type':'application/json'},body:JSON.stringify(body),signal:AbortSignal.timeout(8000)})
  check(response.ok)
  return response.json()
}
export async function commit(by,op,target,updates={}) {
  updates['management/audit/'+id()]={at:Date.now(),by,op,target}
  await db.ref().update(updates)
}
export async function bootstrap(uid) {
  check(uid!==env.DEVICE_UID)
  const a=await auth.getUser(uid)
  check(!(await auth.getUser(env.DEVICE_UID)).disabled)
  check(a.emailVerified && !a.disabled)
  const key=id()
  const latest=await db.ref("sessions").orderByKey().endAt("S-899999").limitToLast(1).get()
  const last=Object.keys(latest.val()||{})[0]
  const sequence=/^S-[0-9]{6}$/.test(last)?Number(last.slice(2)):0
  const result=await db.ref('management').transaction(m=>m ? undefined : {
    device:env.DEVICE_UID,sequence,
    users:{[key]:{id:key,uid,email:a.email,name:'Administrator',role:'Admin',active:true,version:1}},
    audit:{[id()]:{by:key,op:'bootstrap',target:key,at:Date.now()}}
  })
  check(result.committed)
}
export async function execute(token,q,device) {
  const users=await directory(), me=await actor(token,users), admin=me.role==='Admin'
  const visible=users.filter(p=>scope(me,p))
  if(q.op==='view') return {me,users:visible,game:await read('management/game') || {seconds:300,level:1,version:0}}
  if(q.op==='history') {
    const records=await read('sessions') || {}
    return Object.entries(records).filter(([key,r])=> (admin || visible.some(p=>p.id===r.playerId)) &&
      (!q.id || q.id===r.playerId) && (!q.result || q.result===r.result))
      .map(([key,r])=>({...r,sessionId:key})).reverse()
  }
  check(q.confirm===true)
  const audit=(target,updates)=>commit(me.id,q.op,target,updates)
  if(q.op==='verify') {
    await audit(me.id)
    await identity('sendOobCode',{requestType:'VERIFY_EMAIL',idToken:token})
  } else if(q.op==='invite') {
    const u=users.find(p=>p.id===q.id)
    check(admin && enabled(u) && !u.cardOnly && u.version===q.version)
    await audit(u.id)
    await identity('sendOobCode',{requestType:'PASSWORD_RESET',email:u.email})
  } else if(q.op==='erase') {
    check(admin && /^S-[0-9]{6}$/.test(q.key) && typeof q.key==='string')
    check(await read('sessions/'+q.key))
    await audit(q.key,{['grants/'+q.key]:null,['sessions/'+q.key]:null,['deletedSessions/'+q.key]:true})
  } else if(q.op==='game') {
    check(admin && Number.isInteger(q.seconds) && q.seconds>=30 && q.seconds<=3600 && [1,2,3].includes(q.level))
    check(((await read('management/game'))?.version || 0)===q.version)
    await audit('console',{'management/game':{seconds:q.seconds,level:q.level,version:q.version+1}})
  } else if(q.op==='wifi' || q.op==='pair') {
    check(admin)
    if(q.op==='wifi') check(typeof q.ssid==='string' && typeof q.pass==='string' &&
      /^[ -~]{1,32}$/.test(q.ssid) && /^(?:[ -~]{8,63})?$/.test(q.pass))
    await audit('console')
    return device(q,token)
  } else {
    const u=change(users,me,q)
    if(u.role==='Admin' && u.active && ['role','toggle'].includes(q.op)) {
      const candidate=await auth.getUser(u.uid)
      check(candidate.emailVerified && candidate.metadata.lastSignInTime)
    }
    if(me.role==='Admin' && me.id===u.id && (u.role!=='Admin'||!u.active)) {
      const others=users.filter(v=>v.id!==me.id && enabled(v) && v.role==='Admin')
      check((await Promise.all(others.map(v=>auth.getUser(v.uid)))).some(a=>!a.disabled && a.emailVerified))
    }
    const path='management/users/'+u.id
    if(q.op==='create') {
      check(typeof u.email==='string' && u.email.length<=254)
      u.uid=(await auth.createUser({email:u.email,password:id()+id(),disabled:true})).uid
      try { await audit(u.id,{[path]:u}) }
      catch(e) { await auth.deleteUser(u.uid); throw e }
      await auth.updateUser(u.uid,{disabled:false})
      await identity('sendOobCode',{requestType:'PASSWORD_RESET',email:u.email})
    } else {
      const updates={[path]:q.op==='delete'?null:u}
      if(['role','delete'].includes(q.op)) for(const p of users.filter(p=>p.facilitator===u.id))
        updates['management/users/'+p.id]={...p,facilitator:'',version:p.version+1}
      if(u.cardOnly) updates['management/cardSync/'+u.id]=id()
      if(!u.cardOnly && q.op==='toggle' && u.active) await auth.updateUser(u.uid,{disabled:false})
      await audit(u.id,updates)
      if(u.cardOnly) return {ok:true}
      if(q.op==='delete') await auth.deleteUser(u.uid)
      else if(q.op==='toggle' && !u.active) {
        await auth.updateUser(u.uid,{disabled:true})
        await auth.revokeRefreshTokens(u.uid)
      }
    }
  }
  return {ok:true}
}
