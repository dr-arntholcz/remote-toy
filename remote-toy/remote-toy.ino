#include "esp_camera.h"
#include <WiFi.h>
#include <WebSocketsClient.h>
#include "soc/rtc_cntl_reg.h" // Для отключения brownout

// 🔥 Строгая бинарная структура (6 байт), без выравнивания
#pragma pack(push, 1)
struct ControlPacket {
  uint8_t led_state; // 1 байт (0 или 1)
  int16_t moved;     // 2 байта (газ/назад, -255 до 255)
  int16_t turn;      // 2 байта (поворот, уже с trim от Python)
  uint8_t brake;     // 1 байт (тормоз, 0 до 255)
};
#pragma pack(pop)

// Конфигурация пинов для AI Thinker ESP32-CAM
#define PWDN_GPIO_NUM     32
#define RESET_GPIO_NUM    -1
#define XCLK_GPIO_NUM      0
#define SIOD_GPIO_NUM     26
#define SIOC_GPIO_NUM     27
#define Y9_GPIO_NUM       35
#define Y8_GPIO_NUM       34
#define Y7_GPIO_NUM       39
#define Y6_GPIO_NUM       36
#define Y5_GPIO_NUM       21
#define Y4_GPIO_NUM       19
#define Y3_GPIO_NUM       18
#define Y2_GPIO_NUM        5
#define VSYNC_GPIO_NUM    25
#define HREF_GPIO_NUM     23
#define PCLK_GPIO_NUM     22

const char* ssid = "ASUS";
const char* password = "gtx280gtx";
const char* server_host = "192.168.1.6"; // IP твоего ПК с Python
const uint16_t port_m = 8025; // Порт управления
const uint16_t port_v = 8026; // Порт видео

WebSocketsClient client_m;
WebSocketsClient client_v;

unsigned long lastFrameTime = 0;
const int frameInterval = 50; // 20 FPS (50 мс)

void stop_motors() {
  analogWrite(12, 0); 
  analogWrite(13, 0);
  digitalWrite(14, LOW); 
  digitalWrite(15, LOW);
  digitalWrite(2, LOW);  // Выключаем свет при остановке
}

esp_err_t init_camera() {
  camera_config_t config;
  config.ledc_channel = LEDC_CHANNEL_0;
  config.ledc_timer = LEDC_TIMER_0;
  config.pin_d0 = Y2_GPIO_NUM; config.pin_d1 = Y3_GPIO_NUM;
  config.pin_d2 = Y4_GPIO_NUM; config.pin_d3 = Y5_GPIO_NUM;
  config.pin_d4 = Y6_GPIO_NUM; config.pin_d5 = Y7_GPIO_NUM;
  config.pin_d6 = Y8_GPIO_NUM; config.pin_d7 = Y9_GPIO_NUM;
  config.pin_xclk = XCLK_GPIO_NUM; config.pin_pclk = PCLK_GPIO_NUM;
  config.pin_vsync = VSYNC_GPIO_NUM; config.pin_href = HREF_GPIO_NUM;
  config.pin_sscb_sda = SIOD_GPIO_NUM; config.pin_sscb_scl = SIOC_GPIO_NUM;
  config.pin_pwdn = PWDN_GPIO_NUM; config.pin_reset = RESET_GPIO_NUM;
  
  config.xclk_freq_hz = 20000000; 
  config.pixel_format = PIXFORMAT_JPEG;
  config.frame_size = FRAMESIZE_HD; 
  config.jpeg_quality = 25;           
  config.fb_count = 2;

  esp_err_t err = esp_camera_init(&config);
  if (err != ESP_OK) {
    Serial.printf("❌ Camera init FAIL: 0x%x\n", err);
    return err;
  }

  // 🔥 НАСТРОЙКА СЕНСОРА (СТРОГО ВНУТРИ ФУНКЦИИ, ДО return ESP_OK!)
  sensor_t * s = esp_camera_sensor_get();
  
  s->set_exposure_ctrl(s, 0); 
  s->set_ae_level(s, -2);      
  s->set_gain_ctrl(s, 0);      
  s->set_agc_gain(s, 30);      
  
  s->set_whitebal(s, 0);       
  s->set_awb_gain(s, 0);       
  s->set_wb_mode(s, 1);        
  
  s->set_special_effect(s, 0); 
  s->set_bpc(s, 1);            
  s->set_wpc(s, 1);            
  s->set_raw_gma(s, 0);        
  s->set_lenc(s, 0);           
  
  Serial.println("✅ Camera init OK (HD + Motion Blur Fix)");
  
  return ESP_OK; // ← Обязательно должно быть здесь!
}
// Обработчик канала управления
void handleEvents_m(WStype_t type, uint8_t * payload, size_t length) {
  if (type == WStype_DISCONNECTED) {
    Serial.println("[WS_M] ❌ Отключён");
    stop_motors();
  } 
  else if (type == WStype_CONNECTED) {
    Serial.println("[WS_M] ✅ Подключён к серверу управления (порт 8025)");
  } 
  else if (type == WStype_BIN) {
    // 🔥 ПЕЧАТАЕМ РАЗМЕР ПОЛУЧЕННОГО ПАКЕТА
    Serial.printf("[WS_M] 📦 Получено BIN-сообщение. Длина: %d байт (ожидалось 6)\n", length);
    
    if (length == sizeof(ControlPacket)) {
      ControlPacket cmd;
      memcpy(&cmd, payload, sizeof(ControlPacket));
      
      Serial.printf("   -> РАСШИФРОВКА: LED=%d, Move=%d, Turn=%d, Brake=%d\n", 
                    cmd.led_state, cmd.moved, cmd.turn, cmd.brake);

      digitalWrite(2, cmd.led_state);

      int force = 0;
      if (cmd.moved > 0) force = cmd.moved - cmd.brake;
      else if (cmd.moved < 0) force = cmd.moved + cmd.brake;
      else force = -cmd.brake;

      force = constrain(force, -255, 255);

      if (force > 0) { analogWrite(12, force); analogWrite(13, 0); } 
      else if (force < 0) { analogWrite(12, 0); analogWrite(13, -force); } 
      else { analogWrite(12, 0); analogWrite(13, 0); }

      // 🔥 НОВОЕ: логируем поворот
      if (cmd.turn != 0) {
        Serial.printf("   -> 🔄 ПОВОРОТ: Turn=%d\n", cmd.turn);
      }

      if (cmd.turn > 0) { 
        Serial.println("   -> Поворот ВПРАВО (14=HIGH, 15=LOW)");
        digitalWrite(14, HIGH); 
        digitalWrite(15, LOW); 
      } 
      else if (cmd.turn < 0) { 
        Serial.println("   -> Поворот ВЛЕВО (14=LOW, 15=HIGH)");
        digitalWrite(14, LOW); 
        digitalWrite(15, HIGH); 
      } 
      else { 
        Serial.println("   -> Поворот ВЫКЛЮЧЕН (14=LOW, 15=LOW)");
        digitalWrite(14, LOW); 
        digitalWrite(15, LOW); 
      }
      
    } else {
      // 🔥 ЕСЛИ РАЗМЕР НЕ 6 БАЙТ, ПЕЧАТАЕМ СОДЕРЖИМОЕ, ЧТОБЫ ПОНЯТЬ, ЧТО ЭТО
      Serial.print("   -> ⚠️ НЕВЕРНЫЙ РАЗМЕР! Содержимое: ");
      for (size_t i = 0; i < length && i < 20; i++) {
        Serial.print(payload[i], HEX);
        Serial.print(" ");
      }
      Serial.println();
    }
  }
}
// Обработчик канала видео
void handleEvents_v(WStype_t type, uint8_t * payload, size_t length) {
  if (type == WStype_DISCONNECTED) {
    Serial.println("[WS_V] ❌ Отключён");
  } 
  else if (type == WStype_CONNECTED) {
    Serial.println("[WS_V] ✅ Подключён к видеосерверу");
  }
}

void setup() {
  // 1. Инициализация пинов
  pinMode(12, OUTPUT);
  pinMode(13, OUTPUT);
  pinMode(14, OUTPUT);
  pinMode(15, OUTPUT);
  pinMode(2, OUTPUT);
  
  stop_motors(); // Гарантированно всё выключено при старте

  // 2. 🔥 ОТКЛЮЧЕНИЕ BROWNOUT DETECTOR (предотвращает перезагрузки от скачков тока)
  WRITE_PERI_REG(RTC_CNTL_BROWN_OUT_REG, 0);

  Serial.begin(115200);
  Serial.println("\n--- Запуск ESP32-CAM ---");

  // 3. Инициализация камеры
  init_camera();

  // 4. Подключение к Wi-Fi с защитой от зависания
  Serial.print("Подключение к Wi-Fi");
  WiFi.mode(WIFI_STA);
  WiFi.setSleep(false); // 🔥 Отключаем энергосбережение Wi-Fi для стабильности
  WiFi.begin(ssid, password);
  
  int attempts = 0;
  while (WiFi.status() != WL_CONNECTED && attempts < 40) { // Таймаут 20 секунд
    delay(500);
    Serial.print(".");
    attempts++;
  }

  if (WiFi.status() == WL_CONNECTED) {
    Serial.println("\n✅ Wi-Fi подключен!");
    Serial.print("IP адрес: ");
    Serial.println(WiFi.localIP());
    Serial.print("Сила сигнала (RSSI): ");
    Serial.print(WiFi.RSSI());
    Serial.println(" dBm");
  } else {
    Serial.println("\n❌ Не удалось подключиться к Wi-Fi! Перезагрузка...");
    delay(2000);
    ESP.restart();
  }

  // 5. Инициализация WebSocket клиентов
  client_m.begin(server_host, port_m, "/");
  client_m.onEvent(handleEvents_m);
  client_m.setReconnectInterval(2000); // Переподключение каждые 2 сек при обрыве
  // ❌ НЕ ИСПОЛЬЗУЙ client_m.enableHeartbeat() с Python websockets!

  client_v.begin(server_host, port_v, "/");
  client_v.onEvent(handleEvents_v);
  client_v.setReconnectInterval(2000);

  Serial.println("🚀 Клиенты WebSocket инициализированы. Ожидание команд...");
}

void loop() {
  // Обслуживаем WebSocket соединения
  client_m.loop();
  client_v.loop();

  // 🔥 Безопасность: если связь с управлением пропала, останавливаем машинку
  if (!client_m.isConnected()) {
    stop_motors();
  }

  // Отправка видео с ограничением FPS (чтобы не перегружать Wi-Fi)
  if (client_v.isConnected()) {
    unsigned long now = millis();
    if (now - lastFrameTime >= frameInterval) {
      lastFrameTime = now;
      
      camera_fb_t * fb = esp_camera_fb_get();
      if (fb) {
        client_v.sendBIN(fb->buf, fb->len);
        esp_camera_fb_return(fb);
      }
    }
  } else {
    delay(10); // Небольшая пауза, если видео не подключено, чтобы разгрузить watchdog
  }
}
