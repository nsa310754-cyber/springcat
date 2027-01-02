/*
 * FApp の部品 (Bionic Runner が、FApp の HTML の頭に自動で入れる)。デスクトップに頼みごとをする:
 *   fapp.onMenu(action => ...)       メニューバーの項目 (Info.json の menus) が押されたとき
 *   fapp.setTitle("題名")            窓の題名
 *   await fapp.alert("文")           知らせ (Mac 風のシート)
 *   await fapp.confirm("文")         true / false
 *   await fapp.prompt("文", "初め")  入力された文 (やめたら null)
 *   fapp.toast("文")                 短い知らせ
 *   await fapp.saveFile("名前.txt", 文)   → {ok, name}   (保存する場所は使う人が選ぶ)
 *   await fapp.openFile()                 → {ok, name, text}
 *   fapp.quit()                      窓を閉じる
 * 保存は localStorage が使える (FApp ごとに分かれていて、閉じても残る)。インターネットにはつながらない。
 */
(function () {
  "use strict";
  var SHELL = "https://shell.fapp.local";
  var seq = 0, waits = {}, menuFns = [];
  function call(t, data) {
    return new Promise(function (res) {
      var id = ++seq;
      waits[id] = res;
      var m = { fapp: t, id: id };
      for (var k in data) m[k] = data[k];
      parent.postMessage(m, SHELL);
    });
  }
  window.addEventListener("message", function (e) {
    if (e.origin !== SHELL || e.source !== parent) return;
    var m = e.data || {};
    if (m.fapp === "reply" && waits[m.id]) { waits[m.id](m.value); delete waits[m.id]; }
    else if (m.fapp === "menu") {
      menuFns.forEach(function (f) { try { f(m.action); } catch (x) { console.error(x); } });
      document.dispatchEvent(new CustomEvent("fappmenu", { detail: m.action }));
    }
  });
  window.fapp = {
    version: "fapp-1",
    onMenu: function (f) { if (typeof f === "function") menuFns.push(f); },
    setTitle: function (t) { return call("title", { text: String(t) }); },
    alert: function (t) { return call("alert", { text: String(t) }); },
    confirm: function (t) { return call("confirm", { text: String(t) }); },
    prompt: function (t, v) { return call("prompt", { text: String(t), value: v == null ? "" : String(v) }); },
    toast: function (t) { return call("toast", { text: String(t) }); },
    saveFile: function (name, text) { return call("save", { name: String(name), text: String(text) }); },
    openFile: function () { return call("open", {}); },
    quit: function () { return call("quit", {}); }
  };
})();
