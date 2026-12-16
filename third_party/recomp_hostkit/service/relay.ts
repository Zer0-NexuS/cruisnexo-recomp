import {randomBytes,createHash,createHmac,timingSafeEqual} from 'node:crypto';
import {createSocket} from 'node:dgram';
import {openLeaderboard, validResult} from './leaderboard.mjs';

// A single persistent room owner. No database, game images, remote files,
// executable messages, save states, uploads, or packet/token/IP logs.
const H32=/^[0-9a-f]{32}$/,H64=/^[0-9a-f]{64}$/;
const random=n=>randomBytes(n).toString('hex');
const hash=s=>createHash('sha256').update(s).digest();
const integer=(n,a,b)=>Number.isSafeInteger(n)&&n>=a&&n<=b;
class Failure extends Error{constructor(status,message){super(message);this.status=status;}}
function need(ok,status=400,message='Invalid request'){if(!ok)throw new Failure(status,message);}
function fields(d,keys){need(d&&typeof d==='object'&&!Array.isArray(d)&&Object.keys(d).every(k=>keys.includes(k)));}
function json(text){let depth=0,quoted=false,escaped=false;for(const c of text){if(quoted){if(escaped)escaped=false;else if(c==='\\')escaped=true;else if(c==='"')quoted=false;}else if(c==='"')quoted=true;else if(c==='{'||c==='[')need(++depth<=8);else if(c==='}'||c===']')need(--depth>=0);}try{return JSON.parse(text);}catch{throw new Failure(400,'Invalid JSON');}}
async function body(req,timeoutMs){
 need(req.headers.get('content-type')?.split(';')[0]==='application/json',415,'JSON required');const length=req.headers.get('content-length');need(length===null||(/^\d+$/.test(length)&&Number(length)<=2048),413,'Request too large');
 need(req.body);const reader=req.body.getReader();let timer;
 const consume=async()=>{let size=0,chunks=[];for(;;){const {done,value}=await reader.read();if(done)break;size+=value.length;if(size>2048){await reader.cancel();throw new Failure(413,'Request too large');}chunks.push(value);}const bytes=new Uint8Array(size);let offset=0;for(const chunk of chunks){bytes.set(chunk,offset);offset+=chunk.length;}
  try{return json(new TextDecoder('utf-8',{fatal:true}).decode(bytes));}catch(e){if(e instanceof Failure)throw e;throw new Failure(400,'Invalid JSON');}
 };
 try{return await Promise.race([consume(),new Promise((_,reject)=>{timer=setTimeout(()=>{reject(new Failure(408,'Request timed out'));reader.cancel().catch(()=>{});},timeoutMs);})]);}finally{clearTimeout(timer);}
}
function reply(data,status=200){return Response.json(data,{status,headers:{'cache-control':'no-store','x-content-type-options':'nosniff','strict-transport-security':'max-age=31536000'}});}
function bucket(capacity,perSecond){return {tokens:capacity,capacity,perSecond,last:Date.now()};}
function take(b,count=1){const now=Date.now();b.tokens=Math.min(b.capacity,b.tokens+Math.max(0,now-b.last)*b.perSecond/1000);b.last=now;if(b.tokens<count)return false;b.tokens-=count;return true;}
export function createRelay({port=Number(globalThis.Bun?.env.PORT||34280),hostname=globalThis.Bun?.env.HOST||'127.0.0.1',clock=()=>Date.now(),maxRooms=128,requestTimeoutMs=8000,runtime=globalThis.Bun,udpPort=Number(globalThis.Bun?.env.UDP_PORT||0),publicIPv4=globalThis.Bun?.env.PUBLIC_IPV4||'',trustProxy=globalThis.Bun?.env.TRUST_PROXY==='1',leaderboardPath=globalThis.Bun?.env.LEADERBOARD_PATH||''}={}){
 if(!runtime?.serve)throw new Error('A Bun-compatible server runtime is required');
 const standings=openLeaderboard(leaderboardPath);
 const rooms=new Map(),codes=new Map(),admissions=new Map(),total=bucket(1000,200),traffic=bucket(32768,16384),bandwidth=bucket(8388608,4194304);let pending=0,stopping=false,udp=null,udpReady=false;const registrations=bucket(2048,1024);
 const advertised=/^(?:[0-9]{1,3}\.){3}[0-9]{1,3}$/.test(publicIPv4)&&publicIPv4.split('.').every(v=>Number(v)<=255)&&integer(udpPort,1024,65535)?`${publicIPv4}:${udpPort}`:'';
 function roomCode(){
  const alphabet='23456789ABCDEFGHJKLMNPQRSTUVWXYZ';let code;
  do{code=Array.from(randomBytes(8),b=>alphabet[b&31]).join('');}while(codes.has(code));
  return code;
 }
 function metadata(r){return {id:r.id,name:r.name,game:r.game,delay:r.delay,prediction:r.prediction,playing:r.playing,capacity:r.capacity,...(r.code?{code:r.code}:{}),players:1+[...r.peers.values()].filter(p=>p.role==='player').length,spectators:[...r.peers.values()].filter(p=>p.role==='spectator').length};}
 function profile(data){
  if(data.profile===undefined&&data.tag===undefined)return undefined;
  need(typeof data.profile==='string'&&H64.test(data.profile)&&!/^0+$/.test(data.profile));
  need(typeof data.tag==='string'&&/^[A-Za-z0-9 _-]{1,16}$/.test(data.tag)&&data.tag.trim());
  return {driver:createHash('sha256').update(data.profile).digest('hex').slice(0,32),name:data.tag.trim()};
 }
 function admit(r,slot,role,id=0,identity){const token=random(32),p={id,slot,role,identity,digest:hash(token),expires:clock()+15000,ws:null,packets:bucket(slot===0?8192:1024,slot===0?4096:512),bytes:bucket(slot===0?2097152:262144,slot===0?1048576:131072),controls:bucket(8,2)};r.peers.set(id,p);return {protocol:1,...(udpReady?{udp_broker:advertised}:{}),room:metadata(r),peer:id,seat:slot,token,...(slot===0?{}:{invitation:`RHK:${r.id}:${role==='player'?r.player:r.spectator}`})};}
 function authorize(req,r,id){const v=req.headers.get('authorization');need(typeof v==='string'&&/^Bearer [0-9a-f]{64}$/.test(v),401,'Authorization required');const digest=hash(v.slice(7));const candidates=id===undefined?[...r.peers.values()]:[r.peers.get(id)];const p=candidates.find(p=>p&&timingSafeEqual(p.digest,digest));need(p,401,'Invalid lobby admission');return p;}
 function push(p,data){if(p.ws?.readyState!==1)return;try{p.ws.send(data);}catch{p.ws.close(1011,'Connection interrupted');}}
 function members(r){const text=JSON.stringify({type:'members',peers:[...r.peers.values()].filter(p=>p.ws?.readyState===1).map(p=>({id:p.id,role:p.role,seat:p.slot}))});for(const p of r.peers.values())push(p,text);}
 function remove(r,p){if(!p||rooms.get(r.id)!==r||r.peers.get(p.id)!==p)return;r.peers.delete(p.id);if(r.race&&!r.race.saved)r.race=null;p.ws?.close(1001,'Lobby connection closed');if(p.id===0){rooms.delete(r.id);if(r.code)codes.delete(r.code);for(const other of r.peers.values())other.ws?.close(1001,'Host left');r.peers.clear();}else members(r);}
 function cleanup(){for(const r of rooms.values())for(const p of [...r.peers.values()])if(!p.ws&&p.expires<clock())remove(r,p);for(const [k,b]of admissions)if(Date.now()-b.last>120000)admissions.delete(k);}
 function throttle(req,srv,op,limit){const forwarded=req.headers.get('x-forwarded-for')?.split(',')[0]?.trim();const ip=(trustProxy&&forwarded&&/^[0-9a-fA-F:.]{3,64}$/.test(forwarded)?forwarded:srv.requestIP(req)?.address)||'unknown';const k=createHash('sha256').update(op+':'+ip).digest('hex');let b=admissions.get(k);if(!b){need(admissions.size<4096,429,'Admission busy');admissions.set(k,b=bucket(limit,limit/60));}need(take(b),429,'Please wait before retrying');}
 const server=runtime.serve({port,hostname,idleTimeout:10,maxRequestBodySize:2048,
  async fetch(req,srv){
   let counted=false;try{
    need(!stopping,503,'Service restarting');need(pending<256&&take(total),429,'Service busy');++pending;counted=true;
    need(!req.headers.has('origin'),403,'Browser connections are disabled');let bytes=0,count=0;for(const [k,v]of req.headers){bytes+=k.length+v.length;count++;}need(bytes<=4096&&count<=32,431,'Header limit');
    const url=new URL(req.url);need(url.search===''&&url.pathname.length<160,400,'Unexpected query');
    if(req.method==='GET'&&url.pathname==='/health')return reply({ok:true,protocol:1,direct_discovery:udpReady,leaderboard:standings.enabled});
    if(req.method==='GET'&&url.pathname==='/api/v1/leaderboard'){throttle(req,srv,'leaderboard',120);return reply({protocol:1,enabled:standings.enabled,players:standings.top(),recent:standings.recent()});}
    if(req.method==='GET'&&url.pathname==='/')return reply({service:'Recomp HostKit Online',protocol:1,help:'Use Online Play in the game to create, browse or spectate a lobby.'});cleanup();
    const upgrade=url.pathname.match(/^\/ws\/([0-9a-f]{32})\/(0|[1-9][0-9]{0,4})$/);
    if(upgrade){need(req.method==='GET');const id=Number(upgrade[2]);need(id<=65535);const r=rooms.get(upgrade[1]);need(r,404,'Lobby closed');const p=authorize(req,r,id);need(!p.ws&&!p.upgrading&&p.expires>=clock(),409,'Admission expired or already connected');p.upgrading=true;if(!srv.upgrade(req,{data:{r,p}})){p.upgrading=false;throw new Failure(400,'WebSocket upgrade required');}p.expires=clock()+15000;return;}
    if(url.pathname==='/api/v1/rooms'&&req.method==='GET'){throttle(req,srv,'list',240);return reply({protocol:1,rooms:[...rooms.values()].filter(r=>r.peers.get(0)?.ws?.readyState===1).map(metadata)});}
    if(url.pathname==='/api/v1/rooms'&&req.method==='POST'){
     throttle(req,srv,'create',12);const d=await body(req,requestTimeoutMs);fields(d,['protocol','id','name','game','delay','prediction','player','spectator','capacity','profile','tag']);need(d.protocol===1&&typeof d.id==='string'&&H32.test(d.id)&&typeof d.game==='string'&&H64.test(d.game)&&typeof d.player==='string'&&H64.test(d.player)&&typeof d.spectator==='string'&&H64.test(d.spectator)&&d.player!==d.spectator&&!/^0+$/.test(d.player)&&!/^0+$/.test(d.spectator));need(integer(d.delay,0,6)&&integer(d.prediction,2,12));need(typeof d.name==='string'&&/^[A-Za-z0-9 ._-]{1,24}$/.test(d.name));need(!rooms.has(d.id),409,'Room identifier already used');need(rooms.size<maxRooms,503,'Lobby directory full');
     need(d.capacity===undefined||d.capacity===4);
     const capacity=d.capacity??2,code=capacity===4?roomCode():'';
     const identity=profile(d);delete d.profile;delete d.tag;
     const r={...d,capacity,code,name:d.name.trim()||'PLAYER LOBBY',playing:false,created:clock(),peers:new Map(),used:new Set([0])};rooms.set(r.id,r);if(code)codes.set(code,r);return reply(admit(r,0,'host',0,identity),201);
    }
    const m=url.pathname.match(/^\/api\/v1\/rooms\/([0-9a-f]{32})(?:\/(join))?$/);
    const invite=url.pathname.match(/^\/api\/v1\/invites\/([23456789ABCDEFGHJKLMNPQRSTUVWXYZ]{8})$/);
    need(m||invite,404,'Unknown operation');const r=invite?codes.get(invite[1]):rooms.get(m[1]);need(r,404,'Lobby is no longer available');
    if((invite||m[2]==='join')&&req.method==='POST'){
     throttle(req,srv,'join',120);const d=await body(req,requestTimeoutMs);fields(d,['protocol','game','role','profile','tag']);need(d.protocol===1&&typeof d.game==='string'&&H64.test(d.game)&&['player','spectator'].includes(d.role));need(d.game===r.game,409,'Game version or build does not match');need(r.peers.get(0)?.ws?.readyState===1,404,'Host is not connected');need(d.role!=='player'||!r.playing,409,'Match already started');
     need(r.capacity===2||d.role==='player',409,'Cabinet lobbies only admit players');
     const identity=profile(d);need(!identity||![...r.peers.values()].some(p=>p.identity?.driver===identity.driver),409,'That player profile is already in this lobby');
     const occupied=new Set([...r.peers.values()].map(p=>p.slot));
     let slot=d.role==='player'?1:2;const limit=d.role==='player'?r.capacity:10;
     while(slot<limit&&occupied.has(slot))++slot;
     need(slot<limit,409,d.role==='player'?'Lobby is full':'Spectator seats full');
     need(r.used.size<32768,503,'Please recreate this lobby');let id;do{id=randomBytes(2).readUInt16LE();}while(r.used.has(id));r.used.add(id);return reply(admit(r,slot,d.role,id,identity),201);
    }
    need(m,405,'Unsupported operation');
    const p=authorize(req,r);if(req.method==='DELETE'&&!m[2]){remove(r,p);return reply({ok:true});}throw new Failure(405,'Unsupported operation');
   }catch(e){return reply({error:e instanceof Failure?e.message:'Service temporarily unavailable'},e instanceof Failure?e.status:503);}finally{if(counted)--pending;}
  },
  websocket:{maxPayloadLength:514,backpressureLimit:262144,closeOnBackpressureLimit:true,perMessageDeflate:false,idleTimeout:30,sendPings:true,
   open(ws){const {r,p}=ws.data;if(rooms.get(r.id)!==r||r.peers.get(p.id)!==p||p.ws){ws.close(1008,'Admission expired');return;}p.ws=ws;members(r);},
   close(ws){const {r,p}=ws.data;remove(r,p);},
   message(ws,data){const {r,p}=ws.data;try{
    const binary=typeof data!=='string';const length=binary?data.byteLength:Buffer.byteLength(data);need(take(traffic)&&take(bandwidth,length)&&take(p.packets)&&take(p.bytes,length),429);need(rooms.get(r.id)===r&&r.peers.get(p.id)===p,410);
    if(!binary){
     need(length<=128&&take(p.controls),403);const d=json(data);
     if(Object.hasOwn(d,'playing')){
      fields(d,['playing','roster']);need(p.slot===0&&typeof d.playing==='boolean',403);
      if(r.capacity===4&&d.playing){
       const members=[...r.peers.values()];const mask=members.reduce((m,entry)=>m|(1<<entry.slot),0);
       if(!r.playing){
        if(members.length<2||mask!==d.roster||!members.every(entry=>entry.ws?.readyState===1)){
         push(p,JSON.stringify({type:'start_failed'}));return;
        }
        r.race={members:new Map(members.map(entry=>[entry.id,entry.identity])),results:new Map(),started:clock()};
       }
       push(p,JSON.stringify({type:'start_locked'}));
      }
      if(r.capacity===4&&r.playing&&!d.playing)return;
      r.playing=d.playing;return;
     }
     fields(d,['result']);need(r.capacity===4&&validResult(d.result),403);
     if(!standings.enabled||!r.race?.members.has(p.id)){push(p,JSON.stringify({type:'result_failed'}));return;}
     const race=r.race,elapsed=clock()-race.started;
     if(elapsed<10000||elapsed<d.result.time*10-2000||elapsed>1800000){push(p,JSON.stringify({type:'result_failed'}));return;}
     if(race.saved||race.results.has(p.id))return;
     race.results.set(p.id,d.result);
     if(race.results.size===race.members.size){
      let type='result_failed';
      try{
       const results=[...race.members].map(([id,identity])=>({...identity,result:race.results.get(id)}));
       standings.write({id:r.id,results});race.saved=true;type='result_saved';
      }catch{/* A conflicting result or unavailable storage never alters standings. */}
      for(const member of r.peers.values())push(member,JSON.stringify({type}));
     }return;
    }
    need(length>=34&&length<=514);const wire=Buffer.from(data),to=wire.readUInt16LE(0),packet=wire.subarray(2);
    need(packet.subarray(0,4).toString('ascii')==='RHK1'&&packet[4]===1&&packet[5]>=1&&packet[5]<=3&&!packet[6]&&!packet[7]);
    const kind=packet[5];if(kind!==3)need(packet.subarray(8,24).toString('hex')===r.id);
    if(kind!==3)need(packet.length===192);else need(packet.length>=48);
    if(kind===1)need(packet[32]===(p.role==='spectator'?2:1),403);
    const dest=r.peers.get(to);
    if(r.capacity===2){
     need(p.slot===0?to!==0:to===0,403);
     need(p.slot===0?[2,3].includes(kind):[1,3].includes(kind),403);
    }else{
     need(to!==p.id,403);if(!dest?.ws)return;
     need(kind===3||(kind===1?p.slot>dest.slot:p.slot<dest.slot),403);
    }
    if(!dest?.ws)return;wire.writeUInt16LE(p.id,0);push(dest,wire);
   }catch{ws.close(1008,'Invalid game packet');}},
  },
 });
 // UDP carries only authenticated endpoint registration, never relayed traffic.
 // There is no UDP response, avoiding reflection/amplification. Candidate
 // addresses are delivered to the two admitted players through TLS WebSockets.
 if(advertised){udp=createSocket('udp4');udp.on('listening',()=>{udpReady=true;});
  udp.on('error',()=>{udpReady=false;});
  udp.on('message',(data,from)=>{try{
   if(stopping||!take(registrations)||data.length!==62||data.subarray(0,4).toString('ascii')!=='CEXU')return;
   const r=rooms.get(data.subarray(4,20).toString('hex')),id=data.readUInt16LE(20),p=r?.peers.get(id);
   if(!p||p.role==='spectator'||p.ws?.readyState!==1)return;
   if(!p.registrations)p.registrations=bucket(8,2);if(!take(p.registrations))return;
   const stamp=data.readBigUInt64LE(22);if(stamp>BigInt(Number.MAX_SAFE_INTEGER))return;
   const time=Number(stamp);if(Math.abs(clock()-time)>15000||time<=(p.lastRegistration||0))return;
   const mac=createHmac('sha256',p.digest).update(data.subarray(0,30)).digest();
   if(!timingSafeEqual(mac,data.subarray(30)))return;
   p.lastRegistration=time;const endpoint=`${from.address}:${from.port}`;if(endpoint===p.udpEndpoint)return;p.udpEndpoint=endpoint;
   for(const other of r.peers.values())if(other!==p&&other.role!=='spectator'&&other.udpEndpoint){
    push(other,JSON.stringify({type:'direct',peer:p.id,endpoint:p.udpEndpoint}));
    push(p,JSON.stringify({type:'direct',peer:other.id,endpoint:other.udpEndpoint}));
   }
  }catch{/* Drop malformed, stale and unauthenticated datagrams silently. */}});
  udp.bind(udpPort,hostname);
 }
 return {server,rooms,udp,async close(){stopping=true;udpReady=false;if(udp){await new Promise(resolve=>{try{udp.close(resolve);}catch{resolve();}});}for(const r of [...rooms.values()])remove(r,r.peers.get(0));await server.stop(true);}};
}
if(import.meta.main){const service=createRelay();console.log('Recomp HostKit directory/relay ready');for(const signal of ['SIGTERM','SIGINT'])process.once(signal,()=>{service.close().then(()=>process.exit(0));});}
