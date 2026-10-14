#include "net.h"

#include "config.h"
#include "door.h"
#include "store.h"
#include "types.h"

#include <ArduinoOTA.h>
#include <ESPmDNS.h>
#include <WiFi.h>
#include <cstdio>
#include <esp_task_wdt.h>

#if __has_include("wifi_secrets.h")
#include "wifi_secrets.h"
#define PR_OTA_PASS kOtaPassword
#else
#define PR_OTA_PASS "reserve-ota"
#endif

namespace {
bool ota_started = false;

void stopPwm() { ledcWrite(0, 0); }
}  // namespace

void netBegin(NetBootStatus status) {
  const Settings& s = store.settings;
  store.networking_active = false;
  if (s.networking_disabled == 1) {
    WiFi.mode(WIFI_OFF);
    if (status) status("Networking disabled", "USB and local controls available");
    Serial.println(F("[net] disabled; Wi-Fi, web, mDNS and OTA off"));
    return;
  }
  store.networking_active = true;
  bool sta_ok = false;
  if (s.wifi_sta_ssid[0] != '\0') {
    if (status) status("Connecting to Wi-Fi...", s.wifi_sta_ssid);
    WiFi.mode(WIFI_STA);
    WiFi.setSleep(WIFI_PS_NONE);
    WiFi.begin(s.wifi_sta_ssid, s.wifi_sta_password);
    Serial.print(F("[net] STA "));
    Serial.println(s.wifi_sta_ssid);
    const uint32_t t0 = millis();
    uint32_t last_second = 0;
    while (WiFi.status() != WL_CONNECTED &&
           millis() - t0 < s.wifi_sta_timeout_ms) {
      delay(200);
      esp_task_wdt_reset();
      const uint32_t seconds = (millis() - t0) / 1000;
      if (status && seconds != last_second) {
        last_second = seconds;
        char progress[48];
        snprintf(progress, sizeof(progress), "Connecting to Wi-Fi... %lu s",
                 static_cast<unsigned long>(seconds));
        status(progress, s.wifi_sta_ssid);
      }
    }
    sta_ok = WiFi.status() == WL_CONNECTED;
  }

  if (!sta_ok) {
    if (status) {
      status(s.wifi_sta_ssid[0] ? "Wi-Fi connection timed out" : "No saved Wi-Fi network",
             "Starting access point...");
    }
    WiFi.mode(WIFI_AP);
    WiFi.setSleep(WIFI_PS_NONE);
    const bool ap_ok = s.wifi_ap_password[0] != '\0'
                           ? WiFi.softAP(s.wifi_ap_ssid, s.wifi_ap_password)
                           : WiFi.softAP(s.wifi_ap_ssid);
    if (status) status(ap_ok ? "Access point ready" : "Access point failed",
                       s.wifi_ap_ssid);
    Serial.print(F("[net] SoftAP "));
    Serial.print(s.wifi_ap_ssid);
    if (s.wifi_ap_password[0] != '\0') {
      Serial.print(F("  pw "));
      Serial.print(s.wifi_ap_password);
    } else {
      Serial.print(F("  open"));
    }
    Serial.print(F("  "));
    Serial.println(WiFi.softAPIP());
  } else {
    if (status) status("Wi-Fi connected", WiFi.localIP().toString().c_str());
    Serial.print(F("[net] STA IP "));
    Serial.println(WiFi.localIP());
  }

  if (MDNS.begin(kOtaHostname)) {
    MDNS.addService("http", "tcp", 80);
  }

  ArduinoOTA.setHostname(kOtaHostname);
  ArduinoOTA.setPassword(PR_OTA_PASS);
  ArduinoOTA.onStart([]() {
    if (!door.idle()) {
      Serial.println(F("[ota] refused — motor not idle"));
    }
    stopPwm();
    esp_task_wdt_reset();
  });
  ArduinoOTA.onProgress([](unsigned int, unsigned int) { esp_task_wdt_reset(); });
  ArduinoOTA.begin();
  ota_started = true;
}

void netLoop() {
  if (store.networking_active && ota_started && door.idle()) {
    ArduinoOTA.handle();
  }
}
