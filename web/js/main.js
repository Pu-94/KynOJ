import { Scene3D, SEATS, SPAWN } from './scene3d.js';

const $ = (id) => document.getElementById(id);
const bridge = (window.chrome && window.chrome.webview) ? window.chrome.webview : null;

const pad2 = (n) => String(n).padStart(2, '0');
const esc = (s) => String(s).replace(/[&<>"']/g, (c) => ({ '&': '&amp;', '<': '&lt;', '>': '&gt;', '"': '&quot;', "'": '&#39;' }[c]));
const r3 = (v) => Math.round(v * 1000) / 1000;

const S = {
  inGame: false,
  myId: 0,
  hostId: 0,
  name: '',
  phase: 'lobby',
  duration: 1800,
  left: 0,
  problems: [],
  players: new Map(),
  board: [],
  seated: -1,
  curProb: 0,
  code: {},
  records: [],
  submitSeq: 0,
};

const scene = new Scene3D($('gl'));
scene.camera.position.set(0, 1.64, 7.2);

// ------------------------------------------------------------------ bridge
function toCpp(obj) {
  if (bridge) bridge.postMessage(obj);
  else console.log('[no bridge]', obj);
}
function sendMsg(m) { toCpp({ cmd: 'send', m }); }

if (bridge) {
  bridge.addEventListener('message', (e) => onServerMessage(e.data));
}

window.addEventListener('error', (e) => {
  toCpp({ cmd: 'log', msg: 'JSERR ' + (e.message || '') + ' @' + (e.filename || '') + ':' + (e.lineno || 0) });
});
window.addEventListener('unhandledrejection', (e) => {
  toCpp({ cmd: 'log', msg: 'JSREJ ' + ((e.reason && e.reason.message) || e.reason || '') });
});

// ------------------------------------------------------------------ helpers
function fmt(sec) {
  sec = Math.max(0, Math.floor(sec));
  const h = Math.floor(sec / 3600);
  const m = Math.floor((sec % 3600) / 60);
  const s = sec % 60;
  return h > 0 ? `${h}:${pad2(m)}:${pad2(s)}` : `${pad2(m)}:${pad2(s)}`;
}

function playerNameMap() {
  const m = new Map();
  for (const [id, p] of S.players) m.set(id, p.name);
  return m;
}

function toast(text, kind = 'info') {
  const box = $('toasts');
  const el = document.createElement('div');
  el.className = 'toast ' + kind;
  el.textContent = text;
  box.appendChild(el);
  setTimeout(() => { el.classList.add('out'); setTimeout(() => el.remove(), 400); }, 3000);
  while (box.children.length > 6) box.removeChild(box.firstChild);
}

function anyOverlayOpen() {
  return !$('editor').classList.contains('hidden') || !$('board').classList.contains('hidden') || !$('menu').classList.contains('hidden');
}

// ------------------------------------------------------------------ launcher
function initLauncher() {
  try {
    const savedName = localStorage.getItem('kyn.name');
    $('in-name').value = savedName || ('考生' + pad2(Math.floor(Math.random() * 90) + 10));
    const savedPort = localStorage.getItem('kyn.port');
    if (savedPort) $('in-port').value = savedPort;
    const savedIp = localStorage.getItem('kyn.ip');
    if (savedIp) $('in-ip').value = savedIp;
  } catch (_) { $('in-name').value = '考生'; }

  $('btn-host').addEventListener('click', () => {
    const name = readName();
    const port = readPort();
    if (!port) return;
    try { localStorage.setItem('kyn.name', name); localStorage.setItem('kyn.port', String(port)); } catch (_) {}
    S.name = name;
    setLauncherMsg('正在创建考场…', false);
    toCpp({ cmd: 'host', name, port });
  });

  $('btn-join').addEventListener('click', () => {
    const name = readName();
    const port = readPort();
    if (!port) return;
    const ip = $('in-ip').value.trim() || '127.0.0.1';
    try { localStorage.setItem('kyn.name', name); localStorage.setItem('kyn.port', String(port)); localStorage.setItem('kyn.ip', ip); } catch (_) {}
    S.name = name;
    setLauncherMsg(`正在连接 ${ip}:${port} …`, false);
    toCpp({ cmd: 'join', name, ip, port });
  });

  $('in-ip').addEventListener('keydown', (e) => { if (e.key === 'Enter') $('btn-join').click(); });
  $('in-name').addEventListener('keydown', (e) => { if (e.key === 'Enter') $('btn-host').click(); });
}

function readName() {
  const v = $('in-name').value.trim();
  return v || ('考生' + Math.floor(Math.random() * 90 + 10));
}
function readPort() {
  const v = parseInt($('in-port').value, 10);
  if (!v || v < 1 || v > 65535) { setLauncherMsg('端口号需在 1 ~ 65535 之间', true); return 0; }
  return v;
}
function setLauncherMsg(text, isError) {
  const el = $('launcher-msg');
  el.textContent = text || '';
  el.classList.toggle('error', !!isError);
}

// ------------------------------------------------------------------ connection lifecycle
function onWelcome(msg) {
  S.inGame = true;
  S.myId = msg.id;
  S.hostId = msg.hostId;
  S.phase = msg.phase || 'lobby';
  S.duration = msg.duration || 1800;
  S.left = msg.left || 0;
  S.problems = msg.problems || [];
  S.players = new Map((msg.players || []).map((p) => [p.id, p]));
  S.players.set(S.myId, { id: S.myId, name: S.name });
  S.board = msg.board || [];
  S.seated = -1;
  S.records = [];
  S.code = {};
  S.curProb = 0;

  scene.setMyId(S.myId);
  scene.setNames(playerNameMap());
  scene.active = true;
  scene.seat = -1;
  scene.inputEnabled = false;
  scene.pos.set(SPAWN.x, 0, SPAWN.z);
  scene.vy = 0;
  scene.yaw = 0;
  scene.pitch = 0;

  $('launcher').classList.add('hidden');
  $('hud').classList.remove('hidden');
  $('editor').classList.add('hidden');
  $('board').classList.add('hidden');
  $('menu').classList.add('hidden');

  buildTabs();
  if (S.problems.length) { loadCodeFor(0); showStatement(); }
  updateHud();
  updateTimers();
  updateWall();
  renderBoard();
  updateEditorHeader();
  setLauncherMsg('');
  toast(`欢迎，${S.name}！${S.myId === S.hostId ? '你是房主，准备好后可以开始比赛。' : '等待房主开始比赛。'}`, 'ok');
}

function resetToLauncher(msg, isError) {
  toCpp({ cmd: 'leave' });
  if (document.pointerLockElement) document.exitPointerLock();
  S.inGame = false;
  S.myId = 0;
  S.hostId = 0;
  S.phase = 'lobby';
  S.left = 0;
  S.problems = [];
  S.players = new Map();
  S.board = [];
  S.seated = -1;
  S.records = [];
  S.code = {};
  S.curProb = 0;
  scene.reset();
  setWallScreenIdle();
  ['hud', 'editor', 'board', 'menu'].forEach((id) => $(id).classList.add('hidden'));
  $('launcher').classList.remove('hidden');
  $('hint').classList.add('hidden');
  setLauncherMsg(msg || '', isError);
  updateHud();
}

// ------------------------------------------------------------------ server messages
function onServerMessage(msg) {
  if (!msg || typeof msg !== 'object') return;
  switch (msg.t) {
    case '_error':
      resetToLauncher(msg.msg || '操作失败', true);
      break;
    case '_disconnect':
      resetToLauncher((msg.msg || '连接已断开') + '，请重新加入。', true);
      break;
    case 'welcome':
      onWelcome(msg);
      break;
    case 'join':
      S.players.set(msg.p.id, msg.p);
      scene.setNames(playerNameMap());
      if (S.inGame) toast(`${msg.p.name} 进入考场`);
      updateHud();
      renderBoard();
      break;
    case 'leave': {
      const pl = S.players.get(msg.id);
      S.players.delete(msg.id);
      scene.setNames(playerNameMap());
      if (S.inGame) toast(`${pl ? pl.name : '一名考生'} 离开考场`);
      updateHud();
      renderBoard();
      break;
    }
    case 'host':
      S.hostId = msg.hostId;
      updateHud();
      renderBoard();
      if (S.hostId === S.myId) toast('你成为了新房主', 'ok');
      break;
    case 'state':
      if (scene.active) scene.applyState(msg.ps);
      break;
    case 'sitok':
      onSitOk(msg.seat);
      break;
    case 'sitfail':
      toast(msg.msg || '无法入座', 'warn');
      break;
    case 'standok':
      onStandOk();
      break;
    case 'contest':
      onContest(msg);
      break;
    case 'timer':
      S.left = msg.left;
      updateTimers();
      break;
    case 'board':
      S.board = msg.rows || [];
      renderBoard();
      updateHud();
      break;
    case 'judge':
      onJudge(msg);
      break;
    case 'judgefail':
      toast(msg.msg || '提交失败', 'warn');
      if (S.seated >= 0) setResult('warn', msg.msg || '提交失败');
      break;
    case 'submitok':
      break;
    case 'problems': {
      // Server-side problems.json was reloaded (hot edit on the host machine).
      const list = msg.list || [];
      if (!list.length) break;
      S.problems = list;
      if (S.curProb >= list.length) S.curProb = Math.max(0, list.length - 1);
      buildTabs();
      if (S.problems.length) {
        if (S.code[S.curProb] === undefined) loadCodeFor(S.curProb);
        showStatement();
      }
      renderBoard();
      updateEditorHeader();
      updateHud();
      toast(`服务器题库已更新：共 ${list.length} 题`, 'ok');
      break;
    }
    case 'toast':
      toast(msg.msg || '');
      break;
    default:
      break;
  }
}

// ------------------------------------------------------------------ contest flow
function onContest(msg) {
  S.phase = msg.phase;
  if (msg.phase === 'running') {
    S.duration = msg.duration || S.duration;
    S.left = msg.left || S.duration;
    if (msg.problems) {
      S.problems = msg.problems;
      S.curProb = 0;
      S.code = {};
      try { for (const p of S.problems) localStorage.removeItem(storageKey(p)); } catch (_) {}
    }
    S.records = [];
    buildTabs();
    if (S.problems.length) { loadCodeFor(0); showStatement(); }
    renderRecords();
    setResult('idle', '尚未提交');
    toast('比赛开始！走到空机位按 E 入座，然后开始写题。', 'ok');
  } else {
    S.left = 0;
    saveCode();
    toast('比赛结束！', 'ok');
    if (S.seated < 0 && !anyOverlayOpen()) openBoard();
  }
  updateHud();
  updateTimers();
  updateWall();
  updateEditorHeader();
}

function buildTabs() {
  const tabs = $('ed-tabs');
  tabs.innerHTML = '';
  S.problems.forEach((p, i) => {
    const b = document.createElement('button');
    b.className = 'tab' + (i === S.curProb ? ' active' : '');
    b.innerHTML = `<b>${esc(p.id)}</b>${esc(p.title)}`;
    b.title = p.title;
    b.addEventListener('click', () => switchProblem(i));
    tabs.appendChild(b);
  });
  if (!S.problems.length) $('ed-statement').textContent = '等待房主开始比赛…';
}

function templateFor(p) {
  return `#include <bits/stdc++.h>\nusing namespace std;\n\nint main() {\n    ios::sync_with_stdio(false);\n    cin.tie(nullptr);\n\n    // ${p.id}. ${p.title}\n\n    return 0;\n}\n`;
}

function storageKey(p) {
  return `kyn.code.${S.name}.${p.id}`;
}

function loadCodeFor(i) {
  const p = S.problems[i];
  if (!p) return;
  let c = S.code[i];
  if (c === undefined) {
    try { c = localStorage.getItem(storageKey(p)); } catch (_) { c = null; }
  }
  if (c === null || c === undefined) c = templateFor(p);
  S.code[i] = c;
  $('ed-text').value = c;
  updateGutter();
}

function saveCode() {
  const p = S.problems[S.curProb];
  if (!p) return;
  S.code[S.curProb] = $('ed-text').value;
  try { localStorage.setItem(storageKey(p), S.code[S.curProb]); } catch (_) {}
}

function switchProblem(i) {
  if (i === S.curProb || i < 0 || i >= S.problems.length) return;
  saveCode();
  S.curProb = i;
  buildTabs();
  loadCodeFor(i);
  showStatement();
  updateEditorHeader();
  setResult('idle', '尚未提交');
}

function showStatement() {
  const el = $('ed-statement');
  const p = S.problems[S.curProb];
  if (!p) { el.textContent = '等待房主开始比赛…'; return; }
  el.textContent = `${p.id}. ${p.title}\n${'─'.repeat(24)}\n\n${p.desc}`;
  el.scrollTop = 0;
}

function updateGutter() {
  const ta = $('ed-text');
  const lines = ta.value.split('\n').length;
  let out = '';
  for (let i = 1; i <= lines; i++) out += i + '\n';
  $('ed-gutter').textContent = out;
  $('ed-gutter').scrollTop = ta.scrollTop;
}

function setResult(kind, text) {
  const el = $('ed-result');
  el.className = 'ed-result ' + kind;
  el.textContent = text;
}

function renderRecords() {
  const box = $('ed-subs');
  box.innerHTML = '';
  S.records.slice(0, 12).forEach((r, idx) => {
    const p = S.problems[r.p] || { id: '?' };
    const d = document.createElement('div');
    d.className = 'ed-sub';
    d.innerHTML = `<span class="v ${esc(r.verdict)}">${esc(r.verdict)}</span>` +
      `<span>${esc(p.id)} 题 · ${r.score} 分</span>` +
      `<span class="d">${esc(r.detail || '')}</span>`;
    box.appendChild(d);
  });
}

function updateEditorHeader() {
  const seated = S.seated >= 0;
  if (seated) $('ed-seat').textContent = `${pad2(S.seated + 1)} 号机位`;
  const st = $('ed-status');
  const running = S.phase === 'running';
  if (running) st.textContent = '比赛进行中 · 可提交评测';
  else if (S.phase === 'lobby') st.textContent = '候考中 · 等待房主开始比赛';
  else st.textContent = '比赛已结束 · 仅可查看代码';
  $('ed-submit').disabled = !running;
  $('ed-text').readOnly = !running;
  const p = S.problems[S.curProb];
  $('ed-file').textContent = p ? `${p.id}.cpp` : 'main.cpp';
}

function updateTimers() {
  const fmtLeft = fmt(S.left);
  const t = $('hud-timer');
  const et = $('ed-timer');
  if (S.phase === 'running') {
    t.textContent = fmtLeft;
    t.className = 'pill timer running' + (S.left <= 60 ? ' danger' : S.left <= 300 ? ' warn' : '');
    t.classList.remove('idle');
    et.textContent = fmtLeft;
    et.className = 'ed-timer' + (S.left <= 60 ? ' danger' : S.left <= 300 ? ' warn' : '');
  } else if (S.phase === 'lobby') {
    t.textContent = '未开赛';
    t.className = 'pill timer idle';
    et.textContent = '--:--';
    et.className = 'ed-timer';
  } else {
    t.textContent = '已结束';
    t.className = 'pill timer idle';
    et.textContent = '00:00';
    et.className = 'ed-timer';
  }
  updateWall();
}

function updateWall() {
  if (!S.inGame) { setWallScreenIdle(); return; }
  const n = S.players.size;
  if (S.phase === 'running') {
    scene.setWallScreen({
      title: 'KYN · OI 模拟赛 · 进行中',
      big: fmt(S.left),
      sub: `${n} 名考生正在作答 · 祝好运`,
    });
  } else if (S.phase === 'lobby') {
    scene.setWallScreen({
      title: 'KYN · OI 模拟赛',
      big: '候考中',
      sub: `${n} 名考生已入场 · 等待房主开始比赛`,
    });
  } else {
    scene.setWallScreen({ title: 'KYN · OI 模拟赛', big: '已结束', sub: `${n} 名考生 · 查看榜单` });
  }
}

function setWallScreenIdle() {
  scene.setWallScreen({ title: 'KYN · OI 模拟考场', big: '候考中', sub: '等待考生入场' });
}

function updateHud() {
  const phaseText = S.phase === 'running' ? '比赛进行中' : S.phase === 'ended' ? '比赛已结束' : '候考中';
  $('hud-phase').textContent = phaseText;
  $('hud-count').textContent = S.inGame ? S.players.size : 0;

  const isHost = S.inGame && S.myId === S.hostId;
  const showHostBar = isHost && S.phase !== 'running';
  $('host-bar').classList.toggle('hidden', !showHostBar);
  $('btn-start').textContent = S.phase === 'ended' ? '重新开始比赛' : '开始比赛';

  let myTotal = 0;
  for (const r of S.board) if (r.id === S.myId) myTotal = r.total;
  $('hud-me').textContent = S.inGame ? `${S.name}${isHost ? '（房主）' : ''} · 当前总分 ${myTotal}` : '';

  refreshClickTip();
}

function refreshClickTip() {
  const locked = document.pointerLockElement === scene.canvas;
  const show = S.inGame && S.seated < 0 && !anyOverlayOpen() && !locked;
  $('click-tip').classList.toggle('hidden', !show);
  scene.inputEnabled = locked && S.seated < 0 && S.inGame && S.phase !== undefined;
}

// ------------------------------------------------------------------ seating
function onSitOk(seat) {
  if (seat < 0 || seat >= SEATS.length) return;
  S.seated = seat;
  scene.seat = seat;
  scene.inputEnabled = false;
  if (document.pointerLockElement === scene.canvas) document.exitPointerLock();

  $('editor').classList.remove('hidden');
  $('hint').classList.add('hidden');
  $('click-tip').classList.add('hidden');
  $('menu').classList.add('hidden');

  updateEditorHeader();
  updateTimers();
  showStatement();
  if (S.problems.length && S.code[S.curProb] === undefined) loadCodeFor(S.curProb);
  setResult('idle', S.phase === 'running' ? '尚未提交' : '比赛尚未开始，可以先熟悉一下题目');
  renderRecords();
  setTimeout(() => { try { $('ed-text').focus(); } catch (_) {} }, 30);
}

function standUp() {
  if (S.seated < 0) return;
  sendMsg({ t: 'stand' });
}

function onStandOk() {
  const seat = S.seated;
  saveCode();
  S.seated = -1;
  scene.seat = -1;
  scene.inputEnabled = false;
  if (seat >= 0) {
    scene.pos.set(SEATS[seat].x, 0, SEATS[seat].z + 1.65);
    scene.vy = 0;
    scene.yaw = 0;
    scene.pitch = 0;
  }
  $('editor').classList.add('hidden');
  refreshClickTip();
}

// ------------------------------------------------------------------ editor events
function initEditor() {
  const ta = $('ed-text');
  ta.addEventListener('input', () => {
    updateGutter();
    saveCode();
  });
  ta.addEventListener('scroll', () => { $('ed-gutter').scrollTop = ta.scrollTop; });
  ta.addEventListener('keydown', (e) => {
    if (e.key === 'Tab') {
      e.preventDefault();
      const s = ta.selectionStart, en = ta.selectionEnd;
      const v = ta.value;
      ta.value = v.slice(0, s) + '    ' + v.slice(en);
      ta.selectionStart = ta.selectionEnd = s + 4;
      updateGutter();
      saveCode();
    } else if (e.key === 'Enter' && (e.ctrlKey || e.metaKey)) {
      e.preventDefault();
      submitCode();
    }
  });
  $('ed-submit').addEventListener('click', submitCode);
  $('ed-stand').addEventListener('click', standUp);

  window.addEventListener('keydown', (e) => {
    if (e.code === 'Tab') {
      if (!S.inGame || S.seated >= 0 || !$('editor').classList.contains('hidden')) return;
      e.preventDefault();
      toggleBoard();
    } else if (e.code === 'Escape') {
      if (S.seated >= 0) {
        e.preventDefault();
        standUp();
      }
    }
  });
}

function submitCode() {
  if (S.seated < 0) return;
  if (S.phase !== 'running') { toast('比赛尚未开始或已结束', 'warn'); setResult('warn', '当前不在比赛时间内，无法提交'); return; }
  saveCode();
  const p = S.problems[S.curProb];
  const code = $('ed-text').value;
  if (!p) return;
  if (!code.trim()) { toast('代码为空', 'warn'); return; }
  setResult('pending', `已提交 ${p.id} 题，正在编译评测…（结果将在此显示）`);
  sendMsg({ t: 'submit', p: S.curProb, code });
}

function onJudge(msg) {
  const p = S.problems[msg.p] || { id: '?' };
  if (msg.pid === S.myId) {
    S.records.unshift({ p: msg.p, verdict: msg.verdict, score: msg.score, detail: msg.detail, timeMs: msg.timeMs });
    S.records = S.records.slice(0, 30);
    renderRecords();
    const ok = msg.verdict === 'AC';
    setResult(ok ? 'ok' : 'bad', `${p.id} 题 · ${msg.verdict} · ${msg.score} 分\n${msg.detail || ''}`);
    toast(`${p.id} 题：${msg.verdict}（${msg.score} 分）`, ok ? 'ok' : 'warn');
  } else if (msg.verdict === 'AC') {
    toast(`${msg.name} 通过了 ${p.id} 题`, 'info');
  }
}

// ------------------------------------------------------------------ board / menu
function renderBoard() {
  const rows = S.board || [];
  const body = $('board-body');
  if (!rows.length) {
    body.innerHTML = '<div class="empty">暂无考生成绩</div>';
    return;
  }
  const probs = S.problems || [];
  let h = '<table class="board-table"><thead><tr><th>排名</th><th class="name">选手</th>';
  probs.forEach((p) => { h += `<th title="${esc(p.title)}">${esc(p.id)} 题</th>`; });
  h += '<th>总分</th></tr></thead><tbody>';
  rows.forEach((r, i) => {
    const me = r.id === S.myId ? ' class="me"' : '';
    h += `<tr${me}><td class="rank">${i + 1}</td><td class="name">${esc(r.name)}${r.id === S.hostId ? '<span class="host-tag">房主</span>' : ''}</td>`;
    (r.scores || []).forEach((v) => {
      h += `<td class="${v >= 100 ? 'full' : v > 0 ? 'part' : 'zero'}">${v}</td>`;
    });
    h += `<td class="total">${r.total}</td></tr>`;
  });
  h += '</tbody></table>';
  body.innerHTML = h;
}

function openBoard() {
  $('board').classList.remove('hidden');
  renderBoard();
  if (document.pointerLockElement === scene.canvas) document.exitPointerLock();
  refreshClickTip();
}

function closeBoard() {
  $('board').classList.add('hidden');
  refreshClickTip();
}

function toggleBoard() {
  if ($('board').classList.contains('hidden')) openBoard();
  else closeBoard();
}

function showMenu() {
  if (S.seated >= 0) return;
  $('menu').classList.remove('hidden');
  refreshClickTip();
}

function hideMenu() {
  $('menu').classList.add('hidden');
  refreshClickTip();
}

// ------------------------------------------------------------------ pointer lock & canvas
function initPointer() {
  scene.canvas.addEventListener('click', () => {
    if (!S.inGame || S.seated >= 0) return;
    if (anyOverlayOpen()) return;
    scene.lock();
  });

  document.addEventListener('pointerlockchange', () => {
    const locked = document.pointerLockElement === scene.canvas;
    if (locked) {
      $('menu').classList.add('hidden');
      $('click-tip').classList.add('hidden');
      scene.inputEnabled = true;
    } else {
      scene.inputEnabled = false;
      scene.keys.clear();
      if (S.inGame && S.seated < 0 && !anyOverlayOpen()) showMenu();
      refreshClickTip();
    }
  });
}

function initSceneCallbacks() {
  scene.onInteract = (seat) => {
    sendMsg({ t: 'sit', seat });
  };
  scene.onHintChange = (seat) => {
    const el = $('hint');
    if (seat >= 0 && S.inGame && S.seated < 0) {
      el.textContent = `按 E 入座 · ${pad2(seat + 1)} 号机位`;
      el.classList.remove('hidden');
    } else {
      el.classList.add('hidden');
    }
  };
}

// ------------------------------------------------------------------ misc wiring
function initMisc() {
  $('btn-start').addEventListener('click', () => {
    const duration = parseInt($('duration').value, 10) || 1800;
    sendMsg({ t: 'start', duration });
  });
  $('btn-reload').addEventListener('click', () => {
    sendMsg({ t: 'reload' });
  });
  $('btn-board-close').addEventListener('click', closeBoard);
  $('btn-board2').addEventListener('click', () => { hideMenu(); openBoard(); });
  $('btn-resume').addEventListener('click', () => { hideMenu(); refreshClickTip(); });
  $('btn-leave').addEventListener('click', () => resetToLauncher('已离开考场', false));

  // send local position ~20 times per second
  setInterval(() => {
    if (!S.inGame || S.seated >= 0) return;
    const p = scene.pos;
    sendMsg({ t: 'pos', x: r3(p.x), y: r3(p.y), z: r3(p.z), yaw: r3(scene.yaw) });
  }, 50);

  window.addEventListener('resize', () => refreshClickTip());
}

// ------------------------------------------------------------------ boot
initLauncher();
initEditor();
initPointer();
initSceneCallbacks();
initMisc();
updateTimers();
setWallScreenIdle();
toCpp({ cmd: 'log', msg: 'boot ok url=' + location.href + ' bridge=' + !!bridge });