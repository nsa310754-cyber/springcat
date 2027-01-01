// 設定画面 (拡張機能のアイコンを押すと出る)
const DEFAULTS = { autoReload: true, resumeOnReload: true, anyError: false };
const ids = Object.keys(DEFAULTS);

chrome.storage.local.get(['settings'], (d) => {
  const s = Object.assign({}, DEFAULTS, d.settings || {});
  for (const id of ids) document.getElementById(id).checked = !!s[id];
});

for (const id of ids) {
  document.getElementById(id).addEventListener('change', () => {
    const s = {};
    for (const k of ids) s[k] = document.getElementById(k).checked;
    chrome.storage.local.set({ settings: s }, () => show('保存しました'));
  });
}

document.getElementById('clear').addEventListener('click', () => {
  chrome.storage.local.set({ positions: {}, pending: null }, () => show('消しました'));
});

function show(t) {
  const m = document.getElementById('msg');
  m.textContent = t;
  setTimeout(() => { m.textContent = ''; }, 1500);
}
