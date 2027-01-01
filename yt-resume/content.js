// YouTube エラーから続き再生 ─ YouTube のページの中で動く部分
//  1. 再生中の位置を数秒ごとに覚えておく (動画ごと)
//  2. 「オーディオ レンダラーでエラー」などが出たら、位置を控えて自動でリロード
//  3. リロード後、控えた位置から再生を続ける
(() => {
  'use strict';

  const SAVE_EVERY_MS = 2000;      // 位置を覚える間隔
  const KEEP_MAX = 200;            // 覚えておく動画の数
  const PENDING_TTL_MS = 10 * 60 * 1000;   // エラーでリロードしてから、この時間内なら続きから
  const RELOAD_RESUME_MS = 30 * 60 * 1000; // ふつうのリロードで続きにする目安 (最後に見てからの時間)
  const LOOP_WINDOW_MS = 3 * 60 * 1000;    // この時間内に
  const LOOP_MAX = 3;                      // これ以上リロードしたら止める (無限リロード防止)

  // オーディオ系のエラーの文言 (日本語・英語ほか)
  const AUDIO_ERROR_WORDS = [
    'オーディオ', 'レンダラー', 'audio renderer', 'audio', 'renderer',
    '音声', 'audio-renderer'
  ];

  let settings = { autoReload: true, resumeOnReload: true, anyError: false };
  let lastVid = null;
  let resumedFor = null;   // この読み込みで続き再生を済ませた動画
  let reloading = false;

  // ---------------------------------------------------------------- 小道具
  const store = chrome.storage.local;
  const get = (keys) => new Promise((r) => store.get(keys, r));
  const set = (obj) => new Promise((r) => store.set(obj, r));

  function videoId() {
    const u = new URL(location.href);
    if (u.searchParams.get('v')) return u.searchParams.get('v');
    const m = u.pathname.match(/^\/(shorts|live|embed)\/([\w-]{6,})/);
    return m ? m[2] : null;
  }

  function urlHasTime() {
    const u = new URL(location.href);
    return u.searchParams.has('t') || u.searchParams.has('start') || /[#&]t=/.test(u.hash);
  }

  function player() {
    return document.querySelector('#movie_player') || document.querySelector('.html5-video-player');
  }

  function video() {
    return document.querySelector('#movie_player video') ||
           document.querySelector('video.html5-main-video') ||
           document.querySelector('video');
  }

  function isAd() {
    const p = player();
    return !!(p && (p.classList.contains('ad-showing') || p.classList.contains('ad-interrupting')));
  }

  function isLive(v) {
    const p = player();
    if (v && !isFinite(v.duration)) return true;
    return !!(p && p.querySelector('.ytp-live'));
  }

  function fmt(t) {
    t = Math.floor(t);
    const h = Math.floor(t / 3600), m = Math.floor((t % 3600) / 60), s = t % 60;
    const mm = String(m).padStart(h ? 2 : 1, '0'), ss = String(s).padStart(2, '0');
    return h ? `${h}:${mm}:${ss}` : `${mm}:${ss}`;
  }

  // 画面の右下に短い知らせを出す
  function toast(text, ms = 4000) {
    let el = document.getElementById('ytresume-toast');
    if (!el) {
      el = document.createElement('div');
      el.id = 'ytresume-toast';
      el.style.cssText = 'position:fixed;right:20px;bottom:20px;z-index:2147483647;' +
        'background:rgba(20,20,20,.92);color:#fff;padding:10px 14px;border-radius:8px;' +
        'font:14px/1.4 system-ui,sans-serif;box-shadow:0 2px 10px rgba(0,0,0,.4);' +
        'pointer-events:none;transition:opacity .3s';
      document.documentElement.appendChild(el);
    }
    el.textContent = text;
    el.style.opacity = '1';
    clearTimeout(el._t);
    el._t = setTimeout(() => { el.style.opacity = '0'; }, ms);
  }

  // ---------------------------------------------------------------- 位置を覚える
  async function savePosition() {
    const v = video(), vid = videoId();
    if (!v || !vid || isAd() || isLive(v)) return;
    const t = v.currentTime;
    if (!(t > 3)) return;
    const dur = v.duration;
    const data = await get(['positions']);
    const pos = data.positions || {};
    // 最後まで見た動画は忘れる (次に開いたとき最初から)
    if (isFinite(dur) && dur - t < 10) delete pos[vid];
    else pos[vid] = { t, at: Date.now() };
    // 古いものから消す
    const ids = Object.keys(pos);
    if (ids.length > KEEP_MAX) {
      ids.sort((a, b) => pos[a].at - pos[b].at);
      for (const id of ids.slice(0, ids.length - KEEP_MAX)) delete pos[id];
    }
    await set({ positions: pos });
  }

  // ---------------------------------------------------------------- エラーを見つける
  function errorText() {
    const p = player();
    const root = p || document;
    const el = root.querySelector('.ytp-error, .ytp-error-content, .ytp-error-content-wrap');
    if (!el) return null;
    // 見えているときだけ
    const box = el.getBoundingClientRect();
    const style = getComputedStyle(el);
    if (style.display === 'none' || style.visibility === 'hidden' || (box.width === 0 && box.height === 0)) return null;
    return (el.innerText || el.textContent || '').trim();
  }

  function isTargetError(text) {
    if (text == null) return false;
    if (settings.anyError) return true;
    const low = text.toLowerCase();
    return AUDIO_ERROR_WORDS.some((w) => low.includes(w.toLowerCase()));
  }

  async function handleError(reason) {
    if (reloading || !settings.autoReload) return;
    const vid = videoId();
    if (!vid) return;

    // 無限リロードを防ぐ
    const now = Date.now();
    let hist = [];
    try { hist = JSON.parse(sessionStorage.getItem('ytresume-reloads') || '[]'); } catch (e) { hist = []; }
    hist = hist.filter((x) => now - x < LOOP_WINDOW_MS);
    if (hist.length >= LOOP_MAX) {
      toast('エラーが続くため、自動リロードを止めました。パソコンの音の設定(出力先)を確かめてから、手でリロードしてください。', 12000);
      reloading = true; // この読み込みではもう試さない
      return;
    }
    hist.push(now);
    sessionStorage.setItem('ytresume-reloads', JSON.stringify(hist));

    reloading = true;
    // 覚えている位置 (エラーで video の位置が 0 に戻っていることがあるので、保存済みの方も見る)
    const v = video();
    const data = await get(['positions']);
    const saved = (data.positions || {})[vid];
    let t = v && v.currentTime > 3 ? v.currentTime : 0;
    if (saved && saved.t > t) t = saved.t;

    await set({ pending: { vid, t, at: now } });
    toast(`エラーを見つけました (${reason})。${t > 0 ? fmt(t) + ' から' : ''}続きを再生するためにリロードします…`, 3000);
    setTimeout(() => location.reload(), 1200);
  }

  function checkError() {
    const text = errorText();
    if (isTargetError(text)) handleError(text.split('\n')[0].slice(0, 60));
  }

  // ---------------------------------------------------------------- 続きから再生
  function waitForVideo(timeoutMs = 20000) {
    return new Promise((resolve) => {
      const start = Date.now();
      (function loop() {
        const v = video();
        if (v && v.readyState >= 1 && !isAd()) return resolve(v);
        if (Date.now() - start > timeoutMs) return resolve(null);
        setTimeout(loop, 300);
      })();
    });
  }

  function isReloadNavigation() {
    try {
      const nav = performance.getEntriesByType('navigation')[0];
      return !!(nav && nav.type === 'reload');
    } catch (e) { return false; }
  }

  async function tryResume() {
    const vid = videoId();
    if (!vid || resumedFor === vid) return;
    const data = await get(['pending', 'positions']);
    const now = Date.now();
    let target = null, why = '';

    const p = data.pending;
    if (p && p.vid === vid && now - p.at < PENDING_TTL_MS && p.t > 0) {
      target = p.t; why = 'エラーのあと';
    } else if (settings.resumeOnReload && isReloadNavigation() && !urlHasTime()) {
      const s = (data.positions || {})[vid];
      if (s && now - s.at < RELOAD_RESUME_MS) { target = s.t; why = 'リロードのあと'; }
    }
    if (p && p.vid === vid) await set({ pending: null });
    if (target == null) return;

    resumedFor = vid;
    const v = await waitForVideo();
    if (!v || videoId() !== vid || isLive(v)) return;
    // すでに近くにいれば何もしない
    if (Math.abs(v.currentTime - target) < 3) return;
    const seekTo = Math.max(0, target - 2); // 2秒だけ戻して、聞きのがしを防ぐ
    v.currentTime = seekTo;
    // YouTube が最初の位置に戻すことがあるので、少しあとにもう一度確かめる
    setTimeout(() => { if (videoId() === vid && Math.abs(v.currentTime - seekTo) > 5 && v.currentTime < 5) v.currentTime = seekTo; }, 1500);
    if (v.paused) v.play().catch(() => {});
    toast(`${why}、${fmt(seekTo)} から続きを再生しました`);
  }

  // ---------------------------------------------------------------- 起動
  async function loadSettings() {
    const d = await get(['settings']);
    settings = Object.assign(settings, d.settings || {});
  }

  chrome.storage.onChanged.addListener((ch) => {
    if (ch.settings) settings = Object.assign(settings, ch.settings.newValue || {});
  });

  function onNavigate() {
    const vid = videoId();
    if (vid !== lastVid) {
      lastVid = vid;
      tryResume();
    }
  }

  function attachVideoErrorListener() {
    const v = video();
    if (v && !v._ytresume) {
      v._ytresume = true;
      v.addEventListener('error', () => setTimeout(checkError, 500));
    }
  }

  loadSettings().then(() => {
    onNavigate();
    // YouTube はページを切り替えずに動画を変えるので、その知らせも見る
    document.addEventListener('yt-navigate-finish', onNavigate);
    window.addEventListener('popstate', onNavigate);

    setInterval(() => {
      onNavigate();
      attachVideoErrorListener();
      checkError();
      if (!reloading) savePosition().catch(() => {});
    }, SAVE_EVERY_MS);

    // エラーの表示はすぐに見つけたいので、画面の変化も見る
    const mo = new MutationObserver(() => {
      if (mo._t) return;
      mo._t = setTimeout(() => { mo._t = null; checkError(); }, 400);
    });
    mo.observe(document.documentElement, { childList: true, subtree: true });

    // タブを閉じる・リロードする直前にも位置を覚える
    window.addEventListener('pagehide', () => { savePosition().catch(() => {}); });
  });
})();
