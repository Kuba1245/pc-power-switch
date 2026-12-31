// Google Home (Matter) on/off switch for a PC. ESP32-S3, "esp32 by Espressif" core 4.0.0.
//   On  -> Wake-on-LAN packet (optional fallback: press the case power button)
//   Off -> authenticated request to the listener on the PC, which shuts Windows down
#include <Arduino.h>
#include <Matter.h>
#include <NetworkClient.h>
#include <WiFi.h>
#include <SHA2Builder.h>
#include <lwip/sockets.h>
#include <platform/DeviceInstanceInfoProvider.h>

#if !__has_include("settings.h")
#error "Copy settings.example.h to settings.h and fill it in."
#elif !__has_include("secrets.h")
#error "Run pc/Install.ps1 on the PC first. It creates secrets.h."
#else
#include "settings.h"
#include "secrets.h"
#endif

// ---- Settings ----
const IPAddress PC_IP(PC_IP_ADDRESS);
const IPAddress LAN_BROADCAST(LAN_BROADCAST_ADDRESS);
const uint8_t PC_MAC[6] = {PC_MAC_ADDRESS};
const uint16_t PC_PORT = 8765;

// Fallback, off by default. Set to a GPIO that drives an optocoupler across the
// motherboard's PWR_SW pins. Never wire the GPIO straight to the motherboard.
const int POWER_BUTTON_PIN = -1;

const uint32_t WOL_TIMEOUT_MS = 90000;   // no sign of the PC by then -> press the button
const uint32_t ON_GRACE_MS = 180000;     // keep showing "on" while the PC boots
const uint32_t OFF_GRACE_MS = 180000;    // keep showing "off" while it shuts down
const uint32_t OFF_RETRY_MS = 10000;     // then drop the request, so it can't fire later
const uint32_t STATUS_EVERY_MS = 5000;

// ---- State ----
enum Command : uint8_t { CMD_NONE, CMD_ON, CMD_OFF };
volatile Command requested = CMD_NONE;   // set by Matter, handled in loop()
Command active = CMD_NONE;
uint32_t activeSince = 0;
bool buttonPressed = false;
bool offAccepted = false;
uint32_t lastStatus = 0;
uint8_t missedChecks = 0;
TaskHandle_t loopTask = nullptr;

MatterOnOffPlugin pcSwitch;
MatterButton resetButton;

bool onSwitchChange(bool on) {
  // setOnOff() in loop() also lands here; only act on commands from Google Home.
  if (xTaskGetCurrentTaskHandle() != loopTask) requested = on ? CMD_ON : CMD_OFF;
  return true;
}

String hmacSha256(const String &key, const String &message) {
  uint8_t block[64] = {0}, pad[64], digest[32];
  if (key.length() > sizeof(block)) {
    SHA2Builder h(SHA2_256_HASH_SIZE);
    h.begin();
    h.add((const uint8_t *)key.c_str(), key.length());
    h.calculate();
    h.getBytes(block);
  } else {
    memcpy(block, key.c_str(), key.length());
  }
  for (int i = 0; i < 64; i++) pad[i] = block[i] ^ 0x36;
  SHA2Builder inner(SHA2_256_HASH_SIZE);
  inner.begin();
  inner.add(pad, sizeof(pad));
  inner.add((const uint8_t *)message.c_str(), message.length());
  inner.calculate();
  inner.getBytes(digest);
  for (int i = 0; i < 64; i++) pad[i] = block[i] ^ 0x5c;
  SHA2Builder outer(SHA2_256_HASH_SIZE);
  outer.begin();
  outer.add(pad, sizeof(pad));
  outer.add(digest, sizeof(digest));
  outer.calculate();
  return outer.toString();
}

void sendWakeOnLan() {
  uint8_t packet[102];
  memset(packet, 0xFF, 6);
  for (int i = 0; i < 16; i++) memcpy(packet + 6 + i * 6, PC_MAC, 6);

  int s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
  if (s < 0) {
    Serial.println("WOL: could not open a socket");
    return;
  }
  int yes = 1;
  setsockopt(s, SOL_SOCKET, SO_BROADCAST, &yes, sizeof(yes));
  struct sockaddr_in to = {};
  to.sin_family = AF_INET;
  to.sin_port = htons(9);
  to.sin_addr.s_addr = (uint32_t)LAN_BROADCAST;
  int sent = 0;
  for (int i = 0; i < 3; i++) {
    if (sendto(s, packet, sizeof(packet), 0, (struct sockaddr *)&to, sizeof(to)) == (int)sizeof(packet)) sent++;
    delay(50);
  }
  close(s);
  Serial.printf("WOL: sent %d/3 packets\r\n", sent);
}

// Connects and reads the listener's greeting. Returns the nonce, or "" if the PC isn't up.
String openPc(NetworkClient &client) {
  if (!client.connect(PC_IP, PC_PORT, 1000)) return "";
  client.setTimeout(2000);
  String line = client.readStringUntil('\n');
  line.trim();
  return line.startsWith("PCPWR1 ") ? line.substring(7) : "";
}

bool pcIsUp() {
  NetworkClient client;
  bool up = openPc(client).length() > 0;
  client.stop();
  return up;
}

bool requestShutdown() {
  NetworkClient client;
  String nonce = openPc(client);
  if (nonce.length() == 0) {
    client.stop();
    Serial.println("Shutdown: PC listener not reachable");
    return false;
  }
  client.print("OFF " + hmacSha256(PC_KEY, nonce + ":OFF") + "\n");
  String reply = client.readStringUntil('\n');
  reply.trim();
  client.stop();
  Serial.printf("Shutdown: PC replied \"%s\"\r\n", reply.c_str());
  return reply == "OK";
}

void pressPowerButton() {
  Serial.println("No response to WOL: pressing the power button");
  digitalWrite(POWER_BUTTON_PIN, HIGH);
  delay(300);  // short press only; a long one would cut the power
  digitalWrite(POWER_BUTTON_PIN, LOW);
}

// The board joins Wi-Fi itself, so the phone's own band doesn't matter when pairing.
void connectWiFi() {
  WiFi.mode(WIFI_STA);
  WiFi.enableIPv6(true);
  bool ready = strlen(WIFI_PASSWORD) > 0;
  while (true) {
    if (ready) {
      Serial.printf("Connecting to \"%s\"\r\n", WIFI_SSID);
      WiFi.begin(WIFI_SSID, WIFI_PASSWORD);
      for (int i = 0; i < 60 && WiFi.status() != WL_CONNECTED; i++) delay(250);
      if (WiFi.status() == WL_CONNECTED) {
        Serial.printf("Wi-Fi connected, IP %s\r\n", WiFi.localIP().toString().c_str());
        return;
      }
      Serial.println("Could not connect. Check the name and password in settings.h");
      WiFi.disconnect();
    } else {
      Serial.println("No password in settings.h yet");
    }
    int n = WiFi.scanNetworks();
    Serial.printf("2.4 GHz networks in range: %d\r\n", n);
    for (int i = 0; i < n; i++) {
      Serial.printf("  \"%s\"  signal %d  channel %d  security %d\r\n", WiFi.SSID(i).c_str(),
                    (int)WiFi.RSSI(i), (int)WiFi.channel(i), (int)WiFi.encryptionType(i));
    }
    WiFi.scanDelete();
    delay(5000);
  }
}

void setup() {
  loopTask = xTaskGetCurrentTaskHandle();
  Serial.begin(115200);
  if (POWER_BUTTON_PIN >= 0) {
    digitalWrite(POWER_BUTTON_PIN, LOW);
    pinMode(POWER_BUTTON_PIN, OUTPUT);
  }
  resetButton.begin(BOOT_PIN);

  Matter.selectNetwork(MATTER_NETWORK_WIFI, true);  // true: pair over Wi-Fi, not Bluetooth
  connectWiFi();
  pcSwitch.begin(false);
  pcSwitch.onChange(onSwitchChange);
  Matter.setProductName("PC Power Switch");
  Matter.setDeviceName("PC");
  Matter.begin();
  if (!Matter.isStackStarted()) {
    Serial.println("Matter failed to start. Check the partition scheme.");
    while (true) delay(1000);
  }

  uint16_t vid = 0, pid = 0;
  auto *info = chip::DeviceLayer::GetDeviceInstanceInfoProvider();
  if (info) {
    info->GetVendorId(vid);
    info->GetProductId(pid);
  }
  Serial.printf("Vendor ID: 0x%04X  Product ID: 0x%04X\r\n", vid, pid);
}

void loop() {
  static uint32_t lastHint = 0;
  uint32_t now = millis();

  while (matterButtonEvent_t ev = resetButton.poll()) {
    if (ev == MATTER_BUTTON_LONG_HOLD) {  // hold BOOT for 5 s to unpair
      Serial.println("Unpairing");
      Matter.decommission();
      delay(1000);
      ESP.restart();
    }
  }

  if (!Matter.isDeviceCommissioned()) {
    if (lastHint == 0 || now - lastHint > 15000) {
      lastHint = now;
      Serial.printf("Not paired. Code: %s\r\nQR: %s\r\n", Matter.getManualPairingCode().c_str(),
                    Matter.getOnboardingQRCodeUrl().c_str());
    }
    delay(50);
    return;
  }
  if (!Matter.isWiFiConnected()) {
    delay(50);
    return;
  }

  Command cmd = requested;
  if (cmd != CMD_NONE) {
    requested = CMD_NONE;
    active = cmd;
    activeSince = now;
    buttonPressed = false;
    offAccepted = false;
    missedChecks = 0;
    Serial.printf("Google Home: turn %s\r\n", cmd == CMD_ON ? "on" : "off");
    if (cmd == CMD_ON) sendWakeOnLan();
    else offAccepted = requestShutdown();
    lastStatus = millis();
    return;
  }

  if (now - lastStatus < STATUS_EVERY_MS) {
    delay(20);
    return;
  }
  bool up = pcIsUp();
  lastStatus = millis();
  if (requested != CMD_NONE) return;  // a new command arrived meanwhile
  uint32_t elapsed = lastStatus - activeSince;

  if (active == CMD_ON) {
    if (up) {
      Serial.println("PC is on");
      active = CMD_NONE;
    } else if (elapsed > ON_GRACE_MS) {
      Serial.println("PC did not come on");
      active = CMD_NONE;
    } else {
      if (elapsed < 30000) sendWakeOnLan();
      if (POWER_BUTTON_PIN >= 0 && !buttonPressed && elapsed > WOL_TIMEOUT_MS) {
        buttonPressed = true;
        pressPowerButton();
      }
      return;
    }
  } else if (active == CMD_OFF) {
    if (up && !offAccepted && elapsed < OFF_RETRY_MS) {
      offAccepted = requestShutdown();
      return;
    }
    if (up && offAccepted && elapsed < OFF_GRACE_MS) return;
    Serial.println(up ? "PC is still on" : "PC is off");
    active = CMD_NONE;
  }

  // Keep Google Home in step with the PC, including when you use its own power button.
  // Three misses in a row before showing "off", so one dropped packet doesn't flip it.
  missedChecks = up ? 0 : min(missedChecks + 1, 3);
  bool show = up || (pcSwitch.getOnOff() && missedChecks < 3);
  if (pcSwitch.getOnOff() != show) pcSwitch.setOnOff(show);
}
