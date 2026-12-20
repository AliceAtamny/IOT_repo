# Hand unit receiver (for the console)

**HandReceiverTest.ino** is a stand-alone test of the hand-unit link. It shows the
steps on a 5x5 grid, counts lost and duplicate messages, and can join Wi-Fi and send
an HTTPS request every second to repeat the Firebase load. Steps: `HandUnit/README.md`, section 3.

## For Nur: adding the hand unit to the game sketch

1. Copy these files into the game sketch folder: `HandReceiver.h`, `HandReceiver.cpp`,
   `HandLinkTracker.h`, `HandLinkTracker.cpp`, `hand_link_protocol.h`.
   (`common_types.h` is already there.)
2. In the sketch:
   ```cpp
   #include "HandReceiver.h"
   HandReceiver hand;

   void setup() {
     // ... WiFi.mode() / WiFi.begin() first, if the game uses Wi-Fi ...
     hand.begin();                 // prints the console MAC for the hand unit
   }

   void loop() {
     const uint32_t now = millis();
     for (InputEvent e; (e = hand.poll(now)) != InputEvent::None;)
       game.handleInput(e, now);   // NavUp / NavDown / NavLeft / NavRight / Confirm
     switch (hand.takeLinkChange()) {
       case HandLinkTracker::LinkChange::Lost:      /* pause, show "hand unit lost" */ break;
       case HandLinkTracker::LinkChange::Connected: /* show "hand unit OK"          */ break;
       default: break;
     }
   }
   ```
3. Optional settings, in `config_parameters.h` **before** `#include "HandReceiver.h"`:
   `HAND_ESPNOW_CHANNEL` (only used while the console is not on Wi-Fi),
   `HAND_LINK_TIMEOUT_MS` (1000), `HAND_RX_QUEUE_LEN` (32), and `HAND_LOG_EVENTS` (1).

## Rules when Wi-Fi and Firebase run on the same board
- Call `hand.begin()` **after** `WiFi.mode()` and `WiFi.begin()`. Never switch Wi-Fi off later,
  because ESP-NOW stops with it.
- `hand.begin()` calls `WiFi.setSleep(false)`. If someone calls `WiFi.setSleep(true)` later,
  the console starts missing messages.
- ESP-NOW runs on the router's channel. The hand unit finds that channel by itself.
- The radio callback only copies each message into a queue. A blocking Firebase call is
  fine: up to 32 messages wait (6 s of heartbeats). The link is not declared lost because
  of a slow `loop()`. This is tested on the PC in `test_console_blocked_by_cloud_write`.
- `hand.printStatus(millis())` prints the link status and counters. Use it for technician mode.
- `hand.tracker().last()` gives the hand's live pitch, roll and status, for Alice's page.
