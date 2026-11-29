#define LDR_PIN 34

void setup() {
  Serial.begin(115200);
  pinMode(LDR_PIN, INPUT);
  analogReadResolution(12);

  Serial.println("Light Sensor Test");
}

void loop() {
  int lightValue = analogRead(LDR_PIN);

  Serial.print("Light value: ");
  Serial.println(lightValue);

  delay(500);
}