#include <WiFi.h>
#include <Firebase_ESP_Client.h>
#include <Wire.h>
#include <Adafruit_GFX.h>
#include <Adafruit_SSD1306.h>
#include <Keypad.h>
#include <Adafruit_Fingerprint.h>
#include <time.h> 

#include "addons/TokenHelper.h"
#include "addons/RTDBHelper.h"

// ==========================================
// 1. THÔNG TIN BẢO MẬT & HỆ THỐNG
// ==========================================
#define WIFI_SSID "smartlock"
#define WIFI_PASSWORD "123456789"

#define API_KEY "AIzaSyCcIVxCfsvAa88dXB_3Y8PlDn6JrkvhFoM"
#define DATABASE_URL "https://smartlock-iot102-default-rtdb.asia-southeast1.firebasedatabase.app" 
#define DEVICE_ID "LOCK_01"

// TÀI KHOẢN NÀY BẮT BUỘC PHẢI ĐƯỢC TẠO TRÊN WEB TRƯỚC!
#define USER_EMAIL "deptrai123@gmail.com" 
#define USER_PASSWORD "deptrai123"

// ==========================================
// 2. CẤU HÌNH PHẦN CỨNG
// ==========================================
#define SCREEN_WIDTH 128
#define SCREEN_HEIGHT 64
Adafruit_SSD1306 display(SCREEN_WIDTH, SCREEN_HEIGHT, &Wire, -1);

const byte ROWS = 4; 
const byte COLS = 4; 
char keys[ROWS][COLS] = {
  {'1','2','3','A'},
  {'4','5','6','B'},
  {'7','8','9','C'},
  {'*','0','#','D'}
};
byte rowPins[ROWS] = {13, 14, 27, 26}; 
byte colPins[COLS] = {25, 33, 32, 4};  
Keypad keypad = Keypad(makeKeymap(keys), rowPins, colPins, ROWS, COLS);

HardwareSerial mySerial(2);
Adafruit_Fingerprint finger = Adafruit_Fingerprint(&mySerial);

#define RELAY_PIN 5 

// ==========================================
// 3. BIẾN LOGIC HỆ THỐNG
// ==========================================
String masterPassword = "1234"; 
String inputPassword = "";      

bool isOfflineMode = false;
bool isWebUnlockRequested = false; 

bool isWebAddRequested = false;
bool isWebDelRequested = false;
int targetFingerId = -1;

unsigned long lastActivityTime = 0;
const unsigned long SLEEP_TIMEOUT = 15000; 
bool isAsleep = false;

FirebaseData fbdo;
FirebaseAuth auth;
FirebaseConfig config;
FirebaseData stream;

// ==========================================
// 4. HÀM GHI LỊCH SỬ (LOGGING)
// ==========================================
void pushLogToFirebase(String actionName) {
  if (isOfflineMode) return; 

  struct tm timeinfo;
  if (!getLocalTime(&timeinfo)) {
    Serial.println(">>> Chua lay duoc thoi gian NTP!");
    return;
  }
  
  char timeStringBuff[50];
  strftime(timeStringBuff, sizeof(timeStringBuff), "%H:%M:%S - %d/%m/%Y", &timeinfo);
  String finalLog = String(timeStringBuff) + " | " + actionName;
  
  if (Firebase.RTDB.pushString(&fbdo, "/Locks/" + String(DEVICE_ID) + "/History", finalLog)) {
    Serial.println(">>> Da ghi log: " + finalLog);
  }
}

// ==========================================
// 5. HÀM QUẢN LÝ GIAO DIỆN
// ==========================================
void wakeUpSystem() {
  lastActivityTime = millis();
  if (isAsleep) {
    display.ssd1306_command(SSD1306_DISPLAYON);
    isAsleep = false;
  }
}

void drawCenteredText(String text, int y, int textSize) {
  display.setTextSize(textSize);
  int16_t x1, y1; uint16_t w, h;
  display.getTextBounds(text, 0, 0, &x1, &y1, &w, &h);
  display.setCursor((SCREEN_WIDTH - w) / 2, y);
  display.print(text);
}

void showStandbyScreen() {
  display.clearDisplay();
  display.setTextColor(SSD1306_WHITE);
  display.drawRoundRect(0, 0, 128, 18, 3, SSD1306_WHITE);
  drawCenteredText(isOfflineMode ? "OFFLINE MODE" : "SMART LOCK", 5, 1);
  drawCenteredText("Enter PIN or", 26, 1);
  drawCenteredText("Scan Finger", 38, 1);
  display.display();
}

void updateInputScreen() {
  display.clearDisplay();
  display.setTextColor(SSD1306_WHITE);
  display.drawRoundRect(0, 0, 128, 18, 3, SSD1306_WHITE);
  drawCenteredText(isOfflineMode ? "OFFLINE MODE" : "SMART LOCK", 5, 1);
  String stars = "";
  for(int i=0; i < inputPassword.length(); i++) { stars += "* "; }
  drawCenteredText(stars, 32, 2);
  display.display();
}

void showMessageScreen(String msg, int delayTime) {
  wakeUpSystem();
  display.clearDisplay();
  display.drawRoundRect(5, 12, 118, 40, 5, SSD1306_WHITE);
  display.setTextColor(SSD1306_WHITE);
  drawCenteredText(msg, 25, 2);
  display.display();
  delay(delayTime);
  inputPassword = "";
  showStandbyScreen();
  wakeUpSystem();
}

// ==========================================
// 6. HÀM ĐIỀU KHIỂN KHÓA & VÂN TAY
// ==========================================
void openDoorAction() {
  wakeUpSystem();
  display.clearDisplay();
  display.fillRoundRect(5, 12, 118, 40, 5, SSD1306_WHITE);
  display.setTextColor(SSD1306_BLACK); 
  drawCenteredText("UNLOCKED", 25, 2);
  display.display();
  
  digitalWrite(RELAY_PIN, LOW); 
  delay(50); display.display(); 
  
  delay(2950); 
  
  digitalWrite(RELAY_PIN, HIGH); 
  delay(50);
  
  inputPassword = "";
  showStandbyScreen();
  wakeUpSystem(); 
}

void checkFingerprint() {
  uint8_t p = finger.getImage();
  if (p == FINGERPRINT_NOFINGER) return; 

  wakeUpSystem(); 

  if (p == FINGERPRINT_OK) {
    p = finger.image2Tz();
    if (p == FINGERPRINT_OK) {
      p = finger.fingerSearch();
      if (p == FINGERPRINT_OK) {
        pushLogToFirebase("Mo khoa bang Van tay ID #" + String(finger.fingerID));
        openDoorAction(); 
      } else {
        showMessageScreen("DENIED", 2000); 
      }
    }
  }
}

void handleRemoteFingerprintManagement() {
  if (isWebAddRequested && targetFingerId > 0) {
    isWebAddRequested = false;
    wakeUpSystem();
    display.clearDisplay();
    drawCenteredText("ENROLL ID " + String(targetFingerId), 10, 1);
    drawCenteredText("Put Finger", 30, 2);
    display.display();

    unsigned long startWait = millis();
    uint8_t p = -1;
    while (p != FINGERPRINT_OK && millis() - startWait < 10000) {
      p = finger.getImage();
    }
    
    if (p == FINGERPRINT_OK) {
      finger.image2Tz(1);
      display.clearDisplay(); drawCenteredText("Remove Finger", 25, 1); display.display();
      delay(2000);
      
      display.clearDisplay(); drawCenteredText("Put Again", 25, 2); display.display();
      p = -1; startWait = millis();
      while (p != FINGERPRINT_OK && millis() - startWait < 10000) { p = finger.getImage(); }
      
      if (p == FINGERPRINT_OK) {
        finger.image2Tz(2);
        if (finger.createModel() == FINGERPRINT_OK) {
          finger.storeModel(targetFingerId);
          pushLogToFirebase("Da THEM Van tay moi ID #" + String(targetFingerId));
          showMessageScreen("SUCCESS", 2000);
          Firebase.RTDB.setString(&fbdo, "/Locks/" + String(DEVICE_ID) + "/Command", "IDLE");
          return;
        }
      }
    }
    showMessageScreen("TIMEOUT", 2000);
    Firebase.RTDB.setString(&fbdo, "/Locks/" + String(DEVICE_ID) + "/Command", "IDLE");
  }

  if (isWebDelRequested && targetFingerId > 0) {
    isWebDelRequested = false;
    if (finger.deleteModel(targetFingerId) == FINGERPRINT_OK) {
      pushLogToFirebase("Da XOA Van tay ID #" + String(targetFingerId));
      showMessageScreen("DELETED", 2000);
    } else {
      showMessageScreen("ERROR", 2000);
    }
    Firebase.RTDB.setString(&fbdo, "/Locks/" + String(DEVICE_ID) + "/Command", "IDLE");
  }
}

// ==========================================
// 7. FIREBASE CALLBACK
// ==========================================
void streamCallback(FirebaseStream data) {
  String path = data.dataPath();      
  String dataType = data.dataType();  

  if (dataType == "string") {
    String value = data.stringData();
    if (path == "/Command") {
      if (value == "UNLOCK") {
        isWebUnlockRequested = true; 
      } else if (value.startsWith("ADD_FINGER_")) {
        targetFingerId = value.substring(11).toInt();
        isWebAddRequested = true;
      } else if (value.startsWith("DEL_FINGER_")) {
        targetFingerId = value.substring(11).toInt();
        isWebDelRequested = true;
      }
    }
    if (path == "/Passcode") {
      masterPassword = value; 
      pushLogToFirebase("Mat khau da bi thay doi tren Web");
    }
  }
}
void streamTimeoutCallback(bool timeout) {}

// ==========================================
// 8. SETUP
// ==========================================
void setup() {
  Serial.begin(115200);

  pinMode(RELAY_PIN, OUTPUT_OPEN_DRAIN);
  digitalWrite(RELAY_PIN, HIGH); 

  if(!display.begin(SSD1306_SWITCHCAPVCC, 0x3C)) { for(;;); }
  
  mySerial.begin(57600, SERIAL_8N1, 16, 17);
  finger.begin(57600);

  display.clearDisplay();
  display.setTextColor(SSD1306_WHITE);
  drawCenteredText("Connecting...", 28, 1);
  display.display();

  WiFi.begin(WIFI_SSID, WIFI_PASSWORD);
  unsigned long startAttemptTime = millis();
  
  while (WiFi.status() != WL_CONNECTED && millis() - startAttemptTime < 15000) {
    delay(500); Serial.print(".");
  }

  if (WiFi.status() == WL_CONNECTED) {
    Serial.println("\n[ONLINE] WiFi Connected!");
    isOfflineMode = false;
    
    // Đồng bộ thời gian NTP
    configTime(7 * 3600, 0, "pool.ntp.org", "time.nist.gov");
    Serial.print(">>> Dang dong bo gio tu Internet...");
    struct tm timeinfo;
    while (!getLocalTime(&timeinfo)) {
      Serial.print("."); delay(500);
    }
    Serial.println("\n[OK] Da lay duoc gio he thong!");

    // ========================================================
    // BẢN VÁ LỖI SSL: MỞ RỘNG RAM BUFFER LÊN GẤP NHIỀU LẦN
    // ========================================================
    // Cấp phát 8192 bytes (8KB) cho bộ đệm nhận (Rx) thay vì 4KB
    fbdo.setBSSLBufferSize(8192, 2048);   
    stream.setBSSLBufferSize(8192, 2048); 
    
    // Tối ưu hóa kích thước phản hồi từ máy chủ
    fbdo.setResponseSize(4096);
    // ========================================================
    
    config.api_key = API_KEY;
    config.database_url = DATABASE_URL;
    auth.user.email = USER_EMAIL;
    auth.user.password = USER_PASSWORD;
    
    config.token_status_callback = tokenStatusCallback;
    
    Firebase.begin(&config, &auth);
    Firebase.reconnectWiFi(true);

    while (!Firebase.ready()) { delay(500); }
    Firebase.RTDB.beginStream(&stream, "/Locks/" + String(DEVICE_ID));
    Firebase.RTDB.setStreamCallback(&stream, streamCallback, streamTimeoutCallback);
    
    pushLogToFirebase("He thong khoi dong (Online)");
  } else {
    Serial.println("\n[OFFLINE] Khong co WiFi!");
    isOfflineMode = true;
    WiFi.disconnect(true);
  }

  showStandbyScreen(); 
  wakeUpSystem(); 
}

// ==========================================
// 9. LOOP
// ==========================================
void loop() {
  
  if (!isAsleep && (millis() - lastActivityTime > SLEEP_TIMEOUT)) {
    display.ssd1306_command(SSD1306_DISPLAYOFF); 
    isAsleep = true;
  }

  if (!isOfflineMode && isWebUnlockRequested) {
    isWebUnlockRequested = false; 
    pushLogToFirebase("Mo khoa bang Web (Admin)");
    openDoorAction(); 
    Firebase.RTDB.setString(&fbdo, "/Locks/" + String(DEVICE_ID) + "/Command", "LOCKED");
  }

  handleRemoteFingerprintManagement();
  checkFingerprint();

  char key = keypad.getKey();
  if (key) {
    wakeUpSystem(); 
    
    if (key == '*') {
      inputPassword = "";
      showStandbyScreen();
    } 
    else if (isDigit(key)) {
      inputPassword += key;
      updateInputScreen();
      
      if (inputPassword.length() == 4) {
        if (inputPassword == masterPassword) {
          pushLogToFirebase("Mo khoa bang Keypad (PIN)");
          openDoorAction();
        } else {
          showMessageScreen("WRONG PIN", 2000);
        }
      }
    }
  }
}