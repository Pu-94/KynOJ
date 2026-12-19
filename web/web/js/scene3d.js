import * as THREE from '../vendor/three.module.min.js';

export const ROOM = { W: 24, D: 18, H: 4.2 };
export const SEAT_COLS = 5;
export const SEAT_ROWS = 4;

// Must match src/server.cpp: SeatX = -8 + col*4, SeatZ = -4.5 + row*3
export const SEATS = [];
for (let r = 0; r < SEAT_ROWS; r++) {
  for (let c = 0; c < SEAT_COLS; c++) {
    SEATS.push({ x: -8 + c * 4, z: -4.5 + r * 3 });
  }
}

const EYE = 1.64;
const RADIUS = 0.34;
const GRAVITY = -22;
const JUMP_V = 7.2;
const WALK = 4.4;
const RUN = 6.8;
export const SPAWN = { x: -2, z: 8.2 };

const AVATAR_COLORS = [
  0x5eead4, 0xfbbf24, 0xf472b6, 0x60a5fa, 0xa78bfa,
  0xf87171, 0x34d399, 0xfb923c, 0x93c5fd, 0xfacc15,
];

function clamp(v, a, b) { return Math.max(a, Math.min(b, v)); }

export class Scene3D {
  constructor(canvas) {
    this.canvas = canvas;
    this.renderer = new THREE.WebGLRenderer({ canvas, antialias: true });
    this.renderer.setPixelRatio(Math.min(window.devicePixelRatio || 1, 2));

    this.scene = new THREE.Scene();
    this.scene.background = new THREE.Color(0x0a0e15);
    this.camera = new THREE.PerspectiveCamera(72, 1, 0.05, 140);
    this.camera.rotation.order = 'YXZ';
    this.camera.position.set(SPAWN.x, EYE, SPAWN.z);

    // local player
    this.pos = new THREE.Vector3(SPAWN.x, 0, SPAWN.z);
    this.vy = 0;
    this.yaw = 0;
    this.pitch = 0;
    this.seat = -1;          // >= 0 while seated
    this.active = false;     // in game (HUD visible)
    this.inputEnabled = false; // pointer locked and free to move
    this.keys = new Set();

    this.myId = 0;
    this.names = new Map();
    this.avatars = new Map(); // id -> { group, bodyMat, ... }
    this.occupied = new Set();
    this.nearestSeat = -1;

    this.onInteract = null;     // (seatIndex) => void
    this.onHintChange = null;   // (seatIndex) => void

    this._lastWall = '';
    this._buildRoom();
    this._buildSeats();
    this._bindInput();

    window.addEventListener('resize', () => this.resize());

    this._last = performance.now();
    this._tick = this._tick.bind(this);
    requestAnimationFrame(this._tick);
    this.resize();
    this.setWallScreen({ title: 'KYN · OI 模拟考场', big: '候考中', sub: '' });
  }

  // ------------------------------------------------------------ textures / labels
  _floorTexture() {
    const c = document.createElement('canvas');
    c.width = c.height = 256;
    const g = c.getContext('2d');
    g.fillStyle = '#1d2735';
    g.fillRect(0, 0, 256, 256);
    g.strokeStyle = '#28364a';
    g.lineWidth = 4;
    g.strokeRect(2, 2, 252, 252);
    g.fillStyle = '#212d3d';
    g.fillRect(0, 0, 128, 128);
    g.fillRect(128, 128, 128, 128);
    g.strokeStyle = '#2e3e55';
    g.lineWidth = 2;
    g.strokeRect(0, 0, 129, 129);
    g.strokeRect(128, 128, 129, 129);
    const t = new THREE.CanvasTexture(c);
    t.wrapS = t.wrapT = THREE.RepeatWrapping;
    t.colorSpace = THREE.SRGBColorSpace;
    t.anisotropy = 4;
    return t;
  }

  _makeLabel(text, color, w, h) {
    const c = document.createElement('canvas');
    c.width = 256; c.height = 64;
    const g = c.getContext('2d');
    g.clearRect(0, 0, 256, 64);
    g.fillStyle = 'rgba(8, 13, 21, 0.78)';
    const r = 16;
    g.beginPath();
    g.moveTo(r, 4); g.lineTo(256 - r, 4); g.quadraticCurveTo(252, 4, 252, 4 + r);
    g.lineTo(252, 60 - r); g.quadraticCurveTo(252, 60, 256 - r, 60);
    g.lineTo(r, 60); g.quadraticCurveTo(4, 60, 4, 60 - r);
    g.lineTo(4, 4 + r); g.quadraticCurveTo(4, 4, r, 4);
    g.closePath();
    g.fill();
    g.strokeStyle = color;
    g.lineWidth = 3;
    g.stroke();
    g.fillStyle = color;
    g.font = 'bold 34px "Segoe UI", "Microsoft YaHei", sans-serif';
    g.textAlign = 'center';
    g.textBaseline = 'middle';
    g.fillText(text, 128, 34);
    const tex = new THREE.CanvasTexture(c);
    tex.colorSpace = THREE.SRGBColorSpace;
    const mat = new THREE.SpriteMaterial({ map: tex, transparent: true, depthWrite: false });
    const sp = new THREE.Sprite(mat);
    sp.scale.set(w, h, 1);
    return sp;
  }

  // ------------------------------------------------------------ room
  _buildRoom() {
    const { W, D, H } = ROOM;

    // floor
    const floorMat = new THREE.MeshStandardMaterial({ map: this._floorTexture(), roughness: 0.82, metalness: 0.08 });
    floorMat.map.repeat.set(W / 2, D / 2);
    const floor = new THREE.Mesh(new THREE.PlaneGeometry(W, D), floorMat);
    floor.rotation.x = -Math.PI / 2;
    this.scene.add(floor);

    // ceiling
    const ceil = new THREE.Mesh(
      new THREE.PlaneGeometry(W, D),
      new THREE.MeshStandardMaterial({ color: 0x121821, roughness: 1 })
    );
    ceil.rotation.x = Math.PI / 2;
    ceil.position.y = H;
    this.scene.add(ceil);

    // walls
    const wallMat = new THREE.MeshStandardMaterial({ color: 0x2a3546, roughness: 0.92 });
    const wallFrontMat = new THREE.MeshStandardMaterial({ color: 0x1b2534, roughness: 0.9 });
    const mk = (w, h, d, x, y, z, mat) => {
      const m = new THREE.Mesh(new THREE.BoxGeometry(w, h, d), mat || wallMat);
      m.position.set(x, y, z);
      this.scene.add(m);
      return m;
    };
    mk(W + 0.6, H, 0.3, 0, H / 2, -D / 2 - 0.15, wallFrontMat); // front (screen wall)
    mk(W + 0.6, H, 0.3, 0, H / 2, D / 2 + 0.15);              // back
    mk(0.3, H, D + 0.6, -W / 2 - 0.15, H / 2, 0);              // left
    mk(0.3, H, D + 0.6, W / 2 + 0.15, H / 2, 0);               // right

    // decorative wall stripes
    const stripeMat = new THREE.MeshBasicMaterial({ color: 0x2dd4bf });
    for (const sx of [-W / 2 + 0.01, W / 2 - 0.01]) {
      const st = new THREE.Mesh(new THREE.PlaneGeometry(0.05, H - 0.8), stripeMat);
      st.position.set(sx, H / 2, D / 2 - 0.01);
      st.rotation.y = sx < 0 ? Math.PI / 2 : -Math.PI / 2;
      this.scene.add(st);
    }

    // big wall screen on the front wall
    this.screenCanvas = document.createElement('canvas');
    this.screenCanvas.width = 1024;
    this.screenCanvas.height = 384;
    this.screenTex = new THREE.CanvasTexture(this.screenCanvas);
    this.screenTex.colorSpace = THREE.SRGBColorSpace;
    const screen = new THREE.Mesh(
      new THREE.PlaneGeometry(8.6, 3.22),
      new THREE.MeshBasicMaterial({ map: this.screenTex })
    );
    screen.position.set(0, 2.55, -D / 2 + 0.075);
    this.scene.add(screen);

    const frame = new THREE.Mesh(
      new THREE.BoxGeometry(8.9, 3.5, 0.08),
      new THREE.MeshStandardMaterial({ color: 0x080b10, roughness: 0.5, metalness: 0.4 })
    );
    frame.position.set(0, 2.55, -D / 2 + 0.03);
    this.scene.add(frame);

    // ceiling lamps (emissive panels)
    const lampMat = new THREE.MeshBasicMaterial({ color: 0xdcf1ff });
    for (const lx of [-8, -2.7, 2.7, 8]) {
      for (const lz of [-5.2, 0.8, 6.6]) {
        const lamp = new THREE.Mesh(new THREE.PlaneGeometry(2.4, 0.55), lampMat);
        lamp.rotation.x = Math.PI / 2;
        lamp.position.set(lx, H - 0.02, lz);
        this.scene.add(lamp);
      }
    }

    // lighting
    this.scene.add(new THREE.HemisphereLight(0xcfe0ff, 0x1c2433, 1.05));
    const dir = new THREE.DirectionalLight(0xffffff, 1.7);
    dir.position.set(6, 13, 8);
    this.scene.add(dir);
    const dir2 = new THREE.DirectionalLight(0x8fb8ff, 0.55);
    dir2.position.set(-7, 9, -8);
    this.scene.add(dir2);

    // podium near the screen
    const podium = new THREE.Mesh(
      new THREE.BoxGeometry(2.6, 0.95, 0.8),
      new THREE.MeshStandardMaterial({ color: 0x36445a, roughness: 0.7, metalness: 0.15 })
    );
    podium.position.set(0, 0.475, -7.7);
    this.scene.add(podium);
    const podiumTop = new THREE.Mesh(
      new THREE.BoxGeometry(2.8, 0.06, 0.95),
      new THREE.MeshStandardMaterial({ color: 0x4a5c78, roughness: 0.5 })
    );
    podiumTop.position.set(0, 0.98, -7.7);
    this.scene.add(podiumTop);
    this.podiumBox = { minX: -1.45, maxX: 1.45, minZ: -8.25, maxZ: -7.15 };

    // entrance mat on the back wall
    const door = new THREE.Mesh(
      new THREE.PlaneGeometry(1.8, 2.5),
      new THREE.MeshStandardMaterial({ color: 0x0f1722, roughness: 0.8 })
    );
    door.position.set(0, 1.25, D / 2 - 0.01);
    door.rotation.y = Math.PI;
    this.scene.add(door);
    const exitSign = this._makeLabel('出口 EXIT', '#5eead4', 1.6, 0.4);
    exitSign.position.set(0, 2.8, D / 2 - 0.1);
    exitSign.rotation.y = Math.PI;
    this.scene.add(exitSign);
  }

  // ------------------------------------------------------------ desks & chairs
  _buildSeats() {
    const group = new THREE.Group();
    this.scene.add(group);

    const woodMat = new THREE.MeshStandardMaterial({ color: 0x93a4b8, roughness: 0.6, metalness: 0.2 });
    const darkMat = new THREE.MeshStandardMaterial({ color: 0x1a222d, roughness: 0.55, metalness: 0.35 });
    const chairMat = new THREE.MeshStandardMaterial({ color: 0x22303f, roughness: 0.7 });
    const screenMat = new THREE.MeshStandardMaterial({
      color: 0x16304f, emissive: 0x2f7fe0, emissiveIntensity: 1.25, roughness: 0.25,
    });

    this.obstacles = [];
    SEATS.forEach((s, i) => {
      const g = new THREE.Group();
      g.position.set(s.x, 0, s.z);

      const top = new THREE.Mesh(new THREE.BoxGeometry(1.7, 0.06, 0.8), woodMat);
      top.position.y = 0.74;
      g.add(top);
      for (const sx of [-0.78, 0.78]) {
        const leg = new THREE.Mesh(new THREE.BoxGeometry(0.05, 0.72, 0.72), darkMat);
        leg.position.set(sx, 0.36, 0);
        g.add(leg);
      }

      // monitor
      const base = new THREE.Mesh(new THREE.BoxGeometry(0.3, 0.02, 0.2), darkMat);
      base.position.set(0, 0.78, -0.16);
      g.add(base);
      const neck = new THREE.Mesh(new THREE.BoxGeometry(0.055, 0.2, 0.04), darkMat);
      neck.position.set(0, 0.88, -0.18);
      g.add(neck);
      const panel = new THREE.Mesh(new THREE.BoxGeometry(0.68, 0.4, 0.04), darkMat);
      panel.position.set(0, 1.16, -0.15);
      g.add(panel);
      const sn = new THREE.Mesh(new THREE.PlaneGeometry(0.62, 0.34), screenMat);
      sn.position.set(0, 1.16, -0.128);
      g.add(sn);

      // keyboard + mouse pad
      const kb = new THREE.Mesh(new THREE.BoxGeometry(0.46, 0.02, 0.16), darkMat);
      kb.position.set(-0.08, 0.78, 0.14);
      g.add(kb);

      // chair
      const seat = new THREE.Mesh(new THREE.BoxGeometry(0.52, 0.07, 0.5), chairMat);
      seat.position.set(0, 0.46, 0.88);
      g.add(seat);
      const back = new THREE.Mesh(new THREE.BoxGeometry(0.52, 0.54, 0.06), chairMat);
      back.position.set(0, 0.78, 1.14);
      g.add(back);
      const pole = new THREE.Mesh(new THREE.BoxGeometry(0.07, 0.44, 0.07), darkMat);
      pole.position.set(0, 0.22, 0.88);
      g.add(pole);
      const foot = new THREE.Mesh(new THREE.BoxGeometry(0.5, 0.04, 0.5), darkMat);
      foot.position.set(0, 0.02, 0.88);
      g.add(foot);

      // seat number floating above the chair
      const label = this._makeLabel(String(i + 1).padStart(2, '0'), '#5eead4', 0.54, 0.28);
      label.position.set(0, 1.66, 0.88);
      g.add(label);

      group.add(g);
      this.obstacles.push({ minX: s.x - 0.88, maxX: s.x + 0.88, minZ: s.z - 0.42, maxZ: s.z + 1.2 });
    });
    this.obstacles.push(this.podiumBox);
  }

  // ------------------------------------------------------------ wall screen
  setWallScreen({ title = 'KYN · OI 模拟赛场', big = '', sub = '' }) {
    const key = `${title}|${big}|${sub}`;
    if (key === this._lastWall) return;
    this._lastWall = key;
    const c = this.screenCanvas;
    const g = c.getContext('2d');
    const W = c.width, H = c.height;
    const grad = g.createLinearGradient(0, 0, W, H);
    grad.addColorStop(0, '#071424');
    grad.addColorStop(0.55, '#0b1d36');
    grad.addColorStop(1, '#0a1730');
    g.fillStyle = grad;
    g.fillRect(0, 0, W, H);

    // grid pattern
    g.strokeStyle = 'rgba(70, 130, 190, 0.12)';
    g.lineWidth = 1;
    for (let x = 0; x < W; x += 32) { g.beginPath(); g.moveTo(x, 0); g.lineTo(x, H); g.stroke(); }
    for (let y = 0; y < H; y += 32) { g.beginPath(); g.moveTo(0, y); g.lineTo(W, y); g.stroke(); }

    g.strokeStyle = '#2b5585';
    g.lineWidth = 6;
    g.strokeRect(8, 8, W - 16, H - 16);

    g.textAlign = 'center';
    g.fillStyle = '#7dd3fc';
    g.font = 'bold 46px "Segoe UI", "Microsoft YaHei", sans-serif';
    g.fillText(title, W / 2, 82);

    g.fillStyle = '#e0f2fe';
    g.font = 'bold 156px Consolas, "Cascadia Mono", monospace';
    g.fillText(big, W / 2, 246);

    g.fillStyle = '#93c5fd';
    g.font = '36px "Segoe UI", "Microsoft YaHei", sans-serif';
    g.fillText(sub, W / 2, 338);

    this.screenTex.needsUpdate = true;
  }

  // ------------------------------------------------------------ network glue
  setMyId(id) { this.myId = id; }

  setNames(map) {
    this.names = map;
    // refresh avatar labels
    for (const [id, a] of this.avatars) {
      if (a.label) {
        a.group.remove(a.label);
        const tex = a.label.material.map;
        a.label.material.dispose();
        if (tex) tex.dispose();
        a.label = this._makeLabel(this.names.get(id) || ('#' + id), '#e2ecf7', 1.5, 0.375);
        a.label.position.set(0, 2.08, 0);
        a.group.add(a.label);
      }
    }
  }

  reset() {
    for (const [, a] of this.avatars) this.scene.remove(a.group);
    this.avatars.clear();
    this.names = new Map();
    this.occupied = new Set();
    this.myId = 0;
    this.active = false;
    this.inputEnabled = false;
    this.seat = -1;
    this.pos.set(SPAWN.x, 0, SPAWN.z);
    this.vy = 0;
    this.yaw = 0;
    this.pitch = 0;
    this.keys.clear();
    this.nearestSeat = -1;
    if (this.onHintChange) this.onHintChange(-1);
  }

  _avatarFor(id) {
    let a = this.avatars.get(id);
    if (a) return a;
    const color = AVATAR_COLORS[(id - 1) % AVATAR_COLORS.length];
    const group = new THREE.Group();
    const bodyMat = new THREE.MeshStandardMaterial({ color, roughness: 0.55, metalness: 0.1 });
    const skinMat = new THREE.MeshStandardMaterial({ color: 0xf2c9a5, roughness: 0.7 });
    const darkMat = new THREE.MeshStandardMaterial({ color: 0x1b2430, roughness: 0.7 });

    const body = new THREE.Mesh(new THREE.BoxGeometry(0.46, 0.72, 0.28), bodyMat);
    body.position.y = 0.94;
    group.add(body);
    for (const sx of [-0.3, 0.3]) {
      const arm = new THREE.Mesh(new THREE.BoxGeometry(0.11, 0.58, 0.13), bodyMat);
      arm.position.set(sx, 1.0, 0);
      group.add(arm);
    }
    const head = new THREE.Mesh(new THREE.BoxGeometry(0.3, 0.3, 0.3), skinMat);
    head.position.y = 1.5;
    group.add(head);
    const hair = new THREE.Mesh(new THREE.BoxGeometry(0.33, 0.1, 0.33), darkMat);
    hair.position.y = 1.67;
    group.add(hair);
    for (const sx of [-0.12, 0.12]) {
      const leg = new THREE.Mesh(new THREE.BoxGeometry(0.16, 0.56, 0.18), darkMat);
      leg.position.set(sx, 0.28, 0);
      group.add(leg);
    }
    const label = this._makeLabel(this.names.get(id) || ('#' + id), '#e2ecf7', 1.5, 0.375);
    label.position.set(0, 2.08, 0);
    group.add(label);

    this.scene.add(group);
    a = { group, label, bodyMat, color };
    this.avatars.set(id, a);
    return a;
  }

  applyState(ps) {
    const seen = new Set();
    const occ = new Set();
    for (const row of ps) {
      const [id, x, y, z, yaw, seat] = row;
      if (id === this.myId) continue;
      seen.add(id);
      if (seat >= 0) occ.add(seat);
      const a = this._avatarFor(id);
      if (seat >= 0) {
        a.group.visible = false;
      } else {
        a.group.visible = true;
        a.group.position.set(x, y, z);
        a.group.rotation.y = yaw;
      }
    }
    this.occupied = occ;
    for (const [id, a] of this.avatars) {
      if (!seen.has(id)) {
        this.scene.remove(a.group);
        this.avatars.delete(id);
      }
    }
  }

  // ------------------------------------------------------------ input
  _bindInput() {
    window.addEventListener('keydown', (e) => {
      if (!this.inputEnabled) return;
      this.keys.add(e.code);
      if (e.code === 'Space') e.preventDefault();
      if (e.code === 'Tab') e.preventDefault();
      if (e.code === 'KeyE' && !e.repeat) {
        if (this.seat < 0 && this.nearestSeat >= 0 && this.onInteract) this.onInteract(this.nearestSeat);
      }
    });
    window.addEventListener('keyup', (e) => this.keys.delete(e.code));
    window.addEventListener('blur', () => this.keys.clear());

    document.addEventListener('mousemove', (e) => {
      if (document.pointerLockElement !== this.canvas) return;
      if (!this.inputEnabled) return;
      this.yaw -= e.movementX * 0.0022;
      this.pitch -= e.movementY * 0.0022;
      this.pitch = clamp(this.pitch, -1.45, 1.45);
    });
  }

  lock() {
    if (this.seat >= 0) return;
    try {
      const p = this.canvas.requestPointerLock();
      if (p && p.catch) p.catch(() => {});
    } catch (_) { /* ignore */ }
  }

  // ------------------------------------------------------------ loop
  resize() {
    const w = window.innerWidth, h = window.innerHeight;
    this.renderer.setSize(w, h, false);
    this.camera.aspect = w / h;
    this.camera.updateProjectionMatrix();
  }

  _tick(now) {
    requestAnimationFrame(this._tick);
    const dt = clamp((now - this._last) / 1000 || 0.016, 0.001, 0.05);
    this._last = now;
    if (this.active) this._update(dt);
    this.renderer.render(this.scene, this.camera);
  }

  _update(dt) {
    // sitting: fixed seat view towards the monitor
    if (this.seat >= 0) {
      const s = SEATS[this.seat];
      this.camera.position.set(s.x, 1.24, s.z + 0.86);
      this.camera.rotation.y = 0;
      this.camera.rotation.x = -0.07;
      this.camera.rotation.z = 0;
      if (this.nearestSeat !== -1) {
        this.nearestSeat = -1;
        if (this.onHintChange) this.onHintChange(-1);
      }
      return;
    }

    // ---- free movement ----
    let f = 0, r = 0;
    if (this.inputEnabled) {
      if (this.keys.has('KeyW') || this.keys.has('ArrowUp')) f += 1;
      if (this.keys.has('KeyS') || this.keys.has('ArrowDown')) f -= 1;
      if (this.keys.has('KeyD') || this.keys.has('ArrowRight')) r += 1;
      if (this.keys.has('KeyA') || this.keys.has('ArrowLeft')) r -= 1;
    }
    if (f !== 0 || r !== 0) {
      const len = Math.hypot(f, r);
      const speed = (this.keys.has('ShiftLeft') || this.keys.has('ShiftRight')) ? RUN : WALK;
      const sin = Math.sin(this.yaw), cos = Math.cos(this.yaw);
      const vx = ((-sin * f) + (cos * r)) / len * speed;
      const vz = ((-cos * f) + (-sin * r)) / len * speed;
      let nx = this.pos.x + vx * dt;
      let nz = this.pos.z + vz * dt;

      const lim = 0.2 + RADIUS;
      nx = clamp(nx, -ROOM.W / 2 + lim, ROOM.W / 2 - lim);
      nz = clamp(nz, -ROOM.D / 2 + lim, ROOM.D / 2 - lim);

      // circle vs AABB push-out (2 passes)
      for (let it = 0; it < 2; it++) {
        for (const o of this.obstacles) {
          const cx = clamp(nx, o.minX, o.maxX);
          const cz = clamp(nz, o.minZ, o.maxZ);
          const dx = nx - cx, dz = nz - cz;
          const d2 = dx * dx + dz * dz;
          if (d2 < RADIUS * RADIUS) {
            if (d2 > 1e-8) {
              const d = Math.sqrt(d2);
              nx = cx + dx / d * RADIUS;
              nz = cz + dz / d * RADIUS;
            } else {
              const pl = nx - o.minX, pr = o.maxX - nx, pt = nz - o.minZ, pb = o.maxZ - nz;
              const m = Math.min(pl, pr, pt, pb);
              if (m === pl) nx = o.minX - RADIUS;
              else if (m === pr) nx = o.maxX + RADIUS;
              else if (m === pt) nz = o.minZ - RADIUS;
              else nz = o.maxZ + RADIUS;
            }
          }
        }
      }
      this.pos.x = nx;
      this.pos.z = nz;
    }

    // ---- gravity / jump ----
    if (this.inputEnabled && this.keys.has('Space') && this.pos.y <= 0.001) this.vy = JUMP_V;
    this.vy += GRAVITY * dt;
    this.pos.y += this.vy * dt;
    if (this.pos.y <= 0) { this.pos.y = 0; this.vy = 0; }

    this.camera.position.set(this.pos.x, this.pos.y + EYE, this.pos.z);
    this.camera.rotation.y = this.yaw;
    this.camera.rotation.x = this.pitch;
    this.camera.rotation.z = 0;

    // ---- nearest free seat ----
    let best = -1, bestD = 2.45;
    for (let i = 0; i < SEATS.length; i++) {
      if (this.occupied.has(i)) continue;
      const s = SEATS[i];
      const d = Math.hypot(this.pos.x - s.x, this.pos.z - (s.z + 0.86));
      if (d < bestD) { bestD = d; best = i; }
    }
    if (best !== this.nearestSeat) {
      this.nearestSeat = best;
      if (this.onHintChange) this.onHintChange(best);
    }
  }
}