// HTML for the web server. Included by web.cpp only.
#pragma once

// ------------------------------------------------------------ Status ---
static const char HOME_HTML[] = R"HTML(<!doctype html>
<html lang="en">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1">
<title>TIG Spot Timer</title>
<style>
body{margin:0;background:#1b1d21;color:#e6e6e6;font-family:system-ui,-apple-system,"Segoe UI",sans-serif}
main{max-width:420px;margin:0 auto;padding:16px}
nav{display:flex;gap:22px;margin-bottom:14px}
nav a{color:#8ab4f8;text-decoration:none;font-weight:600;padding-bottom:2px}
nav a.on{color:#fff;border-bottom:2px solid #8ab4f8}
.screen{background:#000;border:8px solid #2e3136;border-radius:12px;overflow:hidden;text-align:center;font-family:ui-monospace,Consolas,"Courier New",monospace;padding-bottom:14px}
.bar{font-size:30px;font-weight:700;padding:10px 0;background:#444;color:#fff}
.lbl{color:#8a8a8a;font-size:13px;letter-spacing:.12em;margin-top:16px}
.big{font-size:32px;color:#fff;margin-top:2px}
.time{color:#00e5ff}
.info{color:#ffd600;font-size:15px;margin-top:2px;min-height:1.2em}
hr{border:0;border-top:1px solid #333;margin:16px 12px 0}
.net{color:#bbb;font-size:14px;margin-top:10px}
.warn{color:#ff8a80;min-height:1.2em;font-size:14px}
.diag{color:#9aa0a6;font-size:13px;line-height:1.5;white-space:pre-wrap;word-break:break-word}
</style>
</head>
<body><main>
<nav><a href="/" class="on">Status</a><a href="/setup">Setup</a></nav>
<div class="screen">
  <div class="bar" id="bar">CONNECTING</div>
  <div class="lbl">UPTIME</div><div class="big time" id="up">--:--:--</div>
  <div class="lbl">PULSE WIDTH</div><div class="big" id="pw">---</div><div class="info" id="pwi"></div>
  <div class="lbl">LAST PULSE</div><div class="big" id="lp">---</div><div class="info" id="lpi"></div>
  <hr><div class="net" id="net"></div>
</div>
<p class="warn" id="warn"></p>
<p class="diag" id="diag"></p>
</main>
<script>
const $=id=>document.getElementById(id);
const COLORS={starting:["#444","#fff"],armed:["#00c853","#000"],postflow:["#00c8a8","#000"],
  release:["#ffd600","#000"],welding:["#e00000","#fff"],repeat:["#2962ff","#fff"],
  wait:["#ff8c00","#000"],fault:["#e00000","#fff"]};
const hms=s=>[Math.floor(s/3600),Math.floor(s/60)%60,s%60].map(v=>String(v).padStart(2,"0")).join(":");
async function tick(){
  try{
    const d=await (await fetch("/api/status",{cache:"no-store"})).json();
    const c=COLORS[d.state]||COLORS.fault, bar=$("bar");
    bar.textContent=d.bar;bar.style.background=c[0];bar.style.color=c[1];
    $("up").textContent=hms(d.uptime_s);
    $("pw").textContent=d.pulse_ms+" ms";
    $("pwi").textContent="pre "+d.preflow_ms+" + arc "+d.arc_ms+" ms";
    if(d.weld_count>0){
      $("lp").textContent=(d.last_pulse_us/1000).toFixed(2)+" ms";
      $("lpi").textContent="#"+d.weld_count+" at "+hms(d.last_weld_s);
    }else{$("lp").textContent="---";$("lpi").textContent="no weld yet";}
    $("net").textContent=d.net;
    const t=[];
    if(d.fault)t.push("Fault: "+d.fault);
    t.push("Last reset: "+d.last_reset);
    t.push("Since power-on: "+d.crash_resets+" crash, "+d.watchdog_resets+" watchdog, "+
      d.brownout_resets+" brown-out resets; "+d.timer_glitches+" timer glitches"+
      (d.last_glitch_s>=0?" (last "+(d.last_glitch_ms>0?"+":"")+d.last_glitch_ms+" ms at "+hms(d.last_glitch_s)+")":""));
    t.push("Memory: "+d.ram_free_kb+" KB internal RAM free (lowest "+d.ram_lowest_kb+" KB); PSRAM "+(d.psram_kb>0?"in use":"not used"));
    if(d.crash)t.push((d.crash_fresh?"Crash record (this reset): ":"Older crash record: ")+d.crash);
    $("diag").textContent=t.join("\n");
    $("warn").textContent="";
  }catch(e){$("warn").textContent="Connection lost, retrying...";}
  setTimeout(tick,500);
}
tick();
</script>
</body>
</html>
)HTML";

// ------------------------------------------------------------- Setup ---
static const char SETUP_HTML[] = R"HTML(<!doctype html>
<html lang="en">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1">
<title>TIG Spot Timer - Setup</title>
<style>
body{margin:0;background:#1b1d21;color:#e6e6e6;font-family:system-ui,-apple-system,"Segoe UI",sans-serif}
main{max-width:420px;margin:0 auto;padding:16px}
nav{display:flex;gap:22px;margin-bottom:14px}
nav a{color:#8ab4f8;text-decoration:none;font-weight:600;padding-bottom:2px}
nav a.on{color:#fff;border-bottom:2px solid #8ab4f8}
form{background:#24272c;border-radius:12px;padding:16px}
.row{margin-bottom:20px}
label{display:block;font-weight:600;margin-bottom:6px}
.in{display:flex;align-items:center;gap:10px}
input[type=number]{width:96px;font-size:18px;padding:6px 8px;background:#111;color:#fff;border:1px solid #555;border-radius:6px}
input[type=number]:invalid{border-color:#ff5252}
input[type=range]{flex:1;min-width:0;accent-color:#8ab4f8}
.unit{color:#9aa0a6}
.hint{color:#9aa0a6;font-size:13px;margin-top:4px}
.calc{background:#111;border-radius:8px;padding:10px 12px;font-family:ui-monospace,Consolas,monospace;line-height:1.8}
.calc b{color:#00e5ff;font-weight:600}
.note{color:#ffd600;font-size:13px;line-height:1.45}
button{font-size:17px;font-weight:600;padding:10px 24px;border:0;border-radius:8px;background:#8ab4f8;color:#000;cursor:pointer}
button:disabled{opacity:.5;cursor:default}
#msg{margin-left:12px;font-size:14px}
.ok{color:#69f0ae}.err{color:#ff8a80}
</style>
</head>
<body><main>
<nav><a href="/">Status</a><a href="/setup" class="on">Setup</a></nav>
<form id="f">
  <div class="row">
    <label for="arc">Weld pulse (arc time)</label>
    <div class="in"><input type="range" id="arcr" aria-label="Arc time slider"><input type="number" id="arc" required><span class="unit">ms</span></div>
    <div class="hint" id="arch"></div>
  </div>
  <div class="row">
    <label for="pre">Pre-flow</label>
    <div class="in"><input type="number" id="pre" required><span class="unit">s</span></div>
    <div class="hint" id="preh"></div>
  </div>
  <div class="row">
    <label for="post">Post-flow</label>
    <div class="in"><input type="number" id="post" required><span class="unit">s</span></div>
    <div class="hint" id="posth"></div>
  </div>
  <div class="row">
    <label for="rep">Continuous mode: repeat period</label>
    <div class="in"><input type="range" id="repr" aria-label="Repeat period slider"><input type="number" id="rep" required><span class="unit">ms</span></div>
    <div class="hint" id="reph"></div>
  </div>
  <div class="row calc">Spot, gas off: <b id="tot">-</b><br>Spot during post-flow: <b id="tpf">-</b><br>Held <span id="hold">1.0</span> s after a spot: <b id="cont">-</b></div>
  <p class="note err" id="contw"></p>
  <p class="note">Pre-flow and post-flow here do <b>not</b> change the welder. Set the same values on the welder's front panel: the timer needs them to time the arc.</p>
  <button id="save" type="submit">Save</button><span id="msg"></span>
</form>
</main>
<script>
const $=id=>document.getElementById(id);
let skip=true,margin=0,RL=[100,5000,10];
function setLimits(el,l,scale){el.min=l[0]/scale;el.max=l[1]/scale;el.step=l[2]/scale;}
function hint(l,scale,unit){const d=scale>1?1:0;
  return (l[0]/scale).toFixed(d)+" to "+(l[1]/scale).toFixed(d)+" "+unit+", in "+(l[2]/scale)+" "+unit+" steps";}
function values(){return{pre:Math.round(parseFloat($("pre").value)*1000),
  post:Math.round(parseFloat($("post").value)*1000),arc:parseInt($("arc").value,10),
  rep:parseInt($("rep").value,10)};}
// Longest repeat period for a post-flow: every repeat must start while the
// gas is still on (same rule as repeatMaxMs() in the firmware).
function repMax(post){if(!skip)return RL[1];const lim=post-margin;if(lim<=RL[0])return 0;
  return Math.min(RL[1],RL[0]+Math.floor((lim-1-RL[0])/RL[2])*RL[2]);}
function calc(){const v=values(),full=v.pre+v.arc,each=skip?v.arc:full;
  if(!isNaN(v.post)){const m=repMax(v.post);$("rep").max=$("repr").max=m;
    $("reph").textContent=RL[0]+" to "+m+" ms, in "+RL[2]+" ms steps. Torch switch open between two arcs while the trigger is held."+
      (skip?" The maximum follows the post-flow (post-flow - "+(margin/1000).toFixed(1)+" s), so every repeat starts with the gas still on: arc only.":"");
    $("contw").textContent=v.rep>m?"Too long for a "+(v.post/1000).toFixed(1)+" s post-flow: at most "+m+" ms.":"";}
  $("tot").textContent=isNaN(full)?"-":full+" ms (pre-flow + arc)";
  $("tpf").textContent=isNaN(full)?"-":skip?v.arc+" ms (arc only, gas still on)":full+" ms (welder runs pre-flow again)";
  $("cont").textContent=isNaN(full+v.rep)?"-":each+" ms on, "+v.rep+" ms off, until released";}
function pair(a,b){$(a).addEventListener("input",()=>{$(b).value=$(a).value;calc();});
  $(b).addEventListener("input",()=>{$(a).value=$(b).value;calc();});}
async function load(){
  const d=await (await fetch("/api/settings",{cache:"no-store"})).json(), L=d.limits;
  skip=d.skips_preflow_in_postflow;margin=d.postflow_margin_ms;RL=L.repeat_ms;
  $("hold").textContent=(d.continuous_hold_ms/1000).toFixed(1);
  setLimits($("arc"),L.arc_ms,1);setLimits($("arcr"),L.arc_ms,1);
  setLimits($("rep"),L.repeat_ms,1);setLimits($("repr"),L.repeat_ms,1);
  setLimits($("pre"),L.preflow_ms,1000);setLimits($("post"),L.postflow_ms,1000);
  $("arch").textContent=hint(L.arc_ms,1,"ms");
  $("preh").textContent=hint(L.preflow_ms,1000,"s");
  $("posth").textContent=hint(L.postflow_ms,1000,"s");
  $("arc").value=$("arcr").value=d.arc_ms;
  $("rep").value=$("repr").value=d.repeat_ms;
  $("pre").value=(d.preflow_ms/1000).toFixed(1);
  $("post").value=(d.postflow_ms/1000).toFixed(1);
  calc();
}
pair("arcr","arc");pair("repr","rep");
$("pre").addEventListener("input",calc);
$("post").addEventListener("input",calc);
$("f").addEventListener("submit",async e=>{
  e.preventDefault();
  const m=$("msg");
  if(!$("f").checkValidity()){$("f").reportValidity();return;}
  const v=values();
  $("save").disabled=true;m.className="";m.textContent="Saving...";
  try{
    const r=await fetch("/api/settings",{method:"POST",
      body:new URLSearchParams({preflow_ms:v.pre,postflow_ms:v.post,arc_ms:v.arc,repeat_ms:v.rep})});
    const d=await r.json();
    if(d.ok){m.className="ok";m.textContent="Saved. Applies from the next pulse.";}
    else{m.className="err";m.textContent=d.error;}
  }catch(err){m.className="err";m.textContent="No response from the timer.";}
  $("save").disabled=false;
});
load().catch(()=>{$("msg").className="err";$("msg").textContent="Could not load the settings.";});
</script>
</body>
</html>
)HTML";
