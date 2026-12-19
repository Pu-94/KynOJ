# KYN · 3D 联机 OI 考场

局域网联机的第一人称 3D 考场模拟器：一台电脑创建考场（C++ 服务端 + 客户端一体），其他电脑输入主机 IP 加入；考生在 3D 机房中走动、找机位入座、在线写 C++ 代码提交，由主机上的本地 g++ 自动评测并实时更新榜单。

- **界面 / 3D 渲染**：HTML + CSS + three.js（WebGL），由 C++ 程序内嵌 WebView2 承载
- **网络 / 逻辑 / 评测**：C++17（Winsock2 + 线程），单个 `kyn.exe`（约 3.7 MB，静态链接）
- **无需安装任何运行库**：WebView2 Runtime 系统自带（Win11 / 新版 Win10 已内置），编译器使用工程自带的 `toolchain\mingw64`

---

## 一、快速开始

### 1. 主机（房主）

1. 双击运行 `build\kyn.exe`
2. 启动器里填昵称、端口（默认 `9527`），点 **创建考场**
3. 本机会启动 TCP 服务端并自动以第一名考生身份进入考场，同时成为 **房主**
4. 右上角选择比赛时长（3 分钟测试 / 30 / 60 / 90 / 120 分钟），点 **开始比赛**

> 其他电脑要连进来，需要知道主机在局域网里的 IPv4 地址：主机上打开 `cmd` 执行 `ipconfig`，看「无线局域网适配器 / 以太网适配器」里的 IPv4 地址（例如 `192.168.1.23`）。
> 首次运行时 Windows 防火墙可能弹窗，请选择 **允许访问**（专用网络即可），否则其他电脑连不上。

### 2. 考生（其他电脑）

1. 把 `build\kyn.exe`、`build\WebView2Loader.dll`、`web\` 三项（保持目录结构：`kyn.exe` 与 `WebView2Loader.dll` 同级，`web\` 在其上一级）拷到对方电脑即可；考生端不读题库、不编译，题目与测试数据全部由主机经网络下发
2. 运行 `kyn.exe`，在启动器右侧输入主机的 IPv4 地址，点 **加入考场**

### 3. 操作

| 按键 | 功能 |
| --- | --- |
| 点击画面 | 锁定鼠标，进入第一人称操控 |
| `W` `A` `S` `D` / 方向键 | 在考场中移动 |
| 鼠标 | 转动视角 |
| `空格` | 跳跃 |
| `Shift` | 奔跑 |
| `E` | 靠近空机位时入座（弹出代码编辑器） |
| `Ctrl+Enter` | 在编辑器内提交评测 |
| `Esc` | 坐着时起立；站立时解锁鼠标并打开暂停菜单 |
| `Tab` | 打开 / 关闭实时榜单 |

### 4. 一局流程

```
启动器 → 创建/加入考场 → 候考大厅（3D 机房，可自由走动）
   → 房主点「开始比赛」→ 全员倒计时开始
   → 走到空机位按 E 入座 → 读题、写 C++ 代码 → 提交评测
   → 主机用 g++ 编译并跑测试点 → 返回 AC / WA / TLE / RE / CE 与得分（按通过比例给部分分）
   → 时间到自动结束，展示榜单；房主可以「重新开始比赛」
```

- 比赛期间才能提交；未入座时提交会被服务端拒绝
- 每个机位同一时刻只能坐一个人，被占用时会提示
- 候考阶段也可以先入座看题（题目此时已下发，只是不能提交）
- 选手中途退出：机位自动释放；如果房主退出，房主身份自动移交给下一名考生

---

## 二、目录结构

```
H:\Kyn\
├─ build\                 构建产物
│   ├─ kyn.exe            主程序（服务端 + 客户端 + 3D 考场一体）
│   └─ WebView2Loader.dll WebView2 加载器（从 third_party\sdk 拷入）
├─ src\                   C++ 源码
│   ├─ main.cpp           入口、Win32 窗口、消息泵、WebView2 桥接、--selftest、--capture
│   ├─ webview.h/.cpp     WebView2 封装（虚拟域名映射本地 web 目录、JS↔C++ 消息）
│   ├─ server.h/.cpp      权威服务端：房间、座位、计时、榜单 + g++ 评测线程
│   ├─ client.h/.cpp      客户端网络线程（TCP 按行 JSON）
│   ├─ net.h              Winsock 小工具
│   ├─ log.h              调试日志（写到 kyn.exe 同目录 kyn_debug.log）
│   └─ json.hpp           nlohmann/json 单头文件（第三方）
├─ web\                   前端（由 WebView2 通过 https://kyn.local/ 加载）
│   ├─ index.html
│   ├─ css\style.css
│   ├─ js\main.js         界面逻辑：启动器、HUD、编辑器、榜单、消息分发
│   ├─ js\scene3d.js      three.js 考场：房间、20 个机位、玩家化身、第一人称控制与碰撞
│   ├─ vendor\three.module.min.js
│   └─ dev\               仅开发预览用：mock-bridge.js + preview.html（不参与正式运行）
├─ problems\              题库（只有主机端读取；可随时改，支持热重载）
│   ├─ problems.json      题目列表：id / title / timeLimit / desc
│   ├─ A\1.in 1.out ...   A 题测试点
│   └─ B\1.in 1.out ...   B 题测试点
├─ tools\preview-shot.mjs 无头 Edge + CDP 自动截图脚本（开发验证用）
├─ build.ps1              一键编译脚本（直接调用自带 g++）
├─ CMakeLists.txt         CMake 工程描述（备用；自带 toolchain 缺少 cmake 模块目录，故默认用 build.ps1）
├─ toolchain\mingw64\     GCC 16.1 / GDB / Ninja 等
├─ third_party\           miniblink、WebView2 SDK（当前使用 WebView2）
└─ udata\                 WebView2 用户数据目录（自动生成）
```

---

## 三、工作方式

### 1. 整体架构

```
┌────────────────────────── kyn.exe（主机） ──────────────────────────┐
│  WebView2(HTML/three.js) ⇄ main.cpp ⇄ Client线程 ⇄ TCP 127.0.0.1 ─┐  │
│                                                        Server线程 ←┘  │
│                                            Server线程：select 循环     │
│                                               ├ 房间状态 / 20Hz 广播   │
│                                               ├ 座位 / 计时 / 榜单     │
│                                               └ Judge线程：g++ 编译运行 │
└──────────────────────────────────────────────────────────────────────┘
                   ▲ TCP（换行分隔 JSON）
┌──────────────────┴──────── kyn.exe（其他电脑） ─────────────────────┐
│  WebView2(HTML/three.js) ⇄ main.cpp ⇄ Client线程                    │
└──────────────────────────────────────────────────────────────────────┘
```

- 主机自己也是一个普通客户端（连 `127.0.0.1`），所以主机/考生走完全相同的代码路径
- 服务端是权威：座位归属、比赛阶段、倒计时、分数、榜单都在服务端计算

### 2. JS ↔ C++ 桥

- JS → C++：`window.chrome.webview.postMessage({cmd, ...})`
  - `{cmd:'host', name, port}` 启动服务端并本地连接
  - `{cmd:'join', name, ip, port}` 连接远端主机
  - `{cmd:'send', m:{...}}` 把一条游戏消息发给服务端
  - `{cmd:'leave'}` 断开并（若为主机）关闭服务端
- C++ → JS：`PostWebMessageAsJson`，把服务端消息原样转发给页面（`{t:'welcome'|'state'|'contest'|'timer'|'judge'|'board'|...}`）

### 3. 协议消息（换行分隔 JSON）

| 方向 | `t` | 说明 |
| --- | --- | --- |
| C→S | `hello` | `{name}`，首条消息，服务端分配 id / 房主 |
| C→S | `pos` | `{x,y,z,yaw}`，客户端约 20Hz 上报自身位置 |
| C→S | `sit` / `stand` | `{seat}` / 无，入座与起立 |
| C→S | `start` / `end` | `{duration}` / 无，仅房主可用 |
| C→S | `submit` | `{p, code}`，仅比赛进行中且已入座 |
| C→S | `reload` | 无，仅房主、仅非比赛进行中：让服务端重读 `problems.json` 与测试点 |
| S→C | `welcome` | id、hostId、阶段、题目、榜单、在线玩家 |
| S→C | `problems` | `{list:[...]}`，服务端题库热更新后广播的全新题目列表 |
| S→C | `join` / `leave` / `host` | 玩家进出、房主移交 |
| S→C | `state` | 约 15Hz：`ps:[[id,x,y,z,yaw,seat],...]` |
| S→C | `contest` | `{phase:'running'|'ended', duration, left, problems?}` |
| S→C | `timer` | `{left}` 每秒一次 |
| S→C | `sitok` / `sitfail` / `standok` | 入座/起立结果 |
| S→C | `judge` | `{pid, name, p, verdict, score, detail, timeMs}` |
| S→C | `board` | `{rows:[{id,name,total,scores:[...]}]}` |

### 4. 评测（Judge 线程）

1. 把代码写到 `build\judge_tmp\<玩家id>_<序号>\main.cpp`
2. `g++.exe -O2 -std=c++17 -pipe -o main.exe main.cpp`（超时 20s，失败判 `CE` 并返回编译错误摘要）
3. 逐个跑 `problems\<题号>\1.in, 2.in ...`：标准输入/输出重定向到文件，限时 `timeLimit + 0.3s`，超时杀进程判 `TLE`，非零退出码判 `RE`
4. 输出逐行去行尾空白后比对，相同即通过；`得分 = round(100 × 通过数 / 总数)`，取多次提交的最高分
5. 结果推回服务端线程 → 更新分数 → 广播 `judge` 与 `board`

### 5. 3D 场景约定（前端与后端一致）

- 房间 24 × 18 × 4.2 m，前端墙（z = −9）挂大屏显示阶段与倒计时
- 20 个机位：5 列 × 4 排，`x = −8 + 列×4`，`z = −4.5 + 排×3`，机位号 = 排×5 + 列 + 1
- 出生点：过道 `(−2, 0, 8.2)`；碰撞：圆形玩家 vs 桌子/椅子/讲台 AABB + 墙体夹紧
- 其他玩家：方块小人 + 名字标签；入座后隐藏化身（避免和椅子穿模）

---

## 四、修改题目与测试数据（只在主机/服务端改）

题库和测试数据**只存在于主机电脑的 `H:\Kyn\problems\` 目录**里，考生端不需要也不能改——题目列表、计分板列、判题全部由主机服务端驱动。

**怎么改：**

1. 在主机上编辑 `problems\problems.json`：改题面 `desc`、标题 `title`、时限 `timeLimit`（秒），增删 `problems` 数组里的项即可增删题目，顺序即题号 `A/B/C…` 的顺序与榜单列顺序
2. 测试数据放 `problems\<id>\1.in`、`1.out`、`2.in`、`2.out`……必须从 1 开始连续编号；改 `.in/.out` 文件内容随时生效（判题时实时读取磁盘）
3. **生 效 方 式（不需要重启）：**
   - 房主在游戏里点右上角 **重载题库** 按钮；或
   - 非比赛状态下服务端每 0.5 秒检查一次 `problems.json` 内容，改完保存会自动重载并广播给所有人；或
   - 直接点「开始比赛」——开赛前服务端会强制重读一次题库
   - 比赛进行中不允许重载（避免榜单列数错位），比赛结束后自动应用
4. 重载时服务端会校验：JSON 能否解析、每题是否有 `id/title/desc`、是否存在 `1.in/1.out` 测试点。校验失败只给房主弹提示（例如「题库重载失败：题目 C 缺少测试数据」），旧题库继续可用，不会崩服
5. 成功后的表现：所有人收到新 `problems` 列表 → 编辑器题目 Tab、题面、榜单列、计分数组同步重建；各人已写代码按题保留

**题目项格式：**

```json
{ "id": "C", "title": "题目名", "timeLimit": 1, "desc": "题目描述纯文本（支持换行）" }
```

- `id` 同时是测试数据目录名（建议纯英文/数字，如 `A`、`B`、`C`、`D1`）
- 每道题满分 100，按通过测试点比例给分（`round(100 × 通过数 / 总数)`），多次提交取最高分
- 只支持 C++17 判题，评测机固定为工程自带的 `toolchain\mingw64\bin\g++.exe`

---

## 五、重新编译

```powershell
cd H:\Kyn
.\build.ps1
```

- 使用工程自带 `toolchain\mingw64\bin\g++.exe`，产物在 `build\kyn.exe`，同时会把 `WebView2Loader.dll` 拷到 `build\`
- 新增 `.cpp` 时记得在 `build.ps1` 的 `$srcs` 列表里加上（`CMakeLists.txt` 同步维护）
- 前端（`web\`）不需要编译，直接改完重新运行 `kyn.exe` 即可（如被缓存，删除 `udata\` 目录）

### 调试与自检

| 命令 | 作用 |
| --- | --- |
| `kyn.exe --selftest` | 无界面自测：拉起服务端 + 两个模拟客户端，验证 33 项（连接、房主、入座、占座冲突、AC/WA/CE、榜单、结束、房主移交、题库热重载/坏 JSON 拒绝/自动重载），结果写入 `build\selftest.log`，退出码 0 = 全部通过 |
| `kyn.exe --capture <目录>` | 真实 WebView2 走一遍「启动器→创建考场→开赛→入座→提交→评测」并逐屏截图（目录不要带空格） |
| `node tools\preview-shot.mjs <输出目录>` | 用无头 Edge + mock 桥驱动整套前端（启动器→大厅→开赛→入座→编辑器→提交→榜单）并截图，便于改 UI 时回归 |
| `build\kyn_debug.log` | 运行时调试日志（WebView2 初始化、桥消息、脚本错误等） |

---

## 六、已知限制与可玩扩展

- 原型定位：位置由客户端上报、服务端只做边界夹紧，不做反作弊；评测在主机本机直接跑提交的程序（局域网熟人间使用）
- 目前只有 C++17 一种语言；题目在服务端 `problems\` 目录里热改（见第四节），但还没有「在游戏界面里直接编辑题库」的可视化编辑器
- 前端 `web\dev\` 里的 mock 桥仅用于无 kyn.exe 时的浏览器预览
- 可继续加：违规交流检测（靠近他人 / 离开座位计时）、抢机位 buff、匿名榜单、比赛回放、储物柜道具等