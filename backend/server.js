'use strict';
// Single-console, single-process HTTPS/WSS gateway. No credentials in static files.
const fs=require('node:fs');
const path=require('node:path');
const https=require('node:https');
const {WebSocketServer}=require('ws');
const {check,createSecurity}=require('./security');
const {createBridge,failure}=require('./bridge');

function createGateway({auth,db,domain,origin,apiKey,tls,post}) {
  check(new URL(origin).origin===origin && origin.startsWith('https://') && apiKey);
  const security=createSecurity({auth,db,domain,apiKey,post});
  const bridge=createBridge({domain,security,db});
  const cookie=(req)=>req.headers.cookie?.split(/; */).find(x=>x.startsWith('__Host-box='))?.slice(11);
  const setCookie=(res,value)=>res.setHeader('Set-Cookie','__Host-box='+value+
    '; Path=/; Secure; HttpOnly; SameSite=Strict; Max-Age='+(value ? 2700:0));
  const assets=new Map();
  for (const name of ['index.html','script.js','style.css','settings.html','settings.js']) {
    const mime={html:'text/html',js:'text/javascript',css:'text/css'}[name.split('.').pop()];
    assets.set('/'+name,{data:fs.readFileSync(path.resolve(__dirname,'../Website',name)),mime});
  }
  const server=https.createServer({...tls,minVersion:'TLSv1.2',requestTimeout:12000,headersTimeout:10000},async(req,res)=>{
    res.setHeader('Cache-Control','no-store');
    res.setHeader('Strict-Transport-Security','max-age=31536000');
    res.setHeader('Referrer-Policy','same-origin');
    res.setHeader('X-Content-Type-Options','nosniff');
    res.setHeader('Content-Security-Policy',`default-src 'self'; connect-src 'self' ${origin.replace('https:', 'wss:')}; style-src-attr 'unsafe-inline'; img-src 'self' data:; frame-ancestors 'none'; base-uri 'none'; object-src 'none'; form-action 'self'`);
    res.setHeader('Content-Type','application/json');
    try {
      check('https://'+req.headers.host===origin);
      const file=req.url.split('?')[0];
      const asset=assets.get(file==='/'?'/index.html':file);
      if (req.method==='GET' && asset) {
        res.setHeader('Content-Type',asset.mime+'; charset=utf-8');
        return res.end(asset.data);
      }
      check(req.method==='POST' && req.headers.origin===origin && /^application\/json(?:;|$)/i.test(req.headers['content-type']||''));
      const ip=req.socket.remoteAddress;
      security.limit('http:'+ip,360);
      let raw='';
      req.setEncoding('utf8');
      for await (const part of req) {raw+=part;check(raw.length<=8192,413,'Request too large');}
      let b;
      try {b=JSON.parse(raw);} catch {check(false,400,'Invalid JSON');}
      check(b && typeof b==='object' && !Array.isArray(b),400,'Expected request');
      let reply;
      switch(req.url) {
        case '/api/login': {
          const result=await security.login(b,ip);
          bridge.logout(cookie(req));
          setCookie(res,result.key);
          reply=result.account;
          break;
        }
        case '/api/logout':
          bridge.logout(cookie(req));setCookie(res,'');reply={ok:true};break;
        case '/api/reset': reply=await security.reset(b,ip);break;
        case '/api/reauth': reply=await security.reauth(cookie(req),b,ip);break;
        case '/api/action': reply=await bridge.action(cookie(req),b);break;
        default: check(false,404,'Unknown endpoint');
      }
      res.end(JSON.stringify(reply));
    } catch(e) {
      res.statusCode=Number.isInteger(e.status)&&e.status>=400&&e.status<500 ? e.status : 503;
      res.end(JSON.stringify(failure(e)));
    }
  });
  const sockets=new WebSocketServer({noServer:true,maxPayload:8192,perMessageDeflate:false});
  server.on('upgrade',(req,socket,head)=>{
    try {
      check('https://'+req.headers.host===origin && sockets.clients.size<24);
      security.limit('upgrade:'+req.socket.remoteAddress,60);
      check((req.url==='/device' && (!req.headers.origin || req.headers.origin==='file://')) || (req.url==='/ws' && req.headers.origin===origin));
      sockets.handleUpgrade(req,socket,head,ws=>{
        ws.on('error',()=>ws.terminate());
        if (req.url==='/device') bridge.attachDevice(ws);
        else bridge.browser(ws,cookie(req)).catch(e=>ws.close(e.status===403?4403:4401));
      });
    } catch {socket.destroy();}
  });
  const timer=setInterval(()=>bridge.tick(),10000);
  timer.unref();
  server.on('close',()=>clearInterval(timer));
  return server;
}
if (require.main===module) {
  const {loadEnv,requireConfig}=require('./config');
  loadEnv();                                         // backend/.env, if present
  const cfg=requireConfig(['server']);               // clear message instead of a stack trace
  const {initializeApp,applicationDefault}=require('firebase-admin/app');
  const {getAuth}=require('firebase-admin/auth');
  const {getDatabase}=require('firebase-admin/database');
  const {createDomain}=require('./domain');
  const app=initializeApp({credential:applicationDefault(),databaseURL:cfg.databaseURL});
  const auth=getAuth(app),db=getDatabase(app);
  const server=createGateway({auth,db,domain:createDomain({auth,db}),origin:cfg.origin,
    apiKey:cfg.apiKey,tls:{cert:fs.readFileSync(cfg.tlsCert),key:fs.readFileSync(cfg.tlsKey)}});
  server.listen(cfg.port);
}
module.exports={createGateway};
