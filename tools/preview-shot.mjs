// Preview harness: serves H:/Kyn/web over HTTP and drives headless Edge through
// CDP to screenshot the whole UI flow (launcher -> lobby -> contest -> editor -> result).
// Usage: node tools/preview-shot.mjs <outDir>
import http from 'node:http';
import fs from 'node:fs';
import path from 'node:path';
import os from 'node:os';
import { spawn } from 'node:child_process';

const ROOT = 'H:/Kyn/web';
const OUT = process.argv[2] || path.join(os.tmpdir(), 'kyn-preview');
const HTTP_PORT = 8777;
const DEBUG_PORT = 9333;
const EDGE = 'C:/Program Files (x86)/Microsoft/Edge/Application/msedge.exe';

fs.mkdirSync(OUT, { recursive: true });

const MIME = {
  '.html': 'text/html; charset=utf-8',
  '.js': 'text/javascript; charset=utf-8',
  '.css': 'text/css; charset=utf-8',
  '.png': 'image/png',
  '.json': 'application/json',
};

const server = http.createServer((req, res) => {
  let p = decodeURIComponent((req.url || '/').split('?')[0]);
  if (p === '/') p = '/index.html';
  const file = path.normalize(path.join(ROOT, p));
  if (!file.startsWith(path.normalize(ROOT))) { res.writeHead(403); res.end(); return; }
  fs.readFile(file, (err, data) => {
    if (err) { res.writeHead(404); res.end('not found: ' + p); return; }
    res.writeHead(200, { 'Content-Type': MIME[path.extname(file)] || 'application/octet-stream' });
    res.end(data);
  });
});

const sleep = (ms) => new Promise((r) => setTimeout(r, ms));

async function main() {
  await new Promise((r) => server.listen(HTTP_PORT, '127.0.0.1', r));
  const profile = path.join(os.tmpdir(), 'kyn-preview-profile-' + Date.now());
  const proc = spawn(EDGE, [
    '--headless=new', '--remote-debugging-port=' + DEBUG_PORT,
    '--user-data-dir=' + profile, '--window-size=1366,860',
    '--no-first-run', '--disable-extensions', '--disable-sync',
    '--enable-unsafe-swiftshader', '--use-angle=swiftshader',
    '--hide-scrollbars', 'about:blank',
  ], { stdio: 'ignore' });

  let target = null;
  for (let i = 0; i < 40 && !target; i++) {
    await sleep(300);
    try {
      const list = await (await fetch(`http://127.0.0.1:${DEBUG_PORT}/json/list`)).json();
      target = list.find((t) => t.type === 'page');
    } catch (_) { /* not ready */ }
  }
  if (!target) throw new Error('edge devtools not reachable');

  const ws = new WebSocket(target.webSocketDebuggerUrl);
  await new Promise((res, rej) => { ws.onopen = res; ws.onerror = rej; });
  let seq = 0;
  const pending = new Map();
  const logs = [];
  ws.onmessage = (ev) => {
    const msg = JSON.parse(ev.data);
    if (msg.id && pending.has(msg.id)) {
      const { resolve, reject } = pending.get(msg.id);
      pending.delete(msg.id);
      if (msg.error) reject(new Error(JSON.stringify(msg.error)));
      else resolve(msg.result);
    } else if (msg.method === 'Runtime.exceptionThrown') {
      const d = msg.params.exceptionDetails;
      logs.push('EXCEPTION: ' + (d.exception && d.exception.description || d.text));
    } else if (msg.method === 'Runtime.consoleAPICalled') {
      logs.push('console.' + msg.params.type + ': ' + msg.params.args.map((a) => a.value ?? a.description ?? '').join(' '));
    } else if (msg.method === 'Log.entryAdded') {
      logs.push('log[' + msg.params.entry.level + ']: ' + msg.params.entry.text + ' ' + (msg.params.entry.url || ''));
    }
  };
  const send = (method, params = {}) => new Promise((resolve, reject) => {
    const id = ++seq;
    pending.set(id, { resolve, reject });
    ws.send(JSON.stringify({ id, method, params }));
  });
  const evalJs = async (expression) => {
    const r = await send('Runtime.evaluate', { expression, awaitPromise: true, returnByValue: true });
    if (r.exceptionDetails) logs.push('EVAL ERR: ' + (r.exceptionDetails.exception && r.exceptionDetails.exception.description));
    return r.result && r.result.value;
  };
  const shot = async (name) => {
    const r = await send('Page.captureScreenshot', { format: 'png' });
    fs.writeFileSync(path.join(OUT, name), Buffer.from(r.data, 'base64'));
    console.log('shot', name);
  };

  await send('Page.enable');
  await send('Runtime.enable');
  await send('Log.enable');
  await send('Emulation.setDeviceMetricsOverride', { width: 1366, height: 860, deviceScaleFactor: 1, mobile: false });

  await send('Page.navigate', { url: `http://127.0.0.1:${HTTP_PORT}/dev/preview.html` });
  await sleep(3200);
  await shot('01_launcher.png');

  await evalJs("document.getElementById('btn-host').click()");
  await sleep(1400);
  await shot('02_lobby.png');

  await evalJs("var d=document.getElementById('duration'); d.value='180'; document.getElementById('btn-start').click()");
  await sleep(1600);
  await shot('03_contest.png');

  await evalJs("window.chrome.webview.postMessage({cmd:'send', m:{t:'sit', seat:2}})");
  await sleep(1400);
  await shot('04_editor.png');

  const code = '#include <bits/stdc++.h>\\nusing namespace std;\\nint main(){long long a,b;cin>>a>>b;cout<<a+b<<"\\\\n";return 0;}\\n';
  await evalJs("(function(){var t=document.getElementById('ed-text');t.value='" + code + "';t.dispatchEvent(new Event('input'));document.getElementById('ed-submit').click();})()");
  await sleep(1600);
  await shot('05_result.png');

  // stand up and open the scoreboard overlay via the Tab key
  await evalJs("document.getElementById('ed-stand').click()");
  await sleep(700);
  await evalJs("window.dispatchEvent(new KeyboardEvent('keydown', {code:'Tab', key:'Tab', bubbles:true}))");
  await sleep(600);
  await shot('06_board.png');
  console.log('--- page logs ---');
  logs.forEach((l) => console.log(l));

  ws.close();
  proc.kill();
  server.close();
}

main().catch((e) => { console.error(e); process.exit(1); });