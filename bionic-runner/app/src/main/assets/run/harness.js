/*
 * Bionic Runner: HTML / JavaScript / TypeScript を動かすページに最初に読み込ませる補助スクリプト。
 *
 * アプリ側 (Java) が window.BR という窓口を用意する:
 *   BR.kind()   "html" / "js" / "ts" / "jsx"、拡張 (とても大きな数。bignum.js) は "bhtml" / "bjs" / "bjsx"
 *   BR.mode()   "run" (実行モード: 出力を文字で返して終わる) / "game" (ゲームモード: 画面で動かす)
 *   BR.source() 実行するファイルの中身      BR.name() ファイル名
 *   BR.out(s) / BR.err(s) 出力を渡す        BR.exit(code) 終わったことを知らせる
 *
 * ここで行うこと:
 *   - console.log などの出力と、print(...) を BR へ渡す
 *   - エラーをつかまえる。実行モードでは文字で報告して終了、ゲームモードでは画面にエラーと
 *     コードを表示する
 *   - 実行モードでは、タイマーなどの「まだ終わっていない処理」が無くなったら exit 0 で終わる
 *   - ゲームモードでは、画面上のボタンからのキー入力をページへ届ける
 */
(function () {
  'use strict';
  var B = window.BR || {
    kind: function () { return 'html'; }, mode: function () { return 'game'; },
    source: function () { return ''; }, name: function () { return ''; },
    out: function () {}, err: function () {}, exit: function () {}
  };
  var kind = B.kind(), mode = B.mode();
  var exited = false;

  // ---------------------------------------------------------------- localStorage のキーの記録
  // ファイルから開いたページは、みんな同じ localStorage を使う。どのゲームのキーかを後で分けられるように、
  // このページが書いた・消したキーの名前だけを BR.storageKeys へ知らせる (値は知らせない)。
  var storeCheck = function () {};
  (function () {
    var ls;
    try { ls = window.localStorage; } catch (e) { return; }
    if (!ls || typeof B.storageKeys !== 'function') return;
    function snap() {
      var o = {};
      try { for (var i = 0; i < ls.length; i++) { var k = ls.key(i); o[k] = ls.getItem(k); } } catch (e) {}
      return o;
    }
    var base = snap(), touched = {}, sent = '';
    storeCheck = function () {
      var now = snap(), k;
      for (k in now) if (!Object.prototype.hasOwnProperty.call(base, k) || base[k] !== now[k]) touched[k] = 1;
      for (k in base) if (!Object.prototype.hasOwnProperty.call(now, k)) touched[k] = 1;
      base = now;
      var list = Object.keys(touched).sort(), s = JSON.stringify(list);
      if (list.length && s !== sent) { sent = s; try { B.storageKeys(s); } catch (e) {} }
    };
    var P = window.Storage && Storage.prototype, later = null, st = window.setTimeout; // 実行モードの数えに入れない
    function soon() { if (!later) later = st(function () { later = null; storeCheck(); }, 300); }
    if (P) ['setItem', 'removeItem', 'clear'].forEach(function (m) {
      var f = P[m];
      if (typeof f !== 'function') return;
      P[m] = function () {
        if (this === ls && m !== 'clear' && arguments.length) touched[String(arguments[0])] = 1;
        var r = f.apply(this, arguments);
        if (this === ls) soon();
        return r;
      };
    });
    setInterval(storeCheck, 2000);
    window.addEventListener('pagehide', storeCheck);
    document.addEventListener('visibilitychange', storeCheck);
  })();

  // ---------------------------------------------------------------- 出力

  function show(v, depth) {
    if (typeof v === 'string') return depth ? JSON.stringify(v) : v;
    if (window.__bn && v instanceof window.__bn.Big) return String(v); // 拡張の大きな数
    if (v === undefined) return 'undefined';
    if (v === null) return 'null';
    if (typeof v === 'function') return '[Function' + (v.name ? ': ' + v.name : '') + ']';
    if (v instanceof Error) return v.stack || (v.name + ': ' + v.message);
    if (typeof v === 'object') {
      try {
        var seen = [];
        return JSON.stringify(v, function (k, x) {
          if (typeof x === 'object' && x !== null) {
            if (seen.indexOf(x) >= 0) return '[Circular]';
            seen.push(x);
          }
          if (typeof x === 'bigint') return String(x) + 'n';
          if (typeof x === 'function') return '[Function]';
          return x;
        });
      } catch (e) { return String(v); }
    }
    return String(v);
  }

  function join(args) {
    return Array.prototype.map.call(args, function (a) { return show(a, 0); }).join(' ');
  }

  ['log', 'info', 'debug', 'warn', 'error'].forEach(function (k) {
    var orig = console[k];
    console[k] = function () {
      if (!exited) (k === 'warn' || k === 'error' ? B.err : B.out).call(B, join(arguments) + '\n');
      if (orig) orig.apply(console, arguments);
    };
  });
  // print(a) で出力できるようにする (ブラウザ本来の print は「印刷」で、ここでは意味が無い)
  window.print = function () { console.log.apply(console, arguments); };
  if (mode === 'run') {
    window.alert = function (s) { console.log(s); };
    window.confirm = function () { return true; };
    window.prompt = function () { return ''; };
  }

  // -------------------------------------------------------------- エラー

  function escapeHtml(s) {
    return String(s).replace(/&/g, '&amp;').replace(/</g, '&lt;').replace(/>/g, '&gt;');
  }

  /** ゲームモード: 画面いっぱいにエラーとコードを表示する。line は 1 から数えた行 (分からなければ 0) */
  function showOverlay(title, line) {
    var old = document.getElementById('__br_error');
    if (old) old.remove();
    var box = document.createElement('div');
    box.id = '__br_error';
    box.style.cssText = 'position:fixed;left:0;top:0;right:0;bottom:0;z-index:2147483647;'
      + 'background:#1a0b10;color:#e5e7eb;font:13px/1.45 monospace;overflow:auto;'
      + '-webkit-user-select:text;user-select:text;touch-action:auto';
    var html = '<div style="position:sticky;top:0;background:#b91c1c;color:#fff;padding:10px 12px;'
      + 'font-weight:bold;white-space:pre-wrap">⚠ ' + escapeHtml(title) + '</div>'
      + '<div style="padding:8px 0;white-space:pre">';
    var lines = String(B.source()).split('\n');
    for (var i = 0; i < lines.length; i++) {
      var hit = i + 1 === line;
      html += '<div' + (hit ? ' id="__br_error_line" style="background:#7f1d1d;color:#fff"' : '') + '>'
        + '<span style="display:inline-block;width:4em;text-align:right;color:'
        + (hit ? '#fecaca' : '#6b7280') + ';padding-right:1em">' + (i + 1) + '</span>'
        + escapeHtml(lines[i]) + ' </div>';
    }
    box.innerHTML = html + '</div>';
    (document.body || document.documentElement).appendChild(box);
    var at = document.getElementById('__br_error_line');
    if (at) at.scrollIntoView({ block: 'center' });
  }

  function fail(message, line) {
    var where = line > 0 ? ' (' + line + ' 行目)' : '';
    if (mode === 'game') {
      if (!exited) B.err(message + where + '\n');
      if (document.body) showOverlay(message + where, line);
      else document.addEventListener('DOMContentLoaded', function () { showOverlay(message + where, line); });
      return;
    }
    if (exited) return;
    B.err(message + where + '\n');
    exit(1);
  }

  window.addEventListener('error', function (e) {
    if (e.message === undefined) return; // 画像などの読み込み失敗。プログラムの誤りではない
    var m = e.error && e.error.name ? e.error.name + ': ' + e.error.message : e.message;
    // コードを差し込んで実行しているという、利用者には関係の無い前置きを取り除く
    m = String(m).replace(/Failed to execute 'appendChild' on 'Node': /, '').replace(/^Uncaught /, '');
    fail(m, userLine(e.lineno));
  });
  window.addEventListener('unhandledrejection', function (e) {
    var r = e.reason;
    fail(r instanceof Error ? r.name + ': ' + r.message : 'Unhandled rejection: ' + show(r, 0), 0);
  });

  /** ブラウザが報告した行を、利用者のファイルの行に直す (前置きを足して実行したぶんを引く) */
  var lineMap = null; // TypeScript: 変換後の行 → 元の行
  function userLine(n) {
    if (!n) return 0;
    // 拡張 HTML: スクリプトを書き換えて別の場所で動かしているので、行は分からない
    if (kind === 'bhtml') return 0;
    if (lineMap) return lineMap[n] || 0;
    return n;
  }

  /**
   * TypeScript の変換器が出す対応表 (ソースマップ) から、「変換後の何行目が元の何行目か」を作る。
   * 変換器は文を 1 行ずつに並べ直すので、これが無いとエラーの行がずれる。
   */
  function buildLineMap(mapText) {
    var B64 = 'ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/';
    var map = {}, srcLine = 0;
    var lines = JSON.parse(mapText).mappings.split(';');
    for (var i = 0; i < lines.length; i++) {
      var segs = lines[i].split(',');
      for (var j = 0; j < segs.length; j++) {
        var vals = [], v = 0, shift = 0;
        for (var k = 0; k < segs[j].length; k++) {
          var d = B64.indexOf(segs[j].charAt(k));
          v |= (d & 31) << shift;
          if (d & 32) { shift += 5; continue; }
          vals.push(v & 1 ? -(v >> 1) : v >> 1);
          v = 0;
          shift = 0;
        }
        if (vals.length >= 4) {
          srcLine += vals[2];
          if (!map[i + 1]) map[i + 1] = srcLine + 1; // その行で最初に出てくる対応を使う
        }
      }
    }
    return map;
  }

  // ------------------------------------------------- 実行モード: 終わりの判定

  var timers = {}, timerCount = 0, busy = 0, started = false;
  var realSetTimeout = window.setTimeout, realClearTimeout = window.clearTimeout;
  var realSetInterval = window.setInterval, realClearInterval = window.clearInterval;

  function exit(code) {
    if (exited) return;
    exited = true;
    storeCheck();
    B.exit(code);
  }

  function settle() {
    if (exited || !started || mode !== 'run') return;
    // タイマーも通信も残っていなければ終わり。Promise の続きが走れるよう、少し間を置いて確かめる
    realSetTimeout(function () {
      if (timerCount === 0 && busy === 0) realSetTimeout(function () {
        if (timerCount === 0 && busy === 0) exit(0);
      }, 20);
    }, 20);
  }

  if (mode === 'run') {
    window.setTimeout = function (fn, ms) {
      var args = Array.prototype.slice.call(arguments, 2);
      var id = realSetTimeout(function () {
        if (timers[id]) { delete timers[id]; timerCount--; }
        try { if (typeof fn === 'function') fn.apply(null, args); } finally { settle(); }
      }, ms);
      timers[id] = 1;
      timerCount++;
      return id;
    };
    window.clearTimeout = function (id) {
      if (timers[id]) { delete timers[id]; timerCount--; settle(); }
      realClearTimeout(id);
    };
    window.setInterval = function () {
      var id = realSetInterval.apply(window, arguments);
      timers[id] = 1;
      timerCount++;
      return id;
    };
    window.clearInterval = function (id) {
      if (timers[id]) { delete timers[id]; timerCount--; settle(); }
      realClearInterval(id);
    };
    if (window.fetch) {
      var realFetch = window.fetch;
      window.fetch = function () {
        busy++;
        var done = function () { busy--; settle(); };
        var p = realFetch.apply(window, arguments);
        p.then(done, done);
        return p;
      };
    }
    // process.exit(n) で終われるようにする (Node.js 向けに書かれたコードへの配慮)
    window.process = window.process || {
      argv: ['node', B.name()], env: {}, platform: 'android',
      exit: function (c) { exit(c === undefined ? 0 : c | 0); },
      stdout: { write: function (s) { if (!exited) B.out(String(s)); return true; } },
      stderr: { write: function (s) { if (!exited) B.err(String(s)); return true; } }
    };
  }

  // ------------------------------------- ゲームモード: ダウンロード (ページの中で作ったファイル)
  // a.download で保存するもの (blob: / data: の URL) は、アプリのブラウザ部品だけでは保存できないので、
  // ここで受け取ってアプリ (window.BRFILES) へ渡す。アプリが「ダウンロード」フォルダに書く
  if (window.BRFILES) (function () {
    var F = window.BRFILES, blobs = {};
    var realCreate = URL.createObjectURL, realRevoke = URL.revokeObjectURL;
    // 作ってすぐ消す (revokeObjectURL) 書き方が多いので、中身を少しのあいだ覚えておく
    URL.createObjectURL = function (o) {
      var u = realCreate.call(URL, o);
      if (o instanceof Blob) blobs[u] = o;
      return u;
    };
    URL.revokeObjectURL = function (u) {
      realSetTimeout(function () { delete blobs[u]; realRevoke.call(URL, u); }, 60000);
    };
    function saveBlob(b, name) {
      var r = new FileReader();
      r.onload = function () {
        var s = String(r.result);
        F.save(name, b.type || '', s.slice(s.indexOf(',') + 1));
      };
      r.readAsDataURL(b);
    }
    function nameOf(a, href) {
      var n = a && a.getAttribute('download');
      if (n) return n;
      var m = /\/([^\/?#]+)(?:[?#]|$)/.exec(href || '');
      return m && !/^blob:/.test(href) ? decodeURIComponent(m[1]) : 'download';
    }
    /** 保存を引き受けたら true */
    function saveHref(href, name) {
      if (/^blob:/.test(href)) {
        if (blobs[href]) saveBlob(blobs[href], name);
        else fetch(href).then(function (r) { return r.blob(); }).then(function (b) { saveBlob(b, name); });
        return true;
      }
      if (/^data:/.test(href)) { F.saveDataUrl(name, href); return true; }
      if (/^https?:/.test(href)) { F.download(href, name); return true; }
      return false;
    }
    window.__brSaveBlob = function (url, name) { saveHref(url, name); };
    var realClick = HTMLAnchorElement.prototype.click;
    HTMLAnchorElement.prototype.click = function () {
      if (this.hasAttribute('download') && saveHref(this.href, nameOf(this, this.href))) return;
      return realClick.call(this);
    };
    document.addEventListener('click', function (e) {
      var a = e.target && e.target.closest ? e.target.closest('a[download]') : null;
      if (a && saveHref(a.href, nameOf(a, a.href))) e.preventDefault();
    }, true);
  })();

  // -------------------------------------------- ゲームモード: キー入力と画面合わせ

  /** 画面上のボタンから呼ばれる。type は "keydown" か "keyup" */
  window.__brKey = function (type, key, code, keyCode) {
    var e = new KeyboardEvent(type, { key: key, code: code, bubbles: true, cancelable: true });
    // 古い書き方 (e.keyCode / e.which) で調べるゲームのために、番号も持たせる
    try {
      Object.defineProperty(e, 'keyCode', { get: function () { return keyCode; } });
      Object.defineProperty(e, 'which', { get: function () { return keyCode; } });
    } catch (x) { /* 持たせられないブラウザでは key / code だけになる */ }
    (document.activeElement || document.body || document).dispatchEvent(e);
  };

  /** JS / TS だけのファイル用: キャンバスを画面いっぱいに (縦横比を保って) 拡大する */
  function fitCanvases() {
    var list = document.querySelectorAll('body > canvas');
    for (var i = 0; i < list.length; i++) {
      var c = list[i];
      if (!c.width || !c.height) continue;
      var k = Math.min(window.innerWidth / c.width, window.innerHeight / c.height);
      c.style.width = Math.floor(c.width * k) + 'px';
      c.style.height = Math.floor(c.height * k) + 'px';
    }
  }

  // ---------------------------------------------------- JS / TS のファイルを動かす

  function runScript(code) {
    var s = document.createElement('script');
    s.textContent = code;
    document.body.appendChild(s); // ここで実行される。文法の誤りは error イベントで届く
  }

  function loadScript(src, then) {
    var s = document.createElement('script');
    s.src = src;
    s.onload = then;
    s.onerror = function () { fail('補助のスクリプト (' + src + ') を読み込めませんでした', 0); };
    document.head.appendChild(s);
  }

  /**
   * TypeScript の変換器で JavaScript に直す。opt.jsx: JSX を書ける (DOM の要素を作る __brJsx の呼び出しにする)、
   * opt.big: 拡張 (計算を大きな数の計算に書き換える)、opt.file: 変換器に渡すファイル名 (拡張子で文法が決まる)
   */
  function transpile(source, opt) {
    opt = opt || {};
    var ts = window.ts;
    var out = ts.transpileModule(source, {
      reportDiagnostics: true,
      fileName: opt.file || B.name() || 'main.ts',
      compilerOptions: { target: opt.file ? ts.ScriptTarget.ESNext : ts.ScriptTarget.ES2020,
        module: ts.ModuleKind.CommonJS,
        sourceMap: true, alwaysStrict: false, removeComments: false,
        jsx: ts.JsxEmit.React, jsxFactory: '__brJsx', jsxFragmentFactory: '__brFragV',
        newLine: ts.NewLineKind.LineFeed },
      transformers: opt.big ? { before: [window.__bn.transformer(ts)] } : undefined
    });
    var errors = (out.diagnostics || []).filter(function (d) { return d.category === 1; });
    if (errors.length) {
      var first = 0, text = errors.map(function (d) {
        var msg = ts.flattenDiagnosticMessageText(d.messageText, '\n');
        if (!d.file || d.start === undefined) return msg;
        var p = d.file.getLineAndCharacterOfPosition(d.start);
        if (!first) first = p.line + 1;
        return (p.line + 1) + ':' + (p.character + 1) + ': ' + msg;
      }).join('\n');
      return { error: '文法エラー\n' + text, line: first };
    }
    var map = null;
    try { map = buildLineMap(out.sourceMapText); } catch (e) { /* 行は分からないままにする */ }
    return { code: out.outputText.replace(/\n\/\/# sourceMappingURL=.*$/, ''), map: map };
  }

  // ------------------------------------------------------------ JSX (DOM の要素を作る)

  var SVG = /^(svg|path|circle|rect|g|line|polyline|polygon|ellipse|text|tspan|defs|use|symbol|linearGradient|radialGradient|stop|clipPath|mask|pattern|image|foreignObject)$/;
  /** JSX の <></> */
  function Fragment(props) { return props && props.children; }

  function append(el, c) {
    if (c === null || c === undefined || c === false || c === true) return;
    if (Array.isArray(c)) { for (var i = 0; i < c.length; i++) append(el, c[i]); return; }
    el.appendChild(c instanceof Node ? c : document.createTextNode(String(c)));
  }

  /** JSX の 1 つの要素を、本物の DOM の要素にする (React は使わない) */
  function h(tag, props) {
    var kids = Array.prototype.slice.call(arguments, 2);
    props = props || {};
    if (tag === Fragment) { var fr = document.createDocumentFragment(); append(fr, kids); return fr; }
    if (typeof tag === 'function') {
      var p = {};
      for (var k0 in props) p[k0] = props[k0];
      p.children = kids.length <= 1 ? kids[0] : kids;
      return tag(p);
    }
    var el = SVG.test(tag) ? document.createElementNS('http://www.w3.org/2000/svg', tag) : document.createElement(tag);
    for (var k in props) {
      var v = props[k];
      if (k === 'children' || k === 'key' || v === undefined || v === null || v === false) continue;
      if (k === 'ref') { if (typeof v === 'function') v(el); else if (v) v.current = el; continue; }
      if (k === 'style' && typeof v === 'object') { for (var sk in v) el.style[sk] = v[sk]; continue; }
      if (k === 'dangerouslySetInnerHTML') { el.innerHTML = v.__html; continue; }
      if (/^on[A-Z]/.test(k) && typeof v === 'function') { el.addEventListener(k.slice(2).toLowerCase(), v); continue; }
      var name = k === 'className' ? 'class' : k === 'htmlFor' ? 'for' : k;
      if ((k === 'value' || k === 'checked' || k === 'selected') && !(el instanceof SVGElement)) { el[k] = v; continue; }
      el.setAttribute(name, v === true ? '' : String(v));
    }
    append(el, props.children !== undefined && !kids.length ? props.children : kids);
    return el;
  }
  window.__brh = h;
  window.__brF = Fragment;
  // ページが本物の React を読み込んでいれば (拡張 HTML で <script src="…react…">)、そちらを使う
  window.__brJsx = function () {
    var R = window.React;
    return (R && R.createElement && R.createElement !== h ? R.createElement : h).apply(null, arguments);
  };
  Object.defineProperty(window, '__brFragV', {
    get: function () { var R = window.React; return R && R.Fragment && R.createElement !== h ? R.Fragment : Fragment; }
  });

  /** 拡張 HTML: 書き換え待ちのスクリプト (アプリが type="text/x-br-big" にしたもの) を、順に書き換えて動かす */
  function bigHtml() {
    if (!window.ts || !window.__bn) { fail('拡張 HTML の準備 (変換器の読み込み) に失敗しました', 0); return; }
    var list = document.querySelectorAll('script[type="text/x-br-big"]');
    for (var i = 0; i < list.length; i++) {
      var el = list[i];
      var r;
      try {
        r = transpile(el.textContent, { file: el.getAttribute('data-br-jsx') ? 'script.jsx' : 'script.js', big: true });
      } catch (e) { r = { error: '変換に失敗しました: ' + e.message, line: 0 }; }
      if (r.error) { fail(r.error + (el.getAttribute('data-br-src') ? ' (' + el.getAttribute('data-br-src') + ')' : ''), 0); continue; }
      var s = document.createElement('script');
      if (el.getAttribute('data-br-module')) s.type = 'module';
      s.textContent = r.code;
      el.parentNode.insertBefore(s, el.nextSibling); // ここで実行される
    }
    // onclick="score *= 2" のような、要素に書いた処理も書き換える
    var all = document.querySelectorAll('*');
    for (var j = 0; j < all.length; j++) {
      var attrs = all[j].attributes;
      for (var a = 0; a < attrs.length; a++) {
        var at = attrs[a];
        if (!/^on/i.test(at.name) || !at.value) continue;
        try {
          var t = transpile('function __h(event){\n' + at.value + '\n}', { file: 'attr.js', big: true });
          if (t.error) continue;
          var c = t.code, b = c.indexOf('{'), e2 = c.lastIndexOf('}');
          if (b >= 0 && e2 > b) all[j].setAttribute(at.name, c.slice(b + 1, e2).trim());
        } catch (x) { /* 書き換えられなければ、そのまま */ }
      }
    }
  }

  var api = window.__br = {
    bigHtml: bigHtml,
    /** JS / TS 用の土台のページ (host.html) から呼ばれる */
    start: function () {
      var source = String(B.source());
      // require / module / exports が無くて止まらないようにする (中身は空)
      window.module = window.module || { exports: {} };
      window.exports = window.exports || window.module.exports;
      window.require = window.require || function (n) { throw new Error("require('" + n + "') は使えません"); };
      if (mode === 'game') {
        var canvas = document.getElementById('canvas');
        canvas.width = window.innerWidth;
        canvas.height = window.innerHeight;
        // コードが想定している id の要素が無ければ、その場で作る (HTML 無しでも動かすため)
        var realGet = document.getElementById.bind(document), first = true;
        document.getElementById = function (id) {
          var el = realGet(id);
          if (el || !id || String(id).indexOf('__br') === 0) return el;
          if (/canvas|game|board|screen|stage|tetris|field|^c$|^cv$|^cnv$/i.test(id)) {
            // 最初に求められたキャンバスには、用意してある 1 枚を当てる
            if (first && !canvas.dataset.used) { first = false; el = canvas; canvas.dataset.used = '1'; }
            else el = document.body.appendChild(document.createElement('canvas'));
          } else {
            el = document.body.appendChild(document.createElement('div'));
            el.style.cssText = 'position:fixed;left:8px;top:8px;color:#fff;font:14px sans-serif;'
              + 'pointer-events:none;text-shadow:0 0 3px #000';
          }
          el.id = id;
          return el;
        };
        realSetInterval(fitCanvases, 300);
        window.addEventListener('resize', fitCanvases);
      }
      var go = function (code) {
        started = true;
        runScript(code);
        if (mode === 'game') fitCanvases();
        settle();
      };
      if (kind === 'js') return go(source);
      if (kind === 'jsx' || kind === 'bjsx') {
        // 本物の React は無いので、JSX は DOM の要素を作る。React.createElement・ReactDOM.render も同じにする
        window.React = window.React || { createElement: h, Fragment: Fragment };
        window.ReactDOM = window.ReactDOM || {
          render: function (el, root) { root.replaceChildren(el); },
          createRoot: function (root) { return { render: function (el) { root.replaceChildren(el); } }; }
        };
      }
      var big = kind === 'bjs' || kind === 'bjsx';
      var opt = kind === 'ts' ? undefined
        : { file: kind === 'bjs' ? 'main.js' : 'main.jsx', big: big };
      var compile = function () {
        var r;
        try { r = transpile(source, opt); } catch (e) { r = { error: (kind === 'ts' ? 'TypeScript' : 'JSX') + ' の変換に失敗しました: ' + e.message, line: 0 }; }
        if (r.error) {
          started = true;
          fail(r.error, r.line);
          return;
        }
        lineMap = r.map;
        go(r.code);
      };
      if (big) loadScript('bignum.js', function () { loadScript('typescript.js', compile); });
      else loadScript('typescript.js', compile);
    }
  };

  // HTML のファイル: ページの読み込みが済んだら「始まった」とみなす
  if (kind === 'html' || kind === 'bhtml') {
    window.addEventListener('load', function () { started = true; settle(); });
  }
})();
