#pragma once

// WiFi (STA) — join an existing access point
static const char *WIFI_SSID = "";
static const char *WIFI_PASS = "";

// mDNS: http://esp32.local/
static const char *MDNS_HOSTNAME = "esp32";

// ESP32-S2 Mini heap/socket budget with PSRAM (optimized for 30 players)
static const int MAX_PLAYERS = 30;
static const int MAX_GAMES = 10;
static const int NAME_LEN = 24;
static const int IP_LEN = 16;

static const int SCORE_WIN = 3;
static const int SCORE_LOSS = -2;
static const int SCORE_DRAW = 1;

// PSRAM configuration for ESP32-S2
#ifdef CONFIG_IDF_TARGET_ESP32S2
static const bool USE_PSRAM = true;
#else
static const bool USE_PSRAM = false;
#endif
