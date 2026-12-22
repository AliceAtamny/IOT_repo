# Hand unit (Jawad): wiring, flashing and tonight's test plan

The hand unit is the **second ESP32**. It turns a tilt of the hand into **one maze
step** and a press of its single button into **one Confirm**, and sends them to the
console over **ESP-NOW**, with a message number and a heartbeat 5 times a second.

```
HandUnit/
  HandUnit/                 Arduino sketch for the hand unit (flash this on board 2)
    hand_config.h           every pin and default value
    MotionSensor.*          tilt sensor driver: Nunchuk (current) or MPU6500 (register level)
    TiltFilter.h            accel + gyro -> pitch / roll (complementary filter)
    TiltStepDetector.*      tilt -> ONE step, next only after the centre
    ButtonGesture.*         debounce: short press = Confirm, hold 3 s = recalibrate
    HandLinkSender.*        ESP-NOW: order, resends, no late steps, channel search
    HandSettings.h          tuning values saved in flash
  test/run_tests.sh         PC tests (g++ only): 99 checks, incl. a lossy-radio simulation
ESP32/
  HandReceiverTest/         receiver for the console + a test sketch (handed to Nur)
  hand_link_protocol.h      the agreed message format (master copy; copied into both
                            sketches by tools/sync_hand_protocol.sh)
tools/hand_simulator.html   browser simulator of the hand unit's tilt-to-step logic
```

No extra libraries are needed: everything is in the ESP32 board package. Both sketches
compile without warnings on ESP32 core 3.3.0. Core 2.x and 3.0 to 3.2 are handled in the
code, but they have not been compiled.

---

## 1. Wiring (hand unit, board 2)

**Current setup: Wii Nunchuk as the tilt sensor.** The MPU6500 module is faulty, so for
now (approved by the team leader) the Nunchuk's accelerometer is used instead. It is
selected by `HAND_SENSOR_NUNCHUK 1` in `hand_config.h` (the current setting). The sensor
uses the same I2C pins as `MPU6500_test.ino` and `test_nunchuk.ino` (SDA 21, SCL 22).

| Part | Part pin | ESP32 pin | Note |
|------|----------|-----------|------|
| Nunchuk | `+` | **3V3** | never 5 V |
| Nunchuk | `-` | **GND** | |
| Nunchuk | `d` (data) | **GPIO21** (SDA) | |
| Nunchuk | `c` (clock) | **GPIO22** (SCL) | I2C address 0x52 |
| Push button | one leg | **GPIO13** | internal pull-up, so no resistor is needed |
| Push button | the **diagonal** leg | **GND** | on a 4-leg button, the diagonal legs are always on different sides of the switch |
| Status LED | | GPIO2 (on-board blue LED) | nothing to wire |
| Power | USB | | powered from the USB cable (laptop or PC) |

The button is on **GPIO13**. This is not the pin of `push_button_test.ino`, which used GPIO27.

```
        ESP32 DevKit (hand)                 Nunchuk
        3V3  ────────────────────────────── +
        GND  ────────────────────────────── -
        GPIO22 ──────────────────────────── c (clock)
        GPIO21 ──────────────────────────── d (data)

        GPIO13 ──── [ button ] ──── GND
```

The Nunchuk has no gyro, so its tilt is plain smoothed accelerometer data. The step
thresholds and the serial commands below work the same way with both sensors.

### When the replacement MPU6500 arrives
Set `HAND_SENSOR_NUNCHUK` to **0** in `hand_config.h`, flash again, and wire it like this
(same I2C pins as `MPU6500_test.ino`). The button, LED and power stay the same.

| Part | Part pin | ESP32 pin | Note |
|------|----------|-----------|------|
| MPU6500 | VCC | **3V3** | never 5 V |
| MPU6500 | GND | **GND** | |
| MPU6500 | SCL | **GPIO22** | |
| MPU6500 | SDA | **GPIO21** | |
| MPU6500 | AD0 | **GND** (or leave it unconnected) | address 0x68. If AD0 is high, the address is 0x69 (change `MPU_ADDR`) |
| MPU6500 | NCS | **3V3** if your module has this pin | keeps the chip in I2C mode. Wire it the same way as in the unit test |
| MPU6500 | INT, FSYNC, EDA, ECL | not connected | |

```
        ESP32 DevKit (hand)                 MPU6500
        3V3  ────────────────────────────── VCC   (and NCS, if it has one)
        GND  ────────────────────────────── GND   (and AD0)
        GPIO22 ──────────────────────────── SCL
        GPIO21 ──────────────────────────── SDA
```

**Mounting:** the code assumes the sensor lies flat on the back of the hand, with its
X axis (the arrow printed on most boards) pointing to the fingers. If it is mounted
differently, you don't need to re-wire. Fix it with the `swap`, `invp` and `invr`
commands (step 4). Fix the wires to the hand or a glove so they don't pull out when the
hand moves (task 2).

**Status LED:** steady = link OK. Slow blink = looking for the console. Fast blink =
no sensor. A short flicker = a message was queued.

---

## 2. Build and flash

### Arduino IDE (simplest)
1. Board package: *esp32 by Espressif Systems* (Tools > Board > Boards Manager).
2. Open `HandUnit/HandUnit/HandUnit.ino`.
3. Tools > Board > **ESP32 Dev Module**. Tools > Port > the port of the hand board.
4. Click Upload. If it waits at `Connecting....`, hold the **BOOT** button on the board until
   the upload starts.
5. Open the Serial Monitor at **115200** baud, with the line ending set to **Newline**.
   Press the board's **EN** button to see the boot log.

Do the same with `ESP32/HandReceiverTest/HandReceiverTest.ino` on the **other** board:
the console board when Nur can lend it, or any spare ESP32.

### PlatformIO
`cd HandUnit && pio run -t upload && pio device monitor`

### PC tests (no board)
`cd HandUnit/test && ./run_tests.sh` should end with `==== ALL PASSED ====`.

### Developer timings (optional)
Set `DEBUG_MODE 1` in `hand_config.h` (or build with `-DDEBUG_MODE=1`). Serial
commands `perf` (n, avg, min, max, P95 per metric + `PERFCSV,`/`PERFLOSS,` lines)
and `perfreset`. Measured on this board's clock: tilt decided → sent, one radio
attempt → acknowledged by the console, event → acknowledged (with resends), and
delivery loss. See `Documentation/performance_measurement.md`. `perf_metrics.h`
is copied here by `python3 tools/build_website.py`; edit the one in `ESP32/`.

---

## 3. Tonight's test plan (in the order of your tasks)

Every step works even if the later parts are not connected yet. Write down the numbers
for the report as you go.

### Step 0: inventory (task 1)
Two ESP32 boards, two USB cables that carry **data** (not only charging), two power
outlets or USB ports, the Nunchuk (or the MPU6500 once it is replaced), the button,
jumpers (male-male and male-female) and breadboards. Label the boards **CONSOLE** and **HAND**.

### Step 1: board and sensor (task 2)
Flash `HandUnit`. With the Nunchuk, the boot log should show:
```
[imu] Nunchuk found (addr 0x52) - used as the tilt sensor
[cal] no saved rest position yet
[cal] HOLD STILL in the rest position for 1.5 s...
[cal] done: rest p=... r=..., saved
```
With the MPU6500 (`HAND_SENSOR_NUNCHUK 0`) the first line is
`[imu] MPU6500 found (addr 0x68, id 0x70)`.
- `NOT FOUND`: check SDA 21, SCL 22, 3V3 and GND (and NCS on the MPU6500). The sensor is
  retried every second, so you can fix a wire without resetting the board.
- MPU only: `id 0x71` or `0x68` means a different chip (MPU9250 or MPU6050). It works anyway.

### Step 2: measure the rest and the tilts, and choose the thresholds (task 3)
1. Put the sensor on the hand in the rest position. Type `cal` and hold still.
2. Type `noise` and hold still for 3 s. It prints the wobble at rest and suggests an
   `exit` and an `enter` value.
3. Type `raw`. A line appears 10 times a second:
   `pitch  +2.1  roll  -0.8  ARMED  btn=0  peak p+3 r-1  link=-- ch1`
   Tilt to each of the 4 sides as far as is **comfortable**, and read the peak.
   Check the directions: forward must give **+pitch**, right must give **+roll**.
   If they are wrong, type `swap` (axes swapped), `invp` (forward and back
   swapped) or `invr` (left and right swapped).
4. Choose the values. `enter` is about 60% of the smallest comfortable peak. `exit`
   must be at least 3 times the rest wobble and about half of `enter`. Example:
   `enter 20` and `exit 10` (the defaults). Each change is saved at once.
   `plot` draws the same values in Tools > Serial Plotter, with the threshold lines.
5. Type `raw` again to stop the log.

### Step 3: one step per tilt, one Confirm per press (task 4)
With nothing else connected, watch the log:
- Tilt forward and **hold for 5 s**: exactly one `[step] UP` line.
- Tilt halfway back, then forward again (without passing the centre): no new step.
- Back to the centre, then tilt again: a new step.
- Rest for 60 s, and shake the hand a little: **no** steps.
- Quick knock or bump on the table: no step (a tilt must last 80 ms, `hold`).
- Press the button once: exactly one `[press] confirm`.
- Hold the button for 3 s: `[button] held 3 s: re-measuring...`, and no Confirm.

### Step 4: the link with the console (tasks 5 and 6)
1. Flash `HandReceiverTest` on the second board. It prints:
   `[hand] console MAC 24:6F:28:xx:xx:xx  <- type 'mac 24:6F:28:xx:xx:xx' on the hand unit`
2. On the **hand** unit, type that `mac ...` line. It saves the MAC and restarts.
   (Before this, the hand unit sends in broadcast mode. That also works, but without
   delivery checks.)
3. The hand LED turns steady. The console prints `[hand] LINK UP`.
4. Tilt the hand. The console prints the step and moves the `[@]` dot on a 5x5 grid.
   At the edge it prints `bump`. Press the button: `CONFIRM (button)`.
5. Without tilting, type `u`, `d`, `l`, `r` or `p` on the hand unit. These send fake
   events, which is useful to test the link while someone else holds the sensor.
6. Type `s` on the console: `duplicates dropped` shows resends that were caught, so
   no double step. `missing seq ... (while link up N)` shows lost messages. Expect 0
   or close to it.

### Step 5: the link while the console is on Wi-Fi and the cloud (task 7)
1. On the console board, type `wifi <network> <password>`. The board restarts and joins the
   network. The password is saved on the board, not in the code.
2. The console is now on the **router's** channel. The hand unit prints
   `console not answering: searching channels`, then `console found on channel N`,
   and saves it. This takes up to about 4 s.
3. Type `load` on the console. It sends an HTTPS request every second, which
   blocks the loop just as a Firebase write does. Tilt and press for 2 minutes.
4. Type `s` again. Steps must still arrive once each and in order,
   `link losses` must stay 0, and `missing (while link up)` should be about 0.
   When Alice's Firebase code is on the console, repeat this with the real writes
   (shared task 2).
5. Reconnection: unplug the hand unit. Within 1 s the console prints `LINK LOST`.
   Plug it back in: `LINK UP` and `hand restarts 1`.

### Step 6: demo conditions (task 8)
- The hand unit runs from its USB cable (a laptop or PC port). No power bank is needed.
- Walk away while watching `rssi` in `s`: about -40 dBm is close, and below about -85 dBm
  messages start to get lost. Note the distance where the link stays clean.
- Move the hand around normally for 1 minute (not tilting toward a direction): no steps.

---

## 4. Restart, change of network, change of channel (task 9)

| Situation | What to do |
|-----------|------------|
| Normal start | Power on both boards, in any order. The hand finds the console within about 4 s. |
| Hand unit restarted | Nothing. The console counts it (`hand restarts`) and drops no messages by mistake. |
| Console moved to another Wi-Fi network or router | Nothing on the hand unit: it searches the channels by itself and saves the new one. |
| Console replaced, or flashed onto another board | Its MAC changed. Type `mac <new MAC>` on the hand unit, or `mac bcast` for broadcast mode. |
| Want a fixed channel (broadcast mode) | `ch N` on the hand unit and `ch N` on the console (only while it is not on Wi-Fi). |
| Different person or mounting | Rest position: hold the button 3 s (or `cal`). Thresholds: `enter`, `exit`. |
| Start over | `reset` on the hand unit erases its saved settings. `wifi off` on the console forgets the network. |

`info` on the hand unit prints everything that is saved: the MAC, the channel, the thresholds,
the mounting and the calibration.

---

## 5. Message format (shared contract, `ESP32/hand_link_protocol.h`)

28 bytes, the same for every message:

| Field | Meaning |
|-------|---------|
| `magic` 0xE6, `version` 1, `group` 6 | ignore anything that is not ours (other groups use ESP-NOW in the same room) |
| `type` | 1 = Heartbeat (5 per second), 2 = Step, 3 = Press |
| `dir` | Step only: 1 Up, 2 Down, 3 Left, 4 Right |
| `seq` | +1 for every new message. A resend keeps its number, so the console drops duplicates and counts gaps |
| `bootId` | random per power-up, so a restart of the hand unit is seen |
| `retry` | 0 = first send, 1 to 3 = resend |
| `pitch`, `roll`, `status`, `buttonDown`, `channel`, `txFailures` | live state, for technician mode and the facilitator page |

On the console these become the existing `InputEvent` values: `NavUp`, `NavDown`,
`NavLeft`, `NavRight` and `Confirm`. The maze code needs nothing new.

## 6. Troubleshooting

| You see | Check |
|---------|-------|
| `[imu] Nunchuk NOT FOUND` | `d` on 21 and `c` on 22 (not swapped)? `+` on 3V3, `-` on GND? Plug adapter the right way round? |
| `[imu] MPU6500 NOT FOUND` | SDA and SCL swapped? 3V3 and GND? NCS on 3V3? |
| Steps in the wrong direction | `swap`, `invp`, `invr` (step 2) |
| Steps happen by themselves | `noise`, then raise `exit` and `enter`. Recalibrate at the rest position |
| Must tilt too far | lower `enter` (keep it at least 8 degrees above `exit`) |
| LED blinks slowly forever | wrong console MAC (`info` shows it), or the console is not running |
| Console shows nothing at all | Is the receiver sketch running? Try `mac bcast` on the hand and `ch 1` on both |
| Upload stuck at `Connecting...` | hold BOOT. Use a USB cable that carries data |

## 7. What the hand unit needs from the shared tasks (page 5 of the team plan)

| Shared task | What the hand unit needs from it | Without it |
|-------------|-----------------------------|------------|
| 1. Agree on the scenario and the formats | Team sign-off on the message format above (section 5), and on the rule that the game **pauses when the link is lost** (story 15). Agree on times when Jawad gets the **console board**. | The receiver can't be handed to Nur as final. |
| 2. Test both kinds of communication early | Alice's Firebase code running on the console, plus the Wi-Fi name and password used for the demo, so step 5 runs with real cloud writes instead of the `load` stand-in. | Task 7 can only be done with the stand-in. |
| 3. Integrate together | Nur's maze calls `hand.poll()` and passes the events to the maze (5 lines, see `ESP32/HandReceiverTest/README.md`). The "resume needs the player's button" rule uses the hand's Press. | Real tilt with the maze can't be tested. |
| 4. Check the room and network | The router channel and the signal at the demo spot, and a test on a backup network (phone hotspot). The hand finds the channel by itself, but check it there. | There is a risk on demo day. |
| 5. Full rehearsal twice | The hand starts from power-up with no flashing and no laptop. Saved calibration and channel make this possible. | |
