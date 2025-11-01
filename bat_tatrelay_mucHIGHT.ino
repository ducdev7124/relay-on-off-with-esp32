#include <Wire.h>
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <HTTPClient.h>
#include <Adafruit_SSD1306.h>
#include <WiFiAutoConnect.h> // Thư viện tùy chỉnh của bạn
#include <ArduinoJson.h>
#include <time.h>
#include <DHT.h>

// ====== OLED ======
#define SCREEN_WIDTH 128
#define SCREEN_HEIGHT 64
Adafruit_SSD1306 display(SCREEN_WIDTH, SCREEN_HEIGHT, &Wire, -1);

// ====== WiFi + Server ======
const char* saveUrl  = "https://ducdev.click/save.php";
const char* alertUrl = "https://ducdev.click/mail-xacnhan/alert-mail.php";
const char* apiToken = "6c7bbc84ccab3b0228215ff5e900662a"; // API Token của bạn

// ====== Sensors ======
WiFiAutoConnect wifiAuto;

// ====== DHT11 ======
#define DHTPIN 4
#define DHTTYPE DHT11
DHT dht(DHTPIN, DHTTYPE);

// ====== LED ======
#define LED_PIN 2 // D2 là GPIO 2

// ====== Nút nhấn ======
#define RESET_WIFI_PIN 0

// ====== Timings ======
const unsigned long POST_INTERVAL_MS = 5000;
const unsigned long OLED_INTERVAL_MS = 300;
const unsigned long NTP_SYNC_INTERVAL_MS = 24 * 3600 * 1000; // 24 giờ
unsigned long lastNtpSyncMs = 0;

// ====== State ======
unsigned long lastPostMs = 0, lastOledMs = 0;
String currentUser = "Dang tai..."; 
String currentEmail = "N/A"; 
bool ledState = false; // Trạng thái đèn LED thực tế
static bool tempAlertSent = false;

// === BIẾN HẸN GIỜ ===
long pendingTimerTimestamp = 0; // Mốc thời gian (timestamp) để thực thi
bool pendingTimerAction = false; // Hành động (true = on, false = off)
long lastCommandTime = 0; // Dùng để tránh ESP32 ghi đè lệnh mới


// ====== Helpers ======
static String timeString() {
  time_t now = time(nullptr);
  if (now < 100000) return "--:--:--";
  struct tm* t = localtime(&now);
  char buf[9];
  snprintf(buf, sizeof(buf), "%02d:%02d:%02d", t->tm_hour, t->tm_min, t->tm_sec);
  return String(buf);
}

static void oledConnecting() {
  display.clearDisplay();
  display.setTextColor(SSD1306_WHITE);
  display.setTextSize(1);
  display.setCursor(8, 24);
  display.println("Dang ket noi WiFi...");
  display.display();
}

// ====== OLED hiển thị (Đã cập nhật) ======
static void drawOLED(float nhietdoC, float doAm, bool ledOn, String user) {
  display.clearDisplay();
  display.setTextColor(SSD1306_WHITE);
  display.setTextSize(1);

  // Dòng 1: Thời gian + ngày
  time_t now = time(nullptr);
  struct tm* t = localtime(&now);
  display.setCursor(0, 0);
  if (now < 100000) {
    display.println("Time: --:--:--  --/--/----");
  } else {
    char line1[32];
    snprintf(line1, sizeof(line1), "%02d:%02d:%02d  %02d/%02d/%04d",
             t->tm_hour, t->tm_min, t->tm_sec,
             t->tm_mday, t->tm_mon + 1, t->tm_year + 1900);
    display.println(line1);
  }

  // Dòng 2: Tên người dùng
  display.setCursor(0, 16);
  display.print("User: ");
  display.println(user);

  // Dòng 3: Nhiệt độ
  display.setCursor(0, 32);
  display.printf("Nhiet do : %.1f C", nhietdoC);

  // Dòng 4: Độ ẩm
  display.setCursor(0, 48);
  display.printf("Do am    : %.1f %%", doAm);

  // Dòng 5: Trạng thái LED
  display.setCursor(0, 56);
  display.print("LED D2: ");
  if (pendingTimerTimestamp > 0) {
    display.print(pendingTimerAction ? "HEN BAT..." : "HEN TAT...");
  } else {
    display.print(ledOn ? "BAT" : "TAT");
  }

  display.display();
}

// ====== Setup (Đã cập nhật) ======
void setup() {
  Serial.begin(115200);
  Wire.begin(21, 22);
  Wire.setClock(400000);

  pinMode(RESET_WIFI_PIN, INPUT_PULLUP);
  pinMode(LED_PIN, OUTPUT);
  
  // === SỬA LỖI RELAY 1 (KÍCH MỨC CAO) ===
  // Gửi mức LOW (0V) để Relay TẮT khi khởi động
  digitalWrite(LED_PIN, LOW); 
  ledState = false; // Trạng thái logic là TẮT

  dht.begin();

  if (!display.begin(SSD1306_SWITCHCAPVCC, 0x3C)) {
    Serial.println("❌ OLED khong hoat dong");
  } else oledConnecting();

  Serial.println("✅ Thiet bi khoi dong. (Logic Active HIGH)"); // Log mới

  wifiAuto.begin();
  configTime(7 * 3600, 0, "pool.ntp.org", "time.nist.gov");
  for (int i = 0; i < 50 && time(nullptr) < 100000; ++i) delay(100);
  
  lastPostMs = millis();
  lastOledMs = millis();
  lastNtpSyncMs = millis(); 
}

// ====== Main Loop (Đã cập nhật) ======
void loop() {
  unsigned long nowMs = millis();
  time_t nowTime = time(nullptr); 

  // -------- Đọc nhiệt độ & độ ẩm từ DHT11 --------
  float nhietdoC = dht.readTemperature();
  float doAm = dht.readHumidity();
  
  if (isnan(nhietdoC)) nhietdoC = 0;
  if (isnan(doAm)) doAm = 0;

  // -------- Gửi dữ liệu lên server --------
  if (nowMs - lastPostMs >= POST_INTERVAL_MS) {
    lastPostMs = nowMs;
    if (WiFi.status() != WL_CONNECTED) {
      Serial.println("WiFi lost, reconnect...");
      oledConnecting();
      wifiAuto.begin();
    }

    unsigned long ts = nowTime;

    String json = String("{\"nhietdo\":") + String(nhietdoC, 1) + "," +
                  "\"doam\":" + String(doAm, 1) + "," +
                  "\"ts\":" + ts + "}";

    WiFiClientSecure client1; client1.setInsecure();
    HTTPClient http1;
    http1.begin(client1, saveUrl);
    http1.addHeader("Content-Type", "application/json");
    http1.addHeader("X-API-KEY", apiToken);
    
    int code1 = http1.POST(json);
    String resp1 = http1.getString();
    Serial.printf("📤 save.php [%d] %s\n", code1, resp1.c_str());

    // === XỬ LÝ JSON ===
    DynamicJsonDocument docSave(512); 
    DeserializationError error = deserializeJson(docSave, resp1); 
    
    if (error) {
        Serial.print(F("❌ deserializeJson() thất bại với lỗi: "));
        Serial.println(error.c_str());
    } else {
        Serial.println("✅ JSON parsing OK.");
        
        if (docSave.containsKey("user")) {
            currentUser = docSave["user"].as<String>();
        }

        JsonObject controlCommand = docSave["control_command"];
        if (!controlCommand.isNull()) { 

            long commandTime = controlCommand["updated_at"] | 0;
            if (commandTime > lastCommandTime) {
                lastCommandTime = commandTime; 
                
                if (controlCommand.containsKey("execute_at")) {
                    // Đây là lệnh HẸN GIỜ
                    pendingTimerTimestamp = controlCommand["execute_at"];
                    const char* ledCmd = controlCommand["status"];
                    pendingTimerAction = (strcmp(ledCmd, "on") == 0);
                    Serial.printf("⏰ Nhan duoc lenh hen gio: %s luc %ld\n", ledCmd, pendingTimerTimestamp);
                } else {
                    // Đây là lệnh BẬT/TẮT NGAY
                    pendingTimerTimestamp = 0; 
                    const char* ledCmd = controlCommand["status"];
                    ledState = (strcmp(ledCmd, "on") == 0);
                    
                    // === SỬA LỖI RELAY 2 (KÍCH MỨC CAO) ===
                    // Nếu ledState là true (on) thì gửi HIGH, nếu là false (off) thì gửi LOW
                    digitalWrite(LED_PIN, ledState ? HIGH : LOW);
                    
                    Serial.printf("💡 Nhan duoc lenh ngay lap tuc: %s\n", ledCmd);
                }
            } else {
                 Serial.println("🔄 Nhan duoc lenh control cu, bo qua.");
            }
        } else {
            Serial.println("⚠️ Khong tim thay 'control_command' trong JSON.");
        }
    }
    
    http1.end();
    
    // --- Logic gửi mail cảnh báo ---
    bool isTempAbnormal = (nhietdoC > 0 && (nhietdoC > 38.0 || nhietdoC < 23.0));
    if (isTempAbnormal && !tempAlertSent) {
      Serial.println("📧 Phat hien nhiet do bat thuong. Dang gui email...");
      delay(300);
      WiFiClientSecure client2; client2.setInsecure();
      HTTPClient http2;
      http2.begin(client2, alertUrl);
      http2.addHeader("X-API-KEY", apiToken);
      int code2 = http2.POST("");
      String resp2 = http2.getString();
      Serial.printf("📧 alert-mail.php [%d] %s\n", code2, resp2.c_str());
      http2.end();
      DynamicJsonDocument doc(512);
      if (!deserializeJson(doc, resp2)) {
        if (doc["ok"] == true) {
          currentEmail = doc["sent_to"].as<String>();
        }
      }
      tempAlertSent = true;
    }
    if (!isTempAbnormal && tempAlertSent) {
      tempAlertSent = false;
      Serial.println("✅ Trang thai nhiet do da binh thuong.");
    }
  }

  // === KIỂM TRA HẸN GIỜ TRÊN ESP32 ===
  if (pendingTimerTimestamp > 0 && nowTime > 0) { 
    if (nowTime >= pendingTimerTimestamp) {
        Serial.printf("⏰ THUC THI HEN GIO: %s\n", pendingTimerAction ? "BAT" : "TAT");
        ledState = pendingTimerAction;
        
        // === SỬA LỖI RELAY 3 (KÍCH MỨC CAO) ===
        digitalWrite(LED_PIN, ledState ? HIGH : LOW);
        
        pendingTimerTimestamp = 0; 
    }
  }

  // -------- OLED update --------
  if (nowMs - lastOledMs >= OLED_INTERVAL_MS) {
    drawOLED(nhietdoC, doAm, ledState, currentUser);
    lastOledMs = nowMs;
  }
  
  // === TỰ ĐỘNG ĐỒNG BỘ THỜI GIAN (NTP) ===
  if (nowMs - lastNtpSyncMs >= NTP_SYNC_INTERVAL_MS) {
    Serial.println("🔄 Đã 24h, đồng bộ lại thời gian NTP...");
    configTime(7 * 3600, 0, "pool.ntp.org", "time.nist.gov");
    lastNtpSyncMs = nowMs; 
  }
  
  // -------- Reset Wi-Fi --------
  static unsigned long pressStart = 0;
  if (digitalRead(RESET_WIFI_PIN) == LOW) {
    if (pressStart == 0) pressStart = millis();
    else if (millis() - pressStart >= 2000) {
      Serial.println("RESET WiFi & restart...");
      WiFi.disconnect(true, true);
      delay(800);
      ESP.restart();
    }
  } else pressStart = 0;

  delay(5);
}