// Bionic Runner: <localbase> のあるページだけに読み込む。近くの端末とテザリングだけでやり取りする window.localbase
//   localbase.send("名前", データ)   送る (データは JSON にして送る)
//   localbase.on("名前", 関数)       受け取ったときに 関数(データ, 送った相手の番号) を呼ぶ
//   localbase.onPeer(関数)           相手がつながった・切れたときに 関数({id, joined, count}) を呼ぶ
// 合言葉はアプリが持っていて、ページには渡さない (pass: input のときは、ページの入力欄からアプリへ渡す)。
(function () {
  "use strict";
  var conf = window.__brLocalConf || { mode: "off", notes: [] };
  var bridge = window.BRLOCAL || null;
  var handlers = {};
  var peerHandlers = [];
  var state = { id: null, count: 0 };

  function warn(m) { try { console.warn("[localbase] " + m); } catch (e) {} }
  function log(m) { try { console.log("[localbase] " + m); } catch (e) {} }

  function safeCall(f, args) {
    try { f.apply(null, args); } catch (e) { try { console.error(e); } catch (x) {} }
  }

  var api = {
    /** 送る。送った相手の数を返す (まだ誰もつながっていなければ 0) */
    send: function (name, data) {
      if (typeof name !== "string" || !name) throw new TypeError("localbase.send: 名前は文字列で書いてください");
      var json = JSON.stringify(data === undefined ? null : data);
      if (!bridge) { warn("通信していません (pass がありません)"); return 0; }
      return bridge.send(conf.key, name, json);
    },
    /** その名前のデータを受け取ったときに呼ぶ関数を登録する */
    on: function (name, fn) {
      if (typeof fn !== "function") throw new TypeError("localbase.on: 関数を渡してください");
      (handlers[name] = handlers[name] || []).push(fn);
    },
    /** 相手がつながった・切れたときに呼ぶ関数を登録する */
    onPeer: function (fn) {
      if (typeof fn !== "function") throw new TypeError("localbase.onPeer: 関数を渡してください");
      peerHandlers.push(fn);
    },
    /** 今つながっている相手の数 */
    get peers() { return state.count; },
    /** 自分の番号 (通信を始めるまでは null) */
    get id() { return state.id; }
  };
  Object.freeze(api);
  Object.defineProperty(window, "localbase", { value: api, writable: false, configurable: false });

  // アプリから呼ばれるもの
  window.__brLocal = {
    _recv: function (name, json, from) {
      var data;
      try { data = JSON.parse(json); } catch (e) { warn("JSON ではないデータを捨てました (" + name + ")"); return; }
      var list = handlers[name] || [];
      for (var i = 0; i < list.length; i++) safeCall(list[i], [data, from]);
    },
    _peer: function (id, joined, count) {
      state.count = count;
      for (var i = 0; i < peerHandlers.length; i++) safeCall(peerHandlers[i], [{ id: id, joined: joined, count: count }]);
    },
    _ready: function (id) { state.id = id; log("近くの端末を探しています (自分の番号 " + id + ")"); },
    _log: function (m) { log(m); }
  };

  for (var n = 0; n < (conf.notes || []).length; n++) warn(conf.notes[n]);
  if (conf.mode === "off" || !bridge) { warn("pass が無いので通信しません"); return; }

  // 合言葉が決まっているとき: ページの中のスクリプトが on・onPeer を登録し終えてから (DOMContentLoaded) 通信を始める
  var ready = function () { setTimeout(function () { bridge.ready(conf.key); }, 0); };
  if (document.readyState === "loading") document.addEventListener("DOMContentLoaded", ready); else ready();

  // pass: input — ページを開いたときに合言葉の入力欄を出す (入れたものは保存しない)
  if (conf.mode === "input") {
    var show = function () {
      var box = document.createElement("div");
      box.setAttribute("style", "position:fixed;left:0;right:0;top:0;z-index:2147483647;padding:12px;"
        + "background:rgba(15,23,42,.96);color:#fff;font:15px/1.4 sans-serif;display:flex;gap:8px;align-items:center;"
        + "box-shadow:0 2px 8px rgba(0,0,0,.4)");
      var label = document.createElement("span");
      label.textContent = "合言葉";
      var input = document.createElement("input");
      input.type = "password";
      input.autocomplete = "off";
      input.setAttribute("style", "flex:1;min-width:0;font:inherit;padding:8px;border-radius:6px;border:1px solid #475569;"
        + "background:#0f172a;color:#fff");
      var ok = document.createElement("button");
      ok.textContent = "つなぐ";
      ok.setAttribute("style", "font:inherit;padding:8px 14px;border-radius:6px;border:0;background:#2563eb;color:#fff");
      var go = function () {
        var v = input.value.trim();
        input.value = "";
        if (!v) { input.focus(); return; }
        if (bridge.start(conf.key, v)) box.remove();
      };
      ok.onclick = go;
      input.onkeydown = function (e) { if (e.key === "Enter") { e.preventDefault(); go(); } };
      box.appendChild(label);
      box.appendChild(input);
      box.appendChild(ok);
      (document.body || document.documentElement).appendChild(box);
      input.focus();
    };
    if (document.body) show(); else document.addEventListener("DOMContentLoaded", show);
  }
})();
