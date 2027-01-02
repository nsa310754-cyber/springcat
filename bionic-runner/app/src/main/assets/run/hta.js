/*
 * HTA (HTML Application、Windows の mshta.exe で動く .hta) を、このブラウザ部品で動かすための補助。
 * harness.js のあとに読み込む。アプリ (RunBridge) が、先に次のことをしてある:
 *   - <HTA:APPLICATION …> のタグを外し、その設定を window.__brHta に入れる
 *   - <script language="JScript"> の language を外す (そのままだとブラウザが動かさないため)
 *   - VBScript の <script> は動かせないので、type="text/x-br-vbscript" にして止めてある
 *
 * Windows の HTA は「何でもできる」(コマンドの実行・ファイルの読み書き・レジストリ) が、ここでは安全のため:
 *   - Scripting.FileSystemObject は、このページ専用の「仮のファイル置き場」(localStorage) だけを読み書きする
 *     (端末の本物のファイルには触らない)。C:\… などの場所は、名前として扱うだけ
 *   - WScript.Shell の Run・Exec・RegRead・RegWrite など (コマンドの実行・レジストリ) は、使えない (エラーにする)
 *   - ほかの ActiveX は、使えない (エラーにする)
 */
(function () {
  var B = window.BR;
  var mode = B && B.mode ? String(B.mode()) : 'game';
  var info = window.__brHta || {};

  // ---------------------------------------------------------------- 窓
  window.resizeTo = function () {};
  window.moveTo = function () {};
  window.resizeBy = function () {};
  window.moveBy = function () {};
  // HTA の window.close() は、プログラムを終わること
  window.close = function () { if (B && B.exit) B.exit(0); };
  if (!document.title && info.applicationname) document.title = info.applicationname;

  // ---------------------------------------------------------------- 仮のファイル置き場
  var PREFIX = '__br_hta_fs:';
  var store = (function () {
    try { var s = window.localStorage; s.getItem('x'); return s; } catch (e) { return null; }
  })();
  var mem = {};
  function fsGet(p) { var k = PREFIX + norm(p); return store ? store.getItem(k) : (k in mem ? mem[k] : null); }
  function fsSet(p, v) { var k = PREFIX + norm(p); if (store) store.setItem(k, v); else mem[k] = v; }
  function fsDel(p) { var k = PREFIX + norm(p); if (store) store.removeItem(k); else delete mem[k]; }
  function fsKeys() {
    var out = [];
    if (store) { for (var i = 0; i < store.length; i++) { var k = store.key(i); if (k.indexOf(PREFIX) === 0) out.push(k.slice(PREFIX.length)); } }
    else out = Object.keys(mem).map(function (k) { return k.slice(PREFIX.length); });
    return out;
  }
  /** 場所を、大文字と小文字・/ と \ の違いを無くした形にする (Windows と同じく、大文字と小文字は区別しない) */
  function norm(p) {
    p = String(p == null ? '' : p).replace(/\//g, '\\');
    if (!/^[a-z]:\\/i.test(p) && p.indexOf('\\\\') !== 0) p = 'C:\\HTA\\' + p.replace(/^\.\\/, '');
    var parts = [];
    p.split('\\').forEach(function (s, i) {
      if (s === '..') { if (parts.length > 1) parts.pop(); }
      else if (s !== '.' && (s !== '' || i === 0)) parts.push(s);
    });
    return parts.join('\\').toLowerCase();
  }
  var DIRS = PREFIX + 'dirs';
  function dirs() { try { return JSON.parse((store ? store.getItem(DIRS) : mem[DIRS]) || '[]'); } catch (e) { return []; } }
  function saveDirs(a) { var v = JSON.stringify(a); if (store) store.setItem(DIRS, v); else mem[DIRS] = v; }
  function isDir(p) {
    var n = norm(p);
    if (/^[a-z]:$/.test(n) || n === 'c:\\hta') return true;
    if (dirs().indexOf(n) >= 0) return true;
    return fsKeys().some(function (k) { return k !== 'dirs' && k.indexOf(n + '\\') === 0; });
  }
  function err(msg) { var e = new Error(msg); e.number = -2146828235; return e; }

  function TextStream(path, mode, text) {
    var pos = 0, buf = text || '';
    var self = {
      get AtEndOfStream() { return pos >= buf.length; },
      get AtEndOfLine() { return pos >= buf.length || buf[pos] === '\n' || buf[pos] === '\r'; },
      Read: function (n) { var s = buf.substr(pos, n); pos += s.length; return s; },
      ReadLine: function () {
        if (pos >= buf.length) throw err('ファイルの終わりを越えて読もうとしました');
        var i = buf.indexOf('\n', pos), s;
        if (i < 0) { s = buf.slice(pos); pos = buf.length; } else { s = buf.slice(pos, i); pos = i + 1; }
        return s.replace(/\r$/, '');
      },
      ReadAll: function () { var s = buf.slice(pos); pos = buf.length; return s; },
      Skip: function (n) { pos += n; },
      SkipLine: function () { self.ReadLine(); },
      Write: function (s) { if (mode === 1) throw err('読むために開いたファイルには書けません'); buf += String(s); },
      WriteLine: function (s) { self.Write((s === undefined ? '' : String(s)) + '\r\n'); },
      WriteBlankLines: function (n) { for (var i = 0; i < n; i++) self.Write('\r\n'); },
      Close: function () { if (mode !== 1) fsSet(path, buf); }
    };
    return self;
  }

  function fileObj(p) {
    var n = norm(p);
    return {
      get Name() { return n.split('\\').pop(); },
      get Path() { return p; },
      get Size() { var t = fsGet(p); return t == null ? 0 : t.length; },
      get ParentFolder() { return folderObj(n.replace(/\\[^\\]*$/, '')); },
      OpenAsTextStream: function (m) { return fso.OpenTextFile(p, m || 1); },
      Delete: function () { fsDel(p); }
    };
  }
  function folderObj(p) {
    var n = norm(p);
    return {
      get Name() { return n.split('\\').pop(); },
      get Path() { return p; },
      get Files() {
        var a = fsKeys().filter(function (k) { return k !== 'dirs' && k.indexOf(n + '\\') === 0 && k.slice(n.length + 1).indexOf('\\') < 0; });
        return collection(a.map(fileObj));
      },
      get SubFolders() {
        var seen = {};
        fsKeys().concat(dirs()).forEach(function (k) {
          if (k.indexOf(n + '\\') === 0) { var r = k.slice(n.length + 1).split('\\'); if (r.length > 1 || dirs().indexOf(k) >= 0) seen[r[0]] = 1; }
        });
        return collection(Object.keys(seen).map(function (s) { return folderObj(n + '\\' + s); }));
      }
    };
  }
  /** for (var e = new Enumerator(x); !e.atEnd(); e.moveNext()) と x.Count・x.Item(i) で使える入れ物 */
  function collection(a) {
    a.Count = a.length;
    a.Item = function (i) { return a[i]; };
    a.__brList = true;
    return a;
  }
  window.Enumerator = function (c) {
    var a = c && c.__brList ? c : (c && c.length !== undefined ? c : []), i = 0;
    this.atEnd = function () { return i >= a.length; };
    this.moveNext = function () { i++; };
    this.moveFirst = function () { i = 0; };
    this.item = function () { return a[i]; };
  };

  var fso = {
    FileExists: function (p) { return fsGet(p) != null; },
    FolderExists: function (p) { return isDir(p); },
    CreateFolder: function (p) { var d = dirs(), n = norm(p); if (d.indexOf(n) < 0) { d.push(n); saveDirs(d); } return folderObj(p); },
    DeleteFolder: function (p) { var n = norm(p); fsKeys().forEach(function (k) { if (k.indexOf(n + '\\') === 0) fsDel(k); }); saveDirs(dirs().filter(function (d) { return d !== n && d.indexOf(n + '\\') !== 0; })); },
    DeleteFile: function (p) { if (fsGet(p) == null) throw err('ファイルが見つかりません: ' + p); fsDel(p); },
    CopyFile: function (a, b) { var t = fsGet(a); if (t == null) throw err('ファイルが見つかりません: ' + a); fsSet(isDir(b) ? b + '\\' + norm(a).split('\\').pop() : b, t); },
    MoveFile: function (a, b) { fso.CopyFile(a, b); fsDel(a); },
    GetFile: function (p) { if (fsGet(p) == null) throw err('ファイルが見つかりません: ' + p); return fileObj(p); },
    GetFolder: function (p) { return folderObj(p); },
    GetFileName: function (p) { return String(p).split(/[\\\/]/).pop(); },
    GetBaseName: function (p) { return fso.GetFileName(p).replace(/\.[^.]*$/, ''); },
    GetExtensionName: function (p) { var m = /\.([^.\\\/]*)$/.exec(String(p)); return m ? m[1] : ''; },
    GetParentFolderName: function (p) { return String(p).replace(/[\\\/][^\\\/]*$/, ''); },
    GetAbsolutePathName: function (p) { return norm(p).replace(/^c:/, 'C:'); },
    BuildPath: function (a, b) { return String(a).replace(/[\\\/]$/, '') + '\\' + b; },
    GetSpecialFolder: function (n) { return folderObj(['C:\\Windows', 'C:\\Windows\\System32', 'C:\\Temp'][n] || 'C:\\Temp'); },
    GetTempName: function () { return 'rad' + Math.random().toString(36).slice(2, 7).toUpperCase() + '.tmp'; },
    // 1 = 読む、2 = 書く (前の中身を消す)、8 = 後ろに足す
    OpenTextFile: function (p, m, create) {
      m = m || 1;
      var t = fsGet(p);
      if (t == null) {
        if (m === 1 || (!create && m !== 2 && m !== 8)) throw err('ファイルが見つかりません: ' + p);
        t = '';
      }
      return TextStream(p, m, m === 2 ? '' : t);
    },
    CreateTextFile: function (p, overwrite) {
      if (overwrite === false && fsGet(p) != null) throw err('ファイルはもうあります: ' + p);
      fsSet(p, '');
      return TextStream(p, 2, '');
    }
  };

  // ---------------------------------------------------------------- WScript.Shell など
  function refuse(what) {
    throw err(what + ' は使えません (Bionic Runner の HTA では、安全のため、コマンドの実行やレジストリには触れません)');
  }
  var env = { USERNAME: 'user', COMPUTERNAME: 'ANDROID', OS: 'Windows_NT', TEMP: 'C:\\Temp', TMP: 'C:\\Temp',
    USERPROFILE: 'C:\\Users\\user', APPDATA: 'C:\\Users\\user\\AppData\\Roaming', WINDIR: 'C:\\Windows',
    SYSTEMROOT: 'C:\\Windows', PROGRAMFILES: 'C:\\Program Files', HOMEDRIVE: 'C:', HOMEPATH: '\\Users\\user' };
  var shell = {
    Popup: function (text, secs, title) { window.alert((title ? title + '\n\n' : '') + text); return 1; },
    ExpandEnvironmentStrings: function (s) {
      return String(s).replace(/%([^%]+)%/g, function (m, k) { var v = env[k.toUpperCase()]; return v === undefined ? m : v; });
    },
    Environment: function () { var f = function (k) { return env[String(k).toUpperCase()] || ''; }; f.Item = f; return f; },
    SpecialFolders: function (n) { return 'C:\\Users\\user\\' + (n || 'Desktop'); },
    get CurrentDirectory() { return 'C:\\HTA'; },
    set CurrentDirectory(v) {},
    SendKeys: function () {},
    AppActivate: function () { return false; },
    Run: function () { refuse('WScript.Shell の Run (コマンドの実行)'); },
    Exec: function () { refuse('WScript.Shell の Exec (コマンドの実行)'); },
    ShellExecute: function () { refuse('ShellExecute (コマンドの実行)'); },
    RegRead: function () { refuse('RegRead (レジストリ)'); },
    RegWrite: function () { refuse('RegWrite (レジストリ)'); },
    RegDelete: function () { refuse('RegDelete (レジストリ)'); },
    CreateShortcut: function () { refuse('CreateShortcut'); }
  };
  var network = { UserName: 'user', ComputerName: 'ANDROID', UserDomain: 'ANDROID' };
  var dict = function () {
    var m = {};
    var d = {
      Add: function (k, v) { if (('k' + k) in m) throw err('同じキーがもうあります: ' + k); m['k' + k] = v; },
      Exists: function (k) { return ('k' + k) in m; },
      Item: function (k, v) { if (arguments.length > 1) m['k' + k] = v; return m['k' + k]; },
      Remove: function (k) { delete m['k' + k]; },
      RemoveAll: function () { m = {}; },
      Keys: function () { return collection(Object.keys(m).map(function (k) { return k.slice(1); })); },
      Items: function () { return collection(Object.keys(m).map(function (k) { return m[k]; })); },
      get Count() { return Object.keys(m).length; },
      CompareMode: 0
    };
    return d;
  };

  window.ActiveXObject = function (name) {
    var n = String(name).toLowerCase();
    if (n === 'scripting.filesystemobject') return fso;
    if (n === 'wscript.shell') return shell;
    if (n === 'wscript.network') return network;
    if (n === 'scripting.dictionary') return dict();
    if (n === 'shell.application') {
      return { ShellExecute: function () { refuse('Shell.Application の ShellExecute'); },
        BrowseForFolder: function () { return null; }, Namespace: function () { return null; } };
    }
    if (/xmlhttp/.test(n)) return new XMLHttpRequest();
    throw err('ActiveX の「' + name + '」は使えません');
  };
  window.GetObject = function (n) { throw err('GetObject("' + n + '") は使えません'); };

  // ---------------------------------------------------------------- VBScript
  document.addEventListener('DOMContentLoaded', function () {
    var vb = document.querySelectorAll('script[type="text/x-br-vbscript"]');
    if (vb.length) {
      if (B && B.err) B.err('注意: この HTA には VBScript の <script> が ' + vb.length + ' つあります。VBScript は動かせないので、'
        + 'そこは動きません (JScript・JavaScript で書いた部分だけが動きます)\n');
    }
  });

  // ---------------------------------------------------------------- 実行モード
  // HTA は画面に結果を出すものが多いので、実行モードでは、読み込みが済んで処理が落ち着いたときの
  // 画面の文字を出力に出す (console.log などで何も出していなければ)
  if (mode === 'run') {
    var said = false;
    ['log', 'info', 'warn', 'error'].forEach(function (k) {
      var f = console[k];
      console[k] = function () { said = true; return f.apply(console, arguments); };
    });
    window.addEventListener('load', function () {
      setTimeout(function () {
        if (said || !document.body) return;
        var t = (document.body.innerText || '').replace(/\n{3,}/g, '\n\n').trim();
        if (t) B.out('[画面の文字]\n' + t + '\n');
      }, 50);
    });
  }
})();
