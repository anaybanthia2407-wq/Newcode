# ESP32 Mobile-Controlled Car

A 4WD (or 2WD) robot car driven from your phone's browser. The ESP32 DevKit V1 creates its own Wi-Fi hotspot and serves a control page with a touch joystick, a speed slider and an emergency STOP. You don't need to install an app, a router or any extra Arduino library.

```
 Phone (browser)  ──Wi-Fi──►  ESP32 DevKit V1  ──PWM + direction──►  L298N  ──►  DC gear motors
  joystick page    HTTP        (hotspot 192.168.4.1)                 motor driver
```

## How it works

- The phone connects to the `ESP32-Car` hotspot and opens `http://192.168.4.1`.
- The page sends the joystick position about 15 times a second as small web requests (`/drive?x=..&y=..`) to the same address the page came from.
- The car replies with the left and right motor values, which the page shows under the status, so you can see that commands are arriving.
- The ESP32 mixes the joystick into left and right wheel speeds ("arcade drive"), so you can steer while moving and spin in place.
- **Failsafe:** if no command arrives for 600 ms (out of range, phone locked, browser closed), the car stops.
- **Ramping:** speed changes are smoothed. This protects the plastic gearboxes and avoids current spikes that can reset the ESP32.

## Materials required

This list is for the **4-wheel (4WD)** build: four motors, with the two on each side wired together.

| # | Item | Qty | Notes | Approx. cost (₹) |
|---|------|-----|-------|-----------------|
| 1 | ESP32 DevKit V1 (30-pin) | 1 | The controller | 350–450 |
| 2 | L298N motor driver module (with heatsink) | 1 | One driver runs all 4 motors: 2 motors per channel. Its 2 A per channel handles two TT motors in parallel. | 120–180 |
| 3 | 4WD robot chassis kit | 1 | 2 acrylic plates, **4 × TT gear motors** (3–6 V, 1:48), **4 wheels**, motor brackets, brass spacers and screws | 450–750 |
| 4 | 18650 Li-ion cells, **high-drain** (protected) | 2 | 2 in series = 7.4 V. Four motors draw 1–2 A while driving and 4 A+ when starting, so buy genuine ≥10 A cells (e.g. Samsung 25R, LG HG2, Molicel P26A). Avoid fake "9800 mAh" cells. | 200–350 each |
| 5 | 2 × 18650 battery holder (series) | 1 | With leads, or a 2S holder with a built-in switch | 40–80 |
| 6 | Rocker/slide switch, rated ≥ 3 A | 1 | Main power switch | 15–30 |
| 7 | Mini buck converter (MP1584 or LM2596), set to 5 V | 1 | **Recommended for 4WD.** It powers the ESP32 separately so the motors' start-up current can't reset it. | 50–100 |
| 8 | Electrolytic capacitor 1000 µF, ≥ 16 V | 1 | Across the L298N +12V and GND terminals | 10 |
| 9 | Ceramic capacitor 0.1 µF (104) | 4 | One soldered across each motor's terminals, to reduce electrical noise | 5 |
| 10 | Jumper wires (female-female, male-female) | ~15 | ESP32 to L298N signal wires | 60–100 |
| 11 | Hook-up wire 22 AWG (red and black), ~1 m each | 1 set | Motor and battery wires. Jumper wires are too thin for motor current. | 40–60 |
| 12 | Heat-shrink tubing / insulation tape | 1 | Insulate the soldered motor joints | 30 |
| 13 | Zip ties, double-sided foam tape, M3 screws/standoffs | 1 set | Mount the ESP32, L298N and battery on the top plate | 50–80 |
| 14 | Micro-USB **data** cable | 1 | For programming. Some cables are charge-only and won't work. | — |
| 15 | 18650 charger | 1 | Never charge Li-ion without a proper charger | 200–400 |

**Estimated total:** about ₹2,000–3,000 (without the charger).

**Tools:** soldering iron and solder, small screwdriver set, multimeter (needed to set the buck converter to 5 V), wire stripper/cutter.

> **2WD instead?** Use a 2WD chassis kit (2 motors and a caster wheel). In that case the buck converter is optional, and only 2 × 0.1 µF capacitors are needed.

## Wiring

### ESP32 to L298N

| L298N pin | ESP32 pin | Function |
|-----------|-----------|----------|
| ENA | GPIO32 (D32) | Left motor speed (PWM). **Remove the ENA jumper cap.** |
| IN1 | GPIO33 (D33) | Left direction A |
| IN2 | GPIO25 (D25) | Left direction B |
| IN3 | GPIO26 (D26) | Right direction A |
| IN4 | GPIO27 (D27) | Right direction B |
| ENB | GPIO13 (D13) | Right motor speed (PWM). **Remove the ENB jumper cap.** |
| GND | GND | **Common ground is mandatory** |

All six motor pins are on the same side of the DevKit V1 header, which keeps wiring tidy. They avoid the ESP32's boot-strapping pins (0, 2, 5, 12, 15) and the input-only pins (34–39), so the motors won't twitch at power-on.

### Motors and power (4WD)

```
 Battery (+) ─ Switch ─┬──────────────┬─ L298N +12V
                       │              │
                  [1000µF cap]   Buck IN+   Buck OUT+ (5.0V) ─── ESP32 VIN
                       │              │
 Battery (−) ──────────┴──────────────┴─ L298N GND ─── Buck IN−/OUT− ─── ESP32 GND

 L298N OUT1/OUT2 ──┬── Front-left motor
                   └── Rear-left motor     (wired in parallel)
 L298N OUT3/OUT4 ──┬── Front-right motor
                   └── Rear-right motor    (wired in parallel)
```

- **Set the buck converter to 5.0 V with a multimeter before connecting the ESP32.** Many come set to a higher voltage, which would damage the board.
- **No buck converter?** Leave the L298N's 5V-EN jumper on and wire L298N **+5V** to ESP32 **VIN** instead. It works, but with 4 motors expect more resets on hard starts.
- **Check each pair before final wiring.** Briefly touch each motor to the battery. The front and rear motor on the same side must spin the same direction, so the wheels don't fight each other. If one is backwards, swap that motor's two wires.
- 4-wheel cars turn by skidding, which needs more power than a 2-wheel car. If it struggles to spin in place (especially on carpet), raise `MIN_DUTY` (default 110) toward 130.
- **Don't plug in USB while the battery is on** unless you remove the 5V→VIN wire. Otherwise two supplies fight each other.
- If a motor spins the wrong way, swap its two wires or set `LEFT_INVERT` / `RIGHT_INVERT = true` in the code.

The on-board blue LED (GPIO2) needs no wiring. It blinks while waiting and stays on while the phone is sending commands.

## Software setup

1. Install the **Arduino IDE** (2.x).
2. Add the ESP32 boards URL: *File → Preferences → Additional Board Manager URLs*:
   `https://raw.githubusercontent.com/espressif/arduino-esp32/gh-pages/package_esp32_index.json`
   Then *Tools → Board → Boards Manager →* install **esp32 by Espressif** (2.x or 3.x both work).
3. Open `esp32_mobile_car.ino` and change `AP_SSID` / `AP_PASS` if you like (password must be 8+ characters).
4. Select **Tools → Board → ESP32 Dev Module** and your COM port, then click **Upload**.
   If it hangs at `Connecting....`, hold the **BOOT** button until the upload starts.
5. Open the Serial Monitor at **115200** baud to see the IP address and connection messages.

## Driving

1. Switch the car on and wait for the blue LED to blink.
2. On your phone, join the Wi-Fi **ESP32-Car** (password `drive1234`).
   Android may say *"No internet"*: choose **Stay connected / Keep Wi-Fi**. Turning off mobile data helps if the page won't load.
3. Open **http://192.168.4.1** and turn the phone to landscape.
4. Hold and drag the joystick to drive. The car only moves while your finger is on the joystick. Use the slider to set the top speed, and **STOP** to brake.

## Car doesn't move? Find the problem in 3 steps

**1. Look at the status on the phone page.**
- **"Connected"**: Wi-Fi is fine. Go to step 2.
- **"Car restarted (reason: brownout)"**: the ESP32 resets when the motors start because the voltage dips. Charge the batteries, check the buck converter is set to 5.0 V, and fit the 1000 µF capacitor.
- **"No response from car"**: the phone isn't reaching the ESP32. Work through these:
  1. **Turn off mobile data** before joining `ESP32-Car`. When Android says *"This network has no internet access"*, tap **Yes / Stay connected** (tick *Don't ask again*). Otherwise Android silently switches back to mobile data a few seconds after the page loads.
  2. On Samsung phones, turn off **Settings → Connections → Wi-Fi → Intelligent Wi-Fi → Switch to mobile data** (other brands call this *Adaptive Wi-Fi* or *Wi-Fi+*).
  3. **Watch the ESP32's blue LED.** It blinks while waiting and stays on while commands arrive. If it goes out and the phone drops off the Wi-Fi when you push the joystick, the ESP32 is restarting: that's a power problem (see "brownout" above).
  4. **Test with only USB power** (battery off, VIN wire unplugged). If the page now says "Connected", the Wi-Fi side works and the problem is power when the motors run.
  5. **Open Serial Monitor (115200 baud)** and look for:
     - `Last restart reason: brownout`: the voltage dipped (power problem)
     - `Phones connected to ESP32-Car: 0`: the phone left the hotspot (phone setting)
     - `Receiving commands from phone`: commands are arriving

**2. Push the joystick up and watch "Left / Right".**
- **The numbers change** (e.g. `Left 204 | Right 204`) but the wheels don't turn: the ESP32 is sending the right signals, so the problem is wiring or power. Go to step 3.
- **The numbers stay at 0**: make sure you're holding and dragging the knob, not just tapping.

**3. Test the motors without the phone.** Connect USB with the battery switch **ON** and the ESP32's VIN wire unplugged (so USB and the buck converter aren't both powering it). Open Serial Monitor at 115200 baud, type `t` and press Enter. Each side should spin forward and then backward for 1 second.
- **Nothing spins:** check these, most likely first:
  1. **The ENA and ENB jumper caps are removed**, and the D32 and D13 wires go to the ENA/ENB pins nearest the board edge.
  2. **ESP32 GND is connected to L298N GND.** Without a shared ground, the L298N never sees the signals.
  3. **The battery is charged and the switch is on.** With a multimeter, L298N +12V to GND should read 7–8.4 V.
  4. **The motor wires are tight** in OUT1/OUT2 and OUT3/OUT4.
- **The wheels hum but don't turn:** raise `MIN_DUTY` (try 130) and move the speed slider to 100%.
- **Only one side spins:** check that side's ENx and INx wires.

## Motors hum but the car doesn't move

The motors are getting the signal but not enough power. The buck converter only powers the ESP32, so it isn't the cause: if the page says "Connected", it's working.

1. **Lift the car so the wheels are off the ground** and push the joystick forward.
   - **One wheel spins backwards** while its partner on the same side spins forwards: the two are fighting. Swap that motor's two wires at OUT1/OUT2 or OUT3/OUT4.
   - **The wheels spin in the air but not on the floor:** not enough power for 4-wheel skid steering. Go to step 2.
   - **They only hum, even in the air:** go to step 2.
2. **Check where L298N +12V gets its power.** It must come from the **battery switch**, not from the buck converter's 5 V output.
3. **Measure the battery** with a multimeter on the L298N **+12V** and **GND** terminals:
   - Idle: 2 charged 18650s read **7.4–8.4 V**. Below 7 V, charge them.
   - **While holding the joystick forward:** if the reading falls below about **6.5 V**, the cells can't supply enough current. That's common with cheap or fake "9800 mAh" cells. Use genuine high-drain cells.
4. **Measure the motor output** on **OUT1 and OUT2** while holding the joystick fully forward, with the slider at 100%. You want **5 V or more**. The L298N loses about 2–3 V. If you only get 3–4 V even though the battery stays above 7 V, use **3 × 18650 (11.1 V)** with a 3-cell holder, and keep the speed slider around 70% so the TT motors aren't overdriven.

The code helps too: every start from standstill gets a 150 ms full-power kick (`KICK_MS`), and the default speed is 100%. If the wheels still only hum at low speed, raise `MIN_DUTY` to 130–150.

## Tuning and troubleshooting

| Symptom | Fix |
|---------|-----|
| Motors hum but wheels don't turn at low speed | Raise `MIN_DUTY` (default 110; try up to 130). The L298N drops about 2 V, so use 2 × 18650 rather than 4 × AA. |
| ESP32 resets/reboots when the motors start | Brown-out: add the 1000 µF capacitor, use fresh or charged cells, or power the ESP32 from a separate buck converter. Also lower `RAMP_UP`. |
| Car doesn't drive straight | Motors are never identical. Scale one side down slightly in `setDrive()` (e.g. `r = r * 95 / 100`), or add wheel encoders (see upgrades). |
| Turning is too twitchy | Lower the speed slider, or scale `x` in `setDrive()` (e.g. `x = x * 60 / 100`). |
| Page loads but says "No response from car" | Make sure you opened `http://` (not `https://`), the phone is still on the car's Wi-Fi, and mobile data is off. |
| One motor doesn't move | Check the ENA/ENB jumper caps are removed and the wires go to the right GPIOs. Make sure GND is common. |
| Whining noise from motors while they turn | Normal PWM sound on an L298N (500 Hz by default). With a TB6612FNG, set `PWM_FREQ = 20000` for silent drive. |

## Suggestions to make it better

### Easy upgrades
1. **Swap the L298N for a TB6612FNG.** It's MOSFET-based, so it loses about 0.5 V instead of about 2 V, runs cooler, is smaller, and supports silent 20 kHz PWM. Same pin logic: PWMA/PWMB replace ENA/ENB, AIN1/2 and BIN1/2 replace IN1–4, and tie **STBY** to 3.3 V.
2. **Separate 5 V buck converter** for the ESP32 (MP1584/LM2596 set to 5 V). This removes nearly all random resets.
3. **Battery voltage monitor:** a 100 kΩ / 33 kΩ divider from the battery to GPIO34. Read it with `analogReadMilliVolts()`, show it on the page, and auto-slow the car below 6.6 V to protect the cells.
4. **Bigger wheels / N20 metal-gear motors** for more speed and durability than TT motors.
5. **Hide the hotspot password** in a `secrets.h` file, and change the default before showing it off.

### Feature upgrades
6. **Obstacle avoidance:** an HC-SR04 ultrasonic sensor (use a voltage divider on ECHO, since it outputs 5 V) or a VL53L0X ToF sensor (I2C). Block forward motion when something is under about 20 cm away.
7. **FPV camera:** an **ESP32-CAM** on the car streams video to the same phone page. It's the most impressive upgrade.
8. **Bluetooth mode:** use `BluetoothSerial` (classic BT) or BLE with an app like *Dabble* / *RemoteXY* if you prefer a native app.
9. **Control over your home Wi-Fi + mDNS** (`http://esp32car.local`) for longer range through routers, or **ESP-NOW** with a second ESP32 as a physical joystick remote, which gives about 200 m+ range.
10. **OTA updates** (`ArduinoOTA` / ElegantOTA), so you can reprogram without unplugging anything.
11. **Phone tilt steering** using the browser's `DeviceOrientationEvent`.
12. **Line follower mode** with a 3–5 channel IR sensor array, switchable from the page.

### Advanced
13. **Wheel encoders + PID control** for straight driving, precise turns and distance-based moves.
14. **IMU (MPU6050)** for heading hold and crash detection.
15. **Autonomous / ROS 2 (micro-ROS)** or **path recording and replay**.
16. **Custom PCB or perfboard** in place of jumper wires, with a power LED, fuse and reverse-polarity protection.

## Safety notes

- Use **protected** 18650 cells. Never short them, and never charge them unattended or without a proper charger.
- Lift the wheels off the table the first time you power it up.
- The L298N heatsink gets hot under load. Don't stall the motors for long.
