#include <WiFi.h>
#include <ESPAsyncWebServer.h>
#include <ArduinoJson.h>
#include <ESPmDNS.h>
#include <LittleFS.h>

#include "config.h"
#include "game.h"

AsyncWebServer server(80);
AsyncWebSocket ws("/ws");

Player players[MAX_PLAYERS];
Game games[MAX_GAMES];
SlotPool slots;
ScoreStorage scoreStorage;
int nextGameCursor = 0;

// Track pending play requests - prevents the first user from being stuck
struct PendingRequest {
  int slot;
  int requesterSlot;
  int requesterIpSlot;
  uint32_t requesterWsId;
  char requesterName[NAME_LEN];
  char requesterIp[IP_LEN];
  int very;
};
PendingRequest pendingRequests[MAX_PLAYERS];
int pendingRequestCount = 0;

// Check if PSRAM is available and initialized
bool psramAvailable = false;
size_t psramSize = 0;

static int findSlotByWs(uint32_t wsId) {
  for (int i = 0; i < MAX_PLAYERS; i++) {
    if (players[i].alive && players[i].wsId == (int)wsId)
      return i;
  }
  return -1;
}

static int findSlotByIp(const char *ip, int exceptSlot = -1) {
  if (!ip || !ip[0]) return -1;
  for (int i = 0; i < MAX_PLAYERS; i++) {
    if (i == exceptSlot) continue;
    if (players[i].alive && strcmp(players[i].ip, ip) == 0)
      return i;
  }
  return -1;
}

static int allocGame() {
  for (int n = 0; n < MAX_GAMES; n++) {
    int i = (nextGameCursor + n) % MAX_GAMES;
    if (!games[i].active()) {
      games[i].clear();
      games[i].gameId = i;
      nextGameCursor = (i + 1) % MAX_GAMES;
      return i;
    }
  }
  return -1;
}

static void sendJson(uint32_t wsId, JsonDocument &doc) {
  doc["not_list"] = 1;
  String out;
  serializeJson(doc, out);
  ws.text(wsId, out);
}

static void sendError(uint32_t wsId, const char *msg) {
  JsonDocument doc;
  doc["eror"] = msg;
  sendJson(wsId, doc);
}

static void releaseGame(int gameId, int leavingSlot = -1, bool isDisconnect = false) {
  if (gameId < 0 || gameId >= MAX_GAMES) return;
  int x = games[gameId].xSlot;
  int o = games[gameId].oSlot;

  auto notifyLeft = [&](int slot) {
    if (slot < 0 || slot >= MAX_PLAYERS || !players[slot].alive) return;
    if (slot == leavingSlot) return;
    JsonDocument out;
    out["ended"] = 1;
    // Only send "Opponent left" for actual disconnects, not game endings
    if (isDisconnect) {
      out["eror"] = "Opponent left the game";
    }
    sendJson(players[slot].wsId, out);
  };

  notifyLeft(x);
  notifyLeft(o);

  if (x >= 0 && x < MAX_PLAYERS) players[x].gameId = -1;
  if (o >= 0 && o < MAX_PLAYERS) players[o].gameId = -1;
  games[gameId].clear();
}

static void broadcastPlayers() {
  JsonDocument doc;
  JsonArray arr = doc.to<JsonArray>();
  for (int i = 0; i < MAX_PLAYERS; i++) {
    if (!players[i].alive) continue;
    players[i].toJson(arr.add<JsonObject>(), i);
  }
  String out;
  serializeJson(doc, out);
  ws.textAll(out);
}

static void applyScore(Game &g, char win) {
  if (g.xSlot < 0 || g.oSlot < 0) return;
  Player &px = players[g.xSlot];
  Player &po = players[g.oSlot];
  if (win == 'D') {
    px.score += SCORE_DRAW;
    po.score += SCORE_DRAW;
    px.draws++;
    po.draws++;
    scoreStorage.updateScore(px.ip, SCORE_DRAW, 0, 0, 1);
    scoreStorage.updateScore(po.ip, SCORE_DRAW, 0, 0, 1);
  } else if (win == 'X') {
    px.score += SCORE_WIN;
    po.score += SCORE_LOSS;
    px.wins++;
    po.losses++;
    scoreStorage.updateScore(px.ip, SCORE_WIN, 1, 0, 0);
    scoreStorage.updateScore(po.ip, SCORE_LOSS, 0, 1, 0);
  } else if (win == 'O') {
    po.score += SCORE_WIN;
    px.score += SCORE_LOSS;
    po.wins++;
    px.losses++;
    scoreStorage.updateScore(po.ip, SCORE_WIN, 1, 0, 0);
    scoreStorage.updateScore(px.ip, SCORE_LOSS, 0, 1, 0);
  }
}

// Find or create score entry for a player IP
static void ensureScoreEntry(const char *ip) {
  if (!ip || !ip[0]) return;
  scoreStorage.createEntry(ip);
}

static void handleConnect(AsyncWebSocketClient *client) {
  int slot = slots.pop();
  if (slot < 0) {
    sendError(client->id(), "Server full");
    client->close();
    return;
  }

  players[slot].clear();
  players[slot].alive = true;
  players[slot].wsId = client->id();
  players[slot].setIp(client->remoteIP().toString());

  // One live session per device IP
  int other = findSlotByIp(players[slot].ip, slot);
  if (other >= 0) {
    uint32_t oldWs = players[other].wsId;
    if (players[other].gameId >= 0)
      releaseGame(players[other].gameId, other, true);
    players[other].clear();
    slots.push(other);
    ws.close(oldWs);
  }

  // Ensure score entry exists for this player
  scoreStorage.createEntry(players[slot].ip);

  JsonDocument doc;
  doc["init"] = 1;
  doc["id"] = client->id();
  doc["ip"] = players[slot].ip;
  doc["slot"] = slot;
  sendJson(client->id(), doc);
  broadcastPlayers();

  Serial.printf("join slot=%d ws=%u ip=%s free=%d heap=%u",
                slot, client->id(), players[slot].ip,
                slots.available(), ESP.getFreeHeap());
  if (USE_PSRAM && psramAvailable) {
    Serial.printf(" PSRAM=%u", ESP.getPsramSize());
  }
  Serial.println()
}

static void handleDisconnect(AsyncWebSocketClient *client) {
  int slot = findSlotByWs(client->id());
  if (slot < 0) return;

  // Release any pending requests
  for (int i = pendingRequestCount - 1; i >= 0; i--) {
    if (pendingRequests[i].requesterSlot == slot) {
      // Notify requester that their request was cancelled
      JsonDocument out;
      out["request_canceled"] = 1;
      out["eror"] = "Request cancelled - you left";
      sendJson(pendingRequests[i].requesterWsId, out);
      pendingRequestCount--;
      memmove(&pendingRequests[i], &pendingRequests[i + 1],
              (pendingRequestCount - i) * sizeof(PendingRequest));
    }
  }

  if (players[slot].gameId >= 0)
    releaseGame(players[slot].gameId, slot, true);

  players[slot].clear();
  slots.push(slot);
  broadcastPlayers();

  Serial.printf("leave slot=%d ws=%u free=%d\n",
                slot, client->id(), slots.available());
}

static void handleData(AsyncWebSocketClient *client, uint8_t *data, size_t len) {
  int slot = findSlotByWs(client->id());
  if (slot < 0) return;

  JsonDocument doc;
  if (deserializeJson(doc, data, len)) return;

  // Set display name
  if (doc["name"].is<const char *>()) {
    const char *n = doc["name"];
    if (strlen(n) == 0 || strlen(n) >= NAME_LEN) {
      sendError(client->id(), "Name not acceptable");
      return;
    }
    if (doc["ip"].is<const char *>() &&
        strcmp(doc["ip"], players[slot].ip) != 0) {
      return;
    }
    players[slot].setName(n);
    broadcastPlayers();
    return;
  }

  // Challenge another player by IP
  if (doc["request"].is<const char *>()) {
    const char *targetIp = doc["request"];
    int target = findSlotByIp(targetIp);

    // Check if this player already has a pending request
    bool hasPending = false;
    for (int i = 0; i < pendingRequestCount; i++) {
      if (pendingRequests[i].requesterSlot == slot) {
        hasPending = true;
        break;
      }
    }

    if (hasPending) {
      sendError(client->id(), "You already have a pending request");
      return;
    }

    if (target < 0 || target == slot) {
      sendError(client->id(), "Player not found");
      return;
    }
    if (players[slot].gameId >= 0 || players[target].gameId >= 0) {
      sendError(client->id(), "Player is busy");
      return;
    }

    // Add pending request
    if (pendingRequestCount < MAX_PLAYERS) {
      pendingRequests[pendingRequestCount].slot = target;
      pendingRequests[pendingRequestCount].requesterSlot = slot;
      pendingRequests[pendingRequestCount].requesterIpSlot = -1;
      pendingRequests[pendingRequestCount].requesterWsId = client->id();
      strncpy(pendingRequests[pendingRequestCount].requesterName,
              players[slot].name, NAME_LEN - 1);
      pendingRequests[pendingRequestCount].requesterName[NAME_LEN - 1] = '\0';
      strncpy(pendingRequests[pendingRequestCount].requesterIp,
              players[slot].ip, IP_LEN - 1);
      pendingRequests[pendingRequestCount].requesterIp[IP_LEN - 1] = '\0';
      pendingRequests[pendingRequestCount].very = doc["very"];
      pendingRequestCount++;
    }

    JsonDocument out;
    out["request"] = slot;
    out["requester_ip"] = players[slot].ip;
    out["requester_name"] = players[slot].name;
    out["very"] = doc["very"];
    sendJson(players[target].wsId, out);
    return;
  }

  // Accept / decline
  if (doc["decision"].is<int>()) {
    int decision = doc["decision"];
    int requester = doc["player"] | -1;

    if (decision == 121) {
      if (requester >= 0 && requester < MAX_PLAYERS && players[requester].alive) {
        JsonDocument out;
        out["decision"] = -1;
        out["id"] = requester;
        sendJson(players[requester].wsId, out);
      }
      // Remove pending request
      for (int i = 0; i < pendingRequestCount; i++) {
        if (pendingRequests[i].slot == slot) {
          pendingRequestCount--;
          memmove(&pendingRequests[i], &pendingRequests[i + 1],
                  (pendingRequestCount - i) * sizeof(PendingRequest));
          break;
        }
      }
      return;
    }

    if (decision == 122) {
      if (requester < 0 || requester >= MAX_PLAYERS || !players[requester].alive) {
        sendError(client->id(), "Player not found");
        return;
      }
      if (players[slot].gameId >= 0 || players[requester].gameId >= 0) {
        sendError(client->id(), "Player is busy");
        return;
      }

      // Remove pending request
      for (int i = 0; i < pendingRequestCount; i++) {
        if (pendingRequests[i].slot == slot) {
          pendingRequestCount--;
          memmove(&pendingRequests[i], &pendingRequests[i + 1],
                  (pendingRequestCount - i) * sizeof(PendingRequest));
          break;
        }
      }

      int gid = allocGame();
      if (gid < 0) {
        sendError(client->id(), "No free game slots");
        return;
      }

      // Requester plays X (starts), accepter plays O
      Game &g = games[gid];
      g.xSlot = requester;
      g.oSlot = slot;
      g.xWs = players[requester].wsId;
      g.oWs = players[slot].wsId;
      players[requester].gameId = gid;
      players[slot].gameId = gid;

      auto sendAccept = [&](uint32_t toWs, int myCond, const char *oppIp) {
        JsonDocument out;
        out["decision"] = 1;
        out["game"] = gid;
        out["id"] = g.xWs;
        out["oppenent"] = g.oWs;
        out["oppenent_ip"] = oppIp;
        out["cond"] = myCond;
        out["very"] = doc["very"];
        sendJson(toWs, out);
      };
      sendAccept(g.xWs, 1, players[slot].ip);
      sendAccept(g.oWs, 0, players[requester].ip);
      return;
    }
  }

  // Board move
  int gid = players[slot].gameId;
  if (gid < 0 || gid >= MAX_GAMES || !games[gid].active()) {
    sendError(client->id(), "You cannot play without an oppenent");
    return;
  }

  Game &g = games[gid];
  int turn = doc["turn"].is<int>() ? doc["turn"].as<int>() : atoi(doc["turn"] | "");
  int cell = doc["cell"].is<int>() ? doc["cell"].as<int>() : atoi(doc["cell"] | "");
  if (turn < 1 || cell < 1 || cell > 9) {
    sendError(client->id(), "Invalid move");
    return;
  }

  // Enforce turn ownership: odd turns = X, even = O
  bool isX = (slot == g.xSlot);
  bool isO = (slot == g.oSlot);
  if (!isX && !isO) {
    sendError(client->id(), "Not in this game");
    return;
  }
  if ((turn % 2 == 1 && !isX) || (turn % 2 == 0 && !isO)) {
    JsonDocument out;
    out["play"] = 0;
    out["cell"] = 0;
    sendJson(client->id(), out);
    return;
  }

  g.turn = turn;
  g.cell = cell;
  bool ok = g.place();

  JsonDocument out;
  if (!ok) {
    out["play"] = 0;
    out["cell"] = 0;
    out["turn"] = turn;
    out["won"] = "C";
    sendJson(g.xWs, out);
    sendJson(g.oWs, out);
    return;
  }

  char win = g.winner();
  out["cell"] = cell;
  out["play"] = 1;
  out["turn"] = turn;
  out["won"] = String(win);
  sendJson(g.xWs, out);
  sendJson(g.oWs, out);

  if (win == 'X' || win == 'O' || win == 'D') {
    applyScore(g, win);
    releaseGame(gid, -1, false);
    broadcastPlayers();
  }
}

static void onWsEvent(AsyncWebSocket *server, AsyncWebSocketClient *client,
                      AwsEventType type, void *arg, uint8_t *data, size_t len) {
  switch (type) {
    case WS_EVT_CONNECT:
      handleConnect(client);
      break;
    case WS_EVT_DISCONNECT:
      handleDisconnect(client);
      break;
    case WS_EVT_DATA: {
      AwsFrameInfo *info = (AwsFrameInfo *)arg;
      if (info->final && info->index == 0 && info->opcode == WS_TEXT)
        handleData(client, data, len);
      break;
    }
    default:
      break;
  }
}

void setup() {
  Serial.begin(115200);
  delay(200);

  for (int i = 0; i < MAX_PLAYERS; i++) players[i].clear();
  for (int i = 0; i < MAX_GAMES; i++) games[i].clear();
  slots.init();
  scoreStorage.init();

  WiFi.mode(WIFI_STA);
  WiFi.setSleep(false);

#ifdef CONFIG_IDF_TARGET_ESP32S2
  // Enable PSRAM for ESP32-S2
  if (psramInit()) {
    psramAvailable = true;
    psramSize = ESP.getPsramSize();
    Serial.printf("PSRAM initialized: %d bytes available\n", psramSize);
  } else {
    Serial.println("PSRAM not available - using internal RAM");
  }
#endif

  WiFi.begin(WIFI_SSID, WIFI_PASS);
  Serial.printf("Connecting to %s", WIFI_SSID);
  while (WiFi.status() != WL_CONNECTED) {
    delay(500);
    Serial.print('.');
  }
  Serial.printf("\nIP: %s\n", WiFi.localIP().toString().c_str());

  if (!MDNS.begin(MDNS_HOSTNAME)) {
    Serial.println("mDNS failed");
  } else {
    Serial.printf("Open http://%s.local/\n", MDNS_HOSTNAME);
  }

  // Never format-on-fail — that wipes uploadfs data
  if (!LittleFS.begin(false)) {
    Serial.println("LittleFS mount failed — run: pio run -t uploadfs");
    return;
  }

  auto sendFile = [](AsyncWebServerRequest *req, const char *path, const char *type) {
    File file = LittleFS.open(path, "r");
    if (!file || file.isDirectory()) {
      Serial.printf("Missing file: %s\n", path);
      req->send(404, "text/plain", "File not found — run pio run -t uploadfs");
      return;
    }
    req->send(file, String(path), type, false);
  };

  server.on("/", HTTP_GET, [sendFile](AsyncWebServerRequest *req) {
    sendFile(req, "/index.html", "text/html");
  });
  server.on("/index.html", HTTP_GET, [sendFile](AsyncWebServerRequest *req) {
    sendFile(req, "/index.html", "text/html");
  });
  server.on("/style.css", HTTP_GET, [sendFile](AsyncWebServerRequest *req) {
    sendFile(req, "/style.css", "text/css");
  });
  server.on("/script.js", HTTP_GET, [sendFile](AsyncWebServerRequest *req) {
    sendFile(req, "/script.js", "application/javascript");
  });
  server.on("/back.jpg", HTTP_GET, [sendFile](AsyncWebServerRequest *req) {
    sendFile(req, "/back.jpg", "image/jpeg");
  });
  server.on("/animation.gif", HTTP_GET, [sendFile](AsyncWebServerRequest *req) {
    sendFile(req, "/animation.gif", "image/gif");
  });

  ws.onEvent(onWsEvent);
  server.addHandler(&ws);
  server.begin();

  Serial.printf("FS files:");
  File root = LittleFS.open("/");
  File f = root.openNextFile();
  while (f) {
    Serial.printf(" %s", f.name());
    f = root.openNextFile();
  }
  Serial.println();
  Serial.printf("Ready | players=%d games=%d heap=%u",
                MAX_PLAYERS, MAX_GAMES, ESP.getFreeHeap());
  if (USE_PSRAM && psramAvailable) {
    Serial.printf(" PSRAM=%u", ESP.getPsramSize());
  }
  Serial.println();
}

void loop() {
  ws.cleanupClients(MAX_PLAYERS);
  delay(20);
}
