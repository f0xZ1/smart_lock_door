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

// ĐÃ THAY ĐỔI: Chuyển sang GPIO 18 an toàn để tránh lỗi boot mạch của GPIO 5
#define RELAY_PIN 18

// ==========================================
// 3. ĐỊNH NGHĨA MÁY TRẠNG THÁI (FSM)
// ==========================================
enum SystemState {
  STATE_WAIT,
  STATE_OPENING,
  STATE_MESSAGE_BUSY,
  STATE_ENROLL_STAGE1,
  STATE_ENROLL_STAGE2
};
SystemState currentState = STATE_WAIT;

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

// Các biến quản lý thời gian Non-blocking bằng millis()
unsigned long stateTimer = 0;
unsigned long stateDuration = 0;
unsigned long enrollTimer = 0;
String pendingLogMessage = "";

FirebaseData fbdo;
FirebaseAuth auth;
FirebaseConfig config;
FirebaseData stream;

// ==========================================
// 4. HÀM HỖ TRỢ & HÀM GIAO DIỆN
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

void pushLogToFirebase(String actionName) {
  if (isOfflineMode) return; 
  struct tm timeinfo;
  if (!getLocalTime(&timeinfo)) return;
  
  char timeStringBuff[50];
  strftime(timeStringBuff, sizeof(timeStringBuff), "%H:%M:%S - %d/%m/%Y", &timeinfo);
  String finalLog = String(timeStringBuff) + " | " + actionName;
  
  Firebase.RTDB.pushString(&fbdo, "/Locks/" + String(DEVICE_ID) + "/History", finalLog);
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

// Chuyển sang non-blocking bằng cách đặt cấu hình thời gian chuyển đổi trạng thái
void requestMessageScreen(String msg, unsigned long duration) {
  wakeUpSystem();
  display.clearDisplay();
  display.drawRoundRect(5, 12, 118, 40, 5, SSD1306_WHITE);
  display.setTextColor(SSD1306_WHITE);
  drawCenteredText(msg, 25, 2);
  display.display();
  
  stateTimer = millis();
  stateDuration = duration;
  currentState = STATE_MESSAGE_BUSY;
}

void startOpenDoor(String logMsg) {
  wakeUpSystem();
  display.clearDisplay();
  display.fillRoundRect(5, 12, 118, 40, 5, SSD1306_WHITE);
  display.setTextColor(SSD1306_BLACK); 
  drawCenteredText("UNLOCKED", 25, 2);
  display.display();
  
  digitalWrite(RELAY_PIN, LOW); // Mở khóa
  pendingLogMessage = logMsg;
  
  stateTimer = millis();
  stateDuration = 3000; // Mở cửa 3 giây
  currentState = STATE_OPENING;
}

// ==========================================
// 5. HÀM QUẢN LÝ VÂN TAY (NON-BLOCKING)
// ==========================================
void checkFingerprint() {
  if (currentState != STATE_WAIT) return;

  uint8_t p = finger.getImage();
  if (p == FINGERPRINT_NOFINGER) return; 

  wakeUpSystem(); 
  if (p == FINGERPRINT_OK && finger.image2Tz() == FINGERPRINT_OK) {
    if (finger.fingerSearch() == FINGERPRINT_OK) {
      startOpenDoor("Mo khoa bang Van tay ID #" + String(finger.fingerID));
    } else {
      requestMessageScreen("DENIED", 2000); 
    }
  }
}

void handleNonBlockingEnroll() {
  uint8_t p;
  
  switch(currentState) {
    case STATE_WAIT:
      if (isWebAddRequested && targetFingerId > 0) {
        isWebAddRequested = false;
        wakeUpSystem();
        display.clearDisplay();
        drawCenteredText("ENROLL ID " + String(targetFingerId), 10, 1);
        drawCenteredText("Put Finger", 30, 2);
        display.display();
        
        enrollTimer = millis();
        currentState = STATE_ENROLL_STAGE1;
      }
      break;

    case STATE_ENROLL_STAGE1:
      if (millis() - enrollTimer > 10000) { // Timeout 10 giây
        requestMessageScreen("TIMEOUT", 2000);
        Firebase.RTDB.setString(&fbdo, "/Locks/" + String(DEVICE_ID) + "/Command", "IDLE");
        break;
      }
      
      p = finger.getImage();
      if (p == FINGERPRINT_OK) {
        finger.image2Tz(1);
        display.clearDisplay(); 
        drawCenteredText("Remove Finger", 25, 1); 
        display.display();
        
        stateTimer = millis();
        stateDuration = 2000; // Thời gian nhấc tay
        enrollTimer = millis(); // Reset time chờ cho lượt quét 2
        currentState = STATE_ENROLL_STAGE2;
      }
      break;

    case STATE_ENROLL_STAGE2:
      // Tạo khoảng trễ ngắn không chặn bằng cách lồng điều kiện thời gian nhấc tay
      if (millis() - stateTimer < stateDuration) {
        display.clearDisplay(); 
        drawCenteredText("Put Again", 25, 2); 
        display.display();
        break;
      }

      if (millis() - enrollTimer > 10000) {
        requestMessageScreen("TIMEOUT", 2000);
        Firebase.RTDB.setString(&fbdo, "/Locks/" + String(DEVICE_ID) + "/Command", "IDLE");
        break;
      }

      p = finger.getImage();
      if (p == FINGERPRINT_OK) {
        finger.image2Tz(2);
        if (finger.createModel() == FINGERPRINT_OK && finger.storeModel(targetFingerId) == FINGERPRINT_OK) {
          pushLogToFirebase("Da THEM Van tay moi ID #" + String(targetFingerId));
          requestMessageScreen("SUCCESS", 2000);
        } else {
          requestMessageScreen("ERROR", 2000);
        }
        Firebase.RTDB.setString(&fbdo, "/Locks/" + String(DEVICE_ID) + "/Command", "IDLE");
      }
      break;
      
    default:
      break;
  }
}

void handleFingerprintDeletion() {
  if (currentState == STATE_WAIT && isWebDelRequested && targetFingerId > 0) {
    isWebDelRequested = false;
    if (finger.deleteModel(targetFingerId) == FINGERPRINT_OK) {
      pushLogToFirebase("Da XOA Van tay ID #" + String(targetFingerId));
      requestMessageScreen("DELETED", 2000);
    } else {
      requestMessageScreen("ERROR", 2000);
    }
    Firebase.RTDB.setString(&fbdo, "/Locks/" + String(DEVICE_ID) + "/Command", "IDLE");
  }
}

// ==========================================
// 6. FIREBASE CALLBACK & SETUP
// ==========================================
void streamCallback(FirebaseStream data) {
  String path = data.dataPath();      
  String dataType = data.dataType();  

  if (dataType == "string") {
    String value = data.stringData();
    if (path == "/Command") {
      if (value == "UNLOCK") isWebUnlockRequested = true; 
      else if (value.startsWith("ADD_FINGER_")) {
        targetFingerId = value.substring(11).toInt();
        isWebAddRequested = true;
      } else if (value.startsWith("DEL_FINGER_")) {
        targetFingerId = value.substring(11).toInt();
        isWebDelRequested = true;
      }
    }
    if (path == "/Passcode") masterPassword = value; 
  }
}
void streamTimeoutCallback(bool timeout) {}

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
    isOfflineMode = false;

    configTime(7 * 3600, 0, "pool.ntp.org", "time.nist.gov");

    // ĐÃ SỬA: thêm timeout 10 giây cho đồng bộ NTP
    struct tm timeinfo;
    unsigned long ntpStartTime = millis();
    bool ntpSynced = false;
    while (millis() - ntpStartTime < 10000) {
      if (getLocalTime(&timeinfo)) {
        ntpSynced = true;
        break;
      }
      delay(500);
    }
    if (!ntpSynced) {
      Serial.println("[WARN] NTP timeout - tiep tuc chay nhung gio co the sai");
      // Không return, không treo — hệ thống vẫn tiếp tục,
      // chỉ chấp nhận rủi ro log sẽ ghi sai giờ cho tới khi NTP tự đồng bộ lại sau
    }

    fbdo.setBSSLBufferSize(8192, 2048);
    stream.setBSSLBufferSize(8192, 2048);
    fbdo.setResponseSize(2048);

    config.api_key = API_KEY;
    config.database_url = DATABASE_URL;
    auth.user.email = USER_EMAIL;
    auth.user.password = USER_PASSWORD;

    Firebase.begin(&config, &auth);
    Firebase.reconnectWiFi(true);

    // ĐÃ SỬA: thêm timeout 10 giây cho Firebase ready
    unsigned long fbStartTime = millis();
    bool fbReady = false;
    while (millis() - fbStartTime < 10000) {
      if (Firebase.ready()) {
        fbReady = true;
        break;
      }
      delay(500);
    }

    if (fbReady) {
      Firebase.RTDB.beginStream(&stream, "/Locks/" + String(DEVICE_ID));
      Firebase.RTDB.setStreamCallback(&stream, streamCallback, streamTimeoutCallback);
      pushLogToFirebase("He thong khoi dong (Online)");
    } else {
      // ĐÃ SỬA: Firebase timeout -> tự chuyển sang offline thay vì treo cứng
      Serial.println("[ERROR] Firebase timeout - chuyen sang che do Offline");
      isOfflineMode = true;
    }

  } else {
    isOfflineMode = true;
    WiFi.disconnect(true);
  }

  showStandbyScreen();
  wakeUpSystem(); 
}

// ==========================================
// 7. VÒNG LẶP LOOP TRỰC GIAO (MÁY TRẠNG THÁI CHÍNH)
// ==========================================
void loop() {

  // unsigned long t0 = millis();
  // // giữ nguyên toàn bộ code cũ, bật lại 3 hàm vân tay
  // Serial.println(currentState);
  // Cập nhật ngầm các tác vụ giữ kết nối mạng của Firebase
  if (!isOfflineMode && Firebase.ready()) {
    // Luôn giữ luồng Firebase chạy ở nền để nhận sự kiện tức thì
  }

  // Khối tự động tắt màn hình (Screensaver)
  if (!isAsleep && (millis() - lastActivityTime > SLEEP_TIMEOUT)) {
    display.ssd1306_command(SSD1306_DISPLAYOFF); 
    isAsleep = true;
  }

  // ----------------------------------------------------
  // QUẢN LÝ TIẾN TRÌNH THỜI GIAN BẰNG MILLIS() THAY CHO DELAY
  // ----------------------------------------------------
  if (currentState == STATE_OPENING) {
    if (millis() - stateTimer >= stateDuration) {
      digitalWrite(RELAY_PIN, HIGH); // Tự động Đóng khóa chốt
      if(pendingLogMessage != "") {
        pushLogToFirebase(pendingLogMessage);
        pendingLogMessage = "";
      }
      inputPassword = "";
      showStandbyScreen();
      wakeUpSystem();
      currentState = STATE_WAIT;
    }
  }
  
  if (currentState == STATE_MESSAGE_BUSY) {
    if (millis() - stateTimer >= stateDuration) {
      inputPassword = "";
      showStandbyScreen();
      wakeUpSystem();
      currentState = STATE_WAIT;
    }
  }

  // ----------------------------------------------------
  // ĐIỀU KHIỂN TỪ XA QUA WEB ADMIN (ONLINE INTERACTION)
  // ----------------------------------------------------
  if (!isOfflineMode && isWebUnlockRequested && currentState == STATE_WAIT) {
    isWebUnlockRequested = false; 
    startOpenDoor("Mo khoa bang Web (Admin)");
    Firebase.RTDB.setString(&fbdo, "/Locks/" + String(DEVICE_ID) + "/Command", "LOCKED");
  }

  // Quản lý các tiến trình vân tay nền không chặn
  // Serial.println("before enroll");
  handleNonBlockingEnroll();
  // Serial.println("after enroll");
  // Serial.println("before del");
  handleFingerprintDeletion();
  // Serial.println("after del");
  // Serial.println("before check");
  checkFingerprint();
  // Serial.println("after check");

  // ----------------------------------------------------
  // XỬ LÝ KHỐI BÀN PHÍM TẠI CHỖ (LOCAL KEYPAD INTERACTION)
  // ----------------------------------------------------
  char key = keypad.getKey();
  if (key && (currentState == STATE_WAIT)) {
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
          startOpenDoor("Mo khoa bang Keypad (PIN)");
        } else {  
          requestMessageScreen("WRONG PIN", 2000);
        }
      }
    } 
  }
  // Serial.println("finger: " + String(millis() - t0));     
}
