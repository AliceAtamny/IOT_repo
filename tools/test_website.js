// Optional UI smoke tests with a mocked gateway. Run from the repository root.
// Same commands on Windows and macOS (jsdom goes to tools/.web-test, git-ignored):
//   npm install --prefix tools/.web-test --ignore-scripts --no-save jsdom@27
//   node --test tools/test_website.js
'use strict';
const {JSDOM} = (()=>{ try { return require('jsdom'); }
  catch { return require(require('node:path').join(__dirname,'.web-test','node_modules','jsdom')); } })();
const {readFileSync}=require('node:fs');
const {test} = require('node:test');
const assert=require('node:assert/strict');
const page = name => readFileSync('Website/'+name,'utf8');
const admin={role:'admin',uid:'alice',name:'Alice',assigned:[],permissions:[]};
const bob={role:'facilitator',uid:'bob',name:'Bob',email:'bob@example.com',active:true,assigned:['P-1234567890ABCDEF1234'],permissions:['players','sessions']};
const profile={name:'PlayerA',id:bob.assigned[0],level:1,active:true,assigned:true};
const wait = () => new Promise(r=>setImmediate(r));
async function settings(t,session=admin,url='https://game.example/settings.html') {
  const {window:w}=new JSDOM(page('settings.html'),{url,runScripts:'outside-only'});
  t.after(()=>w.close());
  const $ = id => w.document.getElementById(id);
  const requests=[],query=sel=>w.document.querySelector(sel);
  const tabs=()=>Array.from(w.document.querySelectorAll('[data-tab]')).filter(x=>!x.hidden).map(x=>x.dataset.tab);
  const click = async selector=>{query(selector).click(); await wait()};
  const tab = name=>click('[data-tab="'+name+'"]');
  let signedIn=session;
  w.confirm=()=>true;
  w.fetch=async(path,opts)=>{
    const b=JSON.parse(opts.body);
    assert.equal(opts.credentials,'same-origin');
    assert.equal(opts.headers['Content-Type'],'application/json');
    assert.equal(opts.method,'POST');
    assert.equal(opts.cache,'no-store');
    requests.push({...b,path});
    if(path==='/api/login') signedIn=admin;
    const data={
      me:signedIn,players:{version:2,players:[profile]},scanStatus:{captured:true},
      history:{sessions:[{sessionId:'S-000001',result:'SUCCESS',playerId:profile.id,playerName:'<img src=x>',durationSec:35,moves:9,wallHits:3,level:1,pauses:0}],cursor:!b.cursor?'S-000002':undefined},
      historyStats:{totalGames:3,successes:2,successRate:2/3,averageSuccessSec:112.5,averageMoves:12.3,averageWallHits:2,
        bestTime:{durationSec:90,sessionId:'S-000002',playerName:'<img src=x>',endedAt:Date.UTC(2026,11,2)},truncated:false,
        players:[{playerId:profile.id,playerName:'<img src=x>',games:2,successes:2,bestTimeSec:90},{playerId:'P-AAAAAAAAAAAAAAAAAAAA',playerName:'Nour',games:1,successes:0,bestTimeSec:null}],
        series:[
          {sessionId:'S-000001',playerName:'<img src=x>',endedAt:Date.UTC(2026,11,1),result:'SUCCESS',durationSec:135,moves:14,wallHits:3},
          {sessionId:'S-000002',playerName:'<img src=x>',endedAt:Date.UTC(2026,11,2),result:'SUCCESS',durationSec:90,moves:11,wallHits:1},
          {sessionId:'S-000003',playerName:'Nour',endedAt:null,result:'TIMEOUT',durationSec:300,moves:12,wallHits:2}]},
      users:{version:3,users:[bob]},
      settings:{standard:350,advanced:240,expert:180,version:2},
      audit:{entries:[{at:1,uid:admin.uid,target:'player',op:'create',status:'applied'}]},
      wifiStatus:{state:'connected',ssid:'station',connected:true,hotspot:false,rssi:-40,channel:1}
    };
    const res=path==='/api/login'?admin:data[b.op]||{ok:true};
    return {ok:!!signedIn,status:signedIn?200:401,json:async()=>res};
  };
  w.SVGElement && (w.SVGElement.prototype.getBoundingClientRect ||= () => ({left:0,top:0,width:640,height:220}));
  w.eval(page('settings.js'));
  await wait();
  return {$,w,requests,query,tabs,click,tab};
}
test('HTTPS session and active admin actions',async t=>{
  const {$,w,requests,query,tabs,click,tab}=await settings(t,null);
  assert.equal($('login').hidden,false);
  $('email').value='alice@example.com';
  $('password').value='example';
  await click('#login button[type=submit], #login button.btn-start');
  assert.equal($('password').value,'');
  assert.equal($('account').hidden,false);
  assert.deepEqual(tabs(),['players','users','history','game','wifi','audit']);
  assert.equal($('profile').options.length,2);
  $('profileName').value='New player';
  await click('[data-player=scan]');
  await new Promise(r=>setTimeout(r,1100));
  assert.equal(query('[data-player=save]').disabled,false);
  await click('[data-player=save]');
  assert.deepEqual(requests.find(r=>r.op==='create'),{op:'create',id:'',name:'New player',level:1,version:2,useScan:true,confirm:true,path:'/api/action'});
  await tab('users');
  $('user').value=bob.uid; $('user').onchange();
  assert.equal($('role').value,'facilitator');
  assert.equal(query('#assigned input').checked,true);
  await click('#toggleUser');
  assert.equal(requests.find(r=>r.op==='userSave').active,false);
  $('role').value='player'; $('role').onchange();
  $('link').value=profile.id;
  await click('#saveUser');
  assert.equal(requests.filter(r=>r.op==='userSave').at(-1).playerId,profile.id);
  assert.deepEqual(requests.filter(r=>r.op==='userSave').at(-1).permissions,[]);
  await tab('game'); $('advanced').value='275';
  await click('#timers button'); assert.equal(requests.find(r=>r.op==='settingsSave').advanced,275);
  await tab('history');
  assert.equal(query('#sessions img'),null);
  assert.equal(query('#historyStats img')||query('#playerRows img')||query('#timeChart img'),null);
  const tiles=$('historyStats').textContent;
  for (const want of ['Total games','3','67%','2 of 3 games','Best completion time','1:30','12.3 moves'])
    assert.ok(tiles.includes(want),'tile text: '+want);
  assert.equal(w.document.querySelectorAll('#timeChart svg circle').length,3);
  assert.equal(w.document.querySelectorAll('#timeChart svg circle[fill="var(--chart-surface)"]').length,1);   // time-out = hollow
  assert.equal(w.document.querySelectorAll('#countChart svg path.series').length,2);
  assert.equal($('playerRows').children.length,2);
  assert.equal($('playerProgress').hidden,false);
  assert.ok([...$('historyPlayer').options].some(o=>o.value===profile.id));
  $('historyFrom').value='2026-12-01'; $('historyTo').value='2026-12-31'; $('historyPlayer').value=profile.id;
  await click('#filters button');
  const asked=requests.filter(r=>r.op==='historyStats').at(-1);
  assert.equal(asked.playerId,profile.id);
  assert.ok(Number.isInteger(asked.from)&&Number.isInteger(asked.to)&&asked.from<asked.to);
  assert.equal(requests.filter(r=>r.op==='history').at(-1).from,asked.from);
  $('historyFrom').value='2026-12-31'; $('historyTo').value='2026-12-01';
  const before=requests.length;
  await click('#filters button');
  assert.equal(requests.length,before);                                 // wrong order: nothing asked
  assert.match($('notice').textContent,/From date/);
  $('historyFrom').value=''; $('historyTo').value=''; $('historyPlayer').value='';
  await click('#filters button');
  await click('#more');
  assert.equal(requests.at(-1).cursor,'S-000002');
  w.confirm=()=>false;
  await click('#sessions button');
  assert.equal(requests.some(r=>r.op==='historyDelete'),false);
  w.confirm=()=>true;
  await click('#sessions button');
  assert.equal(requests.find(r=>r.op==='historyDelete').confirm,true);
  await tab('wifi');
  assert.equal($('stSsid').textContent,'station');
  await click('#hiddenBtn');
  $('ssid').value='new';
  $('wifiPassword').value='temporary';
  await click('#connectForm button.btn-start');
  assert.equal($('wifiPassword').value,'');
  assert.equal(requests.find(r=>r.op==='wifiConnect').confirm,true);
  await tab('audit');
  assert.match($('entries').textContent,/create/);
});
test('facilitators are limited to their grants',async t=>{
  const {$,query,tabs,tab}=await settings(t,bob);
  assert.deepEqual(tabs(),['players','history']);
  assert.equal($('profile').options.length,1);
  assert.equal(query('[data-player=delete]').hidden,true);
  assert.equal(query('[data-player=revoke]').hidden,false);
  await tab('history');
  assert.equal(query('#sessions button'),null);
  const viewer=await settings(t,{...bob,permissions:['sessions']});
  assert.deepEqual(viewer.tabs(),['history']);
});
test('players see own profile read-only and own results',async t=>{
  const {$,query,tabs,tab}=await settings(t,{role:'player',name:'Alice',playerId:profile.id});
  assert.deepEqual(tabs(),['players','history']);
  assert.equal($('profileName').value,profile.name);
  assert.equal($('profileName').disabled,true);
  assert.equal($('playerActions').hidden,true);
  assert.equal($('dashboard').hidden,true);
  await tab('history');
  assert.equal(query('#sessions button'),null);
  assert.equal($('historyLabel').hidden,true);
});
test('HTTP never exposes login or sends credentials',async t=>{
  const {$,requests}=await settings(t,admin,'http://device.local/settings.html');
  assert.equal($('login').hidden,true);
  assert.equal(requests.length,0);
});
test('mission control ignores console and simulator URL overrides on gateway',async t=>{
  const {window:w}=new JSDOM(page('index.html'),{url:'https://game.example/?sim&console=bad.example',runScripts:'outside-only'});
  t.after(()=>w.close());
  let url;
  w.WebSocket=class {constructor(value){url=value}};
  w.fetch=async()=>({ok:true,json:async()=>bob});
  w.eval(page('script.js')); await wait();
  assert.equal(url,'wss://game.example/ws');
});
test('local simulation uses neither a network session nor a device connection',async t=>{
  const {window:w}=new JSDOM(page('index.html'),{url:'file:///index.html?console=bad.example',runScripts:'outside-only'});
  t.after(()=>w.close());
  let calls=0;
  w.WebSocket=class {constructor(){calls++}};
  w.fetch=async()=>{calls++};
  w.eval(page('script.js')); await wait();
  assert.equal(w.document.getElementById('simPanel').hidden,false);
  assert.equal(calls,0);
});
test('dashboard game history opens on click, updates on a saved result and sends no commands',async t=>{
  const {window:w}=new JSDOM(page('index.html'),{url:'https://game.example/',runScripts:'outside-only'});
  t.after(()=>w.close());
  const $=id=>w.document.getElementById(id),sent=[],asked=[];
  let ws,ok=true;
  w.WebSocket=class {constructor(){ws=this;this.readyState=1} send(x){sent.push(x)} close(){}};
  w.WebSocket.OPEN=1;
  const game={sessionId:'S-000009',playerName:'<img src=x>',level:2,result:'SUCCESS',durationSec:95,moves:14,wallHits:3,endedAt:Date.now()};
  w.fetch=async(path,opts)=>{
    const {op}=JSON.parse(opts.body); asked.push(op);
    return op==='me'?{ok:true,json:async()=>bob}:{ok,status:ok?200:503,json:async()=>({sessions:[game,{...game,result:'TIMEOUT',endedAt:undefined}]})};
  };
  w.eval(page('script.js')); await wait();
  ws.onopen();
  const saved=()=>ws.onmessage({data:JSON.stringify({type:'event',event:'RESULT_SAVED',sessionId:'S-000009'})});
  saved(); await wait();
  assert.equal($('historyPanel').hidden,true);                          // never opens by itself
  assert.deepEqual(asked,['me']);
  $('historyBtn').click(); await wait();
  assert.equal($('historyPanel').hidden,false);
  assert.equal($('recentList').children.length,2);
  assert.equal($('recentList').querySelector('img'),null);
  assert.match($('recentList').textContent,/Success.*Today.*Level 2.*01:35.*Time out.*Date unknown/);
  saved(); await wait();
  assert.deepEqual(asked,['me','history','history']);
  $('historyClose').click();
  assert.equal($('historyPanel').hidden,true);
  ok=false; $('historyBtn').click(); await wait();
  assert.match($('recentStatus').textContent,/Could not load/);
  assert.deepEqual(sent,[]);
});
test('sensitive changes ask for the password again, then retry once',async t=>{
  const {$,w,requests,click,tab}=await settings(t,admin);
  const base=w.fetch;
  let refused=0;
  w.fetch=async(path,opts)=>{
    const b=JSON.parse(opts.body);
    if (path==='/api/action' && b.op==='wifiConnect' && !refused++) {
      requests.push({...b,path});
      return {ok:false,status:403,json:async()=>({error:'Re-enter your password to confirm this change',reauth:true})};
    }
    return base(path,opts);
  };
  const dialog=$('reauthDialog');
  dialog.showModal=function(){
    this.open=true;
    setImmediate(()=>{                                     // the admin types the password and confirms
      $('reauthPassword').value='secret';
      this.returnValue='ok'; this.open=false;
      this.dispatchEvent(new w.Event('close'));
    });
  };
  await tab('wifi');
  await click('#hiddenBtn');
  $('ssid').value='new';
  $('wifiPassword').value='temporary';
  await click('#connectForm button.btn-start');
  for (let i=0;i<5;i++) await wait();
  const ops=requests.map(r=>r.path==='/api/reauth'?'reauth':r.op).filter(op=>['wifiConnect','reauth'].includes(op));
  assert.deepEqual(ops,['wifiConnect','reauth','wifiConnect']);
  assert.equal(requests.find(r=>r.path==='/api/reauth').password,'secret');
  assert.equal($('reauthPassword').value,'');
});
test('audit log pages through older entries',async t=>{
  const {$,w,requests,click,tab}=await settings(t,admin);
  const base=w.fetch;
  w.fetch=async(path,opts)=>{
    const b=JSON.parse(opts.body);
    if (b.op==='audit') {
      requests.push({...b,path});
      const page=b.before?{entries:[{key:'k0',at:1,uid:'alice',op:'login.ok',target:'admin',status:'applied',source:'touch'}]}
        :{entries:[{key:'k1',at:2,uid:'alice',op:'PAUSE',target:'S-000001',status:'denied',reason:'INVALID_STATE',source:'web'}],before:'k1'};
      return {ok:true,status:200,json:async()=>page};
    }
    return base(path,opts);
  };
  await tab('audit');
  assert.match($('entries').textContent,/INVALID_STATE/);
  assert.equal($('olderAudit').hidden,false);
  await click('#olderAudit');
  for (let i=0;i<3;i++) await wait();
  assert.equal(requests.filter(r=>r.op==='audit').at(-1).before,'k1');
  assert.match($('entries').textContent,/login\.ok/);
  assert.equal($('olderAudit').hidden,true);
});
test('simulation: difficulty picker makes solvable 7x7, 9x9 and 11x11 mazes, locked during a game',async t=>{
  const {window:w}=new JSDOM(page('index.html'),{url:'file:///index.html',runScripts:'outside-only',pretendToBeVisual:true});
  t.after(()=>w.close());
  w.eval(page('script.js')+'\nwindow.__Maze=Maze;');
  const btn=l=>w.document.querySelector(`#levelPicker [data-level="${l}"]`);
  const sleep=ms=>new Promise(r=>setTimeout(r,ms));
  const until=async fn=>{for(let i=0;i<300;i++){if(fn())return true;await sleep(10);}return fn();};
  assert(await until(()=>!btn(1).disabled));
  // The Maze helpers: every generated maze is solvable, walls agree on both sides.
  w.eval(`window.__check=(n)=>{const Maze=window.__Maze;const m=Maze.generate(n);let ok=!!Maze.shortestPath(m,{x:0,y:0},{x:n-1,y:n-1});
    for(let y=0;y<n;y++)for(let x=0;x<n;x++){const c=m.cells[y][x];
      if(x+1<n&&c.RIGHT!==m.cells[y][x+1].LEFT)ok=false;if(y+1<n&&c.DOWN!==m.cells[y+1][x].UP)ok=false;
      if((x===0&&!c.LEFT)||(y===0&&!c.UP)||(x===n-1&&!c.RIGHT)||(y===n-1&&!c.DOWN))ok=false;}
    return ok&&m.code.length===n*n;}`);
  for(const n of [7,9,11]) for(let i=0;i<50;i++) assert.equal(w.__check(n),true);
  for(const [l,n,time] of [[2,9,'08:00'],[3,11,'06:00']]){
    btn(l).click();
    assert(await until(()=>btn(l).getAttribute('aria-pressed')==='true'));
    assert.equal(w.document.querySelectorAll('#floor rect.cell').length,n*n);
    assert.equal(w.document.getElementById('timerDigits').textContent,time);
  }
  w.document.querySelector('[data-card]').click();
  assert(await until(()=>!w.document.getElementById('btnStart').disabled));
  w.document.getElementById('btnStart').click();
  assert(await until(()=>btn(1).disabled&&btn(2).disabled&&btn(3).disabled));
  assert.equal(btn(3).getAttribute('aria-pressed'),'true');
});
test('simulation: a lost hand module pauses the game; it continues only after reconnection and a button press',async t=>{
  const {window:w}=new JSDOM(page('index.html'),{url:'file:///index.html',runScripts:'outside-only',pretendToBeVisual:true});
  t.after(()=>w.close());
  w.eval(page('script.js'));
  const $=id=>w.document.getElementById(id);
  const sleep=ms=>new Promise(r=>setTimeout(r,ms));
  const until=async fn=>{for(let i=0;i<300;i++){if(fn())return true;await sleep(10);}return fn();};
  const pill=()=>$('statePill').textContent;
  const hand=on=>{$('simHand').checked=on;$('simHand').dispatchEvent(new w.Event('change',{bubbles:true}));};
  assert(await until(()=>!$('btnStart').disabled||w.document.querySelector('[data-card]')));
  w.document.querySelector('[data-card]').click();
  assert(await until(()=>!$('btnStart').disabled));
  $('btnStart').click();
  assert(await until(()=>!$('btnPause').disabled));               // RUNNING
  hand(false);
  assert(await until(()=>!$('btnResume').disabled));              // auto-paused: Resume available
  assert.match($('ctrlHint').textContent,/Paused automatically/);
  const frozen=$('timerDigits').textContent;
  $('simConfirm').click();                                        // button press while disconnected: ignored
  await sleep(1300);
  assert.equal($('timerDigits').textContent,frozen);              // timer frozen
  assert(!$('btnResume').disabled);
  hand(true);                                                     // link back: WAIT_READY, not running yet
  assert(await until(()=>$('btnResume').disabled&&$('btnPause').disabled));
  assert.match($('ctrlHint').textContent,/hand-module button/);
  await sleep(1300);
  assert.equal($('timerDigits').textContent,frozen);              // still frozen until the press
  $('simConfirm').click();
  assert(await until(()=>!$('btnPause').disabled));               // RUNNING again
});
test('developer timings stay hidden: no escapePerf without ?debug, none in simulation',async t=>{
  const {window:w}=new JSDOM(page('index.html'),{url:'file:///index.html?debug',runScripts:'outside-only'});
  t.after(()=>w.close());
  w.eval(page('script.js'));
  assert.equal(w.escapePerf,undefined);                           // simulation: made-up delays are never measured
  assert.equal(w.document.body.textContent.includes('PERF'),false);
});
