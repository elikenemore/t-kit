#pragma once
// The page guests see. It only ever puts text from others on the screen as text, never as HTML.
static const char PAGE[] = R"HTML(<!DOCTYPE html><html lang="en"><head><meta charset="utf-8"><meta name="viewport" content="width=device-width,initial-scale=1"><title>T-Kit</title><style>
*{box-sizing:border-box}[hidden]{display:none!important}
body{margin:0;background:#0a0e16;color:#e8edf7;font:17px/1.45 system-ui,sans-serif;min-height:100vh}
main{max-width:520px;margin:0 auto;padding:18px 16px 40px}
header{display:flex;align-items:center;gap:10px;padding:14px 16px;background:#121826;border-bottom:1px solid #1f2a3d;position:sticky;top:0;z-index:2}
header b{flex:1;font-size:19px;overflow:hidden;text-overflow:ellipsis;white-space:nowrap}
#who{border:0;border-radius:99px;padding:6px 14px;font:600 15px system-ui;color:#0a0e16;max-width:45%;overflow:hidden;text-overflow:ellipsis;white-space:nowrap}
h1{font-size:28px;line-height:1.2;margin:12px 0 8px}h2{font-size:21px;margin:8px 0 14px}p{margin:8px 0;white-space:pre-wrap;overflow-wrap:anywhere}
.dim{color:#8b98b3;font-size:15px}
input,textarea{width:100%;background:#121826;color:inherit;border:1px solid #2b3850;border-radius:12px;padding:12px 14px;font:inherit;margin:6px 0}
textarea{min-height:92px;resize:vertical}input:focus,textarea:focus{outline:2px solid #2dd4bf;border-color:transparent}
.go{width:100%;border:0;border-radius:12px;padding:14px;font:700 17px system-ui;background:#2dd4bf;color:#06201c;margin:6px 0}.go:disabled{opacity:.45}
.card{background:#121826;border-radius:12px;border-left:5px solid #2dd4bf;padding:10px 14px;margin:12px 0}.card b{font-size:14px}.card p{margin:4px 0 0}
.row{display:flex;gap:10px;margin-top:8px}.row button{flex:1;background:#1f2a3d;color:inherit;border:0;border-radius:9px;padding:9px;font:600 15px system-ui}
#push{display:block;width:min(74vw,320px);height:min(74vw,320px);margin:24px auto;border-radius:50%;border:0;font:800 34px system-ui;color:#0a0e16;user-select:none;-webkit-user-select:none;touch-action:manipulation;box-shadow:0 14px 0 rgba(0,0,0,.45);transition:transform .06s,filter .2s}
#push:active{transform:translateY(8px)}#push.dull{filter:saturate(.35) brightness(.55)}#push.glow{box-shadow:0 14px 0 rgba(0,0,0,.45),0 0 60px 8px var(--c)}
#say{text-align:center;font-size:21px;font-weight:700;min-height:32px}
.score{display:flex;justify-content:space-between;padding:8px 14px;border-radius:9px;background:#121826;margin:6px 0}
.opt{position:relative;display:flex;justify-content:space-between;width:100%;text-align:left;background:#121826;color:inherit;border:2px solid #1f2a3d;border-radius:12px;padding:15px;font:600 18px system-ui;margin:10px 0;overflow:hidden}
.opt i{position:absolute;left:0;top:0;bottom:0;opacity:.35;transition:width .5s}.opt span{position:relative}.opt.mine{border-color:#e8edf7}
#msg{position:fixed;left:16px;right:16px;bottom:16px;background:#e8edf7;color:#0a0e16;border-radius:12px;padding:12px 16px;text-align:center;font-weight:600}
#off{background:#7c2d12;padding:8px 16px;text-align:center;font-size:15px}
</style></head><body><header><b id="top">T-Kit</b><button id="who" hidden></button></header><div id="off" hidden>Not connected. Is your phone still on this Wi-Fi?</div><main>
<section id="hi" hidden><h1>Hello!</h1><p>What should we call you?</p><input id="name" maxlength="16" placeholder="Your name" autocomplete="off"><button class="go" id="join">Come in</button><p class="dim">Your name is only shown to people on this Wi-Fi. This Wi-Fi has no internet: if your phone asks, choose to stay connected.</p></section>
<section id="a0" hidden><h1 id="title"></h1><p id="hello"></p><p class="dim">Keep this page open. What happens next shows up here by itself.</p></section>
<section id="a1" hidden><h2>Message board</h2><textarea id="note" maxlength="200" placeholder="Write something nice"></textarea><button class="go" id="send">Put it on the board</button><div id="notes"></div></section>
<section id="a2" hidden><button id="push">BUZZ</button><div id="say"></div><div id="scores"></div></section>
<section id="a3" hidden><h2 id="q"></h2><div id="opts"></div><p class="dim" id="count"></p></section>
<section id="a4" hidden><h2>Text drop</h2><p class="dim">A link, an address, a recipe: whatever you leave here, everyone on this Wi-Fi can read.</p><textarea id="text" maxlength="2000" placeholder="Paste or type"></textarea><button class="go" id="drop">Drop it</button><div id="texts"></div></section>
</main><div id="msg" hidden></div><script>
const $=i=>document.getElementById(i),C=['#38bdf8','#fb7185','#fbbf24','#4ade80','#a78bfa','#fb923c','#2dd4bf','#f472b6'],el=(t,c,x)=>{const e=document.createElement(t);if(c)e.className=c;if(x!==undefined)e.textContent=x;return e};
let id,mine='',v=-1,s,timer,busy=0;
const keep=(k,x)=>{try{if(x!==undefined)localStorage[k]=x;return localStorage[k]||''}catch(e){return ''}};
id=keep('id');if(!/^[a-z0-9]{8,16}$/.test(id)){id='';while(id.length<12)id+=(Math.random()*36|0).toString(36);keep('id',id)}
mine=keep('name');
function msg(t){$('msg').textContent=t;$('msg').hidden=false;clearTimeout(timer);timer=setTimeout(()=>$('msg').hidden=true,2600)}
async function api(p,b){const r=await fetch(p,b?{method:'POST',headers:{'Content-Type':'application/json'},body:JSON.stringify({id,...b})}:{cache:'no-store'});const j=await r.json();if(!r.ok)throw j.error||'That did not work';return j}
async function post(p,b){try{const j=await api(p,b);look();return j}catch(e){msg(typeof e=='string'?e:'Not connected');return null}}
async function look(){if(busy)return;busy=1;try{const n=await api('/s?v='+v+'&id='+id);$('off').hidden=true;if(n.a!==undefined){s=n;v=n.v;if(!s.me&&mine){busy=0;v=-1;const m=mine;mine='';await post('/name',{name:m});mine=m;return}show()}}catch(e){$('off').hidden=false}busy=0}
function show(){const me=s.me;$('top').textContent=s.t||'T-Kit';$('hi').hidden=!!me;$('who').hidden=!me;if(me){$('who').textContent=me.n;$('who').style.background=C[me.c]}
for(let i=0;i<5;i++)$('a'+i).hidden=!me||s.a!=i;if(!me)return;
if(s.a==0){$('title').textContent=s.t;$('hello').textContent=s.w}
if(s.a==1){$('notes').replaceChildren(...s.notes.slice().reverse().map(n=>{const c=el('div','card');c.style.borderColor=C[n.c];const b=el('b','',n.n);b.style.color=C[n.c];c.append(b,el('p','',n.t));return c}));if(!s.notes.length)$('notes').append(el('p','dim','Nothing here yet. Be the first.'))}
if(s.a==2){const b=s.b,p=$('push');p.style.background=C[me.c];p.style.setProperty('--c',C[me.c]);p.className=b.s==1&&!b.out&&!b.me||b.me==1?'glow':'dull';p.textContent=b.me==1?'YOU!':'BUZZ';
$('say').textContent=b.me==1?'You were first!':b.me?'Number '+b.me+', '+(b.ms/1000).toFixed(2)+' s later':b.out?'Not this round':b.s==1?'Go! Who is first?':b.s==2?b.who+' was first':'Get ready...';
$('scores').replaceChildren(...b.sc.map(x=>{const r=el('div','score');const n=el('b','',x.n);n.style.color=C[x.c];r.append(n,el('b','',x.s));return r}))}
if(s.a==3){const p=s.p,all=p.c.reduce((a,b)=>a+b,0);$('q').textContent=p.q||'No question yet';$('opts').replaceChildren(...p.o.map((o,i)=>{const b=el('button','opt'+(p.me==i?' mine':'')),f=el('i');f.style.background=C[i];f.style.width=p.me<0||!all?0:100*p.c[i]/all+'%';b.append(f,el('span','',o),el('span','',p.me<0?'':p.c[i]));b.onclick=()=>post('/vote',{o:i});return b}));$('count').textContent=p.me<0?'Tap your answer.':all+(all==1?' vote':' votes')+' so far. Tap another answer to change yours.'}
if(s.a==4){$('texts').replaceChildren(...s.d.map(t=>{const c=el('div','card'),r=el('div','row'),a=el('button','','Copy'),b=el('button','','Save'),p=el('p','',t.t);c.append(el('b','',t.n),p,r);r.append(a,b);const get=()=>fetch('/t/'+t.i).then(r=>r.text());
a.onclick=async()=>{const x=el('textarea');x.value=t.m?await get():t.t;document.body.append(x);x.select();document.execCommand('copy');x.remove();msg('Copied')};b.onclick=()=>location.href='/t/'+t.i+'?save';return c}).reverse());if(!s.d.length)$('texts').append(el('p','dim','Nothing here yet.'))}}
$('join').onclick=async()=>{const n=$('name').value.trim();if(!n)return msg('Type a name first');if(await post('/name',{name:n})){mine=n;keep('name',n);v=-1;look()}};
$('who').onclick=()=>{$('name').value=s.me.n;$('hi').hidden=false;$('name').focus()};
$('send').onclick=async()=>{const t=$('note').value.trim();if(t&&await post('/note',{t}))$('note').value=''};
$('drop').onclick=async()=>{const t=$('text').value;if(t.trim()&&await post('/drop',{t})){$('text').value='';msg('Everyone can see it now')}};
$('push').addEventListener('pointerdown',async e=>{e.preventDefault();if(navigator.vibrate)navigator.vibrate(40);const r=await post('/buzz',{});if(r&&r.early)msg('Too early!')});
$('push').addEventListener('contextmenu',e=>e.preventDefault());
(async function loop(){await look();setTimeout(loop,document.hidden?3000:s&&s.a==2?300:1000)})();
</script></body></html>)HTML";
