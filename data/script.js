(function () {
  var turn = 1;
  var playerId = -1;
  var playerIp = "";
  var opponentId = -1;
  var opponentIp = "";
  var cond = 1;
  var very = 0;
  var mVery = 0;
  var gameId = -1;
  var socket = null;
  var inGame = false;
  var myName = "";

  var statusEl = document.getElementById("status");
  var listEl = document.getElementById("playersList");
  var cells = document.querySelectorAll(".cell");

  function setStatus(text) {
    statusEl.textContent = text;
  }

  function hideModals() {
    document.querySelectorAll(".modal-overlay").forEach(function (m) {
      m.classList.add("hidden");
    });
  }

  function showModal(id) {
    hideModals();
    document.getElementById(id).classList.remove("hidden");
  }

  function resetBoard() {
    turn = 1;
    gameId = -1;
    inGame = false;
    cells.forEach(function (c) {
      c.textContent = "";
      c.classList.remove("x", "o");
      c.disabled = false;
    });
  }

  function markCell(cellId) {
    var el = document.querySelector('.cell[data-cell="' + cellId + '"]');
    if (!el || el.textContent) return;
    var mark = turn % 2 === 1 ? "X" : "O";
    el.textContent = mark;
    el.classList.add(mark.toLowerCase());
    turn += 1;
  }

  function requestPlay(ip) {
    if (!socket || socket.readyState !== 1) return;
    if (!ip || ip === playerIp) return;
    if (inGame) return;
    very = Math.floor(Math.random() * 100) + 1;
    opponentIp = ip;
    socket.send(JSON.stringify({ request: ip, very: very }));
    showModal("modalWait");
  }

  function createName() {
    var name = document.getElementById("username").value.trim();
    if (!name) {
      alert("Enter a username");
      return;
    }
    if (name.length >= 24) {
      alert("Name too long (max 23)");
      return;
    }
    if (!socket || socket.readyState !== 1) return;
    myName = name;
    socket.send(JSON.stringify({ name: name, ip: playerIp }));
    setStatus("Playing as " + name);
  }

  function sendMove(cell) {
    if (!inGame) return;
    if (turn % 2 !== cond) return;
    if (!socket || socket.readyState !== 1) return;
    socket.send(JSON.stringify({
      player: playerId,
      oppenent: opponentId,
      game: gameId,
      turn: turn,
      cell: parseInt(cell, 10)
    }));
  }

  function rankClass(i) {
    if (i === 0) return "rank-1";
    if (i === 1) return "rank-2";
    if (i === 2) return "rank-3";
    return "rank-rest";
  }

  function rankLabel(i) {
    if (i === 0) return "1st";
    if (i === 1) return "2nd";
    if (i === 2) return "3rd";
    return (i + 1) + "th";
  }

  function renderPlayers(data) {
    if (!Array.isArray(data)) return;
    data.sort(function (a, b) { return (b.score || 0) - (a.score || 0); });
    listEl.innerHTML = "";

    data.forEach(function (p, i) {
      var me = p.ip === playerIp;
      var row = document.createElement("div");
      row.className = "player-item " + rankClass(i);

      var badge = document.createElement("div");
      badge.className = "rank-badge";
      badge.textContent = rankLabel(i);

      var meta = document.createElement("div");
      meta.className = "player-meta";

      var nameEl = document.createElement("div");
      nameEl.className = "name";
      nameEl.textContent = p.name ? p.name : ("Player " + p.user_id);

      var stats = document.createElement("div");
      stats.className = "stats";
      stats.innerHTML =
        '<span class="pts">' + (p.score || 0) + " pts</span>" +
        " · W " + (p.wins || 0) +
        " · L " + (p.losses || 0) +
        " · D " + (p.draws || 0);

      meta.appendChild(nameEl);
      meta.appendChild(stats);

      var btn = document.createElement("button");
      btn.type = "button";
      btn.className = "play-btn" + (me ? " me" : "");
      btn.textContent = me ? "You" : "Play";
      btn.disabled = me || inGame;
      if (!me) {
        btn.addEventListener("click", function () {
          requestPlay(p.ip);
        });
      }

      row.appendChild(badge);
      row.appendChild(meta);
      row.appendChild(btn);
      listEl.appendChild(row);

      if (me && myName) {
        setStatus(
          myName + " · " + (p.score || 0) + " pts · #" +
          rankLabel(i) + (inGame ? " · in game" : "")
        );
      }
    });
  }

  function processMessage(event) {
    var obj;
    try {
      obj = JSON.parse(event.data);
    } catch (e) {
      return;
    }

    if (!obj.not_list && Array.isArray(obj)) {
      renderPlayers(obj);
      return;
    }

    // Handle "Opponent left the game" error
    if (obj.ended) {
      hideModals();
      resetBoard();
      if (obj.eror) {
        showModal("modalOpponentLeft");
      }
      setStatus(myName ? ("Playing as " + myName) : "Opponent left");
      return;
    }

    // Handle request cancellation when requester leaves
    if (obj.request_canceled) {
      hideModals();
      setStatus("Request cancelled - you left");
      return;
    }

    if (obj.request != null) {
      opponentId = obj.request;
      opponentIp = obj.requester_ip || "";
      mVery = obj.very;
      document.getElementById("requestUsername").textContent =
        obj.requester_name || ("Player " + opponentId);
      showModal("modalJoin");
      return;
    }

    if (obj.decision != null && obj.decision < 0) {
      hideModals();
      setStatus("Challenge declined");
      return;
    }

    if (obj.init) {
      playerId = obj.id;
      playerIp = obj.ip;
      setStatus("Connected · id " + playerId);
    }

    if (obj.decision > 0) {
      hideModals();
      if (obj.oppenent_ip) opponentIp = obj.oppenent_ip;
      if (obj.game != null) gameId = obj.game;

      cond = (obj.cond === 1) ? 1 : 0;
      if (cond === 1) {
        playerId = obj.id;
        opponentId = obj.oppenent;
      } else {
        playerId = obj.oppenent;
        opponentId = obj.id;
      }
      inGame = true;
      turn = 1;
      cells.forEach(function (c) {
        c.textContent = "";
        c.classList.remove("x", "o");
      });
      setStatus(cond === 1 ? "Your turn (X)" : "Opponent turn (X)");
      return;
    }

    if (obj.eror) {
      alert(obj.eror);
      return;
    }

    if (obj.play === 0) {
      setStatus("Invalid move");
      return;
    }

    if (obj.cell) {
      markCell(obj.cell);
      if (inGame && obj.won === "C") {
        setStatus(turn % 2 === cond ? "Your turn" : "Opponent turn");
      }
    }

    if (obj.won === "D") {
      showModal("modalDraw");
      resetBoard();
    } else if (obj.won === "X") {
      showModal(cond === 1 ? "modalWin" : "modalLose");
      resetBoard();
    } else if (obj.won === "O") {
      showModal(cond === 0 ? "modalWin" : "modalLose");
      resetBoard();
    }
  }

  function connect() {
    socket = new WebSocket("ws://" + location.hostname + "/ws");
    socket.onopen = function () { setStatus("Connected"); };
    socket.onclose = function () {
      setStatus("Disconnected · retrying...");
      inGame = false;
      setTimeout(connect, 1500);
    };
    socket.onerror = function () { setStatus("Connection error"); };
    socket.onmessage = processMessage;
  }

  document.getElementById("createBtn").addEventListener("click", createName);
  document.getElementById("username").addEventListener("keydown", function (e) {
    if (e.key === "Enter") createName();
  });
  document.getElementById("acceptBtn").addEventListener("click", function () {
    hideModals();
    socket.send(JSON.stringify({ player: opponentId, very: mVery, decision: 122 }));
  });
  document.getElementById("declineBtn").addEventListener("click", function () {
    hideModals();
    opponentIp = "";
    socket.send(JSON.stringify({ player: opponentId, very: mVery, decision: 121 }));
  });
  document.querySelectorAll(".againBtn").forEach(function (btn) {
    btn.addEventListener("click", function () {
      hideModals();
      if (opponentIp) requestPlay(opponentIp);
    });
  });
  document.querySelectorAll(".closeBtn").forEach(function (btn) {
    btn.addEventListener("click", hideModals);
  });
  cells.forEach(function (cell) {
    cell.addEventListener("click", function () {
      sendMove(cell.getAttribute("data-cell"));
    });
  });

  hideModals();
  connect();
})();
