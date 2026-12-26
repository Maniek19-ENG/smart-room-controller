// ─────────────────────────────────────────────────────────────
// DASHBOARD HTML
//
// Stored in a separate header to avoid the Arduino IDE
// preprocessor mangling JavaScript inside C++ raw literals.
// ─────────────────────────────────────────────────────────────
#ifndef DASHBOARD_H
#define DASHBOARD_H

static const char DASHBOARD_HTML[] PROGMEM = R"rawliteral(
<!DOCTYPE html>
<html>
<head>
<meta charset="UTF-8">
<title>Smart Room Dashboard</title>
<script src="https://cdn.jsdelivr.net/npm/chart.js"></script>
<style>
  body{font-family:Arial;background:#0f172a;color:white;text-align:center;padding-top:30px;margin:0}
  h1{margin-bottom:8px}
  #status{font-size:13px;color:#64748b;margin-bottom:20px}
  .grid{display:grid;grid-template-columns:repeat(auto-fit,minmax(200px,1fr));gap:14px;width:92%;margin:auto}
  .card{background:#1e293b;padding:18px;border-radius:14px;box-shadow:0 0 10px #000}
  .card h2{margin:0 0 6px 0;font-size:16px;color:#94a3b8}
  .value{font-size:30px;color:#38bdf8}
  .state{font-size:26px;color:#fbbf24;font-weight:bold;text-transform:uppercase}
  .on{font-size:30px;color:#22c55e;font-weight:bold}
  .off{font-size:30px;color:#ef4444}
  .timer{font-size:12px;color:#94a3b8;margin-top:4px}
  canvas{background:#1e293b;border-radius:10px;padding:10px;width:90%!important;margin-top:8px}
  button{padding:10px 24px;margin-top:18px;border:none;border-radius:10px;cursor:pointer;background:#22c55e;color:white;font-size:15px}
</style>
</head>
<body>
<h1>&#127968; Smart Room Dashboard</h1>
<div id="status">Connecting&#8230;</div>
<div class="grid">
  <div class="card"><h2>Temperature</h2><div class="value" id="temp">--</div></div>
  <div class="card"><h2>Humidity</h2><div class="value" id="hum">--</div></div>
  <div class="card"><h2>Motion</h2><div class="value" id="motion">--</div></div>
  <div class="card"><h2>Sound RMS</h2><div class="value" id="sound">--</div></div>
  <div class="card"><h2>Light (LDR)</h2><div class="value" id="ldr">--</div></div>
  <div class="card"><h2>Room State</h2><div class="state" id="state">--</div></div>
  <div class="card"><h2>&#128161; Light</h2><div class="value" id="light">--</div><div class="timer" id="lightTime"></div></div>
  <div class="card"><h2>&#127744; Fan</h2><div class="value" id="fan">--</div><div class="timer" id="fanTime"></div></div>
  <div class="card"><h2>&#128293; Heater</h2><div class="value" id="heater">--</div><div class="timer" id="heaterTime"></div></div>
</div>
<h2 style="margin-top:36px;">&#128200; Temperature vs Time</h2>
<canvas id="tempChart"></canvas>
<h2>&#128200; Sound RMS vs Time</h2>
<canvas id="soundChart"></canvas>
<button onclick="fetchData()">Refresh Now</button>
<script>
const ESP_URL="/data";
let t=0,labels=[],tData=[],sData=[];
function mkChart(id,label,color,data){
  return new Chart(document.getElementById(id),{
    type:"line",data:{labels,datasets:[{label,data,borderColor:color,borderWidth:2,fill:false,tension:0.3}]},
    options:{animation:false,plugins:{legend:{labels:{color:"white"}}},
      scales:{x:{ticks:{color:"#94a3b8"},title:{display:true,text:"Time(s)",color:"#94a3b8"}},
              y:{ticks:{color:"#94a3b8"},title:{display:true,text:label,color:"#94a3b8"}}}}});
}
const tc=mkChart("tempChart","Temp (°C)","#38bdf8",tData);
const sc=mkChart("soundChart","Sound RMS","#fbbf24",sData);
function dev(id,on,rem){
  document.getElementById(id).innerText=on?"ON":"OFF";
  document.getElementById(id).className=on?"on":"off";
  document.getElementById(id+"Time").innerHTML=(on&&rem>0)?"&#9201; "+rem+"s left":"";
}
async function fetchData(){
  try{
    const d=await(await fetch(ESP_URL)).json();
    document.getElementById("status").innerHTML="&#10003; Connected, "+new Date().toLocaleTimeString();
    document.getElementById("temp").innerText=d.temperature.toFixed(1)+" °C";
    document.getElementById("hum").innerText=d.humidity.toFixed(1)+" %";
    document.getElementById("motion").innerText=d.motion?"Detected":"None";
    document.getElementById("sound").innerText=d.sound;
    document.getElementById("ldr").innerText=d.ldr==1?"Dark":"Light";
    document.getElementById("state").innerText=d.state;
    dev("light",d.light,d.lightRemaining);
    dev("fan",d.fan,d.fanRemaining);
    dev("heater",d.heater,d.heaterRemaining);
    t++;labels.push(t);tData.push(d.temperature);sData.push(d.sound);
    if(labels.length>30){labels.shift();tData.shift();sData.shift();}
    tc.update();sc.update();
  }catch(e){document.getElementById("status").innerHTML="&#10007; No connection, retrying…";}
}
setInterval(fetchData,2400);fetchData();
</script>
</body>
</html>
)rawliteral";

#endif
