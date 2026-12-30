#pragma once
#include "core.h"
namespace digest { struct Clock; struct Cell; struct Air; }  // today_core.h
// One function per app. Each returns a single static instance.
App* rfApp();        // app_rf.cpp
App* nfcApp();       // app_nfc.cpp
App* irApp();        // app_ir.cpp
App* wifiApp();      // app_wifi.cpp
App* bleApp();       // app_ble.cpp
App* knobApp();      // app_knob.cpp
App* soundApp();     // app_sound.cpp
App* lightApp();     // app_light.cpp
App* clockApp();     // app_clock.cpp
App* batteryApp();   // app_battery.cpp
bool batteryFileGood(const char* path);  // is this really its record of days and charges, from this version?
App* todayApp();     // app_today.cpp: what matters now, out of what the others here know
void clockToday(digest::Clock& to);           // app_clock.cpp
void batteryToday(digest::Cell& to, bool charges);  // app_battery.cpp. charges: what follows from the last ones, which reads a file
void roomToday(digest::Air& to, int part);    // app_room.cpp. 0: the air now, 1: last night, 2: what stood out. The last two think for a while
App* roomApp();      // app_room.cpp: temperature, humidity, pressure from plugged-in sensors
String roomGlance(bool brief = false); // the same: "71 F  48%" for the home screen, "" without a sensor. brief: only the temperature
uint32_t roomPeekEvery();              // app_room.cpp, while it sleeps: seconds between two looks at the sensors, 0 = never
void roomPeek();                       // one such look. Nothing else runs then, not even the storage
void roomPeekFailed();
bool roomFileGood(const char* path, bool year);  // is this really a history of Room, or a year of it, from this version or the one before?
float roomLux();                       // and the light it measures, NAN without a light sensor
App* gameApp();      // app_game.cpp
App* settingsApp();  // app_settings.cpp
App* linkApp();      // app_link.cpp
App* claudeApp();     // app_claude.cpp
App* radioApp();     // app_radio.cpp: internet radio
App* smartApp();      // app_smart.cpp
void showDevices(const char* backTo, bool radar = false);  // app_smart.cpp: everything on the Wi-Fi, or how near it is. Back leads to that app
App* createApp();     // app_create.cpp
App* sensorsApp();    // app_sensors.cpp
App* guestApp();      // app_guest.cpp
App* extenderApp();   // app_extender.cpp
App* prankApp();      // app_prank.cpp
void prankStepAside(const String& id);  // app_prank.cpp: gives up Bluetooth, the microphone or the speaker before another app opens
