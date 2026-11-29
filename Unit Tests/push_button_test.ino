#define BUTTON_PIN 27

void setup() {
  Serial.begin(115200);
  pinMode(BUTTON_PIN, INPUT_PULLUP);

  Serial.println("Push Button Test");
}

void loop() {
  int buttonState = digitalRead(BUTTON_PIN);

  if (buttonState == LOW) {
    Serial.println("Button PRESSED");
  } else {
    Serial.println("Button RELEASED");
  }

  delay(200);
}