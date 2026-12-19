// Development-only mock of the C++ (WebView2) bridge so the whole UI can be
// previewed in any Chromium browser without kyn.exe. It mimics the server
// messages that src/server.cpp emits.
(function () {
  const listeners = [];
  const problems = [
    {
      id: 'A', title: 'A + B Problem', timeLimit: 1,
      desc: '【题目描述】\n输入两个整数 a 和 b，输出它们的和。\n\n【输入格式】\n一行，包含两个用空格隔开的整数 a, b。\n\n【输出格式】\n输出一个整数，表示 a + b 的值。\n\n【样例输入】\n1 2\n\n【样例输出】\n3\n\n【数据范围】\n对于 100% 的数据：-10^9 ≤ a, b ≤ 10^9，结果可能超过 int 范围。\n\n本题共 4 个测试点，全部通过得 100 分，按通过比例计部分分。',
    },
    {
      id: 'B', title: '数列求和', timeLimit: 1,
      desc: '【题目描述】\n给定 n 个整数，求它们的和。\n\n【输入格式】\n第一行一个正整数 n。\n第二行 n 个用空格隔开的整数 a1, a2, ..., an。\n\n【输出格式】\n输出一行一个整数，表示所有数的和。\n\n【样例输入】\n5\n1 2 3 4 5\n\n【样例输出】\n15\n\n【数据范围】\n1 ≤ n ≤ 10，|ai| ≤ 10^9。\n\n本题共 4 个测试点，全部通过得 100 分，按通过比例计部分分。',
    },
  ];
  const S = {
    phase: 'lobby', duration: 1800, left: 0,
    meName: '预览考生', scores: [0, 0], mySeat: -1,
    otherName: '同学A', otherSeat: -1, otherScore: [40, 0],
    pos: { x: -2, y: 0, z: 8.2, yaw: 0 }, t0: performance.now(), timerId: 0,
  };

  function emit(obj) { listeners.forEach((fn) => fn({ data: JSON.parse(JSON.stringify(obj)) })); }

  function board() {
    const rows = [
      { id: 1, name: S.meName, total: S.scores[0] + S.scores[1], scores: [...S.scores] },
      { id: 2, name: S.otherName, total: S.otherScore[0] + S.otherScore[1], scores: [...S.otherScore] },
    ].sort((a, b) => b.total - a.total || a.id - b.id);
    emit({ t: 'board', rows });
  }

  setInterval(() => {
    const t = (performance.now() - S.t0) / 1000;
    const ox = Math.sin(t * 0.45) * 4.5;
    const oz = 1.0 + Math.cos(t * 0.45) * 1.4;
    const ps = [
      [1, S.pos.x, S.pos.y, S.pos.z, S.pos.yaw, S.mySeat],
      [2, ox, 0, oz, t * 0.5, S.otherSeat],
    ];
    emit({ t: 'state', ps });
  }, 66);

  function handle(obj) {
    if (!obj || typeof obj !== 'object') return;
    if (obj.cmd === 'host' || obj.cmd === 'join') {
      setTimeout(() => {
        S.meName = obj.name || S.meName;
        emit({
          t: 'welcome', id: 1, hostId: 1, phase: S.phase, duration: S.duration, left: S.left,
          problems,
          players: [{ id: 2, name: S.otherName }],
          board: [
            { id: 1, name: S.meName, total: 0, scores: [0, 0] },
            { id: 2, name: S.otherName, total: 0, scores: [0, 0] },
          ],
        });
      }, 150);
      return;
    }
    if (obj.cmd === 'leave') return;
    if (obj.cmd !== 'send') return;
    const m = obj.m || {};
    switch (m.t) {
      case 'pos':
        S.pos = { x: m.x, y: m.y, z: m.z, yaw: m.yaw };
        break;
      case 'sit':
        S.mySeat = m.seat;
        setTimeout(() => emit({ t: 'sitok', seat: m.seat }), 30);
        break;
      case 'stand':
        S.mySeat = -1;
        emit({ t: 'standok' });
        break;
      case 'reload':
        emit({ t: 'toast', msg: '题库无变化：共 ' + problems.length + ' 题' });
        break;
      case 'start':
        S.phase = 'running';
        S.duration = m.duration || 1800;
        S.left = S.duration;
        S.scores = [0, 0];
        S.otherScore = [40, 0];
        emit({ t: 'contest', phase: 'running', duration: S.duration, left: S.left, problems });
        board();
        clearInterval(S.timerId);
        S.timerId = setInterval(() => {
          if (S.phase !== 'running') return;
          S.left -= 1;
          emit({ t: 'timer', left: S.left });
        }, 1000);
        break;
      case 'submit':
        setTimeout(() => {
          S.scores[m.p] = 100;
          emit({
            t: 'judge', pid: 1, name: S.meName, p: m.p, verdict: 'AC', score: 100, timeMs: 14,
            detail: '通过全部 4 个测试点 · 最长用时 14 ms',
          });
          board();
        }, 700);
        break;
    }
  }

  window.chrome = window.chrome || {};
  window.chrome.webview = {
    postMessage(obj) { handle(obj); },
    addEventListener(type, fn) { if (type === 'message') listeners.push(fn); },
  };
})();