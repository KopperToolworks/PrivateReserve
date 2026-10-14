#pragma once
const char kMotionTracePage[] PROGMEM = R"HTML(
<!doctype html><html lang="en"><meta charset="utf-8"><meta name="viewport" content="width=device-width,initial-scale=1">
<title>Motion recording</title><style>
body{font:16px system-ui;background:#121820;color:#eee;max-width:1000px;margin:24px auto;padding:0 16px}a{color:#8cdbff}button{padding:12px;margin:4px;border-radius:6px}canvas{width:100%;height:160px;background:#1d2733;display:block;margin:10px 0}#readout{white-space:pre-wrap;min-height:4em}small{color:#bcc9d7}
</style><a href="/">Controller</a><h1>Motion recording</h1>
<p>Arm while the motor is idle, then operate the door with its normal controls. Recording does not move or stop the motor. Keep the path clear; do not use a person or body part as a test obstruction.</p>
<button id="arm">Arm next move</button><button id="freeze">Freeze recording</button> <a id="download" hidden>Download CSV</a>
<p id="status">Connecting...</p><p id="error" role="alert"></p>
<small>20 ms samples, approximately 60 seconds maximum. Keeps 3 seconds after a stop. Download before arming again; recordings are held in RAM and lost on reboot. Encoder speed measures belt motion, not door motion through the spring.</small>
<canvas id="pwm" width="1000" height="160" aria-label="PWM duty versus time"></canvas>
<canvas id="speed" width="1000" height="160" aria-label="Encoder counts per second versus time"></canvas>
<canvas id="amps" width="1000" height="160" aria-label="Motor current versus time"></canvas>
<pre id="readout">Move the pointer over a graph to inspect synchronized readings.</pre>
<script>
const $=id=>document.getElementById(id);let rows=[],csv='',loaded=false,url='',hover=-1;
async function action(name){try{const r=await fetch('/api/motion/'+name,{method:'POST'});if(!r.ok)throw Error(await r.text());if(name==='arm'){loaded=false;rows=[];$('download').hidden=true;draw();}$('error').textContent='';}catch(e){$('error').textContent=e.message;}}
$('arm').onclick=()=>action('arm');$('freeze').onclick=()=>action('freeze');
const graphs=[['pwm','PWM duty (%)',r=>Number(r[4])*100/1023],['speed','Encoder speed (counts/s)',r=>(Number(r[8])&16)?Number(r[2]):NaN],['amps','Current magnitude (A)',r=>Math.abs(Number(r[3]))]];
function draw(){for(const [id,label,value] of graphs){const c=$(id),g=c.getContext('2d');g.clearRect(0,0,c.width,c.height);g.fillStyle='#eee';g.font='14px system-ui';g.fillText(label,10,18);if(!rows.length)continue;
const vals=rows.map(value).filter(Number.isFinite),lo=Math.min(0,...vals),hi=Math.max(id==='pwm'?100:1,...vals),span=hi-lo||1,end=Math.max(1,Number(rows.at(-1)[0]));
g.fillText(hi.toFixed(2),4,40);g.fillText(lo.toFixed(2),4,133);g.fillText('0 s',64,155);g.fillText((end/1000).toFixed(2)+' s',925,155);
g.strokeStyle='#80d4ff';g.beginPath();let connected=false;rows.forEach(r=>{const v=value(r);if(!Number.isFinite(v)){connected=false;return;}const x=65+Number(r[0])/end*920,y=130-(v-lo)/span*95;if(connected)g.lineTo(x,y);else g.moveTo(x,y);connected=true;});g.stroke();if(hover>=0&&rows[hover]){const x=65+Number(rows[hover][0])/end*920;g.strokeStyle='#ffcc77';g.beginPath();g.moveTo(x,25);g.lineTo(x,135);g.stroke();}}}
for(const [id] of graphs)$(id).onpointermove=e=>{if(!rows.length)return;const box=e.target.getBoundingClientRect(),t=Math.max(0,Math.min(1,((e.clientX-box.left)*1000/box.width-65)/920))*Number(rows.at(-1)[0]);hover=rows.reduce((best,r,i)=>Math.abs(Number(r[0])-t)<Math.abs(Number(rows[best][0])-t)?i:best,0);const r=rows[hover],f=Number(r[8]);$('readout').textContent=`${(Number(r[0])/1000).toFixed(3)} s | PWM ${(Number(r[4])*100/1023).toFixed(1)}% | speed ${f&16?r[2]:'invalid'} counts/s | current ${r[3]} A\nDirection: ${r[7]} | phase: ${r[5]} | fault: ${r[6]}\nOPEN ${f&1?'TRIPPED':'CLEAR'} | CLOSE ${f&2?'TRIPPED':'CLEAR'} | encoder ${f&4?'healthy':'unhealthy'} | reference ${f&8?'known':'unknown'} | switches ${f&32?'bench/forced':'physical'}`;draw();};
async function poll(){try{const s=await(await fetch('/api/motion/status')).json();$('status').textContent=`${s.state}: ${s.samples} samples — ${s.reason} | build ${s.build}`;$('arm').disabled=s.moving||s.state==='recording';if(s.state==='armed'||s.state==='recording')loaded=false;if(s.state==='frozen'&&!s.moving&&!loaded){const r=await fetch('/api/motion.csv');if(!r.ok)throw Error(await r.text());csv=await r.text();rows=csv.trim().split('\n').filter(l=>l&&!l.startsWith('#')).slice(1).map(l=>l.split(','));loaded=true;hover=-1;if(url)URL.revokeObjectURL(url);url=URL.createObjectURL(new Blob([csv],{type:'text/csv'}));$('download').href=url;$('download').download='motion-'+new Date().toISOString().replaceAll(':','-')+'.csv';$('download').hidden=false;draw();}}catch(e){$('error').textContent=e.message;}finally{setTimeout(poll,500);}}poll();draw();
</script></html>
)HTML";
