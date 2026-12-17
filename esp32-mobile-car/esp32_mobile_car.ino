/*
  ESP32 DevKit V1 - Mobile (Phone) Controlled Wi-Fi Car
  -----------------------------------------------------
  The ESP32 creates its own Wi-Fi hotspot. Connect your phone to it, open
  http://192.168.4.1 in the browser and drive with the on-screen joystick.
  No app install and no router needed.

  Drive: 4WD - the two left motors are wired in parallel to OUT1/OUT2 and
  the two right motors in parallel to OUT3/OUT4 (also works as 2WD).
  Motor driver: L298N (default) or TB6612FNG - same pin logic.
  No extra libraries needed. Works with ESP32 Arduino core 2.x and 3.x.

  Safety features:
    - Failsafe: motors stop if no command arrives for FAILSAFE_MS
      (phone out of range, browser closed, Wi-Fi dropped).
    - Acceleration ramp: protects the gearbox and avoids current spikes
      that can brown-out/reset the ESP32.
    - Emergency STOP button with active braking.

  Troubleshooting:
    - The phone page shows "Left / Right" motor values sent back by the car.
      If they change when you move the joystick but the wheels don't turn,
      the problem is wiring or power, not Wi-Fi.
    - If the car resets (usually a power dip when the motors start), the
      page shows "Car restarted" with the reason.
    - Open Serial Monitor (115200 baud). It prints why the ESP32 last
      restarted, when a phone joins or leaves the hotspot, and every drive
      change. Type  t  and press Enter to run a motor test without the phone.
*/

#include <WiFi.h>
#include <WebServer.h>
#include <esp_system.h>

// ======================= USER SETTINGS =======================
const char* AP_SSID = "ESP32-Car";
const char* AP_PASS = "drive1234";      // must be at least 8 characters

// Motor driver pins (all safe, non-strapping GPIOs on the DevKit V1)
const int PIN_ENA = 32;   // Left motor speed (PWM)
const int PIN_IN1 = 33;   // Left motor direction A
const int PIN_IN2 = 25;   // Left motor direction B
const int PIN_IN3 = 26;   // Right motor direction A
const int PIN_IN4 = 27;   // Right motor direction B
const int PIN_ENB = 13;   // Right motor speed (PWM)

const int PIN_STATUS_LED = 2;   // on-board blue LED (no wiring needed)

// Flip these if a side drives the wrong way (or swap its motor wires)
const bool LEFT_INVERT  = false;
const bool RIGHT_INVERT = false;

// Tuning
const uint32_t PWM_FREQ     = 500;  // Hz. L298N: 500 Hz gives the most torque. TB6612FNG: up to 20 kHz (silent)
const uint8_t  PWM_RES      = 8;    // bits -> duty 0..255
const int      MIN_DUTY     = 110;  // below this the motors only hum. 4WD: 110-130, 2WD: ~90
const uint32_t KICK_MS      = 150;  // full power for this long when starting from stop (0 = off)
const int      DEADZONE     = 8;    // joystick % ignored around the centre
const int      RAMP_UP      = 10;   // duty change per tick when speeding up
const int      RAMP_DOWN    = 25;   // duty change per tick when slowing down
const uint32_t RAMP_TICK_MS = 10;
const uint32_t FAILSAFE_MS  = 800;  // stop if no command for this long
const uint32_t BRAKE_MS     = 300;  // how long the emergency brake is held
// =============================================================

WebServer http(80);

struct Motor {
  int en, inA, inB;
  uint8_t channel;    // LEDC channel (only used on core 2.x)
  bool invert;
  int current;        // signed duty actually applied (-255..255)
  int target;         // signed duty requested     (-255..255)
  uint32_t kickUntil; // non-zero while the start-up kick is running
};

Motor leftMotor  = {PIN_ENA, PIN_IN1, PIN_IN2, 0, LEFT_INVERT,  0, 0, 0};
Motor rightMotor = {PIN_ENB, PIN_IN3, PIN_IN4, 1, RIGHT_INVERT, 0, 0, 0};

int      maxDuty        = 255;  // set from the speed slider (default 100%)
uint32_t lastCmdMs      = 0;
uint32_t lastRampMs     = 0;
uint32_t brakeUntilMs   = 0;
bool     failsafeActive = true;
int      lastStations   = -1;
uint32_t lastStationChk = 0;
const char* resetReason = "power-on";

// Why did the ESP32 last restart? "brownout" = the supply voltage dipped.
const char* getResetReason() {
  switch (esp_reset_reason()) {
    case ESP_RST_POWERON:  return "power-on";
    case ESP_RST_BROWNOUT: return "brownout";
    case ESP_RST_PANIC:    return "crash";
    case ESP_RST_INT_WDT:
    case ESP_RST_TASK_WDT:
    case ESP_RST_WDT:      return "watchdog";
    case ESP_RST_SW:       return "software";
    case ESP_RST_EXT:      return "reset-button";
    default:               return "other";
  }
}

// ---------------- PWM helpers (core 2.x and 3.x) ----------------
void pwmAttach(const Motor& m) {
#if defined(ESP_ARDUINO_VERSION_MAJOR) && ESP_ARDUINO_VERSION_MAJOR >= 3
  ledcAttach(m.en, PWM_FREQ, PWM_RES);
#else
  ledcSetup(m.channel, PWM_FREQ, PWM_RES);
  ledcAttachPin(m.en, m.channel);
#endif
}

void pwmWrite(const Motor& m, int duty) {
#if defined(ESP_ARDUINO_VERSION_MAJOR) && ESP_ARDUINO_VERSION_MAJOR >= 3
  ledcWrite(m.en, duty);
#else
  ledcWrite(m.channel, duty);
#endif
}

// ---------------- Motor control ----------------
// speed: -255 (full reverse) .. 0 (coast) .. 255 (full forward)
void applyMotor(const Motor& m, int speed) {
  if (m.invert) speed = -speed;
  if (speed > 0) {
    digitalWrite(m.inA, HIGH);
    digitalWrite(m.inB, LOW);
  } else if (speed < 0) {
    digitalWrite(m.inA, LOW);
    digitalWrite(m.inB, HIGH);
  } else {
    digitalWrite(m.inA, LOW);   // coast
    digitalWrite(m.inB, LOW);
  }
  pwmWrite(m, abs(speed));
}

void brakeMotor(const Motor& m) {
  digitalWrite(m.inA, HIGH);    // both inputs HIGH = short brake (L298N & TB6612)
  digitalWrite(m.inB, HIGH);
  pwmWrite(m, 255);
}

void stopAll() {
  leftMotor.target = rightMotor.target = 0;
}

void emergencyStop() {
  stopAll();
  leftMotor.current = rightMotor.current = 0;
  leftMotor.kickUntil = rightMotor.kickUntil = 0;
  brakeMotor(leftMotor);
  brakeMotor(rightMotor);
  brakeUntilMs = millis() + BRAKE_MS;
  Serial.println("EMERGENCY STOP");
}

// Joystick percent (-100..100) -> signed PWM duty with a minimum start duty
int pctToDuty(int pct) {
  if (pct == 0) return 0;
  int top = max(maxDuty, MIN_DUTY);
  int mag = MIN_DUTY + (long)abs(pct) * (top - MIN_DUTY) / 100;
  return pct > 0 ? mag : -mag;
}

// Arcade drive: y = forward/back, x = turn. Both -100..100.
void setDrive(int x, int y) {
  x = constrain(x, -100, 100);
  y = constrain(y, -100, 100);
  if (abs(x) < DEADZONE) x = 0;
  if (abs(y) < DEADZONE) y = 0;

  int l = y + x;
  int r = y - x;
  int biggest = max(abs(l), abs(r));
  if (biggest > 100) {          // keep the turn ratio while staying in range
    l = l * 100 / biggest;
    r = r * 100 / biggest;
  }
  int newLeft  = pctToDuty(l);
  int newRight = pctToDuty(r);
  if (newLeft != leftMotor.target || newRight != rightMotor.target) {
    Serial.printf("Drive x=%d y=%d -> left=%d right=%d\n", x, y, newLeft, newRight);
  }
  leftMotor.target  = newLeft;
  rightMotor.target = newRight;
}

// Move `current` toward `target` gradually; slowing down is faster than speeding up.
// Starting from stop, the motor gets a short full-power kick to break free.
void rampMotor(Motor& m, uint32_t now) {
  if (m.kickUntil) {
    bool cancel = (m.target == 0) || ((m.target > 0) != (m.current > 0));
    if (!cancel && (int32_t)(now - m.kickUntil) < 0) return;  // still kicking
    m.kickUntil = 0;
    applyMotor(m, m.current);   // drop back to the normal speed
  }
  if (m.current == m.target) return;
  if (m.current == 0) {         // skip the dead band where the motor only hums
    int jump = min(MIN_DUTY, abs(m.target));
    m.current = m.target > 0 ? jump : -jump;
    if (KICK_MS > 0) {
      applyMotor(m, m.current > 0 ? 255 : -255);
      m.kickUntil = (now + KICK_MS) | 1;    // never 0
    } else {
      applyMotor(m, m.current);
    }
    return;
  }
  bool slowingDown = (m.target == 0) ||
                     (abs(m.target) < abs(m.current)) ||
                     ((m.target > 0) != (m.current > 0));
  int step = slowingDown ? RAMP_DOWN : RAMP_UP;
  int diff = m.target - m.current;
  if (abs(diff) <= step) m.current = m.target;
  else m.current += (diff > 0 ? step : -step);
  applyMotor(m, m.current);
}

// Serial Monitor test: each side forward then backward, no phone needed.
void motorTest() {
  Serial.println("Motor test (full power): LEFT forward");
  applyMotor(leftMotor, 255);  delay(1000); applyMotor(leftMotor, 0);  delay(300);
  Serial.println("Motor test: LEFT backward");
  applyMotor(leftMotor, -255); delay(1000); applyMotor(leftMotor, 0);  delay(300);
  Serial.println("Motor test: RIGHT forward");
  applyMotor(rightMotor, 255);  delay(1000); applyMotor(rightMotor, 0); delay(300);
  Serial.println("Motor test: RIGHT backward");
  applyMotor(rightMotor, -255); delay(1000); applyMotor(rightMotor, 0);
  leftMotor.current = leftMotor.target = 0;
  rightMotor.current = rightMotor.target = 0;
  leftMotor.kickUntil = rightMotor.kickUntil = 0;
  Serial.println("Motor test done");
}

// ---------------- Web page (served from flash) ----------------
const char INDEX_HTML[] PROGMEM = R"rawliteral(
<!DOCTYPE html><html><head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1,maximum-scale=1,user-scalable=no">
<title>ESP32 Car</title>
<style>
  *{box-sizing:border-box;-webkit-tap-highlight-color:transparent;user-select:none;-webkit-user-select:none}
  html,body{margin:0;height:100%;background:#12141a;color:#e8eaf0;font-family:system-ui,sans-serif;touch-action:none;overflow:hidden}
  .wrap{display:flex;flex-wrap:wrap;align-items:center;justify-content:space-around;gap:16px;height:100%;padding:16px}
  #joy{position:relative;width:min(70vw,70vh,300px);aspect-ratio:1;border-radius:50%;
       background:radial-gradient(circle,#252a36 0%,#1b1f29 70%);border:2px solid #343b4d;touch-action:none}
  #knob{position:absolute;left:50%;top:50%;width:36%;aspect-ratio:1;margin:-18% 0 0 -18%;border-radius:50%;
        background:#4f8cff;box-shadow:0 4px 18px #4f8cff66;pointer-events:none}
  .panel{display:flex;flex-direction:column;gap:12px;min-width:200px}
  .status{font-size:14px;padding:6px 10px;border-radius:999px;background:#3a1f24;color:#ff8a8a;text-align:center}
  .status.ok{background:#1d3324;color:#7be29a}
  #motors{font-size:14px;color:#9aa3b5;text-align:center;font-variant-numeric:tabular-nums}
  label{font-size:14px;color:#9aa3b5}
  input[type=range]{width:100%;accent-color:#4f8cff;touch-action:none}
  .note{font-size:13px;line-height:1.4;padding:8px 10px;border-radius:10px;background:#3a2f16;color:#f3cf7a}
  #stop{font-size:20px;font-weight:700;padding:18px;border:0;border-radius:12px;background:#d33b3b;color:#fff;touch-action:none}
</style></head><body>
<div class="wrap">
  <div id="joy"><div id="knob"></div></div>
  <div class="panel">
    <div id="status" class="status">Connecting...</div>
    <div id="motors">Left 0 &nbsp;|&nbsp; Right 0</div>
    <div id="help" class="note" hidden>Check: phone is on <b>ESP32-Car</b> Wi-Fi, <b>mobile data is OFF</b>, and the car is switched on. Then reload this page.</div>
    <div id="warn" class="note" hidden></div>
    <label>Max speed: <span id="spdv">100</span>%</label>
    <input id="spd" type="range" min="30" max="100" value="100">
    <button id="stop">STOP</button>
  </div>
</div>
<script>
let jx=0, jy=0, active=null, busy=false, lastOk=0, lastUp=-1, restarts=0;
const $=id=>document.getElementById(id);
const joy=$('joy'), knob=$('knob'), st=$('status'), spd=$('spd');

// ---- Joystick ----
function setKnob(dx,dy){ knob.style.transform='translate('+dx+'px,'+dy+'px)'; }
function moveJoy(e){
  const r=joy.getBoundingClientRect(), R=r.width/2, max=R-knob.offsetWidth/2;
  let dx=e.clientX-(r.left+R), dy=e.clientY-(r.top+R);
  const d=Math.hypot(dx,dy);
  if(d>max){ dx=dx*max/d; dy=dy*max/d; }
  setKnob(dx,dy);
  jx=Math.round(dx/max*100); jy=Math.round(-dy/max*100);
}
function releaseJoy(){ active=null; jx=jy=0; setKnob(0,0); }
joy.addEventListener('pointerdown',e=>{ active=e.pointerId; joy.setPointerCapture(e.pointerId); moveJoy(e); });
joy.addEventListener('pointermove',e=>{ if(e.pointerId===active) moveJoy(e); });
['pointerup','pointercancel','lostpointercapture'].forEach(t=>
  joy.addEventListener(t,e=>{ if(e.pointerId===active) releaseJoy(); }));

// ---- Send the joystick to the car ~15x per second (also acts as heartbeat) ----
async function tick(){
  if(busy) return;
  busy=true;
  const ctl=new AbortController(), timer=setTimeout(()=>ctl.abort(),1500);
  try{
    const res=await fetch('/drive?x='+jx+'&y='+jy+'&s='+spd.value,{cache:'no-store',signal:ctl.signal});
    const t=(await res.text()).split(',');   // "left,right,uptimeSeconds,lastResetReason"
    $('motors').innerHTML='Left '+t[0]+' &nbsp;|&nbsp; Right '+t[1];
    st.textContent='Connected'; st.className='status ok'; lastOk=Date.now(); $('help').hidden=true;
    const up=+t[2], why=t[3];
    if((lastUp>=0 && up<lastUp) || (lastUp<0 && why==='brownout' && up<120)){
      restarts++;
      const w=$('warn'); w.hidden=false;
      w.innerHTML='Car restarted'+(restarts>1?' '+restarts+' times':'')+' (reason: <b>'+why+'</b>). '+
        (why==='brownout'?'The battery voltage dipped when the motors started: charge the batteries and check the buck converter and the 1000 &micro;F capacitor.':'');
    }
    lastUp=up;
  }catch(e){
  }finally{ clearTimeout(timer); busy=false; }
}
setInterval(tick,80);
// No reply for 2 seconds -> show the problem
setInterval(()=>{ if(Date.now()-lastOk>2000){ st.textContent='No response from car'; st.className='status'; $('help').hidden=false; } },500);

// ---- Controls ----
spd.addEventListener('input',e=>{ $('spdv').textContent=e.target.value; });
function doStop(){ releaseJoy(); fetch('/stop',{cache:'no-store'}).catch(()=>{}); }
$('stop').addEventListener('pointerdown',doStop);

// Stop if the page is hidden (screen locked, app switched)
document.addEventListener('visibilitychange',()=>{ if(document.hidden) doStop(); });
</script></body></html>
)rawliteral";

// ---------------- HTTP handlers ----------------
void handleRoot() {
  http.send_P(200, "text/html", INDEX_HTML);
}

// /drive?x=..&y=..&s=..   x,y: -100..100   s: max speed % (30..100)
// Replies "left,right,uptimeSeconds,lastResetReason" (motor duty -255..255).
void handleDrive() {
  lastCmdMs = millis();
  if (http.hasArg("s")) {
    maxDuty = map(constrain(http.arg("s").toInt(), 30, 100), 0, 100, 0, 255);
  }
  if (brakeUntilMs == 0) {
    setDrive(http.arg("x").toInt(), http.arg("y").toInt());
  }
  char reply[48];
  snprintf(reply, sizeof(reply), "%d,%d,%lu,%s", leftMotor.target, rightMotor.target,
           (unsigned long)(millis() / 1000), resetReason);
  http.sendHeader("Cache-Control", "no-store");
  http.send(200, "text/plain", reply);
}

void handleStop() {
  lastCmdMs = millis();
  emergencyStop();
  char reply[48];
  snprintf(reply, sizeof(reply), "0,0,%lu,%s", (unsigned long)(millis() / 1000), resetReason);
  http.send(200, "text/plain", reply);
}

// ---------------- Setup / loop ----------------
void setup() {
  Serial.begin(115200);
  resetReason = getResetReason();

  int outputs[] = {PIN_IN1, PIN_IN2, PIN_IN3, PIN_IN4, PIN_STATUS_LED};
  for (int p : outputs) {
    pinMode(p, OUTPUT);
    digitalWrite(p, LOW);
  }
  pwmAttach(leftMotor);
  pwmAttach(rightMotor);
  applyMotor(leftMotor, 0);
  applyMotor(rightMotor, 0);

  WiFi.mode(WIFI_AP);
  WiFi.softAP(AP_SSID, AP_PASS);
  WiFi.setSleep(false);            // lower, steadier latency
  Serial.printf("\nWi-Fi: %s  password: %s\nOpen http://%s\n",
                AP_SSID, AP_PASS, WiFi.softAPIP().toString().c_str());
  Serial.printf("Last restart reason: %s\n", resetReason);
  if (strcmp(resetReason, "brownout") == 0) {
    Serial.println("WARNING: brownout = supply voltage dipped. Check battery, buck converter and capacitor.");
  }
  Serial.println("Type t + Enter in Serial Monitor to test the motors.");

  http.on("/", handleRoot);
  http.on("/drive", handleDrive);
  http.on("/stop", handleStop);
  http.on("/favicon.ico", []() { http.send(204); });
  http.onNotFound(handleRoot);
  http.begin();
}

void loop() {
  http.handleClient();

  if (Serial.available()) {
    char c = Serial.read();
    if (c == 't' || c == 'T') motorTest();
  }

  uint32_t now = millis();

  // Report phones joining/leaving the hotspot
  if (now - lastStationChk >= 1000) {
    lastStationChk = now;
    int n = WiFi.softAPgetStationNum();
    if (n != lastStations) {
      Serial.printf("Phones connected to %s: %d\n", AP_SSID, n);
      lastStations = n;
    }
  }

  // Failsafe: no command recently -> stop
  bool timedOut = (now - lastCmdMs > FAILSAFE_MS);
  if (timedOut && !failsafeActive) {
    stopAll();
    Serial.println("Failsafe: no commands from phone, stopping");
  } else if (!timedOut && failsafeActive) {
    Serial.println("Receiving commands from phone");
  }
  failsafeActive = timedOut;

  // Hold the brake briefly after an emergency stop, then release to coast
  bool braking = (brakeUntilMs != 0);
  if (braking && now >= brakeUntilMs) {
    brakeUntilMs = 0;
    braking = false;
    applyMotor(leftMotor, 0);
    applyMotor(rightMotor, 0);
  }
  if (!braking && now - lastRampMs >= RAMP_TICK_MS) {
    lastRampMs = now;
    rampMotor(leftMotor, now);
    rampMotor(rightMotor, now);
  }

  // Status LED: solid = phone is sending commands, blinking = waiting
  digitalWrite(PIN_STATUS_LED, !timedOut ? HIGH : ((now / 500) % 2));
}
