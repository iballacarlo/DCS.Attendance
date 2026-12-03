#include <WiFi.h>
#include <ArduinoOTA.h>
#include <esp_ota_ops.h>
#include <WiFiClientSecure.h>
#include <HTTPClient.h>
#include <SPI.h>
#include <Wire.h>
#include <RTClib.h>
#include <esp_sntp.h>
#include <sys/time.h>
#include <MFRC522.h>
#define LGFX_USE_V1
#include <LovyanGFX.hpp>
#include <Adafruit_Fingerprint.h>
#include <LittleFS.h>
#include <Preferences.h>
#include <freertos/FreeRTOS.h>
#include <freertos/queue.h>
#include <freertos/semphr.h>
#include <time.h>
#include "device_config.h"
#include "railway_root_ca.h"

#ifndef HARDWARE_ROOT_CA
#error "Configure HARDWARE_ROOT_CA with the API server trusted root CA before uploading."
#endif

#ifndef FORMAT_OFFLINE_STORAGE_ONCE
#define FORMAT_OFFLINE_STORAGE_ONCE false
#endif

#ifndef OTA_HOSTNAME
#define OTA_HOSTNAME "dcs-attendance-tft"
#endif
#ifndef OTA_PASSWORD
#define OTA_PASSWORD ""
#endif
#ifndef DEVICE_ROOM_LABEL
#define DEVICE_ROOM_LABEL ""
#endif

#define RFID_SS_PIN 5
#define RFID_RST_PIN 4
#define BUZZER_PIN 15
#define GREEN_LED_PIN 16
#define RED_LED_PIN 17
#define YELLOW_LED_PIN 2
#define FINGER_RX_PIN 13
#define FINGER_TX_PIN 14
#define TFT_SCK_PIN 32
#define TFT_MOSI_PIN 33
#define TFT_CS_PIN 25
#define TFT_DC_PIN 26
#define TFT_RST_PIN 27
#define RTC_SDA_PIN 21
#define RTC_SCL_PIN 22

class AttendanceDisplay : public lgfx::LGFX_Device {
  lgfx::Panel_ILI9488 panel;
  lgfx::Bus_SPI bus;

 public:
  AttendanceDisplay() {
    {
      auto config = bus.config();
      config.spi_host = SPI2_HOST;
      config.spi_mode = 0;
      config.freq_write = 20000000;
      config.freq_read = 16000000;
      config.spi_3wire = false;
      config.use_lock = true;
      config.dma_channel = 1;
      config.pin_sclk = TFT_SCK_PIN;
      config.pin_mosi = TFT_MOSI_PIN;
      config.pin_miso = -1;
      config.pin_dc = TFT_DC_PIN;
      bus.config(config);
      panel.setBus(&bus);
    }

    {
      auto config = panel.config();
      config.pin_cs = TFT_CS_PIN;
      config.pin_rst = TFT_RST_PIN;
      config.pin_busy = -1;
      config.memory_width = 320;
      config.memory_height = 480;
      config.panel_width = 320;
      config.panel_height = 480;
      config.offset_x = 0;
      config.offset_y = 0;
      config.offset_rotation = 0;
      config.readable = false;
      config.invert = false;
      config.rgb_order = false;
      config.dlen_16bit = false;
      config.bus_shared = false;
      panel.config(config);
    }

    setPanel(&panel);
  }
};

const char* API_BASE_URL = "https://dcsattendance.up.railway.app/api/hardware";
const char* API_HOST = "dcsattendance.up.railway.app";
SemaphoreHandle_t hardwareHttpMutex = nullptr;
SemaphoreHandle_t rfidCacheMutex = nullptr;
String registeredRfidUids;
bool rfidCacheValid = false;
bool rfidCachePersisted = false;
volatile bool rfidCacheSyncRequested = true;
unsigned long lastRfidCacheSync = 0;
const char* RFID_CACHE_PATH = "/rfid-cache.txt";
const char* RFID_CACHE_TEMP = "/rfid-cache.tmp";
const char* RFID_CACHE_BACKUP = "/rfid-cache.bak";
const size_t MAX_RFID_CACHE_BYTES = 16000;

MFRC522 rfid(RFID_SS_PIN, RFID_RST_PIN);
bool rfidSpiReady = false;
AttendanceDisplay lcd;
HardwareSerial fingerSerial(2);
Adafruit_Fingerprint finger(&fingerSerial);
Preferences offlinePreferences;
RTC_DS3231 rtc;
bool rtcAvailable = false;
volatile bool rtcSyncPending = false;

bool fingerprintAvailable = false;
bool waitForFingerRelease = false;
uint8_t fingerprintImageConfirmations = 0;
uint8_t fingerprintReleaseConfirmations = 0;
unsigned long lastClockUpdate = 0;
unsigned long lastFingerprintScan = 0;
unsigned long lastWiFiAttempt = 0;
unsigned long lastFingerprintReconnect = 0;
unsigned long lastRegistrationBlink = 0;
uint16_t fingerprintCapacity = 127;
uint16_t nextFingerprintSlotHint = 1;
bool registrationLedOn = false;
bool offlineStorageAvailable = false;
bool wifiWasConnected = false;
volatile bool queuedUploadBlinking = false;
volatile bool queuedUploadLedOn = false;
uint32_t offlineQueueHead = 0;
uint32_t offlineEventSequence = 0;
unsigned long lastOfflineSyncAttempt = 0;
unsigned long offlineSyncRetryMs = 1500;
String offlineSyncStatus = "FACULTY ATTENDANCE";
volatile bool offlineUploadsPending = false;
volatile bool serverReconnectRequested = false;
uint8_t serverTransportFailures = 0;
volatile int lastServerHttpCode = 0;
volatile unsigned long lastServerResponseAt = 0;
volatile unsigned long lastServerAttemptAt = 0;
uint32_t offlineSyncProcessed = 0;
unsigned long offlineSyncNoticeAt = 0;
time_t timeOutAvailableAt = 0;
unsigned long lastServerReconnect = 0;

const unsigned long WIFI_RETRY_MS = 10000;
const unsigned long DISPLAY_CLOCK_REFRESH_MS = 200;
// Registration is latency-sensitive. Poll frequently enough that a newly
// created request is picked up within a few hundred milliseconds, while the
// worker still serializes all HTTPS requests to protect ESP32 heap.
// The API limits enrollment polling to 120 requests/minute.  Keep the idle
// poll comfortably below that limit so a terminal cannot spend the rest of a
// minute receiving 429 responses after a long idle period.
const unsigned long ENROLLMENT_POLL_MS = 700;
const unsigned long ENROLLMENT_ACTIVE_POLL_MS = 150;
// Cancellation/status checks stay responsive without continuously competing
// with the RFID/fingerprint result upload for the single HTTPS client.
// Cancellation must reach an active terminal quickly, without waiting for
// the normal one-second enrollment poll cycle.
// Status polling is also rate-limited.  ~85 requests/minute still detects an
// administrator cancellation in under a second without exhausting the limit.
const unsigned long ENROLLMENT_STATUS_POLL_MS = 700;
const unsigned long FINGER_SCAN_INTERVAL_MS = 60;
const uint8_t FINGER_CONFIRMATION_SAMPLES = 3;
const unsigned long OFFLINE_SYNC_INTERVAL_MS = 1500;
const uint32_t MAX_OFFLINE_ATTENDANCE = 2000;
const time_t MINIMUM_VALID_TIME = 1700000000;
const char* OFFLINE_QUEUE_PATH = "/attendance.bin";

// RC522 readers can remain in an unfinished anti-collision state after a
// removed card, a failed read, or a shared-SPI display update. Keep recovery
// local to the reader so the attendance/network state is not reset.
unsigned long lastRfidReaderRecovery = 0;
unsigned long lastRfidReaderProbe = 0;
uint8_t rfidReadFailures = 0;

// Keep enrollment connected so requests from the faculty form reach the device.
const bool ENABLE_REMOTE_ENROLLMENT = true;

struct EnrollmentRequest {
  char id[24];
  char method[16];
  char operation[16];
  char currentIdentifier[101];
};

struct __attribute__((packed)) OfflineAttendanceRecord {
  uint8_t version;
  uint32_t occurredAt;
  char eventId[48];
  char identifier[101];
  char method[12];
};

struct AttendanceUploadResult {
  OfflineAttendanceRecord record;
  int code;
  uint32_t durationMs;
  char response[768];
};

QueueHandle_t enrollmentQueue = nullptr;
QueueHandle_t attendanceUploadQueue = nullptr;
QueueHandle_t attendanceResultQueue = nullptr;
SemaphoreHandle_t offlineQueueMutex = nullptr;
volatile bool enrollmentBusy = false;
volatile bool enrollmentPollInFlight = false;
volatile bool attendanceBusy = false;
volatile bool otaUpdating = false;
bool otaStarted = false;
bool otaEnabled = false;
bool otaConfigurationChecked = false;
unsigned int otaLastPercent = 101;
String terminalRoom;
QueueHandle_t terminalRoomQueue = nullptr;
volatile bool liveAttendanceUploadPending = false;
char liveAttendanceEventId[48] = {};
unsigned long feedbackLedOffAt = 0;
volatile bool footerRefreshRequested = false;
volatile bool enrollmentCancelled = false;
volatile bool enrollmentExpired = false;
volatile uint32_t activeEnrollmentId = 0;
volatile unsigned long enrollmentStartedAt = 0;

const uint16_t DISPLAY_BACKGROUND = 0xFFFF;
const uint16_t DISPLAY_GREEN = 0x0266;
const uint16_t DISPLAY_INK = 0x1082;
const uint16_t DISPLAY_MUTED = 0x632C;
const uint16_t DISPLAY_ERROR = 0xB104;
const uint16_t DISPLAY_WARNING = 0x9360;
const uint16_t DISPLAY_RULE = 0xD6BA;
const uint16_t DISPLAY_GOLD = 0xFEA8;
const uint16_t DISPLAY_FOOTER = 0xEF7D;
const int DISPLAY_FIRST_ROW_Y = 48;
const int DISPLAY_SECOND_ROW_Y = 142;
lgfx::LGFX_Sprite displayBuffer(&lcd);
bool displayBufferReady = false;
bool displayFrameReady = false;
bool displayShowingClock = false;
String lastDisplayLines[2];
String lastDisplayFooter;
String lastDisplaySyncStatus;
String lastDisplayHeading;
String lastDisplayServerStatus;
uint32_t displayMessageStarted = 0;
bool marqueeFacultyName = false;
String marqueeFacultyText;
unsigned long lastFacultyMarqueeDraw = 0;
unsigned long marqueeFacultyStarted = 0;
uint8_t fingerprintCommunicationErrors = 0;
uint8_t lastFingerprintImageResult = FINGERPRINT_TIMEOUT;

void drawTextBand(int y, String text, int textSize, uint16_t color,
                  bool compactFont = false, bool marquee = false) {
  lgfx::LGFXBase* target = displayBufferReady
    ? static_cast<lgfx::LGFXBase*>(&displayBuffer)
    : static_cast<lgfx::LGFXBase*>(&lcd);
  int top = displayBufferReady ? 0 : y;
  if (displayBufferReady) {
    displayBuffer.fillSprite(DISPLAY_BACKGROUND);
  } else {
    lcd.fillRect(0, y, lcd.width(), 82, DISPLAY_BACKGROUND);
  }
  target->setFont(compactFont ? &fonts::Font2 : &fonts::Font4);
  target->setTextDatum(marquee ? lgfx::middle_left : lgfx::middle_center);
  target->setTextColor(color, DISPLAY_BACKGROUND);
  target->setTextSize(textSize);
  // Keep every faculty name at the same size without taking over the
  // attendance-result row.
  if (marquee) {
    // Hold the name with a comfortable margin before one gentle pass to the
    // left. It stops with the ending visible instead of looping or reversing.
    int nameWidth = target->textWidth(text);
    int overflow = nameWidth - (lcd.width() - 40);
    unsigned long elapsed = millis() - marqueeFacultyStarted;
    int offset = elapsed <= 1500 ? 0 : min(overflow, static_cast<int>((elapsed - 1500) / 30));
    target->drawString(text, 20 - offset, top + 41);
  } else if (target->textWidth(text) > lcd.width() - 40) {
    while (text.length() && target->textWidth(text + "...") > lcd.width() - 40) {
      text.remove(text.length() - 1);
    }
    text += "...";
    target->drawString(text, lcd.width() / 2, top + 41);
  } else {
    target->drawString(text, lcd.width() / 2, top + 41);
  }
  if (displayBufferReady) displayBuffer.pushSprite(0, y);
}

void drawDisplayFrame() {
  if (displayFrameReady) return;
  lcd.fillScreen(DISPLAY_BACKGROUND);
  lcd.fillRect(0, 0, lcd.width(), 40, DISPLAY_GREEN);
  lcd.fillRect(0, 40, lcd.width(), 2, DISPLAY_GOLD);
  lcd.drawFastHLine(16, 284, lcd.width() - 32, DISPLAY_RULE);
  displayFrameReady = true;
}

void drawDisplayHeading(const String& heading) {
  if (heading == lastDisplayHeading) return;
  lastDisplayHeading = heading;
  lcd.fillRect(0, 0, lcd.width(), 40, DISPLAY_GREEN);
  lcd.drawCircle(25, 20, 8, DISPLAY_BACKGROUND);
  lcd.drawLine(25, 20, 25, 15, DISPLAY_BACKGROUND);
  lcd.drawLine(25, 20, 29, 22, DISPLAY_BACKGROUND);
  lcd.setFont(&fonts::Font2);
  lcd.setTextSize(1);
  lcd.setTextDatum(lgfx::middle_left);
  lcd.setTextColor(DISPLAY_BACKGROUND, DISPLAY_GREEN);
  String roomLabel = terminalRoom.length() ? "ROOM: " + terminalRoom : "ROOM: NOT SET";
  const int roomWidth = 170;
  while (roomLabel.length() && lcd.textWidth(roomLabel) > roomWidth - 12) {
    roomLabel.remove(roomLabel.length() - 1);
  }
  String title = heading;
  int titleWidth = lcd.width() - roomWidth - 54;
  if (lcd.textWidth(title) > titleWidth) {
    while (title.length() && lcd.textWidth(title + "...") > titleWidth) title.remove(title.length() - 1);
    title += "...";
  }
  lcd.drawString(title, 44, 20);
  lcd.drawFastVLine(lcd.width() - roomWidth, 10, 20, DISPLAY_GOLD);
  lcd.setTextDatum(lgfx::middle_right);
  lcd.drawString(roomLabel, lcd.width() - 12, 20);
}

void initializeTerminalRoom() {
  // Display the configured room immediately, before sensors or WiFi finish.
  // The server remains authoritative for attendance and later room updates.
  terminalRoom = DEVICE_ROOM_LABEL;
  terminalRoomQueue = xQueueCreate(1, 65);
  Preferences settings;
  if (settings.begin("terminal-ui", true)) {
    if (settings.getString("device", "") == String(DEVICE_CODE)) {
      String cachedRoom = settings.getString("room", "");
      if (cachedRoom.length()) terminalRoom = cachedRoom;
    }
    settings.end();
  }
}

void setTerminalRoom(const String& room) {
  if (room == terminalRoom) return;
  terminalRoom = room;
  Preferences settings;
  if (settings.begin("terminal-ui", false)) {
    settings.putString("device", DEVICE_CODE);
    settings.putString("room", terminalRoom);
    settings.end();
  }
  String heading = lastDisplayHeading;
  lastDisplayHeading = "";
  drawDisplayHeading(heading);
}

void processTerminalRoomUpdate() {
  char room[65] = {};
  if (terminalRoomQueue && xQueueReceive(terminalRoomQueue, room, 0) == pdTRUE) setTerminalRoom(String(room));
}

void printLine(int row, String text, int fixedTextSize = 0,
               bool compactFont = false, bool marquee = false) {
  if (lastDisplayLines[row] == text && !marquee) return;
  lastDisplayLines[row] = text;
  int size = fixedTextSize > 0
    ? fixedTextSize
    : (displayShowingClock ? (row == 1 ? 2 : 1) : (row == 0 ? 2 : 1));
  uint16_t color = displayShowingClock
    ? (row == 0 ? DISPLAY_MUTED : DISPLAY_INK)
    : (row == 0 ? DISPLAY_INK : DISPLAY_GREEN);
  drawTextBand(row == 0 ? DISPLAY_FIRST_ROW_Y : DISPLAY_SECOND_ROW_Y,
               text, size, color, compactFont, marquee);
}

void refreshFacultyMarquee() {
  if (!marqueeFacultyName || displayShowingClock || millis() - lastFacultyMarqueeDraw < 35) return;
  lastFacultyMarqueeDraw = millis();
  drawTextBand(DISPLAY_FIRST_ROW_Y, marqueeFacultyText, 2, DISPLAY_INK, false, true);
}

void waitWithDisplayRefresh(unsigned long durationMs) {
  unsigned long started = millis();
  while (millis() - started < durationMs) {
    refreshFacultyMarquee();
    refreshTimeOutCountdown();
    delay(20);
  }
}

void updateDisplayFooter() {
  uint32_t pending = pendingOfflineRecordCount();
  bool connected = WiFi.status() == WL_CONNECTED;
  bool recentSuccess = lastServerResponseAt != 0 && millis() - lastServerResponseAt < 60000;
  bool recentAttempt = lastServerAttemptAt != 0 && millis() - lastServerAttemptAt < 60000;
  // A footer status is fresh only while the latest server result is recent.
  // Keep this local so it is always available before the TFT is updated.
  bool freshServerStatus = recentSuccess || recentAttempt;
  String serverText = !connected ? "SERVER / WAITING FOR WI-FI"
    : recentAttempt && (lastServerHttpCode == 401 || lastServerHttpCode == 403) ? "SERVER / ACCESS DENIED"
    : recentAttempt && lastServerHttpCode >= 500 ? "SERVER / SERVER ERROR"
    : serverTransportFailures >= 3 && !recentSuccess ? "SERVER / UNREACHABLE"
    : serverTransportFailures > 0 ? "SERVER / SLOW / RETRYING"
    : recentSuccess ? "SERVER / ONLINE" : "SERVER / CHECKING CONNECTION";
  if (serverText != lastDisplayServerStatus) {
    lastDisplayServerStatus = serverText;
    lcd.fillRect(0, 228, lcd.width(), 28, DISPLAY_BACKGROUND);
    lcd.setFont(&fonts::Font2);
    lcd.setTextSize(1);
    lcd.setTextDatum(lgfx::middle_center);
    lcd.setTextColor(connected && freshServerStatus && lastServerHttpCode > 0 &&
                     lastServerHttpCode < 400 ? DISPLAY_GREEN : DISPLAY_MUTED,
                     DISPLAY_BACKGROUND);
    lcd.drawString(serverText, lcd.width() / 2, 242);
  }
  String syncText;
  bool syncError = false;
  if (offlineSyncStatus.startsWith("SYNC:") &&
      (pending > 0 || (offlineSyncNoticeAt != 0 && millis() - offlineSyncNoticeAt < 5000))) {
    syncText = offlineSyncStatus.substring(6);
    syncError = offlineSyncStatus.indexOf("ERROR") >= 0 ||
                offlineSyncStatus.indexOf("FAILED") >= 0 ||
                offlineSyncStatus.indexOf("REJECTED") >= 0 ||
                offlineSyncStatus.indexOf("HTTP") >= 0;
  } else if (!fingerprintAvailable) {
    syncText = "FINGERPRINT SENSOR UNAVAILABLE";
    syncError = true;
  } else if (!connected && pending > 0) {
    syncText = "SCANS SAVED / WAITING FOR CONNECTION";
  }
  if (syncText != lastDisplaySyncStatus) {
    lastDisplaySyncStatus = syncText;
    lcd.fillRect(0, 260, lcd.width(), 20, DISPLAY_BACKGROUND);
    lcd.setTextDatum(lgfx::middle_center);
    lcd.setFont(&fonts::Font0);
    lcd.setTextSize(1);
    lcd.setTextColor(syncError ? DISPLAY_ERROR : DISPLAY_MUTED, DISPLAY_BACKGROUND);
    lcd.drawString(syncText.substring(0, 73), lcd.width() / 2, 270);
  }
  // The active online tap is durably saved too, but is being checked now.
  // Do not label that in-flight request as an offline/pending upload.
  String uploadStatus = liveAttendanceUploadPending ? "CHECKING..." : "PENDING " + String(pending);
  String text = String(connected ? "WI-FI CONNECTED" : "WI-FI OFFLINE") + uploadStatus;
  if (text == lastDisplayFooter) return;
  lastDisplayFooter = text;
  lcd.fillRect(0, 288, lcd.width(), 32, DISPLAY_FOOTER);
  lcd.fillCircle(20, 303, 4, connected ? DISPLAY_GREEN : DISPLAY_ERROR);
  lcd.setFont(&fonts::Font2);
  lcd.setTextSize(1);
  lcd.setTextColor(DISPLAY_MUTED, DISPLAY_FOOTER);
  lcd.setTextDatum(lgfx::middle_left);
  lcd.drawString(connected ? "WI-FI CONNECTED" : "WI-FI OFFLINE", 34, 303);
  lcd.drawFastVLine(lcd.width() / 2 + 20, 296, 15, DISPLAY_RULE);
  lcd.setTextDatum(lgfx::middle_right);
  lcd.setTextColor(liveAttendanceUploadPending ? DISPLAY_GREEN :
                   (pending ? DISPLAY_WARNING : DISPLAY_MUTED), DISPLAY_FOOTER);
  lcd.drawString(uploadStatus, lcd.width() - 18, 303);
}

void showMessage(String first, String second, bool firstIsFacultyName = false) {
  timeOutAvailableAt = 0;
  displayMessageStarted = millis();
  drawDisplayFrame();
  drawDisplayHeading(firstIsFacultyName ? "ATTENDANCE RESULT" : "DEVICE STATUS");
  if (displayShowingClock) {
    lastDisplayLines[0] = "\x01";
    lastDisplayLines[1] = "\x01";
  }
  displayShowingClock = false;
  lcd.setFont(&fonts::Font4);
  lcd.setTextSize(2);
  marqueeFacultyName = firstIsFacultyName && lcd.textWidth(first) > lcd.width() - 40;
  marqueeFacultyText = marqueeFacultyName ? first : "";
  marqueeFacultyStarted = millis();
  lastFacultyMarqueeDraw = 0;
  // Faculty names stay prominent and uniform. System messages use a smaller
  // compact font so messages such as "Fingerprint not found" remain complete.
  printLine(0, first, 2, !firstIsFacultyName, marqueeFacultyName);
  printLine(1, second, 2, true);
  updateDisplayFooter();
}

void startRegistrationIndicator() {
  registrationLedOn = true;
  lastRegistrationBlink = millis();
  digitalWrite(YELLOW_LED_PIN, HIGH);
}

void updateRegistrationIndicator() {
  if (millis() - lastRegistrationBlink < 250) return;
  registrationLedOn = !registrationLedOn;
  digitalWrite(YELLOW_LED_PIN, registrationLedOn ? HIGH : LOW);
  lastRegistrationBlink = millis();
}

void stopRegistrationIndicator() {
  registrationLedOn = false;
  digitalWrite(YELLOW_LED_PIN, LOW);
}

void queuedUploadBlinkTask(void* parameter) {
  while (true) {
    if (queuedUploadBlinking) {
      queuedUploadLedOn = !queuedUploadLedOn;
      digitalWrite(YELLOW_LED_PIN, queuedUploadLedOn ? HIGH : LOW);
      vTaskDelay(pdMS_TO_TICKS(250));
    } else {
      if (queuedUploadLedOn) {
        queuedUploadLedOn = false;
        digitalWrite(YELLOW_LED_PIN, LOW);
      }
      vTaskDelay(pdMS_TO_TICKS(50));
    }
  }
}

void registrationReadySignal() {
  digitalWrite(GREEN_LED_PIN, LOW);
  digitalWrite(RED_LED_PIN, LOW);
  tone(BUZZER_PIN, 900, 85);
  delay(120);
  noTone(BUZZER_PIN);
  delay(55);
  tone(BUZZER_PIN, 900, 85);
  delay(120);
  noTone(BUZZER_PIN);
}

void successSignal() {
  digitalWrite(RED_LED_PIN, LOW);
  digitalWrite(YELLOW_LED_PIN, LOW);
  digitalWrite(GREEN_LED_PIN, HIGH);
  tone(BUZZER_PIN, 1500, 100);
  delay(150);
  tone(BUZZER_PIN, 1900, 150);
  delay(200);
  noTone(BUZZER_PIN);
  digitalWrite(GREEN_LED_PIN, LOW);
}

void waitSignal() {
  digitalWrite(GREEN_LED_PIN, LOW);
  digitalWrite(RED_LED_PIN, LOW);
  digitalWrite(YELLOW_LED_PIN, HIGH);
  tone(BUZZER_PIN, 850, 120);
  delay(180);
  noTone(BUZZER_PIN);
  digitalWrite(YELLOW_LED_PIN, LOW);
}

void doneSignal() {
  digitalWrite(RED_LED_PIN, LOW);
  digitalWrite(YELLOW_LED_PIN, LOW);
  digitalWrite(GREEN_LED_PIN, HIGH);
  tone(BUZZER_PIN, 1100, 180);
  delay(240);
  tone(BUZZER_PIN, 700, 220);
  delay(280);
  noTone(BUZZER_PIN);
  digitalWrite(GREEN_LED_PIN, LOW);
}

void errorSignal() {
  digitalWrite(GREEN_LED_PIN, LOW);
  digitalWrite(YELLOW_LED_PIN, LOW);
  digitalWrite(RED_LED_PIN, HIGH);
  tone(BUZZER_PIN, 350, 450);
  delay(500);
  noTone(BUZZER_PIN);
  digitalWrite(RED_LED_PIN, LOW);
}

String jsonValue(String json, String key) {
  String marker = String("\"") + key + "\":\"";
  int start = json.indexOf(marker);
  if (start < 0) return "";
  start += marker.length();
  int finish = json.indexOf("\"", start);
  return finish < 0 ? "" : json.substring(start, finish);
}

String rfidUid() {
  String uid = "";
  for (byte i = 0; i < rfid.uid.size; i++) {
    if (rfid.uid.uidByte[i] < 0x10) uid += "0";
    uid += String(rfid.uid.uidByte[i], HEX);
  }
  uid.toUpperCase();
  return uid;
}

bool validRfidList(const String& uids) {
  if (uids.length() > MAX_RFID_CACHE_BYTES) return false;
  if (uids.isEmpty()) return true;
  unsigned int tokenLength = 0;
  for (unsigned int i = 0; i <= uids.length(); i++) {
    char c = i == uids.length() ? ',' : uids[i];
    if (c == ',') {
      if (tokenLength != 8 && tokenLength != 14 && tokenLength != 20) return false;
      tokenLength = 0;
    } else {
      if (!((c >= '0' && c <= '9') || (c >= 'A' && c <= 'F'))) return false;
      tokenLength++;
    }
  }
  return true;
}

uint32_t rfidListChecksum(const String& uids) {
  uint32_t checksum = 2166136261UL;
  for (unsigned int i = 0; i < uids.length(); i++) {
    checksum = (checksum ^ static_cast<uint8_t>(uids[i])) * 16777619UL;
  }
  return checksum;
}

bool readRfidCache(const char* path, String& uids) {
  File file = LittleFS.open(path, FILE_READ);
  if (!file) return false;
  if (file.size() < 9 || file.size() > MAX_RFID_CACHE_BYTES + 9) {
    file.close();
    return false;
  }
  String checksum = file.readStringUntil('\n');
  uids = file.readString();
  file.close();
  if (checksum.length() != 8 || !validRfidList(uids)) return false;
  char expected[9];
  snprintf(expected, sizeof(expected), "%08lX", static_cast<unsigned long>(rfidListChecksum(uids)));
  return checksum == expected;
}

// Caller holds rfidCacheMutex. Keep a verified old file until the new one is installed.
bool saveRfidCache(const String& uids) {
  if (!offlineStorageAvailable) return false;
  File file = LittleFS.open(RFID_CACHE_TEMP, FILE_WRITE);
  if (!file) return false;
  char checksum[10];
  snprintf(checksum, sizeof(checksum), "%08lX\n", static_cast<unsigned long>(rfidListChecksum(uids)));
  bool saved = file.print(checksum) == 9 && file.print(uids) == uids.length();
  file.close();
  String verified;
  if (!saved || !readRfidCache(RFID_CACHE_TEMP, verified) || verified != uids) return false;
  if (LittleFS.exists(RFID_CACHE_PATH)) {
    String previous;
    if (readRfidCache(RFID_CACHE_PATH, previous)) {
      if (LittleFS.exists(RFID_CACHE_BACKUP) && !LittleFS.remove(RFID_CACHE_BACKUP)) return false;
      if (!LittleFS.rename(RFID_CACHE_PATH, RFID_CACHE_BACKUP)) return false;
    } else if (!LittleFS.remove(RFID_CACHE_PATH)) return false;
  }
  if (!LittleFS.rename(RFID_CACHE_TEMP, RFID_CACHE_PATH)) return false;
  return true;
}

void initializeRfidCache() {
  rfidCacheMutex = xSemaphoreCreateMutex();
  if (!rfidCacheMutex || !offlineStorageAvailable) return;
  String uids;
  if (readRfidCache(RFID_CACHE_PATH, uids) || readRfidCache(RFID_CACHE_BACKUP, uids)) {
    registeredRfidUids = uids;
    rfidCacheValid = true;
    rfidCachePersisted = true;
    Serial.println("Registered RFID list restored from storage.");
  }
}

// -1 means no verified list: preserve the tap for server verification.
int cachedRfidRegistration(const String& uid) {
  if (!rfidCacheMutex || xSemaphoreTake(rfidCacheMutex, 0) != pdTRUE) return -1;
  int result = !rfidCacheValid ? -1 :
    (("," + registeredRfidUids + ",").indexOf("," + uid + ",") >= 0 ? 1 : 0);
  xSemaphoreGive(rfidCacheMutex);
  return result;
}

void updateCachedRfid(const String& oldUid, const String& newUid) {
  if (!rfidCacheMutex || xSemaphoreTake(rfidCacheMutex, pdMS_TO_TICKS(1000)) != pdTRUE) return;
  if (rfidCacheValid) {
    String updated = registeredRfidUids.isEmpty() ? "," : "," + registeredRfidUids + ",";
    if (oldUid.length()) updated.replace("," + oldUid + ",", ",");
    if (updated.indexOf("," + newUid + ",") < 0) updated += newUid + ",";
    updated = updated.substring(1, updated.length() - 1);
    if (validRfidList(updated)) {
      registeredRfidUids = updated;
      rfidCachePersisted = saveRfidCache(updated);
      if (!rfidCachePersisted) Serial.println("RFID list updated in RAM; storage update failed.");
    }
  }
  xSemaphoreGive(rfidCacheMutex);
  rfidCacheSyncRequested = true;
}

int requestHardwareServer(String path, String payload, String& response, bool background,
                          bool monitorEnrollment);

void syncRegisteredRfidCards() {
  if (!rfidCacheMutex || attendanceBusy || enrollmentBusy || WiFi.status() != WL_CONNECTED) return;
  unsigned long interval = rfidCacheSyncRequested ? 15000 : 60000;
  if (lastRfidCacheSync != 0 && millis() - lastRfidCacheSync < interval) return;
  lastRfidCacheSync = millis();
  rfidCacheSyncRequested = false;
  String response;
  int code = requestHardwareServer("/rfid-cards", "", response, true, true);
  if (enrollmentBusy) {
    rfidCacheSyncRequested = true;
    return;
  }
  if (code != 200 || jsonValue(response, "complete") != "true") {
    rfidCacheSyncRequested = true;
    if (code != -1002) Serial.println("RFID list sync HTTP " + String(code) + "; previous list retained.");
    return;
  }
  String uids = jsonValue(response, "uids");
  // Publish metadata to the main loop; background workers never draw the TFT.
  // An absent field means an older API, so retain the cached room in that case.
  if (terminalRoomQueue && response.indexOf("\"terminal_room\":") >= 0) {
    char room[65] = {};
    jsonValue(response, "terminal_room").toCharArray(room, sizeof(room));
    xQueueOverwrite(terminalRoomQueue, room);
  }
  // Require the field itself even when a valid server list is empty.
  if (response.indexOf("\"uids\":\"") < 0 || !validRfidList(uids)) return;
  if (xSemaphoreTake(rfidCacheMutex, pdMS_TO_TICKS(1000)) != pdTRUE) return;
  if (!rfidCacheValid || registeredRfidUids != uids) {
    registeredRfidUids = uids;
    rfidCacheValid = true;
    rfidCachePersisted = false;
  }
  if (!rfidCachePersisted) {
    rfidCachePersisted = saveRfidCache(uids);
    if (!rfidCachePersisted) Serial.println("RFID list synced in RAM; storage update failed.");
  }
  xSemaphoreGive(rfidCacheMutex);
}

bool hasValidClock() {
  return time(nullptr) >= MINIMUM_VALID_TIME;
}

void onInternetTimeSync(struct timeval* timestamp) {
  rtcSyncPending = true;
}

void initializeRtc() {
  // RTC stores UTC; the screen and attendance payloads use Philippine time.
  setenv("TZ", "PHT-8", 1);
  tzset();
  sntp_set_time_sync_notification_cb(onInternetTimeSync);
  Wire.begin(RTC_SDA_PIN, RTC_SCL_PIN);
  rtcAvailable = rtc.begin(&Wire);
  if (!rtcAvailable) {
    Serial.println("DS3231 not detected. Check 3.3V, GND, SDA->D21, SCL->D22.");
    return;
  }
  // A DS3231 can report the lost-power flag after a battery replacement,
  // brownout, or a brief power interruption even when its registers still
  // contain a usable date/time. Do not discard that valid time: restore it so
  // the terminal remains usable offline, then let the next SNTP sync clear the
  // flag and correct any drift. Only reject the clock when the stored value is
  // actually invalid or too old.
  bool powerWasLost = rtc.lostPower();
  DateTime storedTime = rtc.now();
  if (!storedTime.isValid() || storedTime.unixtime() < MINIMUM_VALID_TIME) {
    Serial.println(powerWasLost
      ? "DS3231 lost power and has no valid time. Internet sync required."
      : "DS3231 time is invalid. Waiting for internet time sync.");
    return;
  }
  struct timeval restoredTime = {};
  restoredTime.tv_sec = storedTime.unixtime();
  settimeofday(&restoredTime, nullptr);
  if (powerWasLost) {
    // Keep the restored clock available offline, but request a correction as
    // soon as SNTP becomes available. rtc.adjust() also clears the flag.
    rtcSyncPending = true;
    Serial.println("DS3231 time restored offline (power-loss flag set); waiting for internet correction.");
  } else {
    Serial.println("DS3231 detected. System clock restored from battery-backed RTC (UTC).");
  }
}

void syncRtcFromInternet() {
  if (!rtcSyncPending) return;
  rtcSyncPending = false;
  if (!hasValidClock()) return;
  if (!rtcAvailable) rtcAvailable = rtc.begin(&Wire);
  if (!rtcAvailable) return;
  rtc.adjust(DateTime(static_cast<uint32_t>(time(nullptr))));
  Serial.println("DS3231 updated from internet time. Offline clock is ready.");
}

uint32_t storedOfflineRecordCount() {
  if (!offlineStorageAvailable || !LittleFS.exists(OFFLINE_QUEUE_PATH)) return 0;
  File file = LittleFS.open(OFFLINE_QUEUE_PATH, FILE_READ);
  if (!file) return 0;
  size_t size = file.size();
  file.close();
  if (size % sizeof(OfflineAttendanceRecord) != 0) return 0;
  return size / sizeof(OfflineAttendanceRecord);
}

uint32_t pendingOfflineRecordCount() {
  uint32_t stored = storedOfflineRecordCount();
  return stored > offlineQueueHead ? stored - offlineQueueHead : 0;
}

void resetOfflineQueue() {
  if (LittleFS.exists(OFFLINE_QUEUE_PATH)) LittleFS.remove(OFFLINE_QUEUE_PATH);
  offlineQueueHead = 0;
  offlinePreferences.putUInt("head", 0);
}

void initializeOfflineStorage() {
  offlineStorageAvailable = LittleFS.begin(false);
  if (!offlineStorageAvailable && FORMAT_OFFLINE_STORAGE_ONCE) {
    Serial.println("Formatting the offline attendance partition by explicit configuration...");
    if (LittleFS.format()) offlineStorageAvailable = LittleFS.begin(false);
  }
  offlinePreferences.begin("attendance", false);
  offlineQueueHead = offlinePreferences.getUInt("head", 0);
  offlineEventSequence = offlinePreferences.getUInt("sequence", 0);

  if (!offlineStorageAvailable) {
    Serial.println("LittleFS mount failed. Offline attendance is unavailable; storage was not formatted.");
    return;
  }

  if (LittleFS.exists(OFFLINE_QUEUE_PATH)) {
    File file = LittleFS.open(OFFLINE_QUEUE_PATH, FILE_READ);
    size_t size = file ? file.size() : 0;
    if (file) file.close();
    if (size % sizeof(OfflineAttendanceRecord) != 0 || offlineQueueHead > size / sizeof(OfflineAttendanceRecord)) {
      Serial.println("Offline queue is invalid. Offline attendance is disabled to preserve stored data.");
      offlineStorageAvailable = false;
      return;
    }
  } else if (offlineQueueHead != 0) {
    offlineQueueHead = 0;
    offlinePreferences.putUInt("head", 0);
  }

  Serial.println("Offline attendance ready. Pending records: " + String(pendingOfflineRecordCount()));
  offlineUploadsPending = pendingOfflineRecordCount() > 0;
}

String createAttendanceEventId(time_t occurredAt) {
  uint64_t chipId = ESP.getEfuseMac();
  offlineEventSequence++;
  offlinePreferences.putUInt("sequence", offlineEventSequence);
  String eventId = "ESP" + String(static_cast<uint32_t>(chipId >> 32), HEX) +
                   String(static_cast<uint32_t>(chipId), HEX) + "-" +
                   String(static_cast<uint32_t>(occurredAt)) + "-" +
                   String(offlineEventSequence);
  eventId.toUpperCase();
  return eventId;
}

bool createAttendanceRecord(String identifier, String method, OfflineAttendanceRecord& record) {
  time_t occurredAt = time(nullptr);
  if (!hasValidClock()) return false;

  record = {};
  record.version = 1;
  record.occurredAt = static_cast<uint32_t>(occurredAt);
  createAttendanceEventId(occurredAt).toCharArray(record.eventId, sizeof(record.eventId));
  identifier.toCharArray(record.identifier, sizeof(record.identifier));
  method.toCharArray(record.method, sizeof(record.method));
  return true;
}

bool appendOfflineRecord(const OfflineAttendanceRecord& record) {
  if (!offlineStorageAvailable) return false;
  if (offlineQueueMutex && xSemaphoreTake(offlineQueueMutex, pdMS_TO_TICKS(500)) != pdTRUE) return false;
  if (pendingOfflineRecordCount() >= MAX_OFFLINE_ATTENDANCE) {
    if (offlineQueueMutex) xSemaphoreGive(offlineQueueMutex);
    return false;
  }

  File file = LittleFS.open(OFFLINE_QUEUE_PATH, FILE_APPEND);
  if (!file) {
    if (offlineQueueMutex) xSemaphoreGive(offlineQueueMutex);
    return false;
  }
  bool saved = file.write(reinterpret_cast<const uint8_t*>(&record), sizeof(record)) == sizeof(record);
  file.close();
  if (saved) offlineUploadsPending = true;
  if (offlineQueueMutex) xSemaphoreGive(offlineQueueMutex);
  return saved;
}

bool readNextOfflineRecord(OfflineAttendanceRecord& record) {
  if (!offlineStorageAvailable || pendingOfflineRecordCount() == 0) return false;
  if (offlineQueueMutex && xSemaphoreTake(offlineQueueMutex, pdMS_TO_TICKS(500)) != pdTRUE) return false;
  File file = LittleFS.open(OFFLINE_QUEUE_PATH, FILE_READ);
  if (!file || !file.seek(offlineQueueHead * sizeof(OfflineAttendanceRecord))) {
    if (file) file.close();
    if (offlineQueueMutex) xSemaphoreGive(offlineQueueMutex);
    return false;
  }
  bool read = file.read(reinterpret_cast<uint8_t*>(&record), sizeof(record)) == sizeof(record);
  file.close();
  if (offlineQueueMutex) xSemaphoreGive(offlineQueueMutex);
  return read && record.version == 1;
}

void acknowledgeOfflineRecord() {
  if (offlineQueueMutex && xSemaphoreTake(offlineQueueMutex, pdMS_TO_TICKS(500)) != pdTRUE) return;
  offlineQueueHead++;
  offlinePreferences.putUInt("head", offlineQueueHead);
  if (pendingOfflineRecordCount() == 0) resetOfflineQueue();
  offlineUploadsPending = pendingOfflineRecordCount() > 0;
  if (offlineQueueMutex) xSemaphoreGive(offlineQueueMutex);
}

String attendanceTimestamp(const OfflineAttendanceRecord& record) {
  time_t timestamp = static_cast<time_t>(record.occurredAt);
  struct tm info;
  localtime_r(&timestamp, &info);
  char text[20];
  strftime(text, sizeof(text), "%Y-%m-%d %H:%M:%S", &info);
  return String(text);
}

String attendancePayload(const OfflineAttendanceRecord& record) {
  return "{\"device_code\":\"" + String(DEVICE_CODE) + "\",\"method\":\"" + String(record.method) +
         "\",\"identifier\":\"" + String(record.identifier) +
         "\",\"event_id\":\"" + String(record.eventId) +
         "\",\"occurred_at\":\"" + attendanceTimestamp(record) + "\"}";
}

void diagnoseConfiguredWiFi() {
  Serial.println("Scanning for the configured 2.4 GHz WiFi...");
  int networkCount = WiFi.scanNetworks(false, true);
  bool found = false;

  for (int index = 0; index < networkCount; index++) {
    if (WiFi.SSID(index) != WIFI_NAME) continue;

    found = true;
    Serial.print("Configured WiFi found. RSSI: ");
    Serial.print(WiFi.RSSI(index));
    Serial.print(" dBm, channel: ");
    Serial.print(WiFi.channel(index));
    Serial.print(", security code: ");
    Serial.println(static_cast<int>(WiFi.encryptionType(index)));
  }

  if (!found) {
    Serial.println("Configured WiFi was not found. Check the exact SSID and make sure 2.4 GHz is enabled.");
  }
  WiFi.scanDelete();
}

void connectWiFi() {
  lastWiFiAttempt = millis();
  digitalWrite(YELLOW_LED_PIN, HIGH);
  showMessage("Connecting WiFi", "Please wait");
  WiFi.disconnect();
  WiFi.mode(WIFI_STA);
  WiFi.setSleep(false);
  WiFi.begin(WIFI_NAME, WIFI_PASSWORD);
  for (int attempt = 0; WiFi.status() != WL_CONNECTED && attempt < 20; attempt++) delay(500);
  if (WiFi.status() == WL_CONNECTED) {
    wifiWasConnected = true;
    Serial.print("WiFi connected. IP: ");
    Serial.println(WiFi.localIP());
    successSignal();
    configTime(8 * 3600, 0, "pool.ntp.org", "time.nist.gov");
  } else {
    wifiWasConnected = false;
    Serial.print("WiFi connection failed. Status: ");
    Serial.println(WiFi.status());
    diagnoseConfiguredWiFi();
    errorSignal();
    showMessage("WiFi Failed", "Check settings");
  }
  digitalWrite(YELLOW_LED_PIN, LOW);
}

void startWiFiInBackground() {
  lastWiFiAttempt = millis();
  WiFi.disconnect();
  WiFi.mode(WIFI_STA);
  WiFi.setSleep(false);
  WiFi.begin(WIFI_NAME, WIFI_PASSWORD);
  Serial.println("Connecting WiFi in the background.");
}

void maintainWiFi() {
  // Recover a WiFi association that still reports connected while HTTPS keeps
  // failing. Keep flash records intact and reconnect without blocking scans.
  if (serverReconnectRequested && !enrollmentBusy && !attendanceBusy &&
      millis() - lastServerReconnect >= 60000 && hardwareHttpMutex &&
      xSemaphoreTake(hardwareHttpMutex, 0) == pdTRUE) {
    serverReconnectRequested = false;
    serverTransportFailures = 0;
    lastServerReconnect = millis();
    lastWiFiAttempt = millis();
    Serial.println("Repeated server connection failures. Refreshing WiFi; queued records preserved.");
    WiFi.disconnect(false, false);
    WiFi.begin(WIFI_NAME, WIFI_PASSWORD);
    xSemaphoreGive(hardwareHttpMutex);
  }
  bool connected = WiFi.status() == WL_CONNECTED;
  if (connected && !wifiWasConnected) {
    rfidCacheSyncRequested = true;
    Serial.print("WiFi reconnected. IP: ");
    Serial.println(WiFi.localIP());
    configTime(8 * 3600, 0, "pool.ntp.org", "time.nist.gov");
  } else if (!connected && wifiWasConnected) {
    Serial.println("WiFi disconnected. Attendance will be queued while the clock remains valid.");
  }
  wifiWasConnected = connected;

  if (!connected && millis() - lastWiFiAttempt >= WIFI_RETRY_MS) {
    lastWiFiAttempt = millis();
    Serial.println("Retrying WiFi in the background...");
    WiFi.reconnect();
  }
}

void maintainOTA() {
  if (!otaConfigurationChecked) {
    otaConfigurationChecked = true;
    const esp_partition_t* next = esp_ota_get_next_update_partition(nullptr);
    const esp_partition_t* running = esp_ota_get_running_partition();
    if (strlen(OTA_PASSWORD) == 0 || strcmp(OTA_PASSWORD, "CHANGE_ME_BEFORE_UPLOAD") == 0) {
      Serial.println("OTA disabled: set a private OTA_PASSWORD in device_config.h.");
      return;
    }
    if (!next || !running || next->address == running->address) {
      Serial.println("OTA disabled: this partition scheme has no spare OTA app slot. Use USB.");
      return;
    }
    ArduinoOTA.setHostname(OTA_HOSTNAME);
    ArduinoOTA.setPassword(OTA_PASSWORD);
    // Allow brief WiFi stalls while keeping below the uploader's 10s ACK wait.
    ArduinoOTA.setTimeout(5000);
    ArduinoOTA.onStart([]() {
      if (ArduinoOTA.getCommand() != U_FLASH) {
        // onStart runs before any payload is written. Preserve attendance data.
        Serial.println("OTA rejected: only firmware uploads are allowed.");
        Update.abort();
        return;
      }
      otaUpdating = true;
      otaLastPercent = 101;
      Serial.println("OTA firmware update started. Scanning paused.");
      showMessage("UPDATING FIRMWARE", "Keep power connected");
    });
    ArduinoOTA.onProgress([](unsigned int progress, unsigned int total) {
      if (!otaUpdating || !total) return;
      unsigned int percent = static_cast<unsigned int>((uint64_t(progress) * 100) / total);
      // Limit TFT/serial work during transfer to each five-percent milestone.
      if (otaLastPercent != 101 && percent < 100 && percent / 5 == otaLastPercent / 5) return;
      otaLastPercent = percent;
      Serial.printf("OTA: %u%%\n", percent);
      printLine(1, "Uploading: " + String(percent) + "%", 2, true);
    });
    ArduinoOTA.onEnd([]() {
      Serial.println("OTA complete. Rebooting...");
      showMessage("UPDATE COMPLETE", "Restarting device...");
    });
    ArduinoOTA.onError([](ota_error_t error) {
      if (Update.isRunning()) Update.abort();
      otaUpdating = false;
      Serial.printf("OTA failed (error %u). Attendance resumes; retry the upload.\n", error);
      showMessage("OTA UPDATE FAILED", "Retry firmware upload");
    });
    otaEnabled = true;
  }

  // Configuration rejected above; do not start an unauthenticated service.
  if (!otaEnabled) return;
  if (WiFi.status() != WL_CONNECTED) {
    if (otaStarted) ArduinoOTA.end();
    otaStarted = false;
    return;
  }
  if (!otaStarted) {
    ArduinoOTA.begin();
    otaStarted = true;
    Serial.printf("OTA ready: %s at %s (port 3232, password required).\n",
                  OTA_HOSTNAME, WiFi.localIP().toString().c_str());
  }
  // Handle updates only between scans/enrollments, with no TLS request active.
  // handle() receives the complete firmware synchronously; it pauses this loop.
  if (attendanceBusy || enrollmentBusy || !hardwareHttpMutex ||
      xSemaphoreTake(hardwareHttpMutex, 0) != pdTRUE) return;
  ArduinoOTA.handle();
  xSemaphoreGive(hardwareHttpMutex);
}

void showClock() {
  if (liveAttendanceUploadPending) return;
  if (fingerprintImageConfirmations > 0) return;
  if (!displayShowingClock && timeOutAvailableAt > time(nullptr)) return;
  if (!displayShowingClock && millis() - displayMessageStarted < 3000) return;
  drawDisplayHeading(hasValidClock() ? "READY TO SCAN" : "SYNCING CLOCK");
  if (!displayShowingClock) {
    lastDisplayLines[0] = "\x01";
    lastDisplayLines[1] = "\x01";
  }
  displayShowingClock = true;
  timeOutAvailableAt = 0;
  marqueeFacultyName = false;
  marqueeFacultyText = "";
  time_t currentTime = time(nullptr);
  if (!hasValidClock()) {
    printLine(0, "Clock not set", 2, true);
    printLine(1, "Attendance unavailable", 2, true);
    footerRefreshRequested = true;
    return;
  }

  struct tm info;
  localtime_r(&currentTime, &info);
  char dateText[32];
  char timeText[17];
  strftime(dateText, sizeof(dateText), "%a, %b %d, %Y", &info);
  strftime(timeText, sizeof(timeText), "%I:%M:%S %p", &info);
  printLine(0, dateText);
  printLine(1, timeText);
  footerRefreshRequested = true;
}

void setupFingerprint() {
  // Do not call finger.begin(): it begins UART again without explicit pins.
  // Keep AS608 on GPIO13/14; GPIO16/17 now drive the indicator LEDs.
  fingerSerial.end();
  fingerSerial.begin(57600, SERIAL_8N1, FINGER_RX_PIN, FINGER_TX_PIN);
  delay(1000);
  fingerprintAvailable = false;
  for (int attempt = 1; attempt <= 5 && !fingerprintAvailable; attempt++) {
    fingerprintAvailable = finger.verifyPassword() && finger.getParameters() == FINGERPRINT_OK;
    if (!fingerprintAvailable) {
      Serial.println("AS608 detection attempt " + String(attempt) + " of 5 failed.");
      delay(400);
    }
  }
  if (fingerprintAvailable) {
    if (finger.getParameters() == FINGERPRINT_OK && finger.capacity > 0) {
      fingerprintCapacity = finger.capacity;
    }
    if (finger.getTemplateCount() == FINGERPRINT_OK) {
      nextFingerprintSlotHint = finger.templateCount < fingerprintCapacity
        ? finger.templateCount + 1
        : 1;
    }
    Serial.println("AS608 fingerprint sensor detected.");
    Serial.println("Stored fingerprints: " + String(finger.templateCount));
  } else {
    Serial.println("AS608 fingerprint sensor NOT detected. Check 5V, GND, TX->D13 and RX->D14.");
  }
}

bool reconnectFingerprint() {
  if (enrollmentCancelled || enrollmentExpired) return false;
  if (fingerprintAvailable) return true;

  fingerSerial.end();
  fingerSerial.begin(57600, SERIAL_8N1, FINGER_RX_PIN, FINGER_TX_PIN);

  showMessage("AS608 reconnect", "Please wait...");
  fingerprintAvailable = false;
  for (int attempt = 1; attempt <= 5 && !fingerprintAvailable; attempt++) {
    if (enrollmentCancelled || enrollmentExpired) return false;
    Serial.println("Reconnecting AS608, attempt " + String(attempt) + " of 5...");
    fingerprintAvailable = finger.verifyPassword() && finger.getParameters() == FINGERPRINT_OK;
    if (!fingerprintAvailable) {
      updateRegistrationIndicator();
      delay(400);
    }
  }

  if (fingerprintAvailable) {
    if (finger.getParameters() == FINGERPRINT_OK && finger.capacity > 0) {
      fingerprintCapacity = finger.capacity;
    }
    if (finger.getTemplateCount() == FINGERPRINT_OK) {
      nextFingerprintSlotHint = finger.templateCount < fingerprintCapacity
        ? finger.templateCount + 1
        : 1;
    }
    Serial.println("AS608 reconnected. Stored fingerprints: " + String(finger.templateCount));
  }

  return fingerprintAvailable;
}

void addHardwareHeaders(HTTPClient& http) {
  http.addHeader("Content-Type", "application/json");
  http.addHeader("Accept", "application/json");
  http.addHeader("X-Hardware-Key", HARDWARE_API_KEY);
  http.addHeader("X-Device-Code", DEVICE_CODE);
}

bool recoverRfidReader(bool force = false) {
  if (!rfidSpiReady) return false;
  if (!force && millis() - lastRfidReaderRecovery < 1500) return false;
  lastRfidReaderRecovery = millis();
  digitalWrite(TFT_CS_PIN, HIGH);
  pinMode(RFID_RST_PIN, OUTPUT);
  digitalWrite(RFID_RST_PIN, LOW);
  delay(3);
  digitalWrite(RFID_RST_PIN, HIGH);
  delay(50);
  rfid.PCD_Init();
  rfid.PCD_SetAntennaGain(MFRC522::RxGain_max);
  byte version = rfid.PCD_ReadRegister(rfid.VersionReg);
  rfidReadFailures = 0;
  Serial.print("RC522 recovery version: 0x");
  Serial.println(version, HEX);
  return version != 0x00 && version != 0xFF;
}

bool rfidReaderResponding() {
  if (!rfidSpiReady) return false;
  if (millis() - lastRfidReaderProbe < 5000) return true;
  lastRfidReaderProbe = millis();
  digitalWrite(TFT_CS_PIN, HIGH);
  byte version = rfid.PCD_ReadRegister(rfid.VersionReg);
  if (version == 0x00 || version == 0xFF) {
    Serial.println("RC522 did not answer; recovering reader.");
    return recoverRfidReader(true);
  }
  return true;
}

void noteServerConnectionFailure() {
  if (serverTransportFailures < 3) serverTransportFailures++;
  if (serverTransportFailures >= 3) serverReconnectRequested = true;
}

class YieldingSecureClient : public WiFiClientSecure {
 public:
  using WiFiClientSecure::read;

  int read() override {
    // Stream::timedRead() polls read() while waiting for HTTP chunk headers.
    const int value = WiFiClientSecure::read();
    if (value < 0) vTaskDelay(1);
    return value;
  }
};

int requestHardwareServer(String path, String payload, String& response, bool background,
                          bool monitorEnrollment = false) {
  unsigned long requestQueuedAt = millis();
  response = "";
  if (WiFi.status() != WL_CONNECTED) return -1000;
  const bool enrollmentStatusRequest = monitorEnrollment && path.indexOf("/status") >= 0;
  // Status checks only observe cancellation/expiry. Keep them short so they
  // cannot delay the result POST after a card/finger has been captured.
  const TickType_t mutexWait = enrollmentStatusRequest
      ? pdMS_TO_TICKS(500)
      : (background ? 0 : pdMS_TO_TICKS(15000));
  if (!hardwareHttpMutex || xSemaphoreTake(hardwareHttpMutex, mutexWait) != pdTRUE) return -1002;
  unsigned long requestStartedAt = millis();
  unsigned long queueWaitMs = requestStartedAt - requestQueuedAt;

  // One TLS client at a time: simultaneous handshakes compete for ESP32 heap.
  // Enrollment status/cancellation is control traffic and must still pass
  // while an attendance upload is finishing. Only ordinary background sync
  // yields to a live attendance request.
  if (background && !monitorEnrollment &&
      (attendanceBusy || enrollmentBusy)) {
    xSemaphoreGive(hardwareHttpMutex);
    return -1002;
  }
  int code = -1001;
  const int maximumAttempts = 1;
  for (int attempt = 0; attempt < maximumAttempts; attempt++) {
    if (attempt > 0) {
      Serial.println("Connection failed before sending. Retrying with a fresh TLS client...");
      delay(750);
    }
    if (WiFi.status() != WL_CONNECTED) {
      code = -1000;
      break;
    }
    // Both clients are destroyed at the end of each attempt, before retrying.
    YieldingSecureClient secureClient;
    secureClient.setCACert(HARDWARE_ROOT_CA);
    // Hosted enrollment polling runs as a background task, but its first
    // Railway TLS handshake can still need several seconds.  Do not apply
    // the short cache-sync handshake limit to this request.
    secureClient.setHandshakeTimeout(enrollmentStatusRequest ? 4 : (monitorEnrollment ? 8 : (background ? 2 : 15)));
    IPAddress serverIp;
    if (WiFi.hostByName(API_HOST, serverIp) != 1) {
      Serial.println("Server DNS lookup failed. Check WiFi internet access and DNS.");
      code = -1003;
      break;
    }
    Serial.println("Server request " + path + ": DNS=" + serverIp.toString() +
                   ", RSSI=" + String(WiFi.RSSI()) + ", free heap=" + String(ESP.getFreeHeap()) +
                   ", largest block=" + String(ESP.getMaxAllocHeap()));

    HTTPClient http;
    if (!http.begin(secureClient, String(API_BASE_URL) + path)) {
      code = -1001;
      break;
    }
    http.setReuse(false);
    // Enrollment status is only a cancellation/expiry signal. A short,
    // non-blocking timeout keeps the scanner responsive when the network is
    // slow; the next poll reuses the same enrollment id.
    // Railway HTTPS may need more than one second for DNS/TLS on an idle
    // connection. Do not abort enrollment polling before its response arrives.
    // Keep the live tap bounded so the scanner can return to the ready state
    // quickly.  A response received before this limit is authoritative;
    // only a transport failure is placed back in the offline queue.
    const int connectTimeout = enrollmentStatusRequest ? 2500 :
      (monitorEnrollment ? 6000 : (background ? 3500 : 5000));
    // Railway may need several seconds to wake/respond, but a dead host
    // should still fail quickly. Keep connection and response timeouts
    // separate so a slow valid attendance response is not queued offline.
    const int responseTimeout = enrollmentStatusRequest ? 3000 :
      (monitorEnrollment ? 12000 : (background ? 3500 : 12000));
    http.setConnectTimeout(connectTimeout);
    http.setTimeout(responseTimeout);
    addHardwareHeaders(http);
    code = payload.length() ? http.POST(payload) : http.GET();
    response = http.getString();
    if (code < 0) {
      char tlsError[160] = {};
      int tlsCode = secureClient.lastError(tlsError, sizeof(tlsError));
      Serial.println("Server transport error " + String(code) + ": " + HTTPClient::errorToString(code));
      Serial.println("TLS error " + String(tlsCode) + ": " + String(tlsError));
    }
    http.end();
    secureClient.stop();
    // HTTPClient returns this only when connect() fails, before sending HTTP.
    // Do not blindly repeat requests whose response was lost after sending.
    if (code != HTTPC_ERROR_CONNECTION_REFUSED) break;
  }
  if (code < 0 && code != -1002) {
    noteServerConnectionFailure();
  } else if (code > 0) {
    serverTransportFailures = 0;
    serverReconnectRequested = false;
    lastServerResponseAt = millis();
  }
  xSemaphoreGive(hardwareHttpMutex);
  lastServerHttpCode = code;
  lastServerAttemptAt = millis();
  Serial.println("Server timing " + path + ": queue=" + String(queueWaitMs) +
                 " ms, request=" + String(millis() - requestStartedAt) +
                 " ms, total=" + String(millis() - requestQueuedAt) +
                 " ms, HTTP=" + String(code) + ", RSSI=" + String(WiFi.RSSI()) +
                 ", heap=" + String(ESP.getFreeHeap()));
  return code;
}

int lastEnrollmentHttpCode = 0;
String lastEnrollmentError;
bool enrollmentResultRejected = false;

bool sendEnrollmentResult(String id, String status, String identifier, String message) {
  String payload = "{\"status\":\"" + status + "\",\"identifier\":\"" + identifier + "\",\"message\":\"" + message + "\"}";
  String response;
  enrollmentResultRejected = false;
  lastEnrollmentError = "Server unconfirmed";
  for (int attempt = 0; attempt < 2; attempt++) {
    if (enrollmentCancelled || enrollmentExpired) return false;
    // Mark the result request as latency-sensitive: do not let the active
    // cancellation poll compete with the single HTTPS client.
    int code = requestHardwareServer("/enrollments/" + id + "/result", payload, response, false, true);
    lastEnrollmentHttpCode = code;
    Serial.println("Enrollment result HTTP " + String(code) + ": " + response);
    String state = jsonValue(response, "status");
    if (code == 200 && state == status) return true;
    if (code == 409 && (state == "cancelled" || state == "expired")) {
      enrollmentCancelled = state == "cancelled";
      enrollmentExpired = state == "expired";
      return false;
    }
    String error = jsonValue(response, "message");
    if (error.length()) lastEnrollmentError = error;

    if (code >= 400 && code < 500 && code != 408 && code != 409 && code != 429) {
      enrollmentResultRejected = true;
      return false;
    }

    // Reconcile a lost POST reply before retrying or removing a local template.
    String stateResponse;
    // Mark reconciliation as an enrollment status request so its short
    // timeout cannot hold the HTTP mutex behind a slow hosted poll.
    int stateCode = requestHardwareServer("/enrollments/" + id + "/status", "", stateResponse, false, true);
    state = jsonValue(stateResponse, "status");
    if (stateCode == 200 && state == status) return true;
    if (stateCode == 200 && state == "cancelled") enrollmentCancelled = true;
    if (stateCode == 200 && state == "expired") enrollmentExpired = true;
    if (stateCode == 200 && (state == "failed" || state == "cancelled" ||
                            state == "expired" || state == "completed")) {
      enrollmentResultRejected = true;
      error = jsonValue(stateResponse, "message");
      if (error.length()) lastEnrollmentError = error;
      return false;
    }
    delay(500);
  }
  return false;
}

int fingerprintSlot(String code) {
  if (!code.startsWith("FP-") || code.length() <= 3 || code.length() > 8) return 0;
  for (unsigned int i = 3; i < code.length(); i++) {
    if (code[i] < '0' || code[i] > '9') return 0;
  }
  if (code.substring(3).toInt() > 65535) return 0;
  return code.substring(3).toInt();
}

uint8_t readFingerprintIndexPage(uint8_t page, uint8_t* occupied) {
  uint8_t command[] = {0x1F, page};
  Adafruit_Fingerprint_Packet packet(FINGERPRINT_COMMANDPACKET, sizeof(command), command);
  finger.writeStructuredPacket(packet);
  uint8_t result = finger.getStructuredPacket(&packet);
  if (result != FINGERPRINT_OK) return result;
  if (packet.type != FINGERPRINT_ACKPACKET) return FINGERPRINT_PACKETRECIEVEERR;
  if (packet.data[0] != FINGERPRINT_OK) return packet.data[0];
  if (packet.length != 35) return FINGERPRINT_PACKETRECIEVEERR;
  memcpy(occupied, packet.data + 1, 32);
  return FINGERPRINT_OK;
}

int findFreeFingerprintSlot(String currentIdentifier) {
  if (finger.getTemplateCount() != FINGERPRINT_OK) {
    fingerprintAvailable = false;
    Serial.println("Could not read AS608 storage information.");
    return -1;
  }

  String response;
  int code = requestHardwareServer("/fingerprint-slots", "", response, false);
  if (code != 200 || response.indexOf("\"reserved_slots\":\"") < 0) {
    Serial.println("Could not read fingerprint slots reserved on the server. HTTP " + String(code));
    return -2;
  }
  String reservedSlots = "," + jsonValue(response, "reserved_slots") + ",";
  int maximum = fingerprintCapacity > 1 ? fingerprintCapacity - 1 : 127;
  int oldSlot = fingerprintSlot(currentIdentifier);
  int firstSlot = nextFingerprintSlotHint;
  if (oldSlot >= 1 && oldSlot <= maximum) firstSlot = oldSlot;
  if (firstSlot < 1 || firstSlot > maximum) {
    firstSlot = finger.templateCount < maximum ? finger.templateCount + 1 : 1;
  }

  Serial.println("AS608 capacity: " + String(maximum) +
                 ", stored: " + String(finger.templateCount));
  uint8_t occupied[32] = {};
  int loadedPage = -1;
  for (int offset = 0; offset < maximum; offset++) {
    if (enrollmentCancelled || enrollmentExpired) return -1;
    updateRegistrationIndicator();
    int slot = ((firstSlot - 1 + offset) % maximum) + 1;
    if (slot != oldSlot && reservedSlots.indexOf("," + String(slot) + ",") >= 0) continue;
    int page = slot / 256;
    if (finger.templateCount > 0 && loadedPage != page) {
      uint8_t result = readFingerprintIndexPage(page, occupied);
      if (result != FINGERPRINT_OK) {
        Serial.println("AS608 index read error: 0x" + String(result, HEX));
        return -1;
      }
      loadedPage = page;
    }
    bool used = finger.templateCount > 0 && (occupied[(slot % 256) / 8] & (1 << (slot % 8)));
    if (!used) {
      nextFingerprintSlotHint = slot;
      Serial.println("Using free fingerprint slot " + String(slot) + ".");
      return slot;
    }
  }
  return 0;
}

bool waitForFingerprintImage(unsigned long timeoutMs) {
  unsigned long started = millis();
  while (millis() - started < timeoutMs) {
    if (enrollmentCancelled || enrollmentExpired) return false;
    updateRegistrationIndicator();
    uint8_t result = finger.getImage();
    if (result == FINGERPRINT_OK) return true;
    if (result != FINGERPRINT_NOFINGER) return false;
    delay(80);
  }
  return false;
}

bool waitForFingerRemoval() {
  unsigned long started = millis();
  while (millis() - started < 15000) {
    if (enrollmentCancelled || enrollmentExpired) return false;
    updateRegistrationIndicator();
    uint8_t result = finger.getImage();
    if (result == FINGERPRINT_NOFINGER) return true;
    if (result == FINGERPRINT_PACKETRECIEVEERR) {
      fingerprintAvailable = false;
      return false;
    }
    delay(80);
  }
  return false;
}

bool captureFingerprintModel() {
  showMessage("Place finger", "First scan");
  if (!waitForFingerprintImage(30000) || enrollmentCancelled || enrollmentExpired ||
      finger.image2Tz(1) != FINGERPRINT_OK) return false;
  showMessage("Remove finger", "");
  if (!waitForFingerRemoval()) return false;
  for (int i = 0; i < 10; i++) {
    if (enrollmentCancelled || enrollmentExpired) return false;
    delay(50);
  }
  showMessage("Place same", "finger again");
  if (!waitForFingerprintImage(30000) || enrollmentCancelled || enrollmentExpired ||
      finger.image2Tz(2) != FINGERPRINT_OK) return false;
  if (enrollmentCancelled || enrollmentExpired) return false;
  return finger.createModel() == FINGERPRINT_OK;
}

void registrationFeedbackDelay(unsigned long durationMs) {
  // Keep success/rejection feedback visible briefly, but do not leave the
  // terminal unavailable for the old multi-second hold. The next enrollment
  // poll can then finish promptly after a completed or rejected scan.
  durationMs = min(durationMs, 800UL);
  unsigned long started = millis();
  while (!enrollmentCancelled && !enrollmentExpired && millis() - started < durationMs) {
    delay(50);
  }
}

void enrollFingerprint(String id, String currentIdentifier) {
  if (!reconnectFingerprint()) {
    if (enrollmentCancelled || enrollmentExpired) return;
    sendEnrollmentResult(id, "failed", "", "AS608 is not available.");
    errorSignal();
    showMessage("AS608 Error", "Check wiring");
    registrationFeedbackDelay(2500);
    return;
  }

  // loadModel() writes sensor buffer 1. Find a slot before capturing the
  // new template so occupied-slot checks cannot overwrite it before saving.
  int newSlot = findFreeFingerprintSlot(currentIdentifier);
  if (enrollmentCancelled || enrollmentExpired) return;
  if (newSlot == -2) {
    sendEnrollmentResult(id, "failed", "", "Could not verify available fingerprint slots with the server.");
    errorSignal();
    showMessage("Server unavailable", "Try again later");
    registrationFeedbackDelay(2500);
    return;
  }
  if (newSlot < 0) {
    sendEnrollmentResult(id, "failed", "", "Could not read AS608 fingerprint storage. Check sensor wiring and power.");
    errorSignal();
    showMessage("AS608 read error", "Check wiring");
    registrationFeedbackDelay(2500);
    return;
  }
  if (newSlot == 0) {
    sendEnrollmentResult(id, "failed", "", "No free fingerprint slot not assigned to another faculty member.");
    errorSignal();
    showMessage("Finger memory", "is full");
    registrationFeedbackDelay(2500);
    return;
  }

  if (!captureFingerprintModel()) {
    if (enrollmentCancelled || enrollmentExpired) return;
    sendEnrollmentResult(id, "failed", "", "Fingerprint capture failed.");
    errorSignal();
    showMessage("Enroll failed", "Try again");
    registrationFeedbackDelay(2500);
    return;
  }

  if (enrollmentCancelled || enrollmentExpired) return;
  showMessage("Saving finger", "Please wait...");
  uint8_t stored = finger.storeModel(newSlot);
  if (enrollmentCancelled || enrollmentExpired) {
    if (stored == FINGERPRINT_OK) finger.deleteModel(newSlot);
    return;
  }
  if (stored != FINGERPRINT_OK) {
    sendEnrollmentResult(id, "failed", "", "Fingerprint could not be saved to the AS608.");
    errorSignal();
    showMessage("Save failed", "Try again");
    registrationFeedbackDelay(2500);
    return;
  }

  String code = "FP-" + String(newSlot);
  // A successful store command alone is not enough evidence that the sensor
  // retained the template. Read it back before telling the server to link its
  // FP-slot reference to a faculty member.
  uint8_t verified = finger.loadModel(newSlot);
  if (verified != FINGERPRINT_OK) {
    finger.deleteModel(newSlot);
    sendEnrollmentResult(id, "failed", "", "Fingerprint could not be verified in the AS608 memory.");
    errorSignal();
    showMessage("Verify failed", "Register fingerprint again");
    registrationFeedbackDelay(2500);
    return;
  }
  Serial.println("Fingerprint template saved and verified in AS608: " + code);
  if (sendEnrollmentResult(id, "completed", code, "")) {
    Serial.println("Fingerprint reference saved on server for: " + code);
    int oldSlot = fingerprintSlot(currentIdentifier);
    if (oldSlot > 0 && oldSlot != newSlot) {
      finger.deleteModel(oldSlot);
      nextFingerprintSlotHint = oldSlot;
    } else {
      nextFingerprintSlotHint = newSlot < fingerprintCapacity ? newSlot + 1 : 1;
    }
    successSignal();
    showMessage("Fingerprint", "Registered");
  } else {
    if (enrollmentCancelled || enrollmentExpired || enrollmentResultRejected) {
      finger.deleteModel(newSlot);
      nextFingerprintSlotHint = newSlot;
    }
    if (enrollmentCancelled || enrollmentExpired) return;
    errorSignal();
    if (lastEnrollmentHttpCode == 422 || lastEnrollmentError.indexOf("already assigned") >= 0)
      showMessage("Already registered", "Use another finger");
    else if (lastEnrollmentHttpCode < 0 || lastEnrollmentError == "Server unconfirmed")
      showMessage("Server timeout", "Try again");
    else if (lastEnrollmentError.length())
      showMessage("Registration failed", lastEnrollmentError);
    else
      showMessage("Registration failed", "Try again");
  }
  registrationFeedbackDelay(2500);
}

void unlinkFingerprint(String id, String currentIdentifier) {
  if (!reconnectFingerprint()) {
    if (enrollmentCancelled || enrollmentExpired) return;
    sendEnrollmentResult(id, "failed", "", "AS608 is not available to remove the fingerprint.");
    errorSignal();
    showMessage("AS608 Error", "Check wiring");
    registrationFeedbackDelay(2500);
    return;
  }

  int slot = fingerprintSlot(currentIdentifier);
  if (slot <= 0) {
    sendEnrollmentResult(id, "failed", "", "The fingerprint template identifier is invalid.");
    errorSignal();
    showMessage("Remove failed", "Invalid template ID");
    registrationFeedbackDelay(2500);
    return;
  }

  showMessage("Removing fingerprint", "Please wait...");
  uint8_t result = finger.deleteModel(slot);
  if (result != FINGERPRINT_OK) {
    sendEnrollmentResult(id, "failed", "", "AS608 could not delete the fingerprint template.");
    errorSignal();
    showMessage("Remove failed", "Sensor code " + String(result, HEX));
    registrationFeedbackDelay(2500);
    return;
  }

  if (sendEnrollmentResult(id, "completed", currentIdentifier, "")) {
    successSignal();
    showMessage("Fingerprint", "Unlinked");
  } else {
    errorSignal();
    showMessage("Unlink failed", lastEnrollmentError);
  }
  registrationFeedbackDelay(2500);
}

void enrollRfid(String id, String currentIdentifier) {
  if (!rfidSpiReady) {
    sendEnrollmentResult(id, "failed", "", "RC522 SPI bus did not start.");
    errorSignal();
    showMessage("RFID unavailable", "SPI setup failed");
    registrationFeedbackDelay(2500);
    return;
  }
  showMessage("Tap RFID card", "Waiting...");
  unsigned long started = millis();
  while (millis() - started < 60000) {
    if (enrollmentCancelled || enrollmentExpired) return;
    updateRegistrationIndicator();
    if (rfid.PICC_IsNewCardPresent() && rfid.PICC_ReadCardSerial()) {
      rfidReadFailures = 0;
      String uid = rfidUid();
      rfid.PICC_HaltA();
      rfid.PCD_StopCrypto1();
      if (enrollmentCancelled || enrollmentExpired) return;
      if (sendEnrollmentResult(id, "completed", uid, "")) {
        updateCachedRfid(currentIdentifier, uid);
        successSignal();
        showMessage("RFID card", "Registered");
      } else {
        if (enrollmentCancelled || enrollmentExpired) return;
        errorSignal();
        if (lastEnrollmentHttpCode == 422 || lastEnrollmentError.indexOf("already assigned") >= 0)
          showMessage("Already registered", "Use another card");
        else if (lastEnrollmentHttpCode == 409)
          showMessage("Wrong terminal", "Register again");
        else if (lastEnrollmentHttpCode < 0 || lastEnrollmentError == "Server unconfirmed")
          showMessage("Server timeout", "Try again");
        else if (lastEnrollmentError.length())
          showMessage("Registration failed", lastEnrollmentError);
        else
          showMessage("Registration failed", "Try again");
      }
      registrationFeedbackDelay(2500);
      return;
    }
    if (++rfidReadFailures >= 40) {
      // A reader that has lost SPI state must not require a terminal reboot.
      recoverRfidReader();
    }
    delay(60);
  }
  if (enrollmentCancelled || enrollmentExpired) return;
  sendEnrollmentResult(id, "failed", "", "RFID scan timed out.");
  errorSignal();
  showMessage("RFID timeout", "Try again");
  registrationFeedbackDelay(2500);
}

void enrollmentPollTask(void* parameter) {
  Serial.println("Enrollment polling terminal: " + String(DEVICE_CODE));
  unsigned long lastActiveStatusPollAt = 0;
  while (true) {
    if (otaUpdating) {
      vTaskDelay(pdMS_TO_TICKS(100));
      continue;
    }
    unsigned long pollDelay = ENROLLMENT_POLL_MS;
    uint32_t enrollmentId = activeEnrollmentId;
    if (enrollmentBusy && enrollmentId != 0 && !enrollmentCancelled && !enrollmentExpired &&
        WiFi.status() == WL_CONNECTED &&
        (lastActiveStatusPollAt == 0 || millis() - lastActiveStatusPollAt >= ENROLLMENT_STATUS_POLL_MS)) {
      lastActiveStatusPollAt = millis();
      String response;
      enrollmentPollInFlight = true;
      int code = requestHardwareServer("/enrollments/" + String(enrollmentId) + "/status",
                                       "", response, true, true);
      enrollmentPollInFlight = false;
      if (code == 200 && enrollmentBusy && activeEnrollmentId == enrollmentId) {
        String status = jsonValue(response, "status");
        if (status == "cancelled" || status == "expired") {
          // A just-claimed request can briefly race with the status endpoint
          // while the server transaction is being committed. Do not abort a
          // live registration on one stale expired response.
          bool freshRequest = enrollmentStartedAt != 0 &&
                              millis() - enrollmentStartedAt < 5000;
          enrollmentExpired = status == "expired" && !freshRequest;
          enrollmentCancelled = status == "cancelled";
          Serial.println("Enrollment " + String(enrollmentId) + " " + status +
                         (freshRequest ? " (ignored during startup grace)" : "") + " on server.");
        }
      }
      pollDelay = ENROLLMENT_ACTIVE_POLL_MS;
    } else if (!enrollmentBusy) {
      lastActiveStatusPollAt = 0;
    }
    bool queueIsEmpty = enrollmentQueue && uxQueueMessagesWaiting(enrollmentQueue) == 0;
    if (ENABLE_REMOTE_ENROLLMENT &&
        !enrollmentBusy &&
        !attendanceBusy &&
        queueIsEmpty &&
        WiFi.status() == WL_CONNECTED) {
      {
        unsigned long pollStarted = millis();
        String response;
        // Enrollment polling is latency-sensitive even though it runs in the
        // background.  Mark it explicitly so hosted HTTPS gets the longer
        // transport timeout instead of the short cache-sync timeout.
        enrollmentPollInFlight = true;
        int code = requestHardwareServer("/enrollment", "", response, true, true);
        enrollmentPollInFlight = false;
        unsigned long pollDuration = millis() - pollStarted;

        if (code != 204 && code != 200 && code != -1002) {
          Serial.println("Enrollment poll HTTP " + String(code) + " in " +
                         String(pollDuration) + " ms: " + response);
        }

        if (code == 200) {
          String id = jsonValue(response, "id");
          String method = jsonValue(response, "method");
          String operation = jsonValue(response, "operation");
          String currentIdentifier = jsonValue(response, "current_identifier");
          if (id != "") {
            Serial.println("Enrollment command received in " + String(pollDuration) +
                           " ms: " + method);
            EnrollmentRequest request = {};
            id.toCharArray(request.id, sizeof(request.id));
            method.toCharArray(request.method, sizeof(request.method));
            operation.toCharArray(request.operation, sizeof(request.operation));
            currentIdentifier.toCharArray(request.currentIdentifier, sizeof(request.currentIdentifier));
            if (xQueueSend(enrollmentQueue, &request, 0) == pdTRUE) {
              pollDelay = ENROLLMENT_ACTIVE_POLL_MS;
            }
          }
        }

        if (code < 0) {
          if (code != -1002) pollDelay = ENROLLMENT_POLL_MS;
        }
      }
    }

    // Enrollment polling has priority. Refresh the global credential cache only
    // while the terminal is idle so a slow cache request cannot delay a new
    // RFID/fingerprint registration command.
    queueIsEmpty = enrollmentQueue && uxQueueMessagesWaiting(enrollmentQueue) == 0;
    if (!enrollmentBusy && !attendanceBusy && queueIsEmpty &&
        pendingOfflineRecordCount() == 0 &&
        WiFi.status() == WL_CONNECTED) {
      syncRegisteredRfidCards();
    }

    vTaskDelay(pdMS_TO_TICKS(pollDelay));
  }
}

bool processEnrollmentRequest() {
  if (!enrollmentQueue || enrollmentBusy) return false;

  EnrollmentRequest request;
  if (xQueueReceive(enrollmentQueue, &request, 0) != pdTRUE) return false;

  enrollmentCancelled = false;
  enrollmentExpired = false;
  activeEnrollmentId = strtoul(request.id, nullptr, 10);
  enrollmentStartedAt = millis();
  enrollmentBusy = true;
  startRegistrationIndicator();
  String method = String(request.method);
  String operation = String(request.operation);
  if (operation == "unlink") {
    unlinkFingerprint(String(request.id), String(request.currentIdentifier));
  } else if (method == "rfid") {
    showMessage("RFID register", "Ready");
    registrationReadySignal();
    if (!enrollmentCancelled && !enrollmentExpired) enrollRfid(String(request.id), String(request.currentIdentifier));
  } else if (!enrollmentCancelled && !enrollmentExpired && method == "fingerprint") {
    enrollFingerprint(String(request.id), String(request.currentIdentifier));
  }
  stopRegistrationIndicator();
  bool wasCancelled = enrollmentCancelled;
  bool wasExpired = enrollmentExpired;
  activeEnrollmentId = 0;
  enrollmentStartedAt = 0;
  enrollmentBusy = false;
  if (wasCancelled || wasExpired) {
    showMessage(wasCancelled ? "Registration cancelled" : "Registration expired",
                wasCancelled ? "Cancelled by admin" : "Returning to clock");
    delay(1800);
    Serial.println("Enrollment stopped. Returning to attendance.");
  }
  if (method == "fingerprint" && fingerprintAvailable) {
    waitForFingerRelease = true;
    fingerprintImageConfirmations = 0;
    fingerprintReleaseConfirmations = 0;
  }
  return true;
}

int postAttendanceRecord(const OfflineAttendanceRecord& record, String& response) {
  // Any HTTP response means the server received and evaluated the tap.  Do
  // not turn a valid 200 response into a fake transport failure just because
  // an intermediary omitted an optional action field; the response message
  // is still shown to the user and the event id prevents duplicates.
  return requestHardwareServer("/tap", attendancePayload(record), response, false);
}

bool shouldQueueAttendance(int code) {
  // HTTP responses are online responses, even when the server rejects the
  // tap (wrong room, no class, unregistered card, validation error, etc.).
  // Keep those results out of the pending queue. Retry only transport or
  // explicitly retryable server throttling/timeout failures.
  return code < 0 || code == 408 || code == 429 || code >= 500;
}

void showTimeOutWait(const String& message) {
  if (lastDisplayLines[1] == message) return;
  lastDisplayLines[1] = message;
  drawTextBand(DISPLAY_SECOND_ROW_Y, message, 2, DISPLAY_WARNING, true);
}

void refreshTimeOutCountdown() {
  if (timeOutAvailableAt == 0 || displayShowingClock) return;
  time_t now = time(nullptr);
  unsigned long remaining = timeOutAvailableAt > now ? timeOutAvailableAt - now : 0;
  char countdown[40];
  snprintf(countdown, sizeof(countdown), "WAIT %02lu:%02lu for OUT", remaining / 60, remaining % 60);
  showTimeOutWait(remaining ? String(countdown) : "Scan again for OUT");
}

void showAttendanceResponse(int code, const String& response, const String& method) {
  if (code == 200) {
    String action = jsonValue(response, "action");
    String message = jsonValue(response, "message");
    String displayTime = jsonValue(response, "display_time");
    String room = jsonValue(response, "room");
    String expectedRoom = jsonValue(response, "expected_room");
    if ((action == "IN" || action == "OUT") && room.length()) setTerminalRoom(room);
    if (action == "WAIT") {
      showMessage(jsonValue(response, "display_name"), "OUT NOT RECORDED", true);
      drawDisplayHeading("WAIT / OUT NOT RECORDED");
      // WAIT is only a result notice. Do not arm the OUT countdown here: that
      // state intentionally blocks the idle clock until the allowed time and
      // made the terminal appear stuck after a rejected early OUT. The server
      // remains authoritative on the next tap.
      if (displayTime.length()) printLine(1, "OUT available " + displayTime, 2, true);
      waitSignal();
      return;
    }
    String resultLine = action;
    if (action == "IN" || action == "OUT") resultLine += " " + displayTime + (room.length() ? " / " + room : "");
    else if (!resultLine.length()) resultLine = message;
    if (!resultLine.length()) resultLine = "Processed";
    showMessage(jsonValue(response, "display_name"), resultLine, true);
    if (action == "IN" || action == "OUT") {
      if (jsonValue(response, "school_attendance_warning") == "true") waitSignal();
      else successSignal();
    }
    else if (action == "WRONG ROOM") {
      errorSignal();
      showMessage(jsonValue(response, "display_name"), expectedRoom.length() ? "Go to " + expectedRoom : "Wrong scheduled room", true);
      drawDisplayHeading("WRONG ROOM");
    }
    else if (action == "ROOM RESERVED" || action == "ROOM OCCUPIED") {
      errorSignal();
      showMessage(jsonValue(response, "display_name"), displayTime.length() ? "IN available " + displayTime : action, true);
      drawDisplayHeading(action);
    }
    else if (action == "ALREADY OUT") doneSignal();
    else {
      errorSignal();
      showMessage(jsonValue(response, "display_name"), resultLine, true);
    }
  } else if (code == 409) {
    errorSignal();
    showMessage("Record conflict", "See administrator");
  } else if (code == 404) {
    errorSignal();
    showMessage(method == "rfid" ? "Card not registered" : "Fingerprint not registered",
                "See administrator");
  } else if (code == 422) {
    errorSignal();
    String message = jsonValue(response, "message");
    showMessage("Attendance rejected", message.length() ? message : "Invalid request");
  } else {
    errorSignal();
    showMessage("Server error", "Try again");
  }
}

void showOfflineSaved(const OfflineAttendanceRecord& record) {
  digitalWrite(GREEN_LED_PIN, LOW);
  digitalWrite(RED_LED_PIN, LOW);
  digitalWrite(YELLOW_LED_PIN, HIGH);
  tone(BUZZER_PIN, 900, 120);
  feedbackLedOffAt = millis() + 350;
  // Only show this after an offline scan, a queue failure, or a request that
  // actually failed. A slow request keeps its Checking attendance screen.
  if (WiFi.status() == WL_CONNECTED) showMessage("Attendance saved", "Retry pending");
  else showMessage("Attendance saved", "Waiting for WiFi");
  Serial.println("Attendance retained for upload. Pending records: " +
                 String(pendingOfflineRecordCount()));
}

void sendAttendance(String identifier, String method) {
  liveAttendanceEventId[0] = '\0';
  liveAttendanceUploadPending = false;
  OfflineAttendanceRecord record = {};
  if (!createAttendanceRecord(identifier, method, record)) {
    errorSignal();
    showMessage("Clock not set", "Attendance unavailable");
    return;
  }

  // Write first so a reset or slow connection cannot lose a scan.
  attendanceBusy = true;
  if (!appendOfflineRecord(record)) {
    attendanceBusy = false;
    errorSignal();
    showMessage(offlineStorageAvailable ? "Offline full" : "Storage error", "Not recorded");
    return;
  }

  strncpy(liveAttendanceEventId, record.eventId, sizeof(liveAttendanceEventId) - 1);
  liveAttendanceEventId[sizeof(liveAttendanceEventId) - 1] = '\0';
  if (WiFi.status() != WL_CONNECTED || !attendanceUploadQueue || !attendanceResultQueue) {
    attendanceBusy = false;
    liveAttendanceUploadPending = false;
    showOfflineSaved(record);
    return;
  }

  liveAttendanceUploadPending = true;
  digitalWrite(YELLOW_LED_PIN, HIGH);
  tone(BUZZER_PIN, 1100, 80);
  showMessage(method == "rfid" ? "Card detected" : "Fingerprint detected", "Checking attendance...");
  if (xQueueSend(attendanceUploadQueue, &record, 0) != pdTRUE) {
    attendanceBusy = false;
    liveAttendanceUploadPending = false;
    showOfflineSaved(record);
  }
}

void processAttendanceUploadResults() {
  if (!attendanceResultQueue) return;
  AttendanceUploadResult result = {};
  while (xQueueReceive(attendanceResultQueue, &result, 0) == pdTRUE) {
    bool isActive = strcmp(result.record.eventId, liveAttendanceEventId) == 0;
    Serial.println("Attendance upload " + String(result.record.eventId) + ": HTTP " +
                   String(result.code) + " in " + String(result.durationMs) + " ms");
    // A confirmed retry may finish the latest scan's screen. Older queued taps
    // cannot replace a newer scan, even when they upload successfully later.
    if (!isActive) continue;
    attendanceBusy = false;
    liveAttendanceUploadPending = false;
    digitalWrite(YELLOW_LED_PIN, LOW);
    String response = String(result.response);
    // Keep Checking visible until this actual result arrives. A successful
    // reply goes directly to the faculty name and recorded IN/OUT time.
    if (shouldQueueAttendance(result.code)) {
      // Keep this event selected so a later successful retry can show its name
      // and time, until another scan replaces it.
      showOfflineSaved(result.record);
    } else {
      liveAttendanceEventId[0] = '\0';
      showAttendanceResponse(result.code, response, String(result.record.method));
    }
  }
}

void attendanceNetworkTask(void* parameter) {
  while (true) {
    if (otaUpdating) {
      vTaskDelay(pdMS_TO_TICKS(100));
      continue;
    }
    OfflineAttendanceRecord record = {};
    if (!enrollmentPollInFlight && attendanceUploadQueue && xQueueReceive(attendanceUploadQueue, &record, 0) == pdTRUE) {
      if (enrollmentQueue && uxQueueMessagesWaiting(enrollmentQueue) > 0) {
        xQueueSendToFront(attendanceUploadQueue, &record, 0);
        vTaskDelay(pdMS_TO_TICKS(50));
        continue;
      }
      unsigned long startedAt = millis();
      String response;
      int code = -1000;
      for (int attempt = 0; attempt < 2; attempt++) {
        code = postAttendanceRecord(record, response);
        if (!shouldQueueAttendance(code) || code == 401 || code == 403 ||
            WiFi.status() != WL_CONNECTED) break;
        if (attempt == 0) {
          // Retry the same event ID, identifier and timestamp. The API returns
          // the original result if the first request was accepted already.
          Serial.println("Attendance not confirmed (HTTP " + String(code) + "). Retrying the same tap...");
          vTaskDelay(pdMS_TO_TICKS(500));
        }
      }
      if (!shouldQueueAttendance(code)) {
        OfflineAttendanceRecord next = {};
        if (readNextOfflineRecord(next) && strcmp(next.eventId, record.eventId) == 0) acknowledgeOfflineRecord();
      }
      AttendanceUploadResult result = {};
      result.record = record;
      result.code = code;
      result.durationMs = millis() - startedAt;
      response.toCharArray(result.response, sizeof(result.response));
      if (attendanceResultQueue &&
          xQueueSend(attendanceResultQueue, &result, pdMS_TO_TICKS(500)) != pdTRUE) {
        Serial.println("Attendance result queue full; keeping the record for retry.");
      }
      continue;
    }
    if (!enrollmentPollInFlight) syncNextOfflineAttendance();
    vTaskDelay(pdMS_TO_TICKS(25));
  }
}

void syncNextOfflineAttendance() {
  if (!offlineStorageAvailable || attendanceBusy || enrollmentBusy ||
      (enrollmentQueue && uxQueueMessagesWaiting(enrollmentQueue) > 0) ||
      WiFi.status() != WL_CONNECTED || pendingOfflineRecordCount() == 0 ||
      millis() - lastOfflineSyncAttempt < offlineSyncRetryMs) return;

  lastOfflineSyncAttempt = millis();
  OfflineAttendanceRecord record = {};
  if (!readNextOfflineRecord(record)) {
    Serial.println("Could not read the next offline attendance record.");
    offlineSyncRetryMs = 60000;
    offlineSyncStatus = "SYNC: STORAGE READ ERROR / RECORDS PRESERVED";
    footerRefreshRequested = true;
    return;
  }

  queuedUploadBlinking = true;
  offlineSyncStatus = "SYNC: UPLOADING " + String(offlineSyncProcessed + 1) + " OF " +
                      String(offlineSyncProcessed + pendingOfflineRecordCount());
  footerRefreshRequested = true;
  String response;
  int code = postAttendanceRecord(record, response);
  queuedUploadBlinking = false;

  Serial.println("Offline sync HTTP " + String(code) + ": " + response);
  String rejectionMessage = jsonValue(response, "message");
  // Laravel JSON may escape the slash in RFID/fingerprint as RFID\/fingerprint.
  rejectionMessage.replace("\\/", "/");
  // A successful tap includes an action; never discard records for an HTML
  // response or an unrelated 2xx reply from a proxy or wrong endpoint.
  if (code == 200 && jsonValue(response, "action") != "") {
    acknowledgeOfflineRecord();
    offlineSyncProcessed++;
    offlineSyncRetryMs = OFFLINE_SYNC_INTERVAL_MS;
    offlineSyncStatus = pendingOfflineRecordCount() == 0 ? "SYNC: UPLOAD COMPLETE / QUEUE CLEARED" : "SYNC: UPLOADING / CONTINUING QUEUE";
    offlineSyncNoticeAt = millis();
    if (pendingOfflineRecordCount() == 0) offlineSyncProcessed = 0;
    Serial.println("Offline attendance synced. Remaining: " + String(pendingOfflineRecordCount()));
    AttendanceUploadResult result = {};
    result.record = record;
    result.code = code;
    response.toCharArray(result.response, sizeof(result.response));
    if (attendanceResultQueue &&
        xQueueSend(attendanceResultQueue, &result, pdMS_TO_TICKS(500)) != pdTRUE) {
      Serial.println("Offline sync result queue full; leaving upload acknowledgement intact.");
    }
  } else if (code == 404 && rejectionMessage ==
             "RFID/fingerprint is not registered to an active faculty member.") {
    // Only discard a confirmed credential rejection, never a proxy/API 404.
    acknowledgeOfflineRecord();
    offlineSyncProcessed++;
    offlineSyncRetryMs = OFFLINE_SYNC_INTERVAL_MS;
    offlineSyncStatus = "SYNC: UNREGISTERED SCAN REMOVED";
    offlineSyncNoticeAt = millis();
    if (pendingOfflineRecordCount() == 0) offlineSyncProcessed = 0;
    Serial.println("Unregistered queued scan removed: " + String(record.eventId) +
                   ". Remaining: " + String(pendingOfflineRecordCount()));
  } else if (code >= 200 && code < 500 && code != 408 && code != 429) {
    // The server received and evaluated the event, but returned a business
    // result that cannot succeed on a later retry (for example wrong room,
    // no scheduled class, conflict, or validation rejection). Acknowledge it
    // so the same tap is not replayed indefinitely.
    acknowledgeOfflineRecord();
    offlineSyncProcessed++;
    offlineSyncRetryMs = OFFLINE_SYNC_INTERVAL_MS;
    offlineSyncStatus = "SYNC: SERVER RESPONSE " + String(code) + " / RECORD CLOSED";
    offlineSyncNoticeAt = millis();
    if (pendingOfflineRecordCount() == 0) offlineSyncProcessed = 0;
    Serial.println("Queued attendance closed after server response HTTP " + String(code) +
                   ". Remaining: " + String(pendingOfflineRecordCount()));
  } else {
    // Retry transport failures sooner, without showing a misleading fixed
    // "retry 30s" error. HTTP validation/server errors keep the slower backoff.
    offlineSyncRetryMs = code < 0 ? 10000 : (shouldQueueAttendance(code) ? 30000 : 60000);
    // Transport failures are often transient (Wi-Fi handoff, DNS/TLS retry, or
    // a busy server).  Do not expose the low-level -1 code on the TFT or make
    // a single missed request look like a hard server failure.  The footer
    // already tracks the authoritative ONLINE/SLOW/UNREACHABLE state using the
    // consecutive transport-failure counter.
    if (code < 0) offlineSyncStatus = serverTransportFailures >= 3
      ? "SYNC: SERVER UNREACHABLE / RETRYING"
      : "SYNC: SLOW CONNECTION / RETRYING";
    else if (code == 401 || code == 403) offlineSyncStatus = "SYNC: API KEY REJECTED / CHECK SERVER CONFIG";
    else if (code == 404) offlineSyncStatus = "SYNC: 404 / CREDENTIAL OR API NOT FOUND";
    else if (code == 422 && response.indexOf("future") >= 0) offlineSyncStatus = "SYNC: RECORD TIME IN FUTURE / CHECK CLOCK";
    else if (code == 422) offlineSyncStatus = "SYNC: 422 / SERVER REJECTED RECORD DATA";
    else if (code == 409) offlineSyncStatus = "SYNC: 409 / RECORD CONFLICT";
    else if (code >= 500) offlineSyncStatus = "SYNC: SERVER ERROR " + String(code) + " / RETRY 30s";
    else offlineSyncStatus = "SYNC: HTTP " + String(code) + " / UNEXPECTED RESPONSE";
    Serial.println("Queued record preserved: " + String(record.eventId) + " at " + attendanceTimestamp(record));
    if (code < 0) Serial.println("Transport error: " + HTTPClient::errorToString(code));
    Serial.println("Next sync attempt in " + String(offlineSyncRetryMs / 1000) + " seconds.");
  }
  // Start the backoff after the request finishes, not before its timeout.
  lastOfflineSyncAttempt = millis();
  // The network worker must not write to the TFT. The main loop refreshes
  // only the footer on its next pass, preserving whatever screen is visible.
  footerRefreshRequested = true;
}

void processRfidAttendance() {
  if (attendanceBusy) return;
  if (!rfidReaderResponding()) return;
  if (!rfid.PICC_IsNewCardPresent()) return;
  if (!rfid.PICC_ReadCardSerial()) {
    rfid.PICC_HaltA();
    rfid.PCD_StopCrypto1();
    if (++rfidReadFailures >= 3) recoverRfidReader();
    return;
  }
  rfidReadFailures = 0;
  String uid = rfidUid();
  Serial.println("RFID UID: " + uid);
  rfid.PICC_HaltA();
  rfid.PCD_StopCrypto1();
  if (WiFi.status() != WL_CONNECTED && cachedRfidRegistration(uid) == 0) {
    showMessage("Card not registered", "See administrator");
    errorSignal();
    waitWithDisplayRefresh(2500);
    return;
  }
  sendAttendance(uid, "rfid");
}

void processFingerprintAttendance() {
  if (attendanceBusy || !fingerprintAvailable || waitForFingerRelease ||
      millis() - lastFingerprintScan < FINGER_SCAN_INTERVAL_MS) return;
  lastFingerprintScan = millis();
  unsigned long scanStarted = millis();
  uint8_t result = finger.getImage();
  lastFingerprintImageResult = result;
  updateDisplayFooter();
  if (result == FINGERPRINT_NOFINGER) {
    fingerprintCommunicationErrors = 0;
    fingerprintImageConfirmations = 0;
    return;
  }

  if (result != FINGERPRINT_OK) {
    fingerprintImageConfirmations = 0;
    Serial.println("Fingerprint getImage error: 0x" + String(result, HEX));
    if (result == FINGERPRINT_PACKETRECIEVEERR && ++fingerprintCommunicationErrors >= 3) {
      fingerprintAvailable = false;
      showMessage("Fingerprint disconnected", "Check power and TX/RX");
    } else if (result != FINGERPRINT_PACKETRECIEVEERR) {
      fingerprintCommunicationErrors = 0;
      showMessage("Finger image failed", "Sensor code " + String(result, HEX));
      errorSignal();
      waitForFingerRelease = true;
      fingerprintReleaseConfirmations = 0;
      delay(2000);
    }
    return;
  }
  fingerprintCommunicationErrors = 0;
  if (fingerprintImageConfirmations == 0) {
    showMessage("Reading fingerprint", "Hold finger steady");
  }
  if (++fingerprintImageConfirmations < FINGER_CONFIRMATION_SAMPLES) return;
  fingerprintImageConfirmations = 0;

  waitForFingerRelease = true;
  fingerprintReleaseConfirmations = 0;
  showMessage("Reading fingerprint", "Please wait...");
  uint8_t conversion = finger.image2Tz(1);
  uint8_t match = conversion == FINGERPRINT_OK ? finger.fingerSearch(1) : conversion;
  Serial.println("Fingerprint capture + match: " + String(millis() - scanStarted) +
                 " ms / conversion: " + String(conversion, HEX) +
                 " / search: " + String(match, HEX));
  if (conversion == FINGERPRINT_OK && match == FINGERPRINT_OK) {
    Serial.println("Fingerprint matched: FP-" + String(finger.fingerID) +
                   " / score: " + String(finger.confidence));
    sendAttendance("FP-" + String(finger.fingerID), "fingerprint");
  } else {
    Serial.println("Fingerprint conversion: 0x" + String(conversion, HEX) +
                   ", search: 0x" + String(match, HEX));
    // Signal the rejection before updating the TFT. This keeps the red LED
    // independent of any slow display redraw after an unknown fingerprint.
    errorSignal();
    if (match == FINGERPRINT_PACKETRECIEVEERR) {
      fingerprintAvailable = false;
      showMessage("Sensor communication error", "Check power and TX/RX");
    } else if (conversion != FINGERPRINT_OK) {
      showMessage("Scan unclear", "Lift finger and try again");
    } else if (match == FINGERPRINT_NOTFOUND) {
      showMessage("Fingerprint not found", "Try registered finger");
    } else {
      showMessage("Fingerprint scan error", "Code " + String(match));
    }
    delay(2000);
  }
}

String attendanceDisplayLine(String action, String displayTime) {
  if (action == "ALREADY OUT") return "DONE " + displayTime;
  return action + " " + displayTime;
}

void setup() {
  Serial.begin(115200);
  pinMode(BUZZER_PIN, OUTPUT);
  pinMode(GREEN_LED_PIN, OUTPUT);
  pinMode(RED_LED_PIN, OUTPUT);
  pinMode(YELLOW_LED_PIN, OUTPUT);
  digitalWrite(GREEN_LED_PIN, LOW);
  digitalWrite(RED_LED_PIN, LOW);
  digitalWrite(YELLOW_LED_PIN, HIGH);
  xTaskCreatePinnedToCore(queuedUploadBlinkTask, "queue-led", 2048, nullptr, 1, nullptr, 0);
  pinMode(RFID_SS_PIN, OUTPUT);
  pinMode(TFT_CS_PIN, OUTPUT);
  digitalWrite(RFID_SS_PIN, HIGH);
  digitalWrite(TFT_CS_PIN, HIGH);
  lcd.init();
  // Landscape, with the TFT's header pins on the left-hand side.
  lcd.setRotation(1);
  // Halve the persistent sprite allocation to leave more heap for TLS.
  displayBuffer.setColorDepth(8);
  displayBufferReady = displayBuffer.createSprite(lcd.width(), 82) != nullptr;
  initializeTerminalRoom();
  if (!displayBufferReady) Serial.println("Display buffer unavailable. Using opaque text updates.");
  drawDisplayFrame();
  drawDisplayHeading("STARTING UP");
  printLine(0, "Starting device", 2, true);
  printLine(1, "Initializing sensors...", 2, true);
  // Initialize the RC522 bus after the display's SPI setup has completed.
  rfidSpiReady = SPI.begin(18, 19, 23, RFID_SS_PIN);
  if (rfidSpiReady) {
    rfid.PCD_Init();
    rfid.PCD_SetAntennaGain(MFRC522::RxGain_max);
    byte rfidVersion = rfid.PCD_ReadRegister(rfid.VersionReg);
    Serial.print("RC522 version after TFT setup: 0x");
    Serial.println(rfidVersion, HEX);
    if (rfidVersion == 0x00 || rfidVersion == 0xFF) {
      Serial.println("RC522 NOT detected. Check 3.3V and SPI wiring.");
    }
  } else {
    Serial.println("RC522 SPI.begin failed; RFID is unavailable.");
  }
  initializeRtc();
  setupFingerprint();
  offlineQueueMutex = xSemaphoreCreateMutex();
  initializeOfflineStorage();
  initializeRfidCache();
  hardwareHttpMutex = xSemaphoreCreateMutex();
  if (!hardwareHttpMutex) Serial.println("Could not create server request mutex. Records remain queued.");
  WiFi.setTxPower(WIFI_POWER_15dBm);
  // Do not hold the startup screen while WiFi negotiates. The RTC and local
  // attendance queue are ready immediately; maintainWiFi() completes this.
  startWiFiInBackground();
  attendanceUploadQueue = xQueueCreate(4, sizeof(OfflineAttendanceRecord));
  attendanceResultQueue = xQueueCreate(8, sizeof(AttendanceUploadResult));
  if (attendanceUploadQueue && attendanceResultQueue) {
    xTaskCreatePinnedToCore(attendanceNetworkTask, "attendance-net", 12288, nullptr, 2, nullptr, 0);
    Serial.println("Background attendance network worker started.");
  } else {
    Serial.println("Could not create attendance network queues. Records remain stored locally.");
  }
  enrollmentQueue = xQueueCreate(1, sizeof(EnrollmentRequest));
  if (enrollmentQueue) {
    xTaskCreatePinnedToCore(enrollmentPollTask, "enrollment-poll", 12288, nullptr, 2, nullptr, 0);
    Serial.println("Background enrollment polling started.");
  } else {
    Serial.println("Could not create the enrollment request queue.");
  }
  showMessage("DCS Class Attendance System", "Ready to tap");
  tone(BUZZER_PIN, 1400, 180);
  digitalWrite(YELLOW_LED_PIN, LOW);
  delay(1000);
}

void loop() {
  maintainWiFi();
  maintainOTA();
  processTerminalRoomUpdate();
  syncRtcFromInternet();
  processAttendanceUploadResults();
  if (footerRefreshRequested) {
    footerRefreshRequested = false;
    updateDisplayFooter();
  }
  if (feedbackLedOffAt && millis() >= feedbackLedOffAt) {
    digitalWrite(YELLOW_LED_PIN, LOW);
    feedbackLedOffAt = 0;
  }

  if (millis() - lastClockUpdate >= DISPLAY_CLOCK_REFRESH_MS) {
    showClock();
    lastClockUpdate = millis();
  }

  if (!fingerprintAvailable && millis() - lastFingerprintReconnect >= 10000) {
    lastFingerprintReconnect = millis();
    fingerSerial.end();
    fingerSerial.begin(57600, SERIAL_8N1, FINGER_RX_PIN, FINGER_TX_PIN);
    fingerprintAvailable = finger.verifyPassword() && finger.getParameters() == FINGERPRINT_OK;
    fingerprintCommunicationErrors = 0;
    if (fingerprintAvailable) Serial.println("AS608 reconnected for attendance.");
  }

  if (processEnrollmentRequest()) return;

  if (waitForFingerRelease) {
    if (millis() - lastFingerprintScan >= FINGER_SCAN_INTERVAL_MS) {
      lastFingerprintScan = millis();
      uint8_t releaseResult = finger.getImage();
      lastFingerprintImageResult = releaseResult;
      if (releaseResult == FINGERPRINT_NOFINGER) {
        if (++fingerprintReleaseConfirmations >= FINGER_CONFIRMATION_SAMPLES) {
          waitForFingerRelease = false;
          fingerprintReleaseConfirmations = 0;
        }
      } else if (releaseResult == FINGERPRINT_PACKETRECIEVEERR) {
        fingerprintAvailable = false;
        waitForFingerRelease = false;
        fingerprintReleaseConfirmations = 0;
      } else {
        fingerprintReleaseConfirmations = 0;
      }
    }
  } else {
    processFingerprintAttendance();
  }

  processRfidAttendance();
}
