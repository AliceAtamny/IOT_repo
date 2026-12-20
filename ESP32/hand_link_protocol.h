// =============================================================================
//  hand_link_protocol.h  -  the ESP-NOW message between the hand unit and the
//  console (Group 6, IoT Escape Box)
//
//  SHARED CONTRACT. The same file is used by both boards:
//    ESP32/hand_link_protocol.h                    (master copy)
//    HandUnit/HandUnit/hand_link_protocol.h       (copy, Arduino needs it in the sketch folder)
//    ESP32/HandReceiverTest/hand_link_protocol.h (copy)
//  Edit the master copy, then run tools/sync_hand_protocol.sh. A PC test fails if the
//  copies differ. Bump HAND_PROTOCOL_VERSION whenever the layout changes.
//
//  One message type for everything (fixed size, 28 bytes):
//    Heartbeat : sent 5 times a second when nothing else is happening.
//                The console uses it to know the link is alive (story 15).
//    Step      : one maze step (dir = Up/Down/Left/Right). The hand unit sends
//                ONE Step per tilt and the next one only after the hand
//                returned to the centre.
//    Press     : the single button was pressed once (= Confirm on the console).
//
//  Numbering: seq goes up by 1 for every NEW message. A retry of the same
//  message keeps its seq, so the console can drop duplicates (no double step)
//  and count gaps (lost messages). bootId is random per power-up, so the
//  console notices when the hand unit restarted and its seq began again at 1.
// =============================================================================
// Include guard (not #pragma once): the copies in each sketch must count as one file.
#ifndef HAND_LINK_PROTOCOL_H
#define HAND_LINK_PROTOCOL_H
#include <stdint.h>
#include <string.h>

#define HAND_PROTOCOL_MAGIC    0xE6   // "Escape box", first byte of every message
#define HAND_PROTOCOL_VERSION  1
#define HAND_GROUP_ID          6      // our course group: ignore other groups' boards

enum HandMsgType : uint8_t {
  HAND_MSG_HEARTBEAT = 1,
  HAND_MSG_STEP      = 2,
  HAND_MSG_PRESS     = 3,
};

enum HandDir : uint8_t {
  HAND_DIR_NONE  = 0,
  HAND_DIR_UP    = 1,   // tilt forward (fingers down)
  HAND_DIR_DOWN  = 2,   // tilt back
  HAND_DIR_LEFT  = 3,   // roll left
  HAND_DIR_RIGHT = 4,   // roll right
};

// status bits
#define HAND_STATUS_SENSOR_OK   0x01  // MPU6500 answers
#define HAND_STATUS_CALIBRATED  0x02  // rest position measured
#define HAND_STATUS_AT_CENTRE   0x04  // hand is in the rest zone right now

#pragma pack(push, 1)
struct HandMsg {
  uint8_t  magic;        // HAND_PROTOCOL_MAGIC
  uint8_t  version;      // HAND_PROTOCOL_VERSION
  uint8_t  group;        // HAND_GROUP_ID
  uint8_t  type;         // HandMsgType
  uint8_t  dir;          // HandDir (Step only, otherwise HAND_DIR_NONE)
  uint8_t  status;       // HAND_STATUS_* bits
  uint8_t  channel;      // Wi-Fi channel the hand unit is sending on
  uint8_t  retry;        // 0 = first send, 1.. = resend of the same seq
  uint32_t bootId;       // random per power-up
  uint32_t seq;          // 1, 2, 3 ... per new message
  uint32_t uptimeMs;     // hand unit millis() when the message was created
  int16_t  pitchCdeg;    // current tilt, 1/100 degree (for technician mode)
  int16_t  rollCdeg;
  uint16_t txFailures;   // messages the hand unit gave up on since power-up
  uint8_t  buttonDown;   // 1 while the button is held
  uint8_t  reserved;
};
#pragma pack(pop)

static_assert(sizeof(HandMsg) == 28, "HandMsg layout changed: bump HAND_PROTOCOL_VERSION");

// True if a received buffer is a message of ours that this firmware understands.
inline bool handMsgValid(const uint8_t* data, int len) {
  if (data == nullptr || len != (int)sizeof(HandMsg)) return false;
  HandMsg m;
  memcpy(&m, data, sizeof(m));
  if (m.magic != HAND_PROTOCOL_MAGIC || m.version != HAND_PROTOCOL_VERSION) return false;
  if (m.group != HAND_GROUP_ID) return false;
  if (m.type < HAND_MSG_HEARTBEAT || m.type > HAND_MSG_PRESS) return false;
  if (m.type == HAND_MSG_STEP && (m.dir < HAND_DIR_UP || m.dir > HAND_DIR_RIGHT)) return false;
  return m.seq != 0;
}

inline const char* handDirName(uint8_t d) {
  switch (d) {
    case HAND_DIR_UP:    return "UP";
    case HAND_DIR_DOWN:  return "DOWN";
    case HAND_DIR_LEFT:  return "LEFT";
    case HAND_DIR_RIGHT: return "RIGHT";
    default:             return "-";
  }
}

inline const char* handMsgTypeName(uint8_t t) {
  switch (t) {
    case HAND_MSG_HEARTBEAT: return "HEARTBEAT";
    case HAND_MSG_STEP:      return "STEP";
    case HAND_MSG_PRESS:     return "PRESS";
    default:                 return "?";
  }
}

#endif  // HAND_LINK_PROTOCOL_H
