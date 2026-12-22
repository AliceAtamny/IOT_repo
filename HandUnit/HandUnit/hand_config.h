// =============================================================================
//  hand_config.h  -  IoT Escape Box, HAND UNIT (second ESP32), Group 6
//
//  Every pin and tunable value of the hand unit lives here.
//  The values marked (NVS) are only DEFAULTS: they can be changed at run time
//  from the Serial Monitor (type ? for the list) and are then saved in the
//  board's flash, so no re-flash is needed to retune or to change channel.
// =============================================================================
#pragma once
#include <stdint.h>

// ---------------------------------------------------------------- Serial -----
#define SERIAL_BAUD              115200

// ------------------------------------- developer timings (perf_metrics.h) ---
// 1 = measure the real hand unit on its own clock and print to the Serial
// Monitor only (commands: perf = report + CSV, perfreset). 0 = normal build,
// all timing code compiles away. Also: -DDEBUG_MODE=1 (tools/compile_firmware.sh).
#ifndef DEBUG_MODE
#define DEBUG_MODE               0
#endif

// ------------------------------------------------- which tilt sensor -------
// 0 = MPU6500 (the planned sensor). 1 = Wii Nunchuk, using its built-in
// accelerometer as the tilt sensor (team leader's OK on 19 Dec, while the
// MPU6500 module is replaced). Same pins: SDA 21, SCL 22, 3V3, GND.
// Everything after the sensor (steps, button, ESP-NOW, NVS) is unchanged.
#ifndef HAND_SENSOR_NUNCHUK
#define HAND_SENSOR_NUNCHUK      1
#endif
#define NUNCHUK_ADDR             0x52
#define NUNCHUK_ZERO             512.0f // accelerometer reading at 0 g (10-bit)
#define NUNCHUK_COUNTS_PER_G     205.0f // about 205 counts per g on most Nunchuks
#define NUNCHUK_FILTER_ALPHA     0.80f  // no gyro: this is plain smoothing (~50 ms)

// ------------------------------------------------------ MPU6500 (I2C) --------
#define PIN_I2C_SDA              21     // (TESTED in MPU6500_test.ino)
#define PIN_I2C_SCL              22     // (TESTED)
#define I2C_FREQ_HZ              400000
#define MPU_ADDR                 0x68   // AD0 to GND. 0x69 if AD0 is high
#define MPU_SAMPLE_MS            10     // read the sensor at 100 Hz
#define MPU_RETRY_MS             1000   // if the sensor stops answering, retry this often
#define FILTER_ALPHA             0.96f  // complementary filter: gyro weight (0..1)

// ------------------------------------------------------- push button ---------
#define PIN_BUTTON               13     // one leg to GPIO13, other leg to GND (INPUT_PULLUP)
#define BUTTON_DEBOUNCE_MS       30
#define BUTTON_CONFIRM_MAX_MS    1000   // released before this = one Confirm (Press message)
#define BUTTON_RECAL_HOLD_MS     3000   // held this long = re-measure the rest position

// --------------------------------------------------------- status LED --------
#define PIN_STATUS_LED           2      // on-board blue LED of the DevKit
// on = link OK, slow blink = looking for the console, short flicker = message sent

// ------------------------------------------- tilt to step (all NVS) ----------
#define DEFAULT_ENTER_DEG        20.0f  // tilt past this = a step
#define DEFAULT_EXIT_DEG         10.0f  // must come back inside this to arm the next step
#define DEFAULT_HOLD_MS          80     // tilt must stay past ENTER this long (ignores bumps)
#define DEFAULT_CENTRE_MS        150    // must stay inside EXIT this long to re-arm
#define DEFAULT_DOMINANCE_DEG    6.0f   // main axis must beat the other axis by this (no diagonals)
#define CALIBRATION_MS           1500   // rest measurement time (hold still)
#define CALIBRATION_MAX_SPREAD   3.0f   // degrees: more movement than this = "hold still" and retry

// How the sensor is mounted on the hand (NVS, change with the 'axes' command).
// Default: sensor flat on the back of the hand, chip text readable, X axis
// pointing to the fingers.
#define DEFAULT_SWAP_AXES        0      // 1 = pitch and roll swapped
#define DEFAULT_INVERT_PITCH     0      // 1 = forward and back swapped
#define DEFAULT_INVERT_ROLL      0      // 1 = left and right swapped

// ----------------------------------------------------- ESP-NOW link ----------
// Console MAC: printed by the console when it boots ("console MAC: ...").
// All FF = broadcast mode: works with no setup, but has no delivery
// confirmation, so each event is just sent 3 times and the channel is fixed.
#define DEFAULT_CONSOLE_MAC      {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF}   // (NVS)
// Wi-Fi channel 1..13. It MUST equal the channel of the router the console
// is connected to. In unicast mode the hand unit finds it by itself (it
// tries the channels until the console answers), and saves it. (NVS)
#define DEFAULT_CHANNEL          1
#define HEARTBEAT_MS             200    // 5 Hz "I am alive" (story 15)
#define TX_MAX_RETRIES           3      // resends of a Step/Press before giving up
#define TX_RETRY_GAP_MS          15
#define TX_ACK_TIMEOUT_MS        60     // no send callback after this = failed
#define EVENT_MAX_AGE_MS         600    // a step older than this is dropped, never delivered late
#define LINK_LOST_MS             1000   // no ACK for this long = link lost
#define CHANNEL_HUNT_MS          1500   // link lost this long (unicast) = try the next channel
#define BROADCAST_REPEATS        3      // broadcast mode: send each event this many times
