#include <driver/i2s.h>

#define I2S_WS  25
#define I2S_SCK 26
#define I2S_SD  33

#define I2S_PORT I2S_NUM_0

void setup() {
  Serial.begin(115200);

  i2s_config_t config = {};

  config.mode = (i2s_mode_t)(
    I2S_MODE_MASTER | I2S_MODE_RX
  );

  config.sample_rate = 16000;
  config.bits_per_sample = I2S_BITS_PER_SAMPLE_32BIT;
  config.channel_format = I2S_CHANNEL_FMT_ONLY_LEFT;
  config.communication_format = I2S_COMM_FORMAT_STAND_I2S;
  config.intr_alloc_flags = 0;
  config.dma_buf_count = 8;
  config.dma_buf_len = 64;
  config.use_apll = false;

  i2s_pin_config_t pins = {};

  pins.mck_io_num = I2S_PIN_NO_CHANGE;
  pins.bck_io_num = I2S_SCK;
  pins.ws_io_num = I2S_WS;
  pins.data_out_num = I2S_PIN_NO_CHANGE;
  pins.data_in_num = I2S_SD;

  if (i2s_driver_install(I2S_PORT, &config, 0, NULL) != ESP_OK) {
    Serial.println("I2S initialization failed!");
    while (true) delay(100);
  }

  if (i2s_set_pin(I2S_PORT, &pins) != ESP_OK) {
    Serial.println("Pin configuration failed!");
    while (true) delay(100);
  }

  Serial.println("Microphone test started!");
}

void loop() {
  int32_t samples[256];
  size_t bytesRead = 0;

  i2s_read(
    I2S_PORT,
    samples,
    sizeof(samples),
    &bytesRead,
    portMAX_DELAY
  );

  int count = bytesRead / sizeof(int32_t);

  if (count == 0) return;

  double sum = 0;

  for (int i = 0; i < count; i++) {
    sum += abs(samples[i] >> 14);
  }

  Serial.print("Sound Level: ");
  Serial.println(sum / count);

  delay(50);
}
