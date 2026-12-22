// Both displays use the same paged menus. Only the server holds action callbacks.
import {check,id} from './policy.js'
export function panel(run,touch=false) {
  let actions=[], nonce
  function page(title,items=[],offset=0,back=home) {
    const rows=items.slice(offset,offset+4)
    rows.push(offset ? ['Previous',()=>page(title,items,offset-4,back)] : ['Home',back])
    if(offset+4<items.length) rows.push(['Next',()=>page(title,items,offset+4,back)])
    actions=rows.map(r=>r[1])
    nonce=id()
    return {title,labels:rows.map(r=>r[0]),nonce}
  }
  function ask(title,fn,secret=false) {
    actions=[fn,home]
    nonce=id()
    return {title,input:true,secret,nonce}
  }
  function save(label,q) {
    return page('Confirm change',[['Confirm '+label,async()=>{
      const result=await run({...q,confirm:true})
      return page(result.code ? 'Code '+result.code : q.op==='wifi'?'Wi-Fi requested':'Saved')
    }]],0,home)
  }
  function profile(p,data) {
    const edit=(label,op,fields={})=>save(label,{op,id:p.id,version:p.version,...fields})
    const rows=[['Results',()=>history(p.id)]]
    const {me,users}=data
    if(me.id===p.id && !touch) rows.push(['Verify my email',()=>save('send email',{op:'verify'})])
    if(me.role==='Admin' || (me.edit && me.id!==p.id))
      rows.push(['Rename',()=>ask('New name',name=>edit(name,'rename',{name}))])
    if(me.role==='Admin') {
      if(!p.cardOnly) rows.push(['Change role',()=>page('Clears links & card',['Admin','Facilitator','Player'].filter(r=>r!==p.role)
        .map(role=>[role,()=>edit(role,'role',{role})]))])
      if(p.role==='Player') rows.push(
        ['Card '+(p.card||'unassigned'),()=>ask('New card UID',v=>edit(v,'card',{card:v.toUpperCase()}))],
        ['Revoke card',()=>edit('revoke','card',{card:''})],
        ['Assign: '+(users.find(f=>f.id===p.facilitator)?.name||'none'),()=>page('Facilitator',[['Unassign',()=>edit('unlink','assign',{facilitator:''})],
          ...users.filter(f=>f.active && f.role==='Facilitator').map(f=>[f.name+' '+f.id.slice(-5),()=>edit(f.name,'assign',{facilitator:f.id})])])])
      if(p.role==='Facilitator') for(const key of ['sessions','edit'])
        rows.push([(p[key]?'Disable ':'Enable ')+key,()=>edit('toggle '+key,'permissions',{sessions:p.sessions,edit:p.edit,[key]:!p[key]})])
      if(!p.cardOnly) rows.push(['Send password reset',()=>edit('reset email','invite')])
      rows.push([p.active?'Deactivate':'Reactivate',()=>edit(p.name,'toggle')],['Delete account',()=>edit('delete '+p.name,'delete')])
    }
    return page(p.name+' / '+p.role,[[p.email || ('Level '+p.startingLevel+' / '+p.sessionMode),()=>page(p.id)],...rows])
  }
  async function history(player,result) {
    const records=await run({op:'history',id:player,result})
    const {me}=await run({op:'view'})
    return page('Results '+records.length,[
      ...['SUCCESS','TIMEOUT'].map(r=>[r,()=>history(player,r)]),
      ...records.map(r=>[r.sessionId+' '+r.result+' '+r.playerName,()=>page(r.sessionId,[
        [r.durationSec+'s / '+r.moves+' moves',()=>history(player,result)],
        [r.wallHits+' hits / '+r.pauses+' pauses',()=>history(player,result)],
        ...(me.role==='Admin'?[['Delete result',()=>save('delete '+r.sessionId,{op:'erase',key:r.sessionId})]]:[])
      ])])])
  }
  async function home() {
    const data=await run({op:'view'})
    const {me,users,game}=data
    const rows=[['People',()=>page('People',users.map(p=>[(p.active?'':'Off ')+p.name+' '+p.id.slice(-5),()=>profile(p,data)]))],
      ['Game history',()=>history()]]
    if(me.role==='Admin') rows.push(
      ['Create player',()=>ask('Email',email=>ask('Name',name=>save(name,{op:'create',email,name})))],
      ['Game '+game.seconds+'s / level '+game.level,()=>ask('Seconds 30-3600',s=>page('Difficulty',[1,2,3].map(level=>
        ['Level '+level,()=>save(s+'s L'+level,{op:'game',seconds:Number(s),level,version:game.version})])))],
      ['Wi-Fi',()=>ask('SSID',ssid=>ask('Password',pass=>save('Wi-Fi '+ssid,{op:'wifi',ssid,pass}),true))],
      ...(touch?[]:[['Touchscreen code',()=>save('pair',{op:'pair'})]]))
    return {...page(me.role+' / '+me.name,rows),canRegister:!touch && me.role==='Admin'}
  }
  return async q=>{
    if(!q.nonce) return home()
    check(q.nonce===nonce && Number.isInteger(q.index) && actions[q.index])
    nonce=null
    return actions[q.index](q.value)
  }
}
