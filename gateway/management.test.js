import test from 'node:test'
import assert from 'node:assert/strict'
import {createCipheriv,createDecipheriv,randomBytes} from 'node:crypto'
import {change,scope,control} from './policy.js'
import {panel} from './panel.js'
import {channel} from './channel.js'

const admin={id:'a',name:'A',role:'Admin',version:1,active:true,email:'a@example.test'}
const fac={...admin,id:'f',role:'Facilitator',edit:true,sessions:true}
const p={...admin,id:'p',role:'Player',facilitator:'f',card:'AA00BB11'}
const other={...p,id:'x',facilitator:'',card:''}
const users=[admin,fac,p,other]
const mutate=(me,target,q)=>change(users,me,{id:target.id,version:target.version,...q})

test('assigned scope and independent facilitator permissions',()=>{
  assert.ok(scope(fac,p))
  assert.ok(!scope(fac,other))
  assert.ok(!scope(p,other))
  assert.ok(control(fac,p))
  assert.ok(!control({...fac,sessions:false},p))
  assert.ok(!control(fac,other))
  assert.ok(!control(p,p))
  assert.ok(!control({...admin,active:false},p))
  assert.equal(mutate(fac,p,{op:'rename',name:'New',role:'Admin'}).role,'Player')
  assert.throws(()=>mutate(fac,other,{op:'rename',name:'X'}))
  assert.throws(()=>mutate({...fac,edit:false},p,{op:'rename',name:'X'}))
})
test('no escalation, stale updates, duplicate cards or last-admin removal',()=>{
  for(const op of ['role','toggle','delete','assign','permissions','card']) {
    for(const me of [fac,p]) assert.throws(()=>mutate(me,p,{op,role:'Admin',card:''}))
  }
  for(const op of ['role','toggle','delete']) assert.throws(()=>mutate(admin,admin,{op,role:'Player'}),/Last/)
  assert.throws(()=>mutate(admin,p,{op:'rename',name:'A',version:0}),/Refresh/)
  assert.throws(()=>mutate(admin,other,{op:'card',card:p.card}),/in use/)
  assert.equal(mutate(admin,p,{op:'card',card:''}).card,'')
  assert.equal(mutate(admin,p,{op:'role',role:'Facilitator'}).card,undefined)
  assert.equal(change(users,admin,{op:'create',name:'New',role:'Admin'}).role,'Player')
})
test('confirmation is a separate single-use action',async()=>{
  const writes=[]
  const step=panel(async q=>{
    if(q.op==='view')return {me:admin,users:[p],game:{seconds:300,level:1}}
    writes.push(q)
    return {}
  })
  let page=await step({})
  async function click(label) {
    const index=page.labels.findIndex(v=>v.startsWith(label))
    assert.ok(index>=0,page.labels.join(','))
    page=await step({nonce:page.nonce,index})
  }
  for(const label of ['People','A','Next','Next','Delete account'])await click(label)
  assert.equal(writes.length,0)
  const old=page.nonce
  await click('Confirm')
  assert.equal(writes[0].op,'delete')
  assert.equal(writes[0].confirm,true)
  await assert.rejects(step({nonce:old,index:0}))
})
test('player and touch menus limit available actions',async()=>{
  for(const me of [admin,fac,p]){
    const step=panel(async()=>({me,users:[me],game:{seconds:120,level:2}}),true)
    const first=await step({})
    assert.equal(first.labels.includes('Create player'),me===admin)
    assert.ok(!first.labels.includes('Touchscreen code'))
  }
})
test('device frames authenticate, reject replay, tampering and reflection',()=>{
  const key=randomBytes(16), codec=channel(key.toString('hex'))
  const iv=Buffer.alloc(12)
  iv.writeBigUInt64BE(BigInt(Date.now())*1000n,4)
  const cipher=createCipheriv('aes-128-gcm',key,iv)
  const frame=Buffer.concat([iv,cipher.update('{"type":"state"}'),cipher.final(),cipher.getAuthTag()])
  const bad=Buffer.from(frame)
  bad[14]^=1
  assert.throws(()=>codec.decode(bad))
  assert.equal(codec.decode(frame).type,'state')
  assert.throws(()=>codec.decode(frame))
  const sent=codec.encode({type:'command'})
  assert.throws(()=>codec.decode(sent))
  const dec=createDecipheriv('aes-128-gcm',key,sent.subarray(0,12))
  dec.setAuthTag(sent.subarray(-16))
  assert.equal(JSON.parse(Buffer.concat([dec.update(sent.subarray(12,-16)),dec.final()])).type,'command')
})
