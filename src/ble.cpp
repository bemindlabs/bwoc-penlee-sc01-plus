// BLE Wi-Fi provisioning peripheral. See include/ble.h.
//
// BLE is the *config* channel only — it carries no fleet data. A host
// connects, asks the device to scan for Wi-Fi, picks an SSID, and writes
// the credentials; the device joins the LAN. Fleet snapshots then flow
// over the LAN WebSocket (port 81).

#include <Arduino.h>
#include <NimBLEDevice.h>

#include "ble.h"
#include "wifi_provision.h"

namespace {

constexpr char SVC_UUID[]         = "6b1f5e00-9a7e-4b9d-c0de-be11dde0bea1";
constexpr char WIFI_SSID_UUID[]   = "6b1f5e10-9a7e-4b9d-c0de-be11dde0bea1";
constexpr char WIFI_PASS_UUID[]   = "6b1f5e11-9a7e-4b9d-c0de-be11dde0bea1";
constexpr char WIFI_APPLY_UUID[]  = "6b1f5e12-9a7e-4b9d-c0de-be11dde0bea1";
constexpr char WIFI_STATUS_UUID[] = "6b1f5e13-9a7e-4b9d-c0de-be11dde0bea1";
constexpr char WIFI_SCAN_UUID[]   = "6b1f5e14-9a7e-4b9d-c0de-be11dde0bea1";

NimBLECharacteristic* g_status_char = nullptr;
NimBLECharacteristic* g_scan_char   = nullptr;
volatile bool         g_connected   = false;

class ServerCB : public NimBLEServerCallbacks {
  void onConnect(NimBLEServer*) override {
    g_connected = true;
    Serial.println("[ble] central connected");
  }
  void onDisconnect(NimBLEServer*) override {
    g_connected = false;
    Serial.println("[ble] central disconnected");
    NimBLEDevice::startAdvertising();
  }
};

class WifiSsidCB : public NimBLECharacteristicCallbacks {
  void onWrite(NimBLECharacteristic* c) override {
    wifi_set_ssid(c->getValue().c_str());
    Serial.printf("[ble] wifi ssid set: %s\n", c->getValue().c_str());
  }
};

class WifiPassCB : public NimBLECharacteristicCallbacks {
  void onWrite(NimBLECharacteristic* c) override {
    wifi_set_pass(c->getValue().c_str());
    Serial.println("[ble] wifi pass set");
  }
};

class WifiApplyCB : public NimBLECharacteristicCallbacks {
  void onWrite(NimBLECharacteristic* c) override {
    NimBLEAttValue v = c->getValue();
    uint8_t cmd = v.length() ? v.data()[0] : 1;
    Serial.printf("[ble] wifi apply cmd=%u\n", cmd);
    wifi_apply(cmd);  // 1=save+connect 2=disconnect 3=forget 4=scan
  }
};

}  // namespace

void ble_init(const char* device_name) {
  NimBLEDevice::init(device_name);
  NimBLEDevice::setMTU(517);

  NimBLEServer* server = NimBLEDevice::createServer();
  server->setCallbacks(new ServerCB());

  NimBLEService* svc = server->createService(SVC_UUID);
  svc->createCharacteristic(WIFI_SSID_UUID, NIMBLE_PROPERTY::WRITE)
      ->setCallbacks(new WifiSsidCB());
  svc->createCharacteristic(WIFI_PASS_UUID, NIMBLE_PROPERTY::WRITE)
      ->setCallbacks(new WifiPassCB());
  svc->createCharacteristic(WIFI_APPLY_UUID, NIMBLE_PROPERTY::WRITE)
      ->setCallbacks(new WifiApplyCB());
  g_status_char = svc->createCharacteristic(
      WIFI_STATUS_UUID, NIMBLE_PROPERTY::READ | NIMBLE_PROPERTY::NOTIFY);
  g_status_char->setValue(wifi_status_string());
  g_scan_char = svc->createCharacteristic(
      WIFI_SCAN_UUID, NIMBLE_PROPERTY::READ | NIMBLE_PROPERTY::NOTIFY);

  svc->start();

  NimBLEAdvertising* adv = NimBLEDevice::getAdvertising();
  adv->addServiceUUID(SVC_UUID);
  adv->setScanResponse(true);
  adv->start();

  Serial.printf("[ble] advertising as '%s' (wifi config), svc=%s\n",
                device_name, SVC_UUID);
}

void ble_publish_wifi_status(const char* status) {
  if (!g_status_char) return;
  g_status_char->setValue(status);
  g_status_char->notify();
}

void ble_publish_wifi_scan(const char* result) {
  if (!g_scan_char) return;
  g_scan_char->setValue(result);
  g_scan_char->notify();
}

bool ble_is_connected() { return g_connected; }
