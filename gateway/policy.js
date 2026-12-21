import {randomBytes} from 'node:crypto'
export const id = () => randomBytes(10).toString('hex')
export function check(ok, message='Denied') {
  if (!ok) throw new Error(message)
}
export const roles = ['Player','Facilitator','Admin']
export const enabled = u => u?.active === true && roles.includes(u.role)
export function scope(me, p) {
  return enabled(me) && !!p && (me.role==='Admin' || me.id===p.id ||
    (me.role==='Facilitator' && p.role==='Player' && p.facilitator===me.id))
}
export function control(me,p) {
  return enabled(me) && (me.role==='Admin' ||
    (me.role==='Facilitator' && me.sessions && enabled(p) && scope(me,p) && p.role==='Player'))
}
export function change(users, me, input) {
  const old = users.find(u=>u.id===input.id)
  const admin = me.role==='Admin'
  check(enabled(me) && (admin || (me.role==='Facilitator' && me.edit && old?.role==='Player' && scope(me,old))))
  if(input.op==='create') check(admin && !input.id)
  else check(old && old.version===input.version,'Refresh and retry')
  const u = old ? {...old} : {id:id(),role:'Player',active:true,email:input.email,version:0}
  switch(input.op) {
    case 'create':
    case 'rename':
      check(typeof input.name==='string' && /^[ -~]{1,23}$/.test(input.name) && input.name.trim(),'Invalid name')
      u.name=input.name
      break
    case 'card':
      check(admin && u.role==='Player' && typeof input.card==='string' && /^(?:[A-F0-9]{8}|[A-F0-9]{14}|[A-F0-9]{20})?$/.test(input.card))
      check(!input.card || !users.some(v=>v.id!==u.id && v.card===input.card),'Card in use')
      u.card=input.card
      break
    case 'role':
      check(admin && !u.cardOnly && roles.includes(input.role))
      u.role=input.role
      delete u.facilitator
      delete u.card
      u.edit=false
      u.sessions=false
      break
    case 'assign':
      check(admin && u.role==='Player' && (input.facilitator==='' ||
        users.some(v=>v.id===input.facilitator && enabled(v) && v.role==='Facilitator')))
      u.facilitator=input.facilitator
      break
    case 'permissions':
      check(admin && u.role==='Facilitator')
      u.edit=input.edit===true
      u.sessions=input.sessions===true
      break
    case 'toggle': case 'delete':
      check(admin)
      u.active=input.op==='toggle' && !u.active
      break
    default: check(false)
  }
  check([u,...users.filter(v=>v.id!==u.id)].some(v=>enabled(v)&&v.role==='Admin'),'Last active admin')
  u.version++
  return u
}
