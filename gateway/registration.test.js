import test from 'node:test'
import assert from 'node:assert/strict'
import {registration,cacheMessage} from './registration.js'

const me={id:'admin',role:'Admin',active:true}
const state={state:'IDLE',firebaseConnected:true}
const card='04AABBCC'
const command=cmd=>({type:'command',cmd})
function fixture() {
  let time=0
  const sent=[], events=[], commits=[]
  const reader=registration(m=>sent.push(m),async(...args)=>commits.push(args),()=>time)
  const socket={readyState:1,session:{expires:1000000},send:m=>events.push(JSON.parse(m))}
  const begin=()=>reader.command(socket,command('SCAN_CARD'),me,[],state)
  const scanned=(users=[],request=sent[0].request)=>reader.event({request,event:'CARD_SCANNED',uid:card},async()=>({me,users}))
  const save=(users=[])=>reader.command(socket,{...command('SAVE_PLAYER'),name:'Ada',startingLevel:2,
    request:sent[0].request,uid:'FFEEDDCC',sessionMode:'automatic'},me,users,state)
  return {reader,socket,sent,events,commits,begin,scanned,save,advance:t=>{time+=t;reader.tick()}}
}
test('reader ownership, forged UID and replay',async()=>{
  const f=fixture()
  await assert.rejects(f.reader.command(f.socket,command('SCAN_CARD'),{...me,role:'Player'},[],state))
  await f.begin()
  await f.scanned([],'stale')
  assert.equal(f.events.length,0)
  await f.scanned()
  await f.reader.command({...f.socket,send:()=>{}},command('CANCEL_SCAN'),me,[],state)
  assert.equal(f.reader.busy(),true)
  await f.save()
  await f.save()
  assert.equal(f.commits.length,1)
  const [,op,key,updates]=f.commits[0]
  const p=updates['management/users/'+key]
  assert.equal(op,'register')
  assert.equal(p.card,card)
  assert.equal(p.role,'Player')
  assert.equal(p.startingLevel,2)
  assert.ok(updates['management/cardSync/'+key])
  assert.equal(cacheMessage(key,'v',p).profile.sessionMode,'automatic')
  assert.equal(cacheMessage(key,'v',{...p,active:false}).profile,null)
  assert.equal(cacheMessage(key,'v',null).profile,null)
})
test('duplicate checks include inactive cards and assignments racing save',async()=>{
  for(const early of [true,false]){
    const f=fixture(), users=[{card,active:false}]
    await f.begin()
    await f.scanned(early?users:[])
    if(!early)await f.save(users)
    assert.equal(f.commits.length,0)
    assert.equal(f.events.at(-1).reason,'Card already assigned.')
    assert.equal(f.reader.busy(),false)
  }
})
test('busy console, expiry, cancellation and disconnect release the scan',async()=>{
  const f=fixture()
  await f.reader.command(f.socket,command('SCAN_CARD'),me,[],{...state,state:'RUNNING'})
  assert.equal(f.sent.length,0)
  await f.begin()
  f.advance(30000)
  assert.equal(f.sent.at(-1).cmd,'CANCEL_SCAN')
  await f.begin()
  await f.reader.command(f.socket,command('CANCEL_SCAN'),me,[],state)
  assert.equal(f.reader.busy(),false)
  await f.begin()
  await f.scanned([],f.sent.at(-1).request)
  f.advance(60000)
  assert.equal(f.reader.busy(),false)
  await f.begin()
  f.reader.disconnect(f.socket)
  assert.equal(f.reader.busy(),false)
  assert.equal(f.commits.length,0)
})

test('bad level, bad mode, reader failure and database failure release the owner',async()=>{
  for(const fields of [{startingLevel:0},{sessionMode:'other'},{name:'   '}]) {
    const f=fixture()
    await f.begin()
    await f.scanned()
    await f.reader.command(f.socket,{...command('SAVE_PLAYER'),request:f.sent[0].request,
      name:'Player',startingLevel:1,sessionMode:'automatic',...fields},me,[],state)
    assert.equal(f.commits.length,0)
    assert.equal(f.reader.busy(),false)
  }
  const f=fixture()
  await f.begin()
  await f.reader.event({event:'SCAN_ERROR',request:f.sent[0].request})
  assert.equal(f.reader.busy(),false)
  const failed=fixture()
  Object.freeze(failed.commits)
  await failed.begin()
  await failed.scanned()
  await failed.save()
  assert.match(failed.events.at(-1).reason,/unconfirmed/)
  assert.equal(failed.reader.busy(),false)
})
