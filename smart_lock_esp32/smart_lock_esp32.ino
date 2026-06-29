#include <WiFi.h>
#include <Firebase_ESP_Client.h>
#include <Wire.h>
#include <Adafruit_GFX.h>
#include <Adafruit_SSD1306.h>
#include <Keypad.h>

// Các thư viện hỗ trợ xử lý token của Firebase
#include "addons/TokenHelper.h"
#include "addons/RTDBHelper.h"

// ==========================================
// BẠN CẦN ĐIỀN THÔNG TIN VÀO KHU VỰC NÀY
// ==========================================
#define WIFI_SSID "smartlock"
#define WIFI_PASSWORD "123456789"

#define API_KEY "AIzaSyCcIVxCfsvAa88dXB_3Y8PlDn6JrkvhFoM"
#define DATABASE_URL "https://smartlock-iot102-default-rtdb.asia-southeast1.firebasedatabase.app" 
#define DEVICE_ID "LOCK_01"

#define USER_EMAIL "deptrai123@gmail.com"
#define USER_PASSWORD "deptrai123"
// ==========================================

// --- CẤU HÌNH MÀN HÌNH OLED ---
#define SCREEN_WIDTH 128
#define SCREEN_HEIGHT 64
Adafruit_SSD1306 display(SCREEN_WIDTH, SCREEN_HEIGHT, &Wire, -1);

// --- CẤU HÌNH KEYPAD ---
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

// --- CẤU HÌNH RELAY VÀ BIẾN HỆ THỐNG ---
#define RELAY_PIN 5 
String masterPassword = "1234"; 
String inputPassword = "";      
bool isWebUnlockRequested = false; // Cờ hiệu xử lý bất đồng bộ

// --- KHỞI TẠO ĐỐI TƯỢNG FIREBASE ---
FirebaseData fbdo;
FirebaseAuth auth;
FirebaseConfig config;
FirebaseData stream;

// --- CÁC HÀM XỬ LÝ GIAO DIỆN (UI) ---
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
  drawCenteredText("SMART LOCK", 5, 1);
  drawCenteredText("Enter PIN:", 28, 1);
  display.drawLine(15, 50, 113, 50, SSD1306_WHITE);
  drawCenteredText("[*] to Clear", 54, 1);
  display.display();
}

void updateInputScreen() {
  display.clearDisplay();
  display.setTextColor(SSD1306_WHITE);
  display.drawRoundRect(0, 0, 128, 18, 3, SSD1306_WHITE);
  drawCenteredText("SMART LOCK", 5, 1);
  String stars = "";
  for(int i=0; i < inputPassword.length(); i++) { stars += "* "; }
  drawCenteredText(stars, 32, 2);
  display.display();
}

// --- HÀM THỰC THI MỞ KHÓA (ĐÃ FIX NHIỄU MÀN HÌNH BẰNG PHẦN MỀM) ---
void openDoorAction() {
  // 1. Vẽ UI Unlocked
  display.clearDisplay();
  display.fillRoundRect(5, 12, 118, 40, 5, SSD1306_WHITE);
  display.setTextColor(SSD1306_BLACK); 
  drawCenteredText("UNLOCKED", 25, 2);
  display.display();
  
  // 2. Kéo chốt Solenoid (Tạo nhiễu lần 1)
  digitalWrite(RELAY_PIN, LOW); 
  
  // 3. Đợi nhiễu qua đi trong 50ms, Ép render lại OLED
  delay(50);
  display.display(); 
  
  // 4. Giữ cửa mở
  delay(2950); 
  
  // 5. Đóng chốt Solenoid (Tạo nhiễu lần 2)
  digitalWrite(RELAY_PIN, HIGH); 
  
  // 6. Đợi nhiễu qua đi trong 50ms, xóa Passcode và vẽ lại màn hình chờ
  delay(50);
  display.setTextColor(SSD1306_WHITE);
  inputPassword = "";
  showStandbyScreen(); // Hàm này đã có clearDisplay và display bên trong
}

// --- HÀM LẮNG NGHE SỰ KIỆN TỪ FIREBASE ---
void streamCallback(FirebaseStream data) {
  String path = data.dataPath();      
  String dataType = data.dataType();  

  if (dataType == "string") {
    String value = data.stringData();
    
    if (path == "/Command" && value == "UNLOCK") {
      Serial.println(">>> Nhan lenh mo cua tu Web!");
      isWebUnlockRequested = true; // Phất cờ, không delay hệ thống
    }
    
    if (path == "/Passcode") {
      masterPassword = value; 
      Serial.println(">>> Da cap nhat Passcode moi: " + masterPassword);
    }
  }
}

void streamTimeoutCallback(bool timeout) {
  if (timeout) Serial.println("Stream timeout, retrying...");
}

// --- SETUP ---
void setup() {
  Serial.begin(115200);

  // Khởi tạo Relay an toàn
  pinMode(RELAY_PIN, OUTPUT_OPEN_DRAIN);
  digitalWrite(RELAY_PIN, HIGH); 

  if(!display.begin(SSD1306_SWITCHCAPVCC, 0x3C)) { for(;;); }
  
  display.clearDisplay();
  display.setTextColor(SSD1306_WHITE);
  drawCenteredText("Connecting...", 28, 1);
  display.display();

  WiFi.begin(WIFI_SSID, WIFI_PASSWORD);
  while (WiFi.status() != WL_CONNECTED) {
    delay(500); Serial.print(".");
  }
  Serial.println("\nWiFi Connected!");

  config.api_key = API_KEY;
  config.database_url = DATABASE_URL;
  auth.user.email = USER_EMAIL;
  auth.user.password = USER_PASSWORD;
  
  config.token_status_callback = tokenStatusCallback;
  Firebase.begin(&config, &auth);
  Firebase.reconnectWiFi(true);

  // FIX LỖI RACE CONDITION: Chờ xác thực thành công mới đi tiếp
  Serial.print("Dang xac thuc Firebase");
  while (!Firebase.ready()) {
    delay(500); Serial.print(".");
  }
  Serial.println("\n>> Xac thuc thanh cong!");

  if (!Firebase.RTDB.beginStream(&stream, "/Locks/" + String(DEVICE_ID))) {
    Serial.printf("Loi Stream: %s\n", stream.errorReason().c_str());
  }
  Firebase.RTDB.setStreamCallback(&stream, streamCallback, streamTimeoutCallback);

  showStandbyScreen(); 
}

// --- LOOP ---
void loop() {
  
  // 1. XỬ LÝ LỆNH MỞ CỬA TỪ WEB
  if (isWebUnlockRequested) {
    isWebUnlockRequested = false; 
    
    openDoorAction(); 
    
    if (Firebase.RTDB.setString(&fbdo, "/Locks/" + String(DEVICE_ID) + "/Command", "LOCKED")) {
      Serial.println(">>> Da cap nhat LOCKED len Web!");
    }
  }

  // 2. XỬ LÝ NHẬP PHÍM KEYPAD
  char key = keypad.getKey();

  if (key) {
    if (key == '*') {
      inputPassword = "";
      showStandbyScreen();
      return;
    }

    if (isDigit(key)) {
      inputPassword += key;
      updateInputScreen();
      
      if (inputPassword.length() == 4) {
        if (inputPassword == masterPassword) {
          openDoorAction();
        } else {
          display.clearDisplay();
          display.drawRoundRect(5, 12, 118, 40, 5, SSD1306_WHITE);
          display.setTextColor(SSD1306_WHITE);
          drawCenteredText("WRONG PIN", 20, 2);
          drawCenteredText("Try Again", 40, 1);
          display.display();
          delay(2000);
          inputPassword = "";
          showStandbyScreen();
        }
      }
    }
  }
}