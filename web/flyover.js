// The phone's side of Flyover: the sound as a landscape of light, the curve of each plane in it, and a map with the answer.
// The device listens and gives the raw levels ("flyover columns"); everything drawn is made here. flyover-core.js holds the
// device's own search as WebAssembly: a worker runs it finer than the device can and sends the answer back.
// Used by index.html: TKitFlyover.open(element, { send, data, on, toast, closed }) and .close()
window.TKitFlyover = (() => {
const BINS = 576, COLS = 960, RING = 1024, DF = .9765625, BIN0 = 40, COL_S = .25, PAD = .07
const ACCENT = '#74e6f2', GOOD = '#4ade80', WARN = '#fbbf24'
let US = /^en-US/i.test(navigator.language || '') // feet and miles: as the T-Embed is set, once it has answered
const CALM = matchMedia('(prefers-reduced-motion: reduce)')
const esc = s => String(s ?? '').replace(/[&<>"']/g, c => `&#${c.charCodeAt()};`)
const OUT = site => `<a href="https://${site}" target="_blank" rel="noreferrer">${site}</a>`
const clamp = (v, a, b) => v < a ? a : v > b ? b : v, mix = (a, b, k) => a + (b - a) * k
const ease = (v, to, dt, s) => CALM.matches ? to : mix(v, to, 1 - Math.exp(-dt / s))
const two = v => { const p = 10 ** Math.max(0, Math.floor(Math.log10(Math.max(v, 1))) - 1); return Math.ceil(v / p) * p }
const long = m => US ? (m < 480 ? `${two(m * 3.281)} ft` : `${(m / 1609.3).toFixed(m < 16000 ? 1 : 0)} mi`) : m < 1000 ? `${two(m)} m` : `${(m / 1000).toFixed(m < 1e4 ? 1 : 0)} km`
const speed = v => US ? `${Math.round(v * 2.237 / 5) * 5} mph` : `${Math.round(v * 3.6 / 10) * 10} km/h`
const ago = s => s < 50 ? `${Math.max(0, Math.round(s / 5) * 5)} s ago` : `${Math.round(s / 60) || 1} min ago`
const PATHS = { back: 'M15 5l-7 7 7 7', ask: 'M9 9.3a3 3 0 1 1 4.2 2.8c-.8.4-1.2.9-1.2 1.9M12 17v.01M12 21a9 9 0 1 0 0-18 9 9 0 0 0 0 18z', plane: 'M12 3c1 0 1.4 1.4 1.4 3v3.2l7 4.3v1.9l-7-2v4l2 1.6V20.5L12 19.5l-3.4 1V19l2-1.6v-4l-7 2v-1.9l7-4.3V6c0-1.6.4-3 1.4-3z', pin: 'M12 21c4-4.6 6.5-7.7 6.5-11a6.5 6.5 0 0 0-13 0c0 3.3 2.5 6.4 6.5 11zM12 12.3a2.3 2.3 0 1 0 0-4.6 2.3 2.3 0 0 0 0 4.6z', car: 'M4 16v-3.5l2-5h12l2 5V16zM4 12.5h16M7 16v2M17 16v2', close: 'M6 6l12 12M18 6L6 18', right: 'M9 5l7 7-7 7' }
const icon = n => `<svg class="i" viewBox="0 0 24 24" aria-hidden="true"><path d="${PATHS[n]}"/></svg>`

// The falling pitch of a straight pass, the same sums as sCurve() in flyover_core.h: ln of heard over true pitch, s seconds after the true pitch is heard
const fall = (s, mach, tau) => {
  const b = 1 - mach * mach, t = s + mach * tau, u = (t - mach * Math.sqrt(t * t + b * tau * tau)) / b
  return -Math.log(1 + mach * u / Math.sqrt(tau * tau + u * u))
}
const pitch = (p, s) => p.hz * Math.exp(fall(s, p.mach, p.tau) + (p.drift || 0) * s / 60)

// From the dark of the page to white heat. Each step is lighter than the one before, so it reads without colour too
const STOPS = [[0, 7, 8, 15], [.1, 13, 13, 38], [.28, 48, 24, 112], [.46, 122, 38, 168], [.62, 214, 60, 142], [.77, 255, 120, 92], [.9, 255, 200, 110], [1, 255, 249, 224]]
const PAL = new Uint8Array(1024)
for (let i = 0; i < 256; i++) {
  const v = i / 255, k = STOPS.findIndex(s => s[0] >= v) || 1, a = STOPS[k - 1], b = STOPS[k], f = (v - a[0]) / (b[0] - a[0])
  for (let c = 1; c < 4; c++) PAL[i * 4 + c - 1] = mix(a[c], b[c], f)
  PAL[i * 4 + 3] = 255
}

const CSS = `
.fly{--c:${ACCENT};position:absolute;inset:0;background:#07080f;color:var(--text);overflow:auto;overscroll-behavior:contain;display:flex;flex-direction:column;padding:0 env(safe-area-inset-right) 0 env(safe-area-inset-left);scrollbar-width:thin;scrollbar-color:var(--line) transparent}
.fly>header{position:sticky;top:0;z-index:5;padding:calc(6px + env(safe-area-inset-top)) 6px 6px;background:#07080f}
.fly>header b{flex:1}
.fly .tap{width:44px;height:44px;display:grid;place-items:center;border-radius:12px;color:var(--text);flex:none}
.fly .tap:active{background:var(--panel2)}
.fly .dot{background:var(--dim)}.fly .dot.on{background:var(--good)}.fly .dot.demo{background:var(--warn)}
.fly .sky{position:relative;height:clamp(300px,47dvh,520px);flex:none;touch-action:pan-y;user-select:none;-webkit-user-select:none;overflow:hidden;margin-top:-12px}
.fly .sky canvas{position:absolute;inset:0;width:100%;height:100%;display:block}
.fly .tags{position:absolute;inset:0;pointer-events:none;overflow:hidden;font-size:.72rem;color:#b3bcd0;font-variant-numeric:tabular-nums;text-shadow:0 0 4px #07080f,0 0 4px #07080f}
.fly .tags span{position:absolute;left:0;top:0;white-space:nowrap;will-change:transform}
.fly .tags .who{color:#fff;background:#0b1a22d9;border:1px solid #74e6f266;border-radius:9px;padding:2px 8px;font-size:.78rem;font-weight:600;text-shadow:none}
.fly .tags .read{color:#fff;background:#141824e6;border-radius:8px;padding:3px 8px;text-shadow:none}
.fly .tools{position:absolute;left:12px;right:12px;top:14px;display:flex;justify-content:space-between;pointer-events:none}
.fly .tools .seg{pointer-events:auto;margin:0;background:#141824cc;padding:3px;border-radius:11px;gap:2px}
.fly .tools .seg button,.fly .map .seg button{min-width:44px;padding:7px 10px;font-size:.84rem;line-height:1.2;flex:none}
.fly .tools .seg button.on,.fly .map .seg button.on{background:#2a3146}
.fly .calm{position:absolute;left:0;right:0;top:72px;text-align:center;padding:0 40px;pointer-events:none;color:var(--dim);font-size:.92rem}
.fly .info{padding:14px 16px 20px;display:flex;flex-direction:column;gap:14px;flex:1 0 auto}.fly .info>*{flex:none}
.fly .say{display:grid;gap:4px;min-height:86px}
.fly .say h2{margin:0;font-size:1.72rem;line-height:1.16;font-weight:720;letter-spacing:-.015em;text-wrap:balance}
.fly .say p{font-size:.98rem}
.fly .say p b{color:var(--text);font-weight:650}
.fly .how-sure{display:flex;align-items:center;gap:8px;font-size:.88rem;color:var(--text);margin-bottom:3px}
.fly .how-sure i{width:9px;height:9px;border-radius:50%;background:var(--k,var(--dim));box-shadow:0 0 10px var(--k,transparent)}
.fly .work{height:3px;border-radius:2px;background:var(--panel2);overflow:hidden;margin-top:9px;opacity:0;transition:opacity .3s}
.fly .work.on{opacity:1}
.fly .work i{display:block;height:100%;width:0;background:var(--c);border-radius:2px;transition:width .25s}
.fly .map{position:relative;border-radius:18px;overflow:hidden;background:#0a0d16;aspect-ratio:1/.86;border:1px solid #1b2133}
.fly .map canvas{position:absolute;inset:0;width:100%;height:100%;display:block}
.fly .map .seg{position:absolute;left:10px;top:10px;margin:0;background:#141824cc;padding:3px;border-radius:11px;gap:2px}
.fly .map .none{position:absolute;inset:0;display:grid;place-content:center;justify-items:center;gap:12px;text-align:center;padding:24px;background:#0a0d16b8}
.fly .pair{display:flex;gap:8px}.fly .pair>*{flex:1;min-width:0;text-decoration:none;color:var(--text)}
.fly .list svg.s{width:52px;height:30px;flex:none;overflow:visible}
.fly .list svg.i{color:var(--c)}
.fly .list .when{white-space:nowrap}
.fly .quiet{font-size:.86rem;color:var(--dim)}
.fly>footer{position:sticky;bottom:0;z-index:5;display:flex;gap:8px;padding:12px 16px calc(12px + env(safe-area-inset-bottom));background:linear-gradient(#07080f00,#07080f 26%)}
.fly>footer .btn{flex:1}.fly>footer .main{flex:1.7}
.fly .btn.main{color:#04181b}
.fly .veil{position:fixed;inset:0;z-index:9;background:#04050ab3;display:grid;align-items:end;justify-items:center}
.fly .card{background:var(--panel);border-radius:22px 22px 0 0;width:100%;max-width:520px;max-height:88dvh;overflow:auto;padding:18px 18px calc(20px + env(safe-area-inset-bottom));display:grid;gap:12px}
.fly .card h2{margin:0;display:flex;align-items:center;justify-content:space-between;font-size:1.2rem}
.fly .card .list{background:var(--panel2)}
.fly .card input{background:var(--bg)}
.fly .card .chips{margin:0}
.fly .card .chips button{background:var(--panel2)}
.fly .card canvas{width:100%;aspect-ratio:16/10;border-radius:14px;background:#07080f;display:block}
.fly .card ol{padding-left:1.2em;display:grid;gap:7px;color:var(--text)}
.fly .card ol::marker{color:var(--c)}
@media(prefers-reduced-motion:no-preference){.fly .card{animation:flyup .28s cubic-bezier(.2,.8,.2,1)}@keyframes flyup{from{transform:translateY(40px);opacity:0}}}
@media(min-width:920px){
.fly{display:grid;grid-template:auto minmax(0,1fr) auto/minmax(0,1fr) 408px;overflow:hidden}
.fly>header{grid-area:1/1/2/3;padding:10px 14px;background:none}
.fly .sky{grid-area:2/1/4/2;height:auto;margin:0 0 0 14px;border-radius:18px 18px 0 0}
.fly .info{grid-area:2/2;overflow:auto;padding:4px 20px 20px;scrollbar-width:thin;scrollbar-color:var(--line) transparent}
.fly>footer{grid-area:3/2;padding:12px 20px 20px}
.fly .veil{align-items:center}.fly .card{border-radius:22px}
.fly .tools{top:16px;left:16px;right:16px}
}`

// ------------------------------------------------ the landscape of sound, on the graphics chip
// One net of points for both views: seen straight from above it is a flat picture, tilted it is a landscape. x = time, y = pitch, height = loudness.
const LOOK = `
uniform sampler2D L,F,H;uniform float head,span,lo,hi,k;uniform mat4 M;
float lev(vec2 p,float d){return textureLod(L,(p+.5)/vec2(${BINS}.,${RING}.),d).r*255.;}
float shade(float l,float b){return clamp((l-texture(F,vec2((b+.5)/${BINS}.,.5)).r*255.-6.)*.0185,0.,1.);}
float colOf(float x){return head-(${(1 - 2 * PAD).toFixed(3)}-x)*span*.5;}
float xOf(float c){return ${(1 - 2 * PAD).toFixed(3)}-(head-c)*2./span;}
float tail(float c){return c>head?exp((head-c)/span*46.):smoothstep(lo-2.,lo+10.,c);}
float hill(float b,float c){return textureLod(H,(vec2(b,c)+.5)/vec2(${BINS}.,${RING}.),0.).r*255.;}
float high(float b,float c){float m=min(c,head),l=hill(b,m)*.28+(hill(b,m-3.)+hill(b,min(m+3.,head)))*.22+(hill(b,m-6.)+hill(b,min(m+6.,head)))*.14,s=clamp(shade(l-7.,b)*1.75,0.,1.);return s*s*(1.7-.7*s)*tail(c);}`
const NET = [240, 230]
const VERT = `#version 300 es
precision highp float;layout(location=0) in vec2 g;out vec2 uv;out vec2 hi3;${LOOK}
void main(){float s=span/${NET[0] - 18}.,c=(floor(head/s)+17.-g.x)*s,x=clamp(xOf(c),-1.,1.);c=colOf(x);
float b=g.y*${BINS - 1}.;uv=vec2(b,c);hi3=vec2(0.,1.);
if(k>.001){float r=span*.012;hi3=vec2(high(b,c),clamp(1.+(high(b,c+r)-high(b,c-r))*1.5-(high(b+6.,c)-high(b-6.,c))*.8,.45,1.7));}
gl_Position=M*vec4(x,g.y*2.-1.,hi3.x,1.);}`
const FRAG = `#version 300 es
precision highp float;in vec2 uv;in vec2 hi3;out vec4 o;uniform sampler2D P;${LOOK}
float soft(vec2 p){vec2 i=floor(p),f=p-i,a=f*f,b=a*f,w0=(1.-3.*f+3.*a-b)/6.,w1=(4.-6.*a+3.*b)/6.,w3=b/6.,w2=1.-w0-w1-w3,g0=w0+w1,g1=w2+w3,h0=i-1.+w1/g0,h1=i+1.+w3/g1;
return g0.y*(g0.x*lev(vec2(h0.x,h0.y),0.)+g1.x*lev(vec2(h1.x,h0.y),0.))+g1.y*(g0.x*lev(vec2(h0.x,h1.y),0.)+g1.x*lev(vec2(h1.x,h1.y),0.));}
void main(){float b=uv.x,c=min(uv.y,head),t=tail(uv.y);
float s=shade(soft(vec2(b,c)),b),g=shade(lev(vec2(b,c),2.6),b),w=shade(lev(vec2(b,c),4.),b);
float v=(pow(s,1.1)*.84+g*.62)*t;
v=mix(v,max(v*.9,hi3.x*.6+v*.35),k);
vec3 q=texture(P,vec2(clamp(v,0.,1.)*.996+.002,.5)).rgb;
q+=(vec3(.4,.12,.62)*w*1.7+vec3(.8,.24,.32)*g*g*1.5)*t;
q*=mix(1.,hi3.y,k);
float hz=(b+${BIN0}.)*${DF},r=abs(fract(hz/100.+.5)-.5)*100.,m=(uv.y-head)*${COL_S}/30.,n=abs(fract(m+.5)-.5)*30.;
q+=vec3(.13,.16,.25)*(smoothstep(1.5*fwidth(hz),0.,r)+smoothstep(1.5*fwidth(uv.y)*${COL_S},0.,n))*.55*step(uv.y,head+1.);
float l=(uv.y-head)/fwidth(uv.y);q+=vec3(.3,.6,.7)*exp(-l*l*.5)*.35*step(1.,hi);
o=vec4(q,1.);}`
// The curve of a pass: a ribbon of light a few pixels wide that lies on the landscape
const VERT2 = `#version 300 es
precision highp float;layout(location=0) in vec4 a;layout(location=1) in vec3 b;uniform float at,thick;uniform vec2 size;out vec3 v;${LOOK}
vec4 put(vec2 p,float z){return M*vec4(xOf(p.x),p.y/${BINS - 1}.*2.-1.,z,1.);}
void main(){vec2 p=vec2(at+a.x,a.y);float z=0.,y=0.;if(k>.001){for(int i=-6;i<=6;i++){float w=7.-abs(float(i)),t=high(p.y+a.w*float(i),p.x+a.z*float(i));z+=t*w;y+=t*(w-1.)*sign(float(i))*.1;}z=z/49.+.035;y=y/12.;}
vec4 q=put(p,z),r=put(p+a.zw,z+y);vec2 d=(r.xy/r.w-q.xy/q.w)*size;d=d/max(length(d),1e-4);
gl_Position=q;gl_Position.xy+=vec2(-d.y,d.x)*b.x*thick/size*q.w;gl_Position.z-=.05*k;v=vec3(b.x,b.y,b.z*smoothstep(-1.02,-.9,xOf(p.x)));}`
const FRAG2 = `#version 300 es
precision highp float;in vec3 v;out vec4 o;uniform float shown,spark,power;
void main(){float d=abs(v.x),h=v.y-spark,n=v.y-shown;if(n>0.)discard;
float line=smoothstep(.2,.06,d),halo=exp(-d*d*9.)*(1.-d),s=exp(-h*h*900.),e=exp(n*26.)*step(shown,.999);
vec3 q=vec3(.45,.95,1.)*(line*.85+halo*.34)+vec3(.9,1.,1.)*(s+e)*(line+halo*.8);
o=vec4(q*v.z*power*smoothstep(0.,.05,v.y)*smoothstep(1.,.95,v.y),0.);}`

function glView(canvas) {
  const gl = canvas.getContext('webgl2', { antialias: true, alpha: false, powerPreference: 'low-power' })
  if (!gl) return null
  const build = (v, f) => {
    const p = gl.createProgram()
    for (const [t, s] of [[gl.VERTEX_SHADER, v], [gl.FRAGMENT_SHADER, f]]) { const h = gl.createShader(t); gl.shaderSource(h, s); gl.compileShader(h); gl.attachShader(p, h) }
    gl.linkProgram(p)
    if (!gl.getProgramParameter(p, gl.LINK_STATUS)) throw Error(gl.getProgramInfoLog(p) || gl.getShaderInfoLog(gl.getAttachedShaders(p)[0]))
    return { p, at: new Proxy({}, { get: (o, n) => n in o ? o[n] : o[n] = gl.getUniformLocation(p, n) }) }
  }
  let land, line
  try { land = build(VERT, FRAG); line = build(VERT2, FRAG2) } catch (e) { console.warn('Flyover:', e.message); return null }
  const texture = (unit, w, h, inside, format, mip, wrap, bytes) => {
    gl.activeTexture(gl.TEXTURE0 + unit)
    gl.bindTexture(gl.TEXTURE_2D, gl.createTexture())
    gl.texImage2D(gl.TEXTURE_2D, 0, inside, w, h, 0, format, gl.UNSIGNED_BYTE, bytes || null)
    gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_MIN_FILTER, mip ? gl.LINEAR_MIPMAP_LINEAR : gl.LINEAR)
    gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_MAG_FILTER, gl.LINEAR)
    gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_WRAP_S, gl.CLAMP_TO_EDGE)
    gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_WRAP_T, wrap)
    if (mip) gl.generateMipmap(gl.TEXTURE_2D)
  }
  gl.pixelStorei(gl.UNPACK_ALIGNMENT, 1)
  texture(0, BINS, RING, gl.R8, gl.RED, true, gl.REPEAT, new Uint8Array(BINS * RING))
  texture(1, BINS, 1, gl.R8, gl.RED, false, gl.CLAMP_TO_EDGE)
  texture(3, BINS, RING, gl.R8, gl.RED, false, gl.REPEAT, new Uint8Array(BINS * RING))
  texture(2, 256, 1, gl.RGBA, gl.RGBA, false, gl.CLAMP_TO_EDGE, PAL)
  // the net: rows from far to near, so that the near hills cover the far ones without much waste
  const [nx, ny] = NET, pts = new Float32Array((nx + 1) * (ny + 1) * 2), idx = new Uint32Array(nx * ny * 6)
  for (let y = 0, n = 0; y <= ny; y++) for (let x = 0; x <= nx; x++) pts[n++] = nx - x, pts[n++] = y / ny
  for (let y = 0, n = 0; y < ny; y++) for (let x = 0; x < nx; x++) { const a = y * (nx + 1) + x, b = a + nx + 1; idx.set([a, a + 1, b, a + 1, b + 1, b], n); n += 6 }
  const net = gl.createVertexArray()
  gl.bindVertexArray(net)
  gl.bindBuffer(gl.ARRAY_BUFFER, gl.createBuffer()); gl.bufferData(gl.ARRAY_BUFFER, pts, gl.STATIC_DRAW)
  gl.enableVertexAttribArray(0); gl.vertexAttribPointer(0, 2, gl.FLOAT, false, 0, 0)
  gl.bindBuffer(gl.ELEMENT_ARRAY_BUFFER, gl.createBuffer()); gl.bufferData(gl.ELEMENT_ARRAY_BUFFER, idx, gl.STATIC_DRAW)
  const blank = new Uint8Array(BINS * 40)
  // The hills: every level spread over its neighbours, so a tone one step wide becomes a round ridge
  const hills = (n, bytes) => {
    const out = new Uint8Array(BINS * n), a = new Float32Array(BINS), W = [.2, .18, .13, .07, .02]
    for (let r = 0; r < n; r++) {
      const l = bytes.subarray(r * BINS, (r + 1) * BINS)
      for (let b = 0; b < BINS; b++) { let m = 0; for (let i = -3; i <= 3; i++) m = Math.max(m, l[b + i] || 0); a[b] = m }
      for (let b = 0; b < BINS; b++) { let s = a[b] * W[0]; for (let i = 1; i < 5; i++) s += W[i] * (a[Math.max(0, b - i)] + a[Math.min(BINS - 1, b + i)]); out[r * BINS + b] = s }
    }
    return out
  }
  const rows = (from, n, bytes) => { for (let i = 0; i < n;) { const y = (from + i) % RING, m = Math.min(n - i, RING - y); gl.texSubImage2D(gl.TEXTURE_2D, 0, 0, y, BINS, m, gl.RED, gl.UNSIGNED_BYTE, bytes.subarray(i * BINS, (i + m) * BINS)); i += m } }
  const V = {
    three: true,
    put(from, n, bytes, newest) {
      gl.activeTexture(gl.TEXTURE0)
      rows(from, n, bytes)
      if (newest) rows(from + n, 40, blank) // else the glow of the newest second would show what was here 4 minutes ago
      gl.generateMipmap(gl.TEXTURE_2D)
      gl.activeTexture(gl.TEXTURE3)
      rows(from, n, hills(n, bytes))
      if (newest) rows(from + n, 40, blank)
    },
    floor(f) { gl.activeTexture(gl.TEXTURE1); gl.texSubImage2D(gl.TEXTURE_2D, 0, 0, 0, BINS, 1, gl.RED, gl.UNSIGNED_BYTE, f) },
    ribbon(p) {
      const out = [], N = 90
      p.tone.forEach((t, h) => {
        if (t < .25) return
        const y = s => pitch(p, s) * (h + 1) / DF - BIN0
        for (let i = 0; i < N; i++) {
          const a = mix(p.from, p.to, i / N), b = mix(p.from, p.to, (i + 1) / N), ya = y(a), yb = y(b), g = h ? .62 / Math.sqrt(h) : 1
          if (Math.max(ya, yb) > BINS - 1 || Math.min(ya, yb) < 0) continue
          const d = [(b - a) / COL_S, yb - ya], e = [i / N, (i + 1) / N], A = [a / COL_S, ya, ...d], B = [b / COL_S, yb, ...d]
          out.push(...A, -1, e[0], g, ...A, 1, e[0], g, ...B, -1, e[1], g, ...A, 1, e[0], g, ...B, 1, e[1], g, ...B, -1, e[1], g)
        }
      })
      const vao = gl.createVertexArray(), buf = gl.createBuffer()
      gl.bindVertexArray(vao)
      gl.bindBuffer(gl.ARRAY_BUFFER, buf); gl.bufferData(gl.ARRAY_BUFFER, new Float32Array(out), gl.STATIC_DRAW)
      gl.enableVertexAttribArray(0); gl.vertexAttribPointer(0, 4, gl.FLOAT, false, 28, 0)
      gl.enableVertexAttribArray(1); gl.vertexAttribPointer(1, 3, gl.FLOAT, false, 28, 16)
      return { n: out.length / 7, vao, free() { gl.deleteVertexArray(vao); gl.deleteBuffer(buf) } }
    },
    draw(s) {
      gl.viewport(0, 0, canvas.width, canvas.height)
      gl.clearColor(7 / 255, 8 / 255, 15 / 255, 1)
      gl.clear(gl.COLOR_BUFFER_BIT | gl.DEPTH_BUFFER_BIT)
      const same = g => { gl.useProgram(g.p); gl.uniform1i(g.at.L, 0); gl.uniform1i(g.at.F, 1); gl.uniform1i(g.at.H, 3); for (const n of ['head', 'span', 'lo', 'hi', 'k']) gl.uniform1f(g.at[n], s[n]); gl.uniformMatrix4fv(g.at.M, false, s.M) }
      gl.enable(gl.DEPTH_TEST); gl.depthFunc(gl.LEQUAL); gl.disable(gl.BLEND)
      same(land); gl.uniform1i(land.at.P, 2)
      gl.bindVertexArray(net)
      gl.drawElements(gl.TRIANGLES, nx * ny * 6, gl.UNSIGNED_INT, 0)
      gl.depthMask(false); gl.enable(gl.BLEND); gl.blendFunc(gl.ONE, gl.ONE)
      if (s.k < .02) gl.disable(gl.DEPTH_TEST)
      else gl.blendEquation(gl.MAX) // in the tight bends of the hills the ribbon lies over itself, and must not add up to white there
      same(line)
      gl.uniform2f(line.at.size, canvas.width, canvas.height); gl.uniform1f(line.at.thick, 9 * s.dpr * 2)
      for (const r of s.lines) {
        gl.uniform1f(line.at.at, r.at); gl.uniform1f(line.at.shown, r.shown); gl.uniform1f(line.at.spark, r.spark); gl.uniform1f(line.at.power, r.power)
        gl.bindVertexArray(r.ribbon.vao)
        gl.drawArrays(gl.TRIANGLES, 0, r.ribbon.n)
      }
      gl.depthMask(true); gl.blendEquation(gl.FUNC_ADD)
    },
    lost: () => gl.isContextLost(),
    end() { gl.getExtension('WEBGL_lose_context')?.loseContext() },
  }
  return V
}

// The same without WebGL: only the flat picture
function flatView(canvas) {
  const g = canvas.getContext('2d'), keep = document.createElement('canvas'), k = keep.getContext('2d')
  keep.width = COLS; keep.height = BINS
  let low = new Uint8Array(BINS)
  const V = {
    three: false,
    put(from, n, bytes) {
      for (let i = 0; i < n; i++) {
        const im = k.createImageData(1, BINS)
        for (let b = 0; b < BINS; b++) { const at = i * BINS + b, v = clamp((bytes[at] - low[b] - 6) * 4.4, 0, 255) | 0; im.data.set(PAL.subarray(v * 4, v * 4 + 4), (BINS - 1 - b) * 4) }
        k.putImageData(im, (from + i) % COLS, 0)
      }
    },
    floor(f, again) { const first = !low.some(v => v); low = f.slice(); if (first) again() },
    ribbon: p => ({ p, free() {} }),
    draw(s) {
      const w = canvas.width, h = canvas.height, X = c => (1 - 2 * PAD - (s.head - c) * 2 / s.span + 1) / 2 * w
      g.fillStyle = '#07080f'; g.fillRect(0, 0, w, h)
      g.imageSmoothingQuality = 'high'
      for (let c = Math.max(s.lo, Math.floor(s.head - s.span)); c < Math.floor(s.head);) {
        const n = Math.min(COLS - c % COLS, Math.floor(s.head) - c)
        g.drawImage(keep, c % COLS, 0, n, BINS, X(c), 0, X(c + n) - X(c), h)
        c += n
      }
      g.globalCompositeOperation = 'lighter'
      for (const r of s.lines) r.ribbon.p.tone.forEach((t, i) => {
        if (t < .25) return
        const p = r.ribbon.p
        g.beginPath()
        for (let j = 0; j <= 90 * r.shown; j++) { const x = mix(p.from, p.to, j / 90); g.lineTo(X(r.at + x / COL_S), (1 - (pitch(p, x) * (i + 1) / DF - BIN0) / (BINS - 1)) * h) }
        for (const [size, a] of [[9, .14], [2, .8]]) { g.lineWidth = size * s.dpr; g.strokeStyle = `rgba(116,230,242,${a * r.power * (i ? .6 : 1)})`; g.stroke() }
      })
      g.globalCompositeOperation = 'source-over'
    },
    lost: () => false, end() {},
  }
  return V
}

// ------------------------------------------------ the phone's own search, off the page's thread
const WORK = `let x,p=0,busy=0;const mem=()=>new Uint8Array(x.memory.buffer);onmessage=async e=>{const d=e.data;try{
if(d.core){x=(await WebAssembly.instantiate(d.core,{wasi_snapshot_preview1:new Proxy({},{get:()=>()=>0})})).instance.exports;x._initialize();return postMessage({ready:1})}
if(d.block){if(p)x.fly_free(p);p=x.fly_alloc(d.block.length);if(!p)throw Error('memory');mem().set(d.block,p);if(!x.fly_open(p,d.block.length,1))throw Error('block');
let t=0;while(!x.fly_step(1)){const n=performance.now();if(n-t>150){t=n;postMessage({progress:x.fly_progress()})}}
const a=x.fly_answer(),m=mem();return postMessage({answer:new TextDecoder().decode(m.slice(a,m.indexOf(0,a)))})}
if(d.heat){const v=d.heat,a=x.fly_heat(v.w,v.h,v.x,v.y,v.m);return postMessage({heat:v,bytes:a?mem().slice(a,a+v.w*v.h):null})}
}catch(e){postMessage({error:String(e&&e.message||e)})}}`
let coreBytes = null
const core = () => coreBytes ??= new Promise((ok, no) => {
  const s = document.createElement('script')
  s.src = 'flyover-core.js'
  s.onload = () => { s.remove(); try { ok(Uint8Array.from(atob(window.TKitFlyoverCore), c => c.charCodeAt())); window.TKitFlyoverCore = null } catch (e) { no(e) } }
  s.onerror = () => { s.remove(); no(Error('not loaded')) }
  document.head.append(s)
}).catch(e => { coreBytes = null; throw e })
async function phone() { // { search(block, progress) -> answer, heat(view) -> bytes, end() }, or an error where this browser cannot
  if (!window.Worker || !window.WebAssembly) throw Error('This browser cannot do it')
  const bytes = await core(), url = URL.createObjectURL(new Blob([WORK], { type: 'text/javascript' })), w = new Worker(url)
  let wait = null, chain = Promise.resolve(), dead = false
  const ask = (m, most, tell) => chain = chain.catch(() => 0).then(() => new Promise((ok, no) => {
    if (dead) return no(Error('ended'))
    const t = setTimeout(() => { dead = true; w.terminate(); no(Error('too slow')) }, most)
    wait = { ok: v => { clearTimeout(t); ok(v) }, no: e => { clearTimeout(t); no(e) }, tell }
    w.postMessage(m)
  }))
  w.onmessage = e => { const d = e.data; if ('progress' in d) return wait?.tell?.(d.progress); const q = wait; wait = null; d.error ? q?.no(Error(d.error)) : q?.ok(d) }
  w.onerror = e => { dead = true; e.preventDefault?.(); wait?.no(Error('worker')) }
  try { await ask({ core: bytes }, 15000) } finally { URL.revokeObjectURL(url) }
  return { search: async (b, tell) => JSON.parse((await ask({ block: b }, 90000, tell)).answer), heat: async v => (await ask({ heat: v }, 8000)).bytes, get dead() { return dead }, end() { dead = true; w.terminate() } }
}

// ------------------------------------------------ the page part
let now = null // the open one
function open(host, api) {
  close()
  if (!document.getElementById('flycss')) { const s = document.createElement('style'); s.id = 'flycss'; s.textContent = CSS; document.head.append(s) }
  const root = document.createElement('div')
  root.className = 'fly'
  root.innerHTML = `<header><button class="tap" data-a="back" aria-label="Back">${icon('back')}</button><b>Flyover</b><span class="pill"><i class="dot"></i><span data-mode></span></span><button class="tap" data-a="how" aria-label="How it works">${icon('ask')}</button></header>
<div class="sky"><canvas role="img" aria-label="The sound of the last minutes: time from left to right, pitch from low to high, loud is bright"></canvas><div class="tags"></div><p class="calm"></p>
<div class="tools"><div class="seg" data-view><button data-v="flat">Flat</button><button data-v="land">3D</button></div><div class="seg" data-span><button data-s="60">1 min</button><button data-s="120">2</button><button data-s="240">4</button></div></div></div>
<div class="info"><div><div class="say" aria-live="polite"></div><div class="work"><i></i></div></div>
<div class="map"><canvas role="img" aria-label="Map of the planes around you and the places that fit"></canvas><div class="seg" data-zoom><button data-z="0">Wide</button><button data-z="1">Near</button><button data-z="2">Close</button></div><div class="none" hidden></div></div>
<div class="pair" data-maps hidden></div><p class="quiet" data-demo hidden>This is a demo with made-up planes and an easy sky.<span data-mark hidden> The white marks show the place it had to find.</span> Real planes take longer and the answer is less exact.</p>
<div data-heard></div><div class="list"><button data-a="area">${icon('pin')}<span class="grow"></span>${icon('right')}</button></div></div>
<footer></footer>`
  host.append(root)
  const $ = s => root.querySelector(s), cv = $('.sky canvas'), box = $('.sky'), tags = $('.tags'), mapc = $('.map canvas')
  const keep = (k, v) => { try { if (v === undefined) return localStorage.getItem('fly-' + k); localStorage.setItem('fly-' + k, v) } catch { return null } }
  let on = true, st = null, off = null
  let view = glView(cv)
  if (!view) { const c = cv.cloneNode(); cv.replaceWith(c); view = flatView(c) } // a canvas that was asked for WebGL gives nothing else
  const canvas = $('.sky canvas')
  $('[data-view]').hidden = !view.three

  // ---- the sound: raw levels in a ring, column c lies at c % COLS. [lo, hi) is what is here
  const ring = new Uint8Array(BINS * COLS), count = new Uint16Array(BINS * 256), low = new Float32Array(BINS), low8 = new Uint8Array(BINS)
  let lo = 0, hi = 0, made = 0, run = -1, base = 0, rate = 4, head = 0, seenAt = 0, most = 48, floorAt = 0
  function empty(r) { run = r; lo = hi = made = head = 0; seenAt = 0; count.fill(0); low.fill(0); ribbons.forEach(r => r.ribbon.free()); ribbons = []; heat = null; sky = []; searched = ''; next = 0; if (view.three) for (let i = 0; i < RING; i += 40) view.put(i, 40, new Uint8Array(BINS * 40)) }
  const tally = (c, d) => { const o = (c % COLS) * BINS; for (let b = 0; b < BINS; b++) count[b * 256 + ring[o + b]] += d }
  function take(first, n, bytes, newest) {
    for (let i = 0; i < n; i++) {
      const c = first + i
      if (newest && hi - lo >= COLS) tally(lo++, -1)
      ring.set(bytes.subarray(i * BINS, (i + 1) * BINS), (c % COLS) * BINS)
      tally(c, 1)
      if (newest) hi = c + 1
    }
    if (!newest) lo = first
    if (performance.now() - floorAt > 900) floors()
    view.put(first, n, bytes, newest)
  }
  function floors() { // the usual level of each pitch: 45 of 100 columns are below it. Smoothed, or a hum would cut a dark line
    const want = (hi - lo) * .45, f = new Float32Array(BINS), first = !low[100]
    if (!want) return
    floorAt = performance.now()
    for (let b = 0; b < BINS; b++) { let n = 0, v = 0; while (v < 255 && (n += count[b * 256 + v]) < want) v++; f[b] = v }
    // A tone that was there all the time would hide itself. So it may lift its floor only as far as the minutes heard so far prove it
    const proof = clamp((hi - lo - 300) / 600, 0, .9), around = f.map((v, b) => f.slice(Math.max(0, b - 16), b + 17).sort()[10])
    for (let b = 0; b < BINS; b++) f[b] = Math.min(f[b], around[b] + 3 + Math.max(0, f[b] - around[b] - 3) * proof)
    for (let b = 0; b < BINS; b++) {
      let s = 0, n = 0
      for (let i = Math.max(0, b - 3); i <= Math.min(BINS - 1, b + 3); i++) s += f[i], n++
      low[b] = first || hi - lo < 200 ? s / n : mix(low[b], s / n, .3)
      low8[b] = low[b] + .5
    }
    view.floor(low8, () => { for (let c = lo; c < hi; c++) view.put(c, 1, ring.subarray((c % COLS) * BINS, (c % COLS + 1) * BINS)) })
  }
  async function columns(from, n) {
    const t = performance.now(), r = await (api.data || api.send)(`flyover columns ${from} ${n}`)
    if (!on || !r?.bytes) return 0
    const [, first, got, time, m, ru] = r.head.split(' ').map(Number)
    if (ru !== run) { empty(ru); return -1 }
    if (performance.now() - t > 900) most = 12 // Bluetooth: small bites, or the buttons have to wait
    if (m > made) {
      const s = (performance.now() - seenAt) / 1000
      if (seenAt && s > .2) rate = mix(rate, clamp((m - made) / s, 0, 60), .35)
      made = m; seenAt = performance.now()
    }
    if (got) base = time - first * COL_S
    return got && r.bytes.length >= got * BINS ? [first, got, r.bytes] : 0
  }
  async function listen() { // newest first, then backwards until everything the device has is here
    while (on) {
      let wait = 450
      if (!document.hidden && st && st.mode !== 'off') {
        const fresh = hi === 0 && made === 0, a = await columns(fresh ? Math.max(0, (st.made || 0) - most) : hi, most)
        if (!on) return
        if (a?.length) { if (!hi || a[0] > hi) { count.fill(0); lo = hi = a[0] } take(...a, true); if (fresh) head = Math.max(0, hi - 3) }
        if (hi < made - 4) wait = 0
        else if (hi && lo > Math.max(0, made - COLS + 8)) {
          const from = Math.max(0, made - COLS + 4, lo - most), b = await columns(from, lo - from)
          if (b?.length && b[0] + b[1] === lo) take(...b, false), wait = 30
        }
      }
      if (!on) return
      await new Promise(r => setTimeout(r, wait))
    }
  }
  // The time at the right edge, in the clock of the planes
  const time = () => hi ? base + head * COL_S + .8 : st?.now || 0

  // ---- status
  let asking = false, again = false, wrong = ''
  async function status() {
    if (asking) { again = true; return }
    asking = true
    const r = await api.send('flyover status')
    asking = false
    if (!on) return
    if (r.error) { st = st || { mode: 'off', broken: r.error }; if (!st.mode) st.mode = 'off'; st.broken = r.error } else {
      if (r.run !== run) empty(r.run)
      st = r
      US = r.feet ?? US
      passes(r.answer?.passes || [])
      const e = r.area?.error || ''
      if (e !== wrong) { wrong = e; if (e) api.toast(e) } // the T-Embed looked a town up and found nothing
    }
    words()
    if (again) { again = false; status() }
  }
  const command = async c => { const r = await api.send('flyover ' + c); if (r.error) api.toast(r.error); else buzz(); await status(); return r }
  const buzz = () => { try { navigator.vibrate?.(12) } catch {} }

  // ---- the curves
  let ribbons = []
  function passes(list) {
    const keyOf = p => `${Math.round(p.tc / 4)}`, all = list.filter(p => p.plane && p.sure >= 60)
    ribbons = ribbons.filter(r => all.some(p => Math.abs(p.tc - r.p.tc) < 6) || (r.ribbon.free(), false))
    for (const p of all) {
      const old = ribbons.find(r => Math.abs(p.tc - r.p.tc) < 6)
      if (old && keyOf(old.p) === keyOf(p) && old.p.hz === p.hz && old.p.to === p.to) continue
      if (old) { old.ribbon.free(); old.p = p; old.ribbon = view.ribbon(p) } else ribbons.push({ p, ribbon: view.ribbon(p), born: performance.now() })
    }
  }
  const ghost = view.ribbon({ hz: 92, mach: .2, tau: 9, from: -44, to: 44, tone: [1, 1, 1] }) // what to wait for, while there is no sound yet

  // ---- the sky
  let sky = [], skyAll = false
  async function planes() {
    while (on) {
      if (!document.hidden && st && st.mode !== 'off') {
        const r = await (api.data || api.send)(`flyover sky ${skyAll ? 60 : 300}`)
        if (!on) return
        if (r?.bytes?.length > 16) { skyAll = true; readSky(r.bytes) }
      } else skyAll = false
      await new Promise(r => setTimeout(r, rate > 10 ? 1500 : 5000))
    }
  }
  function readSky(b) {
    const d = new DataView(b.buffer, b.byteOffset, b.length), t0 = d.getFloat64(8, true), word = (p, n) => String.fromCharCode(...b.subarray(p, p + n)).replace(/[^ -~]/g, '').trim(), old = new Map(sky.map(p => [p.hex, p]))
    for (let p = 16; p + 20 <= b.length;) {
      const hex = d.getUint32(p, true), n = d.getInt32(p + 16, true) & 63, a = { hex, flight: word(p + 4, 8), type: word(p + 12, 4), f: [] }
      if (p + 20 + n * 20 > b.length) break
      for (let i = 0, q = p + 20; i < n; i++, q += 20) a.f.push({ t: t0 + d.getFloat32(q, true), lat: d.getInt32(q + 4, true) / 1e7, lon: d.getInt32(q + 8, true) / 1e7, h: d.getInt16(q + 12, true) / 2, e: d.getInt16(q + 14, true) / 50, n: d.getInt16(q + 16, true) / 50 })
      const o = old.get(hex)
      if (o && a.f.length) a.f = [...o.f.filter(f => f.t < a.f[0].t - .01), ...a.f]
      old.set(hex, a)
      p += 20 + n * 20
    }
    const t = time()
    sky = [...old.values()].filter(p => p.f.length && p.f.at(-1).t > t - 320)
    for (const p of sky) p.f = p.f.filter(f => f.t > t - 330)
  }

  // ---- the phone's search: after each new plane, and now and then because it hears finer than the device
  let brain = null, noBrain = '', searching = -1, searched = '', next = 0, heat = null, mine = null
  async function search() {
    const s = st
    if (searching >= 0 || noBrain || document.hidden || !s?.area?.set || s.mode === 'off' || hi - lo < 160 || performance.now() < next) return
    if (searched === s.serial + '/' + run && performance.now() < next + 40000) return
    next = performance.now() + 9000
    searched = s.serial + '/' + run
    searching = 0
    try {
      if (!brain || brain.dead) brain = await phone()
      const c = await (api.data || api.send)('flyover clip')
      if (!c?.bytes || !on) { if (c?.error?.startsWith('busy')) searched = ''; return }
      const [, id, first, cols, t0, from, to, ru] = c.head.split(' ').map(Number)
      if (ru !== run || first < lo || first + cols > hi + 40) { searched = ''; next = performance.now() + 1200; return } // the older sound is still on its way
      for (let i = 0; first + cols > hi && i < 20; i++) await new Promise(r => setTimeout(r, 150))
      if (ru !== run || first + cols > hi) return
      const b = new Uint8Array(c.bytes.length + 36 + cols * BINS), d = new DataView(b.buffer), o = c.bytes.length
      b.set(c.bytes)
      d.setUint32(o, 0x474E4F53, true); d.setUint32(o + 4, 28 + cols * BINS, true)
      d.setFloat64(o + 8, t0, true); d.setFloat64(o + 16, from, true); d.setFloat64(o + 24, to, true); d.setInt32(o + 32, cols, true)
      for (let i = 0; i < cols; i++) { const k = ((first + i) % COLS) * BINS; b.set(ring.subarray(k, k + BINS), o + 36 + i * BINS) }
      const a = await brain.search(b, p => { searching = p; work() })
      if (!on || ru !== run) return
      mine = a
      heat = null
      heatFor()
      if (a.state !== 'nothing' && a.spots.length) {
        const n = (v, d) => +v.toFixed(d)
        await api.send('flyover result ' + JSON.stringify({ id, state: a.state, unknown: a.unknown, r68: a.r68, r95: a.r95, heard: a.spots[0].by.length, ...a.outside && { outside: true }, ...a.odd && { odd: true },
          spots: a.spots.slice(0, 3).map(s => ({ lat: n(s.lat, 6), lon: n(s.lon, 6), weight: n(s.weight, 3), r68: s.r68, r95: s.r95, by: s.by.map(b => `${b.flight} ${b.type}`.trim()) })) }))
        searched = '' ; next = performance.now() + 9000
        await status()
        searched = st.serial + '/' + run
      }
    } catch (e) { console.warn('Flyover: the phone cannot search,', e.message); brain?.end(); brain = null; if (e.message !== 'ended') noBrain = e.message } finally { searching = -1; work() }
  }
  // A picture of the likely places, for the part of the map that is shown
  let heatBusy = false
  async function heatFor() {
    if (heatBusy || !brain || brain.dead || !mine?.spots?.length || searching >= 0) return
    heatBusy = true
    const s = mine.spots[0], [x, y] = xy(s), w = 180, m = goal.half * 2.6 / w, v = { w, h: w, m, x: s.x + goal.x - x, y: s.y + goal.y - y } // the core's flat map and this one agree best next to the answer
    try {
      const b = await brain.heat(v)
      if (b && on) {
        const c = document.createElement('canvas'), g = c.getContext('2d'), im = g.createImageData(w, w)
        c.width = c.height = w
        // a likely place is often smaller than a dot of the picture, so every dot glows a little into its neighbours
        const glow = new Float32Array(b.length)
        for (let i = 0; i < b.length; i++) if (b[i] > 8) for (let y = -4; y <= 4; y++) for (let x = -4; x <= 4; x++) { const j = i + y * w + x, d = x * x + y * y; if (j >= 0 && j < b.length && d < 20) glow[j] = Math.max(glow[j], b[i] / 255 * Math.exp(-d / 6)) }
        for (let i = 0; i < b.length; i++) { const k = glow[i]; im.data.set([mix(112, 150, k), mix(76, 240, k), mix(235, 244, k), 225 * k ** .5], i * 4) }
        g.putImageData(im, 0, 0)
        heat = { c, x: goal.x, y: goal.y, half: m * w / 2, for: goal.half }
      }
    } catch {}
    heatBusy = false
  }

  // ---- words
  const who = b => typeof b === 'string' ? { flight: b.split(' ')[0], type: b.split(' ')[1] || '' } : b
  const area = () => st?.area?.set ? st.area : null
  let said = '', heardHtml = '', foot = '', mapsHtml = ''
  function words() {
    const s = st, a = s.answer, mode = s.mode, live = mode !== 'off', p = a?.spots?.[0], near = (a?.passes || []).filter(p => p.plane && p.sure >= 60), n = p?.by?.length || 0
    $('.dot').className = 'dot ' + (mode === 'live' ? 'on' : mode === 'demo' ? 'demo' : '')
    $('[data-mode]').textContent = mode === 'live' ? 'Listening' : mode === 'demo' ? 'Demo' : 'Off'
    let t, more, sure = '', color = ''
    if (s.broken) [t, more] = ['Flyover does not answer', esc(s.broken)]
    else if (a?.state === 'good' && p) {
      t = a.odd ? 'Best place so far' : 'You are here'; color = a.odd ? WARN : GOOD
      more = a.odd ? 'The last plane does not fit this place. Did you move? Then press I moved.' : a.r95 > 0 ? `Within <b>${long(a.r95)}</b> of the dot. ${n > 1 ? `${['', '', 'Two', 'Three', 'Four', 'Five', 'Six'][n] || n} planes agree.` : ''}` : 'The dot is the best place. How exact it is cannot be said.'
      if (a.outside) more += ' It lies outside the area you chose.'
      sure = a.odd ? 'Not sure any more' : p.weight > .985 && n > 1 && a.r95 > 0 && !a.outside ? 'Very sure' : 'Quite sure'
    } else if (a?.state === 'two') { t = 'One of these two places'; more = 'Stay where you are. One more plane may decide it.'; sure = 'Half sure'; color = WARN }
    else if (!area() && mode === 'live') { t = 'Where are you, roughly?'; more = 'Choose your town, so Flyover knows which planes to look at.' }
    else if (near.length) { t = 'Not sure yet'; more = a.state === 'nothing' && s.why ? esc(s.why) + '. Without that a plane cannot be told from another.' : a.outside ? 'You may be outside the area you chose. Pick a wider one, or wait for the next plane.' : a.odd ? 'The last plane does not fit the others. Did you move? Then press I moved.' : near.length > 1 ? `The planes so far ${a.state === 'nothing' ? 'fit no place in this area. A wider one may help' : 'fit many places. Stay where you are for the next one'}.` : near[0].road ? 'It may have been a fast car. Stay where you are for the next one.' : 'One plane fits many places. Stay where you are for the next one.'; sure = 'Just a guess so far'; color = WARN }
    else if (live) { t = 'Listening for planes'; more = s.why ? esc(s.why) : s.sky?.planes ? `${s.sky.planes} planes in the air around you. Stay in one place.` : 'Stay in one place. A small plane or a helicopter works best.' }
    else { t = 'Find yourself by sound'; more = 'Go outside or open a window, and wait for a plane to pass over.' }
    if (mode === 'demo' && a?.state === 'good') t = 'Found the place'
    const h = `${sure ? `<div class="how-sure" style="--k:${color}"><i></i>${sure}</div>` : ''}<h2>${t}</h2><p>${more}</p>`
    if (h !== said) $('.say').innerHTML = said = h
    $('.calm').textContent = live ? hi < 12 ? 'The first sound comes in' : '' : 'The pitch of a plane falls like this when it passes you'
    $('[data-demo]').hidden = mode !== 'demo'; $('[data-mark]').hidden = !s?.secret
    // the planes that were heard
    const by = p?.by?.length === near.length ? p.by.map(who) : [], car = q => q.plane && q.road && !by[near.indexOf(q)]?.flight
    const hh = (a?.passes || []).slice().reverse().map(q => {
      const i = near.indexOf(q), b = by[i], x = v => 26 + v * 26, pts = Array.from({ length: 25 }, (_, i) => { const u = i / 12 - 1; return `${x(u).toFixed(1)},${(15 - fall(u * 2.6 * q.tau, q.mach, q.tau) / q.mach * 12).toFixed(1)}` }).join(' ')
      const name = !q.plane ? 'A car or something near' : b?.flight ? `${a.state === 'good' ? '' : 'Maybe '}${esc(b.flight)}${b.type ? `, ${esc(b.type)}` : ''}` : car(q) ? 'A plane or a fast car' : 'A plane'
      return `<div><svg class="s" viewBox="0 0 52 30" aria-hidden="true"><polyline points="${pts}" fill="none" stroke="${q.plane ? ACCENT : '#96a0b6'}" stroke-width="2.2" stroke-linecap="round" stroke-linejoin="round"/></svg><span class="grow">${name}<small>${q.plane ? `${long(b?.far || q.far)} from you, ${speed(q.speed)}${q.sure < 80 ? ', faint' : ''}` : 'Not used'}</small></span><small class="when">${ago(time() - q.tc)}</small></div>`
    }).join('')
    const list = hh ? `<h2>Heard</h2><div class="list">${hh}</div>` : ''
    if (list !== heardHtml) $('[data-heard]').innerHTML = heardHtml = list
    // the way out to a real map
    const show = a && ['good', 'two'].includes(a.state) && mode !== 'demo' ? a.spots.slice(0, a.state === 'two' ? 2 : 1) : []
    const apple = /iPhone|iPad|Mac/.test(navigator.userAgent), link = s => { const q = `${s.lat.toFixed(6)},${s.lon.toFixed(6)}`; return apple ? `https://maps.apple.com/?q=${q}` : `https://www.google.com/maps/search/?api=1&query=${q}` }
    const mm = show.map((s, i) => `<a class="btn" target="_blank" rel="noopener" href="${link(s)}">${show.length > 1 ? `Place ${i + 1} in Maps` : 'Open in Maps'}</a>`).join('')
    if (mm !== mapsHtml) { $('[data-maps]').innerHTML = mapsHtml = mm; $('[data-maps]').hidden = !mm }
    const ar = area()
    $('[data-a=area] .grow').innerHTML = ar ? `${esc(ar.name || 'Chosen place')}<small>${ar.auto ? 'Rough guess from the internet. ' : ''}Looking ${long(ar.km * 1000)} around it</small>` : 'Choose your area<small>Your town is enough</small>'
    const none = $('.none')
    none.hidden = !!ar || mode === 'demo'
    if (!ar && !none.innerHTML) none.innerHTML = `<p>Flyover needs to know roughly where to look.</p><button class="btn main" data-a="area">Choose your area</button>`
    const f = mode === 'live' ? `<button class="btn main" data-c="stop">Stop</button>${near.length ? '<button class="btn" data-c="clear">I moved</button>' : '<button class="btn" data-c="demo">Demo</button>'}` : mode === 'demo' ? '<button class="btn main" data-c="listen">Listen for real</button><button class="btn" data-c="stop">End demo</button>' : '<button class="btn main" data-c="listen">Listen</button><button class="btn" data-c="demo">Demo</button>'
    if (f !== foot) $('footer').innerHTML = foot = f
    if (!picked) zoom(['good', 'two'].includes(a?.state) ? 1 : 0, true)
    aim()
    work()
  }
  function work() {
    const v = searching >= 0 ? searching : st?.busy ? st.progress || 0 : -1, w = $('.work')
    w.classList.toggle('on', v >= 0)
    if (v >= 0) w.firstElementChild.style.width = `${4 + 96 * clamp(v, 0, 1)}%`
    w.setAttribute('aria-label', v >= 0 ? searching >= 0 ? 'Your phone looks closer' : 'The T-Embed looks closer' : '')
  }

  // ---- the map: metres from the middle of the area, x east, y north
  let level = 0, picked = false, goal = { x: 0, y: 0, half: 30000 }, eye = null
  const mid = () => area() || (st?.answer?.spots?.[0] ?? (sky[0] && { lat: sky[0].f.at(-1).lat, lon: sky[0].f.at(-1).lon })) || { lat: 0, lon: 0 }
  const xy = (p, m = mid()) => [(p.lon - m.lon) * 111320 * Math.cos(m.lat * Math.PI / 180), (p.lat - m.lat) * 111132]
  function zoom(z, auto) { if (!auto) picked = true; level = z; root.querySelectorAll('[data-z]').forEach(b => b.classList.toggle('on', +b.dataset.z === z)) }
  function aim() {
    const a = st?.answer, s = a?.spots?.length && a.state !== 'nothing' ? a.spots : [], wide = (area()?.km || 30) * 1000 * 1.05, g = { x: 0, y: 0, half: wide }
    if (level && s.length) {
      const pts = s.slice(0, a.state === 'two' ? 2 : a.state === 'good' || level === 2 ? 1 : 3).map(p => xy(p)), far = Math.max(600, ...(a.passes || []).filter(p => p.plane && p.sure >= 60).map(p => p.far))
      g.x = pts.reduce((s, p) => s + p[0], 0) / pts.length; g.y = pts.reduce((s, p) => s + p[1], 0) / pts.length
      const apart = Math.max(...pts.map(p => Math.hypot(p[0] - g.x, p[1] - g.y))) * 1.5, r = Math.max(a.state === 'good' ? a.r95 : 0, s[0].r95, 30)
      g.half = Math.min(wide, level === 1 ? Math.max(apart, far * 1.5, r * 3) : Math.max(apart, r * 3.2))
    } else if (level) g.half = wide * (level === 1 ? .4 : .15)
    goal = g
    if (heat && (Math.abs(heat.for - g.half) > g.half * .05 || Math.hypot(heat.x - g.x, heat.y - g.y) > g.half * .05) || !heat && mine) heatFor()
  }
  function drawMap(dt, clock) {
    const r = mapc.getBoundingClientRect(), dpr = Math.min(devicePixelRatio || 1, 2.5), W = r.width, H = r.height
    if (!W) return
    if (mapc.width !== Math.round(W * dpr) || mapc.height !== Math.round(H * dpr)) mapc.width = Math.round(W * dpr), mapc.height = Math.round(H * dpr)
    eye ??= { ...goal }
    eye.half = Math.exp(ease(Math.log(eye.half), Math.log(goal.half), dt, .45)); eye.x = ease(eye.x, goal.x, dt, .35); eye.y = ease(eye.y, goal.y, dt, .35)
    const g = mapc.getContext('2d'), k = Math.min(W, H) / 2 / eye.half, X = x => W / 2 + (x - eye.x) * k, Y = y => H / 2 - (y - eye.y) * k, m0 = mid(), t = time(), a = st?.answer
    g.setTransform(dpr, 0, 0, dpr, 0, 0)
    g.fillStyle = '#0a0d16'; g.fillRect(0, 0, W, H)
    g.font = '11px system-ui,sans-serif'; g.textBaseline = 'middle'; g.lineJoin = g.lineCap = 'round'
    // rings around the middle of the area, or around the answer when it is near
    const step = nice(eye.half / 1.7), here = level && a?.spots?.[0] ? xy(a.spots[0], m0) : [0, 0]
    g.lineWidth = 1
    for (let i = 1; i <= 4; i++) {
      g.strokeStyle = '#1d2439'; g.beginPath(); g.arc(X(here[0]), Y(here[1]), step * i * k, 0, 7); g.stroke()
    }
    g.strokeStyle = '#161c2d'; g.beginPath(); g.moveTo(X(here[0]), 0); g.lineTo(X(here[0]), H); g.moveTo(0, Y(here[1])); g.lineTo(W, Y(here[1])); g.stroke()
    const show = a && a.state !== 'nothing' && a.spots?.length
    if (heat && show) { g.save(); g.globalAlpha = .9; g.imageSmoothingQuality = 'high'; const s = heat.half * 2 * k; if (s < W * 40) g.drawImage(heat.c, X(heat.x) - s / 2, Y(heat.y) - s / 2, s, s); g.restore() }
    // the planes and where they came from
    const by = (a?.spots?.[0]?.by || []).map(who), used = new Set(by.map(b => b.flight).filter(Boolean)), near = (a?.passes || []).filter(p => p.plane && p.sure >= 60)
    for (const p of [...sky].sort((a, b) => used.has(a.flight) - used.has(b.flight))) {
      const mark = used.has(p.flight), f = p.f, l = f.at(-1), late = clamp(t - l.t, 0, 20), [lx, ly] = xy(l, m0), px = X(lx + l.e * late), py = Y(ly + l.n * late)
      if (t - l.t > 60 && !mark) continue
      const pt = f.map(q => { const c = xy(q, m0); return [X(c[0]), Y(c[1]), q.t] }).concat([[px, py, t]])
      g.lineWidth = mark ? 2 : 1.4; g.lineCap = 'butt'
      for (let i = 1; i < pt.length; i++) {
        const age = clamp((t - pt[i][2]) / (mark ? 330 : 150), 0, 1), al = (1 - age) * (mark ? .85 : .42)
        if (al <= .01) continue
        g.strokeStyle = mark ? `rgba(116,230,242,${al})` : `rgba(150,160,182,${al})`
        g.beginPath(); g.moveTo(pt[i - 1][0], pt[i - 1][1]); g.lineTo(pt[i][0], pt[i][1]); g.stroke()
      }
      g.save(); g.translate(px, py); g.rotate(Math.atan2(l.e, l.n)); g.scale(mark ? .86 : .66, mark ? .86 : .66); g.translate(-12, -12)
      g.fillStyle = mark ? ACCENT : '#aab3c7'; g.fill(SHAPE); g.restore()
      if (mark && px > 0 && px < W && py > 0 && py < H) label(g, p.flight, px, py + 17, W, '#e9fbff')
    }
    // the answer
    if (show) {
      const n = a.state === 'two' ? 2 : a.state === 'good' ? 1 : Math.min(3, a.spots.length), color = a.state === 'good' && !a.odd ? '74,222,128' : '251,191,36'
      a.spots.slice(0, n).forEach((s, i) => {
        const [sx, sy] = xy(s, m0), cx = X(sx), cy = Y(sy), sureR = a.state === 'good' ? a.r95 : s.r95, dim = a.state === 'unsure' ? .4 : 1
        if (a.state === 'good') near.forEach((q, j) => { // the line of sight at the moment the plane was nearest
          const p = by[j] && sky.find(p => p.flight === by[j].flight), c = p && at(p, q.tc - q.mach * q.tau)
          if (!c) return
          const [ax, ay] = xy(c, m0)
          g.setLineDash([3, 5]); g.strokeStyle = 'rgba(116,230,242,.55)'; g.lineWidth = 1.2; g.beginPath(); g.moveTo(cx, cy); g.lineTo(X(ax), Y(ay)); g.stroke(); g.setLineDash([])
          g.fillStyle = ACCENT; g.beginPath(); g.arc(X(ax), Y(ay), 2.6, 0, 7); g.fill()
        })
        if (sureR > 0) {
          const R = Math.max(sureR * k, 5), f = g.createRadialGradient(cx, cy, 0, cx, cy, R)
          f.addColorStop(0, `rgba(${color},${.34 * dim})`); f.addColorStop(1, `rgba(${color},${.08 * dim})`)
          g.fillStyle = f; g.strokeStyle = `rgba(${color},${.75 * dim})`; g.lineWidth = 1.3; g.beginPath(); g.arc(cx, cy, R, 0, 7); g.fill(); g.stroke()
          if (s.r68 > 0 && s.r68 * k > 9) { g.strokeStyle = `rgba(${color},${.4 * dim})`; g.beginPath(); g.arc(cx, cy, s.r68 * k, 0, 7); g.stroke() }
        }
        if (!CALM.matches && a.state !== 'unsure') { const u = clock / 2.4 % 1; g.strokeStyle = `rgba(${color},${(1 - u) * .7})`; g.lineWidth = 2; g.beginPath(); g.arc(cx, cy, 7 + u * 26, 0, 7); g.stroke() }
        g.fillStyle = '#07080f'; g.beginPath(); g.arc(cx, cy, 7.5, 0, 7); g.fill()
        g.fillStyle = `rgba(${color},${mix(.55, 1, dim)})`; g.beginPath(); g.arc(cx, cy, 5.5, 0, 7); g.fill()
        if (n > 1 && a.state === 'two') label(g, `Place ${i + 1}`, cx, cy + (cy <= Y(xy(a.spots[1 - i], m0)[1]) ? -19 : 20), W, '#fff')
      })
    }
    if (st?.mode === 'demo' && st.secret && show) { const [sx, sy] = xy(st.secret, m0), x = X(sx), y = Y(sy); for (const [c, w] of [['#07080f', 5], ['#fff', 2]]) { g.strokeStyle = c; g.lineWidth = w; g.beginPath(); for (const [i, j] of [[1, 0], [0, 1], [-1, 0], [0, -1]]) g.moveTo(x + i * 9, y + j * 9), g.lineTo(x + i * 16, y + j * 16); g.stroke() } }
    if (st && st.mode === 'off' && !sky.length) label(g, 'Planes show up here when you listen', W / 2, H * .74, W, '#96a0b6')
    // north and the scale
    g.strokeStyle = g.fillStyle = '#b3bcd0'; g.lineWidth = 1.6
    g.beginPath(); g.moveTo(W - 22, 34); g.lineTo(W - 22, 18); g.moveTo(W - 26, 22); g.lineTo(W - 22, 17); g.lineTo(W - 18, 22); g.stroke()
    g.textAlign = 'center'; g.fillText('N', W - 22, 43)
    const s = nice(eye.half / 2), sw = s * k
    g.beginPath(); g.moveTo(14, H - 18); g.lineTo(14, H - 14); g.lineTo(14 + sw, H - 14); g.lineTo(14 + sw, H - 18); g.stroke()
    g.textAlign = 'left'; g.fillText(US ? (s / 1609.3 >= .19 ? `${+(s / 1609.3).toFixed(2)} mi` : `${Math.round(s * 3.281)} ft`) : s >= 1000 ? `${s / 1000} km` : `${s} m`, 14, H - 27)
  }
  const nice = m => { const u = US ? (m > 400 ? 1609.344 : .3048) : 1, v = m / u, p = 10 ** Math.floor(Math.log10(v)); return ([5, 2.5, 2, 1].find(q => q * p <= v) || 1) * p * u }
  const label = (g, s, x, y, W, color) => { const w = g.measureText(s).width / 2 + 5; x = clamp(x, w + 4, W - w - 4); g.fillStyle = '#0a0d16cc'; g.beginPath(); g.roundRect ? g.roundRect(x - w, y - 8, 2 * w, 16, 6) : g.rect(x - w, y - 8, 2 * w, 16); g.fill(); g.fillStyle = color; g.textAlign = 'center'; g.fillText(s, x, y + .5) }
  const at = (p, t) => { const i = p.f.findIndex(f => f.t >= t); if (i < 1) return null; const a = p.f[i - 1], b = p.f[i], k = (t - a.t) / (b.t - a.t || 1); return b.t - a.t > 40 ? null : { lat: mix(a.lat, b.lat, k), lon: mix(a.lon, b.lon, k) } }

  // ---- each frame
  let span = +(keep('span') || (innerWidth >= 920 ? 240 : 120)), spanNow = span * 4, land = view.three && keep('view') === 'land', k = land ? 1 : 0, yaw = -.36, tilt = .92, yawNow = yaw, last = 0, read = null, seen = [true, true], frame = 0
  const M = new Float32Array(16), pool = []
  function matrix(A, k, sway) { // k = 0: the picture fills the canvas. k = 1: seen from the front, a little from above
    const y = (yawNow + sway) * k, th = tilt * k, c = Math.cos(y), s = Math.sin(y), C = Math.cos(th), S = Math.sin(th), wide = Math.min(A, 1.6)
    const sx = mix(1, A > 1.3 ? .84 : .82, k) * mix(A, wide, k), sy = mix(1, A > 1.3 ? 1.02 : 1.1, k), P = .4 * k, up = .52 * k, drop = -.13 * k
    // x' = c x - s y,  y' = s x + c y, then tilted: up on the screen = y' C + z S, away = y' S - z C
    const away = [s * sx * S, c * sy * S, -up * C]
    M.set([c * sx / A, s * sx * C, away[0] * .4, away[0] * P, -s * sy / A, c * sy * C, away[1] * .4, away[1] * P, 0, up * S, away[2] * .4, away[2] * P, 0, drop, 0, 1])
  }
  const spot = (x, y, z, W, H) => { const w = M[3] * x + M[7] * y + M[11] * z + 1; return [((M[0] * x + M[4] * y + M[8] * z + M[12]) / w + 1) / 2 * W, (1 - (M[1] * x + M[5] * y + M[9] * z + M[13]) / w) / 2 * H] }
  const xOf = c => 1 - 2 * PAD - (head - c) * 2 / spanNow
  function draw(ms) {
    if (!on) return
    requestAnimationFrame(draw)
    if (document.hidden) { last = 0; return }
    const dt = last ? Math.min(.1, (ms - last) / 1000) : .016, clock = ms / 1000
    last = ms; frame++
    // glide: a steady pace with a gentle pull to where the newest column should be
    const want = Math.max(0, hi - 2)
    if (hi) { if (Math.abs(want - head) > 200) head = want; else if (performance.now() - seenAt < 2500) head = Math.min(head + dt * clamp(rate + (want - head) * 1.4, 0, 90), hi - 1); else head = ease(head, hi - 1, dt, .6) }
    spanNow = ease(spanNow, span * 4, dt, .16)
    k = CALM.matches ? +land : clamp(k + (land ? dt : -dt) / .75, 0, 1)
    yawNow = ease(yawNow, yaw, dt, .12)
    if (seen[0]) {
      const W = box.clientWidth, H = box.clientHeight, dpr = Math.min(devicePixelRatio || 1, 2)
      if (canvas.width !== Math.round(W * dpr) || canvas.height !== Math.round(H * dpr)) canvas.width = Math.round(W * dpr), canvas.height = Math.round(H * dpr)
      const q = k * k * (3 - 2 * k)
      matrix(W / H, q, CALM.matches ? 0 : Math.sin(clock * .22) * .07)
      const lines = ribbons.map(r => { const age = (performance.now() - r.born) / 1000; return { ribbon: r.ribbon, at: (r.p.tc - base) / COL_S, shown: CALM.matches ? 1 : clamp(age / 1.8, 0, 1), spark: CALM.matches ? -9 : (age - 1.8) / 3.2 % 1.6, power: CALM.matches ? .6 : mix(1, mix(.5, .85, k), clamp((age - 2) / 1.5, 0, 1)) } })
      if (!hi) lines.push({ ribbon: ghost, at: -spanNow * .43, shown: 1, spark: CALM.matches ? -9 : clock / 4 % 1.5, power: .5 })
      view.draw({ head: hi ? head : 0, span: spanNow, lo, hi, k: q, M, dpr, lines })
      labels(W, H, q)
    }
    if (seen[1] && frame % 2) drawMap(dt * 2, clock)
    if (frame % 40 === 0) { search(); if (st && frame % 400 === 0) words() }
  }
  const observe = window.IntersectionObserver && new IntersectionObserver(l => l.forEach(e => seen[e.target === box ? 0 : 1] = e.isIntersecting), { root: null })
  observe?.observe(box); observe?.observe($('.map'))
  function labels(W, H, k) {
    let n = 0
    const put = (text, x, y, cls = '') => {
      const e = pool[n] ||= tags.appendChild(document.createElement('span'))
      n++
      if (e.dataset.t !== text) { e.dataset.t = e.textContent = text; e.wide = 0 }
      if (e.className !== cls) { e.className = cls; e.wide = 0 }
      e.wide ||= e.offsetWidth
      e.style.transform = `translate(${clamp(x - e.wide / 2, 4, W - e.wide - 4).toFixed(1)}px,${clamp(y, 2, H - 22).toFixed(1)}px)`
      e.style.visibility = ''
    }
    for (const hz of [100, 200, 300, 400, 500]) { const [x, y] = spot(1, (hz / DF - BIN0) / (BINS - 1) * 2 - 1, 0, W, H); put(hz === 500 ? '500 Hz' : String(hz), x + mix(-22, 16, k), y - 9) }
    const each = span === 60 ? 15 : span === 120 ? 30 : 60
    for (let s = 0; s < span; s += each) { const [x, y] = spot(xOf(head - s * 4), -1, 0, W, H); if (x > 14) put(s ? each < 60 ? `${s} s ago` : `${s / 60} min ago` : 'Now', x, y + mix(-21, 5, k)) }
    const by = st?.answer?.spots?.[0]?.by, names = by?.length === ribbons.length ? by.map(who) : []
    ribbons.forEach((r, i) => {
      const x = xOf((r.p.tc - base) / COL_S), top = r.p.tone.reduce((m, t, h) => t > .25 && r.p.hz * (h + 1) < 560 ? h + 1 : m, 1)
      if (x < -.96 || x > .98 || performance.now() - r.born < (CALM.matches ? 0 : 1100)) return
      const [px, py] = spot(x, (r.p.hz * top / DF - BIN0) / (BINS - 1) * 2 - 1, k ? .3 * k : 0, W, H)
      put(st.answer.state === 'good' && names[i]?.flight || (r.p.road && !names[i]?.flight ? 'A plane or a car' : 'A plane'), px + 6, py - mix(34, 48, k), 'who')
    })
    if (read && k < .1) { const c = head - (1 - 2 * PAD - (read.x / W * 2 - 1)) * spanNow / 2, s = (head - c) * COL_S; if (s >= 0 && c >= lo && hi) put(`${Math.round(((1 - read.y / H) * (BINS - 1) + BIN0) * DF)} Hz, ${Math.round(s)} s ago`, read.x, read.y - 34, 'read') }
    for (let i = n; i < pool.length; i++) pool[i].style.visibility = 'hidden'
  }

  // ---- hands
  let drag = null
  box.onpointerdown = e => { if (e.target.closest('button')) return; drag = { x: e.clientX, y: e.clientY, yaw, tilt } }
  box.onpointermove = e => {
    const r = box.getBoundingClientRect()
    read = { x: e.clientX - r.left, y: e.clientY - r.top }
    if (drag && land) { yaw = clamp(drag.yaw + (e.clientX - drag.x) / 220, -1.1, 1.1); if (e.pointerType === 'mouse') tilt = clamp(drag.tilt - (e.clientY - drag.y) / 260, .35, 1.25) }
  }
  box.onpointerup = box.onpointercancel = e => { drag = null; if (e.pointerType !== 'mouse') read = null }
  box.onpointerleave = () => { read = null; drag = null }
  const marks = () => { root.querySelectorAll('[data-v]').forEach(b => { b.classList.toggle('on', (b.dataset.v === 'land') === land); b.setAttribute('aria-pressed', (b.dataset.v === 'land') === land) }); root.querySelectorAll('[data-s]').forEach(b => { const me = +b.dataset.s === span; b.classList.toggle('on', me); b.textContent = me ? `${span / 60} min` : span && b.dataset.s / 60; b.setAttribute('aria-label', `Show ${b.dataset.s / 60} min`) }) }
  marks()
  zoom(0, true)
  root.addEventListener('click', async e => {
    const b = e.target.closest('button'), d = b?.dataset
    if (!d) return
    if (d.v) { land = d.v === 'land'; keep('view', d.v); marks() }
    if (d.s) { span = +d.s; keep('span', span); marks() }
    if (d.z) { zoom(+d.z); aim() }
    if (d.a === 'back') { close(); api.closed?.() }
    if (d.a === 'how') how()
    if (d.a === 'area') places()
    if (d.c) { if (d.c === 'listen' && !area()) places(true); picked = false; b.disabled = true; await command(d.c); foot = ''; if (on) words() }
  })
  function sheet(html, gone) {
    root.querySelector('.veil')?.remove()
    const v = document.createElement('div')
    v.className = 'veil'
    v.innerHTML = `<div class="card" role="dialog" aria-modal="true">${html}</div>`
    const end = () => { v.remove(); gone?.(); removeEventListener('keydown', key) }, key = e => e.key === 'Escape' && end()
    v.onclick = e => { e.stopPropagation(); if (e.target === v || e.target.closest('[data-x]')) end() }
    addEventListener('keydown', key)
    root.append(v)
    return { v, end, $: s => v.querySelector(s) }
  }
  const title = t => `<h2>${t}<button class="tap" data-x aria-label="Close">${icon('close')}</button></h2>`

  // ---- where to look
  function places(then) {
    const a = area(), far = [10, 20, 30, 50]
    let km = a?.km || 30, found = []
    const s = sheet(`${title('Where are you, roughly?')}<p>Your town is enough. Flyover only looks at planes near it.</p><form class="row"><input type="text" placeholder="Town or city" autocomplete="off" enterkeyhint="search" aria-label="Town or city"><button class="btn main">Search</button></form><div class="list" data-l hidden></div>
<div><p class="note" style="margin:0 2px 8px">How far around it</p><div class="chips">${far.map(f => `<button data-k="${f}">${US ? Math.round(f / 1.609) + ' mi' : f + ' km'}</button>`).join('')}</div></div><div class="list"><button data-auto><span class="grow">Guess from the internet<small>Often a town or two off, so it looks wider</small></span></button></div><p class="quiet">The search asks ${OUT('open-meteo.com')} for the name. The flights around this area come from ${OUT('adsb.fi')} or ${OUT('adsb.lol')}, the guess from ${OUT('ipwho.is')}.</p>`)
    const l = s.$('[data-l]'), chips = () => s.v.querySelectorAll('[data-k]').forEach(b => b.classList.toggle('on', +b.dataset.k === km))
    chips()
    const done = async line => { const r = await command('area ' + line); if (r.error) return; picked = false; s.end() }
    s.v.addEventListener('click', e => {
      const b = e.target.closest('button'), d = b?.dataset
      if (!d) return
      if (d.k) { km = +d.k; chips(); if (a && !found.length) command(`area ${a.lat} ${a.lon} ${km} ${a.name || ''}`) }
      if ('auto' in d) done('auto')
      if (d.i) { const f = found[d.i]; done(`${f.latitude.toFixed(4)} ${f.longitude.toFixed(4)} ${km} ${f.name.replace(/[^\p{L}\p{N} .'-]/gu, '').slice(0, 40)}`) }
    })
    s.$('form').onsubmit = async e => {
      e.preventDefault()
      const q = s.$('input').value.trim()
      if (q.length < 2) return
      l.hidden = false; l.innerHTML = '<div><span class="grow">Looking</span></div>'
      try {
        const r = await fetch('https://geocoding-api.open-meteo.com/v1/search?count=5&language=en&name=' + encodeURIComponent(q), { signal: AbortSignal.timeout?.(7000), referrerPolicy: 'no-referrer' })
        found = (await r.json()).results || []
        l.innerHTML = found.map((f, i) => `<button data-i="${i}"><span class="grow">${esc(f.name)}<small>${esc([f.admin1, f.country].filter(Boolean).join(', '))}</small></span></button>`).join('') || '<div><span class="grow">Nothing found<small>Try a bigger town near you</small></span></div>'
      } catch { l.hidden = true; done(q) } // no internet on this phone: the T-Embed looks it up
    }
    if (!matchMedia('(pointer:coarse)').matches || then) s.$('input').focus()
  }

  // ---- how it works
  function how() {
    let go = true
    const s = sheet(`${title('How it works')}<canvas role="img" aria-label="A plane flies over a person. The pitch of its sound falls while it passes."></canvas><ol><li>A plane that comes toward you sounds higher. When it leaves, it sounds lower.</li><li>How fast the pitch falls tells how near it passed and how fast it flew.</li><li>Planes send out where they are. Flyover finds the one that fits the sound.</li><li>One plane fits many places. Two or three planes mostly leave only one: yours.</li></ol><p>Best with small propeller planes and helicopters, outside, while you stay in one place. Most jets are too high to use.</p><p class="quiet">The sound is never kept. Only how loud each low pitch is, for four minutes, and only on your T-Embed and this page. Flights: ${OUT('adsb.fi')} and ${OUT('adsb.lol')}. Weather and height of the land: ${OUT('open-meteo.com')}.</p>`, () => go = false)
    const c = s.$('canvas'), g = c.getContext('2d'), waves = []
    let t0 = 0, sent = -9
    const T = 7, V = .34, MACH = .42 // slower sound than real, or the waves could not be seen
    const step = ms => {
      if (!go || !on) return
      if (!CALM.matches) requestAnimationFrame(step)
      const W = c.clientWidth, H = c.clientHeight, d = Math.min(devicePixelRatio || 1, 2)
      if (c.width !== Math.round(W * d)) c.width = Math.round(W * d), c.height = Math.round(H * d)
      t0 ||= ms
      const t = CALM.matches ? 4.6 : (ms - t0) / 1000 % T, x = s => (s - T / 2) * V * W * .5 + W / 2, y = H * .2, me = [W / 2, H * .5], fast = V * W * .5 / MACH
      if (CALM.matches) for (let i = 0; i < 12; i++) waves.push(t - i * .28)
      else { if (t < sent) { waves.length = 0; sent = -9 } if (t - sent > .28) waves.push(sent = t) }
      g.setTransform(d, 0, 0, d, 0, 0); g.clearRect(0, 0, W, H)
      for (const w of waves) { const r = (t - w) * fast, al = clamp(1 - r / (W * .55), 0, 1) * .55; if (al <= 0) continue; g.strokeStyle = `rgba(214,90,160,${al})`; g.lineWidth = 1.5; g.beginPath(); g.arc(x(w), y, r, 0, 7); g.stroke() }
      g.save(); g.translate(x(t), y); g.rotate(Math.PI / 2); g.scale(1.25, 1.25); g.translate(-12, -12); g.fillStyle = ACCENT; g.fill(SHAPE); g.restore()
      g.fillStyle = GOOD; g.beginPath(); g.arc(me[0], me[1], 5, 0, 7); g.fill()
      g.font = '12px system-ui,sans-serif'; g.fillStyle = '#eef2fa'; g.textAlign = 'center'; g.fillText('You', me[0], me[1] + 19)
      // below: the pitch as it is heard
      const near = (me[1] - y) / (V * W * .5), Yp = s => H * .82 - fall(s - T / 2 - near * MACH, MACH, near) * H * .22
      g.strokeStyle = '#1d2439'; g.lineWidth = 1; g.beginPath(); g.moveTo(16, H * .82); g.lineTo(W - 16, H * .82); g.stroke()
      g.fillStyle = '#96a0b6'; g.textAlign = 'left'; g.fillText('Higher', 16, H * .66); g.textAlign = 'right'; g.fillText('Lower', W - 16, H * .97)
      for (const [w, a] of [[9, .16], [2.5, 1]]) { g.strokeStyle = `rgba(116,230,242,${a})`; g.lineWidth = w; g.lineCap = 'round'; g.beginPath(); for (let s = 0; s <= t; s += .04) g.lineTo(16 + s / T * (W - 32), Yp(s)); g.stroke() }
      g.fillStyle = '#fff'; g.beginPath(); g.arc(16 + t / T * (W - 32), Yp(t), 4, 0, 7); g.fill()
    }
    requestAnimationFrame(step)
  }

  // ---- start
  const back = () => { if (!document.hidden) status() }
  document.addEventListener('visibilitychange', back)
  const heard = e => { if (e?.event && e.event !== 'flyover') return; if (e?.what === 'pass') next = Math.min(next, performance.now() + 500); status() }
  off = api.on?.(heard)
  const timer = setInterval(() => !document.hidden && status(), 2000)
  now = () => {
    on = false
    clearInterval(timer)
    if (typeof off === 'function') off()
    document.removeEventListener('visibilitychange', back)
    observe?.disconnect()
    brain?.end()
    view.end()
    root.remove()
  }
  root.fly = { get state() { return { lo, hi, made, head, rate, run, st, sky, mine, noBrain, searching, frame, heat: !!heat } } } // for the tests
  st = { mode: 'off', area: { set: true } }
  words()
  st.area = null
  api.send('open flyover').then(status)
  listen(); planes(); requestAnimationFrame(draw)
}
const SHAPE = new Path2D('M12 2.5c1 0 1.5 1.4 1.5 3v3.8l7.5 4.5v2l-7.5-2.2v4.2l2.2 1.7V21L12 20l-3.7 1v-1.5l2.2-1.7v-4.2L3 15.8v-2l7.5-4.5V5.5c0-1.6.5-3 1.5-3z')
function close() { const c = now; now = null; c?.() }
return { open, close }
})()
