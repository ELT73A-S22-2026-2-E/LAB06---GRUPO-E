// elt73a - Lab 06 (T6): DHT22 + SSD1306 + MQTT + framebuffer
#include <Arduino.h>
#include <WiFi.h>
#include <PubSubClient.h>
#include <Ticker.h>
#include <DHT.h>
#include <Wire.h>
#include <Adafruit_GFX.h>
#include <Adafruit_SSD1306.h>
#include "mbedtls/base64.h"

#define GRUPO     "e"
#define DHT_PIN   15
#define DHT_TIPO  DHT22
#define OLED_SDA  21
#define OLED_SCL  22
#define OLED_ADDR 0x3C
#define OLED_W    128
#define OLED_H    64

const char *WIFI_SSID  = "Wokwi-GUEST";
const char *WIFI_SENHA = "";
const char *MQTT_HOST  = "broker.hivemq.com";
const uint16_t MQTT_PORTA = 1883;

#define BASE "elt73a/lab06/grupo-" GRUPO
const char *TOPICO_DADOS     = BASE "/dht";
const char *TOPICO_STATUS    = BASE "/status";
const char *TOPICO_OLED      = BASE "/oled";
const char *TOPICO_OLED_FB   = BASE "/oled/fb";
const char *TOPICO_INTERVALO = BASE "/cmd/intervalo";

DHT dht(DHT_PIN, DHT_TIPO);
Adafruit_SSD1306 oled(OLED_W, OLED_H, &Wire, -1);
WiFiClient wifiClient;
PubSubClient mqtt(wifiClient);
Ticker temporizador;

volatile bool leituraPendente = false;
float intervaloS = 5.0;
uint32_t seq = 0;
float ultimaT = NAN, ultimaH = NAN;
bool telaSuja = true;
char clientId[32];

void aoEstourarTemporizador() {
  leituraPendente = true;
}

void indicador(int x, const char *letra, bool ok) {
  if (ok) {
    oled.fillRect(x, 0, 13, 9, SSD1306_WHITE);
    oled.setTextColor(SSD1306_BLACK);
  } else {
    oled.drawRect(x, 0, 13, 9, SSD1306_WHITE);
    oled.setTextColor(SSD1306_WHITE);
  }
  oled.setCursor(x + 4, 1);
  oled.print(letra);
  oled.setTextColor(SSD1306_WHITE);
}

void desenharTela() {
  oled.clearDisplay();
  oled.setTextColor(SSD1306_WHITE);

  oled.setTextSize(1);
  oled.setCursor(0, 1);
  oled.print("LAB06 grupo " GRUPO);
  indicador(98, "W", WiFi.status() == WL_CONNECTED);
  indicador(114, "M", mqtt.connected());
  oled.drawFastHLine(0, 11, OLED_W, SSD1306_WHITE);

  oled.setTextSize(2);
  oled.setCursor(0, 16);
  if (isnan(ultimaT)) oled.print("--.-");
  else oled.printf("%4.1f", ultimaT);
  oled.drawCircle(53, 18, 2, SSD1306_WHITE);
  oled.setCursor(58, 16);
  oled.print("C");

  oled.setCursor(0, 36);
  if (isnan(ultimaH)) oled.print("--.-%");
  else oled.printf("%4.1f%%", ultimaH);
  oled.drawRect(72, 37, 56, 12, SSD1306_WHITE);
  if (!isnan(ultimaH)) oled.fillRect(74, 39, (int)(52 * ultimaH / 100.0), 8, SSD1306_WHITE);

  oled.setTextSize(1);
  oled.setCursor(0, 56);
  oled.printf("seq %lu   int %.0f s", (unsigned long)seq, intervaloS);
  oled.display();
}

void publicarTelaTexto() {
  char t[8] = "--.-", h[8] = "--.-";
  if (!isnan(ultimaT)) snprintf(t, sizeof(t), "%.1f", ultimaT);
  if (!isnan(ultimaH)) snprintf(h, sizeof(h), "%.1f", ultimaH);
  char payload[200];
  snprintf(payload, sizeof(payload),
           "{\"linhas\":[\"LAB06 grupo %s\",\"T: %s C\",\"UR: %s %%\","
           "\"seq %lu | %.0f s\",\"WiFi %s | MQTT %s\"]}",
           GRUPO, t, h, (unsigned long)seq, intervaloS,
           WiFi.status() == WL_CONNECTED ? "ok" : "--", mqtt.connected() ? "ok" : "--");
  mqtt.publish(TOPICO_OLED, payload);
}

void publicarFramebuffer() {
  static unsigned char b64[1400];
  size_t n = 0;
  mbedtls_base64_encode(b64, sizeof(b64), &n, oled.getBuffer(), OLED_W * OLED_H / 8);
  if (!mqtt.publish(TOPICO_OLED_FB, b64, n, false))
    Serial.println("[FB] publish falhou: aumente mqtt.setBufferSize()");
}

void aoReceberMensagem(char *topico, byte *payload, unsigned int tam) {
  char txt[16];
  size_t n = tam < sizeof(txt) - 1 ? tam : sizeof(txt) - 1;
  memcpy(txt, payload, n);
  txt[n] = '\0';
  Serial.printf("[CMD] %s <- '%s'\r\n", topico, txt);

  if (strcmp(topico, TOPICO_INTERVALO) == 0) {
    float v = atof(txt);
    if (v < 2.0 || v > 60.0) {
      Serial.println("[CMD] intervalo fora de 2..60 s - ignorado");
      return;
    }
    intervaloS = v;
    temporizador.detach();
    temporizador.attach(intervaloS, aoEstourarTemporizador);
    Serial.printf("[CMD] novo intervalo: %.1f s\r\n", intervaloS);
    telaSuja = true;
  }
}

void conectarWiFi() {
  Serial.printf("[WiFi] conectando a %s", WIFI_SSID);
  WiFi.mode(WIFI_STA);
  WiFi.begin(WIFI_SSID, WIFI_SENHA, 6);
  while (WiFi.status() != WL_CONNECTED) {
    delay(250);
    Serial.print('.');
  }
  Serial.printf("\r\n[WiFi] conectado, IP %s\r\n", WiFi.localIP().toString().c_str());
}

void conectarMQTT() {
  while (!mqtt.connected()) {
    Serial.printf("[MQTT] conectando a %s como %s ... ", MQTT_HOST, clientId);
    if (mqtt.connect(clientId, TOPICO_STATUS, 1, true, "offline")) {
      Serial.println("ok");
      mqtt.publish(TOPICO_STATUS, "online", true);
      mqtt.subscribe(TOPICO_INTERVALO);
      telaSuja = true;
    } else {
      Serial.printf("falhou (rc=%d), nova tentativa em 2 s\r\n", mqtt.state());
      delay(2000);
    }
  }
}

void lerEPublicar() {
  float t = dht.readTemperature();
  float h = dht.readHumidity();
  if (isnan(t) || isnan(h)) {
    Serial.println("[DHT] falha na leitura (NaN) - descartada");
    return;
  }
  seq++;
  ultimaT = t;
  ultimaH = h;
  char payload[160];
  snprintf(payload, sizeof(payload),
           "{\"grupo\":\"%s\",\"seq\":%lu,\"t\":%.1f,\"h\":%.1f,\"uptime_ms\":%lu,\"intervalo_s\":%.1f}",
           GRUPO, (unsigned long)seq, t, h, (unsigned long)millis(), intervaloS);
  bool ok = mqtt.publish(TOPICO_DADOS, payload);
  Serial.printf("[PUB] %s %s -> %s\r\n", ok ? "ok" : "ERRO", TOPICO_DADOS, payload);
  telaSuja = true;
}

void setup() {
  Serial.begin(115200);
  delay(200);
  Serial.println("\r\n=== Lab 06 - T6: framebuffer ===");
  dht.begin();

  Wire.begin(OLED_SDA, OLED_SCL);
  if (!oled.begin(SSD1306_SWITCHCAPVCC, OLED_ADDR)) {
    Serial.println("[OLED] SSD1306 nao encontrado - confira SDA/SCL/endereco");
  }
  desenharTela();

  uint64_t mac = ESP.getEfuseMac();
  snprintf(clientId, sizeof(clientId), "lab06-%s-%04X%04X", GRUPO,
           (uint16_t)(mac >> 32), (uint16_t)(esp_random() & 0xFFFF));

  conectarWiFi();
  mqtt.setServer(MQTT_HOST, MQTT_PORTA);
  mqtt.setKeepAlive(60);
  mqtt.setBufferSize(1600);
  mqtt.setCallback(aoReceberMensagem);
  conectarMQTT();

  temporizador.attach(intervaloS, aoEstourarTemporizador);
}

void loop() {
  if (WiFi.status() != WL_CONNECTED) conectarWiFi();
  if (!mqtt.connected()) conectarMQTT();
  mqtt.loop();

  if (leituraPendente) {
    leituraPendente = false;
    lerEPublicar();
  }

  if (telaSuja) {
    telaSuja = false;
    desenharTela();
    publicarTelaTexto();
    publicarFramebuffer();
  }
}