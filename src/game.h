#pragma once

#include <Arduino.h>
#include <ArduinoJson.h>
#include "config.h"

struct Player {
  bool alive;
  int wsId;
  int gameId;
  int score;
  int wins;
  int losses;
  int draws;
  char name[NAME_LEN];
  char ip[IP_LEN];

  void clear() {
    alive = false;
    wsId = -1;
    gameId = -1;
    score = 0;
    wins = 0;
    losses = 0;
    draws = 0;
    name[0] = '\0';
    ip[0] = '\0';
  }

  void setName(const char *n) {
    if (!n) {
      name[0] = '\0';
      return;
    }
    strncpy(name, n, NAME_LEN - 1);
    name[NAME_LEN - 1] = '\0';
  }

  void setIp(const String &s) {
    strncpy(ip, s.c_str(), IP_LEN - 1);
    ip[IP_LEN - 1] = '\0';
  }

  void toJson(JsonObject obj, int slot) const {
    obj["name"] = name;
    obj["user_id"] = slot;
    obj["client_id"] = wsId;
    obj["ip"] = ip;
    obj["score"] = score;
    obj["wins"] = wins;
    obj["losses"] = losses;
    obj["draws"] = draws;
  }
};

struct Game {
  int turn;
  int cell;
  int moveCount;
  int gameId;
  int xSlot;
  int oSlot;
  int xWs;
  int oWs;
  char board[9];

  void clear() {
    turn = -1;
    cell = -1;
    moveCount = 0;
    gameId = -1;
    xSlot = -1;
    oSlot = -1;
    xWs = -1;
    oWs = -1;
    memset(board, '-', 9);
  }

  bool active() const { return xSlot >= 0 && oSlot >= 0; }

  bool place() {
    if (cell < 1 || cell > 9) return false;
    int idx = cell - 1;
    if (board[idx] != '-') return false;
    board[idx] = (turn % 2 == 1) ? 'X' : 'O';
    moveCount++;
    return true;
  }

  char winner() const {
    const int lines[8][3] = {
        {0, 1, 2}, {3, 4, 5}, {6, 7, 8},
        {0, 3, 6}, {1, 4, 7}, {2, 5, 8},
        {0, 4, 8}, {2, 4, 6}};
    for (int i = 0; i < 8; i++) {
      char a = board[lines[i][0]];
      if (a != '-' && a == board[lines[i][1]] && a == board[lines[i][2]])
        return a;
    }
    if (moveCount >= 9) return 'D';
    return 'C';
  }
};

class SlotPool {
  int freeIds[MAX_PLAYERS];
  int top;

public:
  void init() {
    top = 0;
    for (int i = 0; i < MAX_PLAYERS; i++)
      freeIds[top++] = i;
  }

  int pop() {
    if (top <= 0) return -1;
    return freeIds[--top];
  }

  void push(int id) {
    if (id < 0 || id >= MAX_PLAYERS || top >= MAX_PLAYERS) return;
    freeIds[top++] = id;
  }

  int available() const { return top; }
};

class ScoreStorage {
  static const char *FILENAME;
  static const int MAX_SCORES = MAX_PLAYERS; // Dynamic based on config

  struct ScoreEntry {
    char ip[IP_LEN];
    int score;
    int wins;
    int losses;
    int draws;
  };
  ScoreEntry scores[MAX_SCORES];

public:
  void init() {
    loadScores();
  }

  void loadScores() {
    File file = LittleFS.open(FILENAME, "r");
    if (!file) {
      Serial.println("No scores file, creating new one");
      return;
    }

    JsonDocument doc;
    DeserializationError error = deserializeJson(doc, file);
    file.close();

    if (error) {
      Serial.printf("Failed to load scores: %s\n", error.c_str());
      return;
    }

    int i = 0;
    for (JsonPair kv : doc.as<JsonObject>()) {
      if (i >= MAX_SCORES) break;
      strncpy(scores[i].ip, kv.key().c_str(), IP_LEN - 1);
      scores[i].ip[IP_LEN - 1] = '\0';
      scores[i].score = kv.value()["score"] | 0;
      scores[i].wins = kv.value()["wins"] | 0;
      scores[i].losses = kv.value()["losses"] | 0;
      scores[i].draws = kv.value()["draws"] | 0;
      i++;
    }
    Serial.printf("Loaded %d scores\n", i);
  }

  int findScoreIndex(const char *ip) {
    if (!ip || !ip[0]) return -1;
    for (int i = 0; i < MAX_SCORES; i++) {
      if (strcmp(scores[i].ip, ip) == 0) return i;
    }
    return -1;
  }

  void updateScore(const char *ip, int scoreDelta, int winChange, int lossChange, int drawChange) {
    int idx = findScoreIndex(ip);
    if (idx >= 0) {
      scores[idx].score += scoreDelta;
      scores[idx].wins += winChange;
      scores[idx].losses += lossChange;
      scores[idx].draws += drawChange;
    } else if (scoreDelta != 0) {
      // Add new score entry
      for (int i = 0; i < MAX_SCORES; i++) {
        if (scores[i].ip[0] == '\0') {
          strncpy(scores[i].ip, ip, IP_LEN - 1);
          scores[i].ip[IP_LEN - 1] = '\0';
          scores[i].score = scoreDelta;
          scores[i].wins = winChange;
          scores[i].losses = lossChange;
          scores[i].draws = drawChange;
          break;
        }
      }
    }
    saveScores();
  }

  void saveScores() {
    JsonDocument doc;
    JsonObject obj = doc.to<JsonObject>();

    for (int i = 0; i < MAX_SCORES; i++) {
      if (scores[i].ip[0] == '\0') continue;
      JsonObject entry = obj.createNestedObject(scores[i].ip);
      entry["score"] = scores[i].score;
      entry["wins"] = scores[i].wins;
      entry["losses"] = scores[i].losses;
      entry["draws"] = scores[i].draws;
    }

    File file = LittleFS.open(FILENAME, "w");
    if (!file) {
      Serial.println("Failed to save scores");
      return;
    }

    serializeJson(doc, file);
    file.close();
    Serial.println("Scores saved");
  }

  JsonArray getAllScores() {
    JsonDocument doc;
    JsonArray arr = doc.to<JsonArray>();

    for (int i = 0; i < MAX_SCORES; i++) {
      if (scores[i].ip[0] == '\0') continue;
      JsonObject entry = arr.add<JsonObject>();
      entry["ip"] = scores[i].ip;
      entry["score"] = scores[i].score;
      entry["wins"] = scores[i].wins;
      entry["losses"] = scores[i].losses;
      entry["draws"] = scores[i].draws;
    }

    return arr;
  }

  void createEntry(const char *ip) {
    if (!ip || !ip[0]) return;
    for (int i = 0; i < MAX_SCORES; i++) {
      if (scores[i].ip[0] == '\0') {
        strncpy(scores[i].ip, ip, IP_LEN - 1);
        scores[i].ip[IP_LEN - 1] = '\0';
        scores[i].score = 0;
        scores[i].wins = 0;
        scores[i].losses = 0;
        scores[i].draws = 0;
        break;
      }
    }
  }
};

const char *ScoreStorage::FILENAME = "/scores.json";
