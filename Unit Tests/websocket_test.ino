#include <WiFi.h>
#include <WebServer.h>
#include <WebSocketsServer.h>
#include <string.h>

WebServer httpServer(80);
WebSocketsServer webSocket(81);

bool running = false;
unsigned long lastUpdate = 0;
unsigned long receivedCommands = 0;

const char webpage[] PROGMEM = R"HTML(
<!DOCTYPE html>
<html>
<head>
  <meta name="viewport" content="width=device-width, initial-scale=1">
  <title>ESP32 Communication Test</title>
</head>
<body>
  <h2>ESP32 HTTP + WebSocket Test</h2>
  <p id="connection">Connecting...</p>

  <button id="start" disabled onclick="sendCommand('START')">
    Start
  </button>
  <button id="pause" disabled onclick="sendCommand('PAUSE')">
    Pause
  </button>

  <p>Reply from ESP32:</p>
  <pre id="reply">Waiting...</pre>

  <script>
    let socket;

    function enableButtons(enabled) {
      document.getElementById('start').disabled = !enabled;
      document.getElementById('pause').disabled = !enabled;
    }

    function connect() {
      socket = new WebSocket('ws://' + location.hostname + ':81/');

      socket.onopen = function() {
        document.getElementById('connection').textContent =
          'WebSocket connected';
        enableButtons(true);
      };

      socket.onmessage = function(event) {
        document.getElementById('reply').textContent = event.data;
      };

      socket.onclose = function() {
        document.getElementById('connection').textContent =
          'Disconnected. Reconnecting...';
        enableButtons(false);
        setTimeout(connect, 2000);
      };

      socket.onerror = function() {
        socket.close();
      };
    }

    function sendCommand(command) {
      if (socket && socket.readyState === WebSocket.OPEN) {
        socket.send(command);
      }
    }

    connect();
  </script>
</body>
</html>
)HTML";

String makeStatus() {
  String message = "State: ";
  message += running ? "RUNNING" : "PAUSED";
  message += "\nCommands received: ";
  message += String(receivedCommands);
  message += "\nESP32 uptime (seconds): ";
  message += String(millis() / 1000);
  return message;
}

void onWebSocketEvent(uint8_t client,
                      WStype_t type,
                      uint8_t* payload,
                      size_t length) {
  if (type == WStype_CONNECTED) {
    Serial.printf("WebSocket client %u connected\n", client);
    String message = makeStatus();
    webSocket.sendTXT(client, message);
    return;
  }

  if (type == WStype_DISCONNECTED) {
    Serial.printf("WebSocket client %u disconnected\n", client);
    return;
  }

  if (type != WStype_TEXT) {
    return;
  }

  if (length == 5 && memcmp(payload, "START", 5) == 0) {
    running = true;
  } else if (length == 5 && memcmp(payload, "PAUSE", 5) == 0) {
    running = false;
  } else {
    String error = "ERROR: Unknown command";
    webSocket.sendTXT(client, error);
    return;
  }

  receivedCommands++;

  String message = makeStatus();
  Serial.println(message);
  webSocket.broadcastTXT(message);
}

void setup() {
  Serial.begin(115200);

  WiFi.mode(WIFI_AP);

  if (!WiFi.softAP("ESP32_Test", "EscapeTest123")) {
    Serial.println("ERROR: Could not start Wi-Fi access point");
    while (true) {
      delay(1000);
    }
  }

  httpServer.on("/", []() {
    httpServer.send_P(200, "text/html", webpage);
  });
  httpServer.begin();

  webSocket.begin();
  webSocket.onEvent(onWebSocketEvent);

  Serial.println("Connect your computer to Wi-Fi: ESP32_Test");
  Serial.println("Password: EscapeTest123");
  Serial.print("Open http://");
  Serial.println(WiFi.softAPIP());
}

void loop() {
  httpServer.handleClient();
  webSocket.loop();

  if (millis() - lastUpdate >= 1000) {
    lastUpdate = millis();
    String message = makeStatus();
    webSocket.broadcastTXT(message);
  }
}