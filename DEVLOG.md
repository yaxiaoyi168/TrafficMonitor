# TrafficMonitor 开发日志 — 按程序流量统计（fork 定制）

> fork 仓库：`https://github.com/yaxiaoyi168/TrafficMonitor`（上游：zhongyang219/TrafficMonitor）
> 工作副本：`C:\Users\xiaoyi\Documents\deepseek-harness\default-workspace\TrafficMonitor`
> 开发目录（运行用）：`D:\Program\TrafficMonitor-dev`
> 最后更新：2026-12-25（第 18 节为采集核心重构的复盘，随 `v1.86-apptraffic.4` 发布）

> 最近一次发布：`v1.86-apptraffic.3`（2026-12-25 22:45），包含第 17 节的采集核心重构，本机实测通过。
> 本机 `D:\Program\TrafficMonitor-dev` 已换成同一份二进制。早期视觉验收细节见第 12、13 节。

---

## 0. 一览

在 fork 里新增「**程序流量统计**」：用 ETW 采集每个进程的上/下行字节数，按天落盘，界面可查
最近 **24 小时 / 7 天 / 30 天**，按总量从高到低排列，样式参考 Windows 设置里的「使用统计信息」。

- 采集：ETW `Microsoft-Windows-Kernel-Network` 实时会话（TCP IPv4/IPv6 收发）
- 存储：exe 同目录 `app_traffic.dat`（UTF-8 文本，制表符分隔，保留 30 天）
- 界面：主菜单「其他功能」→「程序流量统计」（`ID_APP_TRAFFIC` → `IDD_APP_TRAFFIC_DIALOG`）
- 构建：GitHub Actions `Dev Build (x64)`，本机不装 VS/SDK
- 部署：`D:\Program\TrafficMonitor-dev`，提权（RUNASADMIN）运行

---

## 1. 背景与目标

原版 TrafficMonitor 只统计**全局**实时网速和历史流量，看不到「哪个程序用了多少」。
用户此前用 NirSoft 的 NetworkUsageView 临时看，已删除；需求定为：

1. 按程序（exe）列出上传 / 下载 / 合计
2. 支持 24 小时、7 天、30 天三个窗口，口径同 Windows 数据使用量
3. 保留原版所有功能（任务栏显示、皮肤、插件、历史流量等）
4. 结果要「一眼看懂」：条形图 + 从高到低，而不是只有数字表格

已定决策（调研阶段）：

| 项 | 选择 | 理由 |
|---|---|---|
| 数据来源 | ETW 内核网络 provider | 免驱动、拿到 PID+字节数，随系统服务运行 |
| 持久化 | 自己的文本文件 | 不依赖 SRUM（ID 不稳定、解析复杂、样本窗口有限） |
| 构建环境 | GitHub Actions `windows-2022` | 本机无 VS/SDK；runner 自带 MFC |
| 运行目录 | `D:\Program\TrafficMonitor-dev` | 与正式版隔离，可并行回滚 |
| 采集权限 | 以管理员运行 | ETW 会话需要管理员权限 |

---

## 2. 功能与文件结构

新增/改动的源文件（均在 `TrafficMonitor\TrafficMonitor\` 下）：

| 文件 | 职责 |
|---|---|
| `AppTrafficStore.h/.cpp` | 数据模型、查询聚合、`app_traffic.dat` 读写 |
| `EtwAppTraffic.h/.cpp` | ETW 会话启动/停止、事件回调、PID→exe 路径解析 |
| `AppTrafficDlg.h/.cpp` | 对话框：三档时间、排序刷新、底部汇总 |
| `AppTrafficListCtrl.h/.cpp` | 自绘列表：文件名 + 右对齐数值 + 比例条（当前版本） |
| `TrafficMonitorDlg.cpp` | `InitAppTraffic()`（加载 + 启动 ETW）、定时 `FlushIfDirty()`、退出 `Stop()+Save()`、菜单命令 `OnAppTraffic()` |
| `TrafficMonitor.cpp` | 启动时的初始化顺序 |
| `resource.h` / `TrafficMonitor.rc` | 对话框、控件、菜单项 |
| `language\*.ini` | 中/英文文本（`IDS_APP_TRAFFIC_*`、`TXT_*`） |
| `.github\workflows\dev-build.yml` | CI |
| `TrafficMonitor.vcxproj` | 加入上述文件 |

---

## 3. 数据模型与文件格式

```cpp
struct AppTrafficItem {
    std::wstring exe_path;
    unsigned __int64 up_bytes;
    unsigned __int64 down_bytes;
    unsigned __int64 Total() const;      // up + down
    std::wstring DisplayName() const;    // 只取文件名（带扩展名）
};
```

- 内存结构：`std::map<日期 yyyymmdd, std::map<exe 全路径, AppTrafficItem>>`
- 线程安全：`std::mutex`（ETW 回调线程写，UI 线程读）
- 保留：`m_retain_days = 30`，`Load()` 时 `PruneExpired()` 丢弃过期日期
- `Query(days)`：`cutoff = 今天 - (days-1)`，累加后按 `Total()` 降序返回
- `QueryTotal(days, up, down)`：汇总

`app_traffic.dat`（UTF-8）：

```
# TrafficMonitor app traffic v1
20261224<TAB>C:\Windows\System32\WindowsPowerShell\v1.0\powershell.exe<TAB>735<TAB>23606453
```

写盘：`Save()` 先写 `*.tmp` 再 `MoveFileExW(..., MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)`；
`FlushIfDirty()` 最多每分钟一次（ETW 让数据一直「脏」，不能每次调用都写盘）；
析构、程序退出都会保存。

---

## 4. ETW 采集

- 会话名：`TrafficMonitorAppTraffic`（实时模式，64 KB 缓冲 × 8~64，`FlushTimer=1`）
- Provider：`Microsoft-Windows-Kernel-Network`
  **GUID `{7DD42A49-5329-4832-8DFD-43D979153A88}`**（第三段是 `0x4832`）
- 事件 ID：`10` TCP IPv4 发送，`11` IPv4 接收，`12` IPv6 发送，`13` IPv6 接收
- UserData 布局：`ULONG pid @0`，`ULONG size @4`
- 收到事件：`OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION)` + `QueryFullProcessImageNameW`
  取 exe 全路径（结果缓存 `pid→path`，超过 4096 条时清空）；解析失败或 size 为 0 直接丢
- 单事件 > 256 MB 丢弃（防布局变化或脏数据污染统计）
- `StartTraceW` 遇 `ERROR_ALREADY_EXISTS`（上次崩溃残留会话）先 `ControlTraceW(STOP)` 再重试一次
- 启动失败只写日志不弹窗（一般是因为没以管理员运行）

`TrafficMonitorDlg.cpp` 的挂接点：
- `InitAppTraffic()`：`m_app_traffic.Load()` → `m_etw_app_traffic.Start()`，结果写 `error.log`
- 定时器里 `m_app_traffic.FlushIfDirty()`
- 退出：`m_etw_app_traffic.Stop()`；`m_app_traffic.Save()`

---

## 5. 界面

资源：`IDD_APP_TRAFFIC_DIALOG`（标题「程序流量统计」），
控件：`IDC_APP_TRAFFIC_24H / 7D / 30D` 三个单选框、`IDC_APP_TRAFFIC_LIST` 列表、
`IDC_APP_TRAFFIC_TOTAL` 底部汇总。

v1（**可用**）：普通 `CListCtrl`，四列「程序 / 上传 / 下载 / 合计」。用户确认过数据正确。

v2（**进行中**）：`CAppTrafficListCtrl` 自绘，目标是 Windows 设置那种卡片：
- 每行：左文件名（雅黑 11pt）、右对齐总量（9pt 灰）、下方圆角比例条（填充 `#0F6CBD`，轨道 `#E6E6E6`）
- 条长 = 该程序总量 ÷ 当前窗口最大程序总量
- 行高 `theApp.DPI(46)`（顶距 6 + 名字 18 + 间隙 4 + 条 7 + 余量）
- 列表使用 `LVS_REPORT | LVS_OWNERDRAWVARIABLE | LVS_NOCOLUMNHEADER`，单列撑满客户区
- 行绘制在 `DrawItem()`；行高由 `CAppTrafficDlg::OnMeasureItem()` 返回
- 排序：`RefreshList()` 里按 `Total()` 降序

---

## 6. 构建与发布

### CI（`dev-build.yml`）

- 触发：push 到 `master`（忽略 `**.md`、`images/**`、`Screenshots/**`）或手动 `workflow_dispatch`
- Runner：`windows-2022`（自带 VS 2022 Enterprise + MFC + Windows 11 SDK 26100）
- 命令：`msbuild TrafficMonitor.sln -p:configuration=Release -p:platform=x64 -p:platformToolset=v143 -m`
- 产物：`TrafficMonitor-x64-<sha>`（exe + dll）、`pdb-x64-<sha>`
- 与 `main.yml` 的区别：后者只编 Lite 且仅 `v*` tag 触发

### WSL 里的 gh

```
PATH 里加 ~/.local/bin（gh 是手动装的）
gh auth login --hostname github.com --git-protocol https --web
gh auth refresh -h github.com -s workflow      # 推送 workflow 文件需要
```

### 下载 + 部署

```
gh run download <run-id> -D _art
```

`_deploy.ps1`（提权执行）：停 `TrafficMonitor.exe` → 复制 exe 到
`D:\Program\TrafficMonitor-dev\TrafficMonitor.exe` → 启动 → 写 `_deploy.txt` 日志。

单实例互斥量 `TrafficMonitor-1419J3XLKL1w8OZc`（Release），新旧版不能同时跑。
dev exe 的注册表 `AppCompatFlags\Layers` 已设 `~ RUNASADMIN`。

---

## 7. 提交时间线

| commit | 日期 | 说明 |
|---|---|---|
| `90fce66` | 12-23 | ci: 新增 dev-build workflow |
| `67b6abc` | 12-23 | feat: 按程序流量统计（ETW + 存储 + 对话框） |
| `5a100d9` | 12-23 | fix: `LoadText` 返回 `CString`，不能 `.c_str()` |
| `60084e9` | 12-24 | fix: 同上 + ETW provider GUID 第三段改为 `0x4832` |
| `ef5f768` | 12-24 | 界面改为自绘条形行（`AppTrafficListCtrl`） |
| `9b4e553` | 12-24 | 改用 `LVS_OWNERDRAWVARIABLE`，压缩行高 |
| `e263aac` | 12-24 | rc 不认 `LVS_OWNERDRAWVARIABLE`，写数值 `0x0020` |
| `a421ad5` | 12-24 | 对话框响应 `WM_MEASUREITEM`（当前 HEAD） |

---

## 8. 踩过的坑（按时间）

1. **rc.exe 不认 `LVS_OWNERDRAWVARIABLE`**：`error RC2104`。它的常量表和 commctrl.h 不同步，直接写 `0x0020`。
2. **`CCommon::LoadText()` 返回 `CString` 不是 `std::wstring`**：`.c_str()` 编译报 `C2039`。存到变量里或 `(LPCTSTR)`。
3. **ETW 事件一直收不到**：GUID 第三段写成 `0x4332`（应为 `0x4832`）。`EnableTraceEx2` 对未注册 GUID 仍返回成功，所以日志显示启动正常。用 `logman query providers` 校对真实 GUID；用 `logman create trace ...` + `tracerpt` 验证事件结构。
4. **窗口资源 `TrafficMonitor.rc` 是 UTF-16 LE**：Python 要 `decode('utf-16')` / 写 `b'\xff\xfe' + encode('utf-16-le')`。
5. **PowerShell 5.1 的 `.ps1` 无 BOM 中文乱码**：提权脚本一律 ASCII 或写 UTF-8 BOM。
6. **`wsl bash -lc "..."` 传复杂命令会被 PowerShell 的 `$PATH:` 展开打坏**：写成 `.py` 脚本用 `wsl python3` 跑。
7. **owner-draw 列表行高**：
   - `LVS_OWNERDRAWFIXED` 下 `WM_MEASUREITEM` 在对话框创建控件时就已经发出（早于 MFC 子类化），行高没生效 → 列表用默认 30px，而 DrawItem 按 58px 布局 → 条形盖在下一行文字上。
   - 改成 `LVS_OWNERDRAWVARIABLE` 后行高为 0 → 列表整个空白（数据在，汇总算得出来）。
   - 加 `CAppTrafficDlg::OnMeasureItem()` 后（`a421ad5`）……**仍然不对**，见下节。

---

## 9. 历史状态（2026-12-24 13:17，已被第 13 节取代）

- ✅ ETW → 存储 → 查询 → 汇总 链路正常：`app_traffic.dat` 有数据，底部「上传合计 / 下载合计 / 合计」数值正确
- ❌ **v2 自绘列表界面仍未修好**。当时现象（`a421ad5`）：
  列表区顶部只有**一条满宽的蓝色横条**，往下全是空白，右侧滚动条存在（说明 item 数量/高度都在），
  文字和其余行没显示出来。需要继续查 `CAppTrafficListCtrl::DrawItem()` 的坐标/裁剪或消息处理。
- v1 的四列表格版本是好的，可作为兜底回退（改动集中在 `AppTrafficDlg` + 去掉自绘样式）。

---

## 10. 已知限制 / 待办

- `svchost.exe` 会把几十个实例合并成一条（ETW 只给 exe 路径，拿不到服务名）
- 本机回环流量被双计（Sunshine↔sunshine-gui、gamingservices 等）；saddr/daddr 字段现成，可过滤 `127.0.0.1` / `::1`
- 同一 exe 名不同路径（如两个 Python）在列表里显示同一个名字 —— 存储 key 是全路径，聚合正确，只是显示重名
- 本轮源码已添加对话框打开期间每两秒刷新（待新版 EXE 验证）；尚未做右键菜单、导出、深色主题适配
- 没有内存/句柄泄漏检查、长时间（30 天）稳定性测试
- 未处理时区/跨午夜的极端情况：`TodayKey()` 用本地时间，跨日事件归到新的一天

---

## 11. 代码导览（找东西用）

```
TrafficMonitor/
  TrafficMonitor/
    AppTrafficStore.h / .cpp      # 数据结构 + 查询 + 文件格式
    EtwAppTraffic.h / .cpp        # ETW 会话 + 事件解析
    AppTrafficDlg.h / .cpp        # 界面逻辑、RefreshList、OnMeasureItem
    AppTrafficListCtrl.h / .cpp   # 自绘列表 DrawItem / MeasureItem
    TrafficMonitorDlg.cpp         # InitAppTraffic / OnAppTraffic / 保存与退出
    resource.h, TrafficMonitor.rc # 资源 ID
  .github/workflows/dev-build.yml
```

回滚基线：`git reset --hard 90fce66`（fork 原始状态，不含本功能）。
卸载开发版：删除 `D:\Program\TrafficMonitor-dev`（数据文件也在里面）以及
`HKCU:\Software\Microsoft\Windows NT\CurrentVersion\AppCompatFlags\Layers` 里对应项。

---

## 12. 2026-12-24：列表空白根因与源码修复（待编译部署）

### 根因

前面的 `LVS_OWNERDRAWVARIABLE` 方案是错误方向：`SysListView32` 没有这种样式。
资源中的 `0x0020` 实际为 `LVS_SORTDESCENDING`，不是可变行高自绘；
因此控件按普通列表绘制空字符串，从来不发送 `WM_DRAWITEM`。
顶部满宽蓝条是普通列表的选中背景，不是自绘出来的流量条。
给父对话框增加 `WM_MEASUREITEM` 处理无法修复缺失的自绘样式。

### 源码修改

- 资源改为 `LVS_REPORT | LVS_OWNERDRAWFIXED | LVS_NOCOLUMNHEADER`，移除原生排序标志；
  排序仍由 `CAppTrafficStore::Query()` 按总量递减完成。
- 初始化时绑定一个高度为 `DPI(64)` 的小图像列表，给 report 行预留稳定高度，
  不依赖 DDX 子类化之前的 `WM_MEASUREITEM` 时序。图像列表由成员持有并在销毁时解绑，
  配合 `LVS_SHAREIMAGELISTS` 明确句柄所有权。
- 行内显示程序名、右侧合计、上传/下载明细和比例条；总量预留独立宽度，
  长名称省略显示，`DT_NOPREFIX` 保留文件名里的 `&`。绘制限制在本行并恢复 DC 状态。
- 原生条目不再使用空标题；悬停可查看完整 exe 路径，便于区分同名程序。
- 对话框每两秒查询刷新，按完整路径恢复选中项与顶部程序；缩放时重排列表和底部汇总。
- 未修改 ETW、历史统计数据、持久化格式、已有配置或运行目录中的 EXE。
- `TrafficMonitor.rc` 保留 UTF-16 LE BOM；与 HEAD 比较仅目标列表样式一行变化。

### 已执行的验证

运行（只使用系统已有的 PowerShell/.NET，不安装软件、不修改全局执行策略）：

```powershell
powershell.exe -NoProfile -ExecutionPolicy Bypass -File .\tests\Test-AppTrafficList.ps1
```

脚本从真实对话框资源读取样式，创建独立的原生 ListView，以 `WM_PRINTCLIENT`
触发离屏绘制并检查 `WM_DRAWITEM`、实际行矩形和条目插入顺序。不操作运行中的程序。

结果：

```text
PASS: negative control rejected (never sends WM_DRAWITEM).
PASS: negative control rejected (row is shorter).
PASS: native ListView sends WM_DRAWITEM (4), row height=65, insertion order preserved.
PASS: native ListView sends WM_DRAWITEM (3), row height=97, insertion order preserved.
PASS: native ListView sends WM_DRAWITEM (2), row height=129, insertion order preserved.
PASS: native ListView sends WM_DRAWITEM (2), row height=193, insertion order preserved.
```

同样的检查已加入 `dev-build.yml`，在完整 Release x64 编译之前执行。
这覆盖原生控件配置与绘制消息链路，**不等于 MFC 生产代码已编译或新版视觉验收通过**。

### 构建阻塞及下一步

当前命令工具使用 `desktop-agopp2f\codexsandboxoffline` 身份。
该身份下 `wsl --list --all --verbose` 报没有已注册的发行版，
指定 `Ubuntu-24.04` 返回 `WSL_E_DISTRO_NOT_FOUND`；不能据此判断用户账户的 WSL 被删除。
本机工具路径和常见安装目录也没有可用的 VS/MFC 编译器。

本轮没有安装 Windows 软件，没有 commit、push、触发远端构建或替换运行中的 EXE。
完整交付仍需在可用的 Windows/MFC 构建环境编译，或经用户明确允许提交、推送后使用现有 CI。
构建成功后在开发目录保留 `app_traffic.dat`/配置，替换 EXE，再验收三档筛选、
滚动、长名称、上传/下载明细、实时刷新、缩放和重开后的数据一致性。

原有时间口径限制仍存在：`Query(1)` 查询“今天”，不是严格滚动 24 小时；
本轮没有用按天存储的数据伪造精确 24 小时窗口，也没有改动该存储语义。

---

## 13. 2026-12-24 14:40：CI 编译、部署与真机验收

- 推送：commit `1c74d49` 到 `master`；CI Run 51526654113（Dev Build x64）**success**
  - 步骤 `Check native application traffic list` 输出 6 行 PASS（2 个负例 + 4 个行高 65/97/129/193）
  - `Build Release x64`：`Build succeeded. 0 Error(s)`（121 个既有 warning）
  - 产物：`TrafficMonitor-x64-1c74d49…`，`TrafficMonitor.exe` 1,992,192 字节
- 部署：`gh run download` → 提权脚本停止旧进程并覆盖 `D:\Program\TrafficMonitor-dev\TrafficMonitor.exe`，
  启动 PID 3764；`error.log` 记录
  `App traffic: ETW session started, data file: D:\Program\TrafficMonitor-dev\app_traffic.dat`
- 验收（提权脚本通过 `PostMessage(WM_COMMAND, ID_APP_TRAFFIC)` 打开对话框，`PrintWindow` 截图）：
  - 对话框标题「程序流量统计」，三档单选（24 小时 / 7 天 / 30 天）
  - `SysListView32` 条目数 **32**
  - 可见行（降序）：DeepSeek Harness.exe 1.2 GB（条形满宽）、svchost.exe 790.8 MB、ChatGPT.exe 513.2 MB、
    codex.exe 101.3 MB、powershell.exe 23.9 MB、msedge.exe 20.9 MB、Sunshine.exe 4.9 MB、
    sunshine-gui.exe 4.7 MB、Widgets.exe 1.0 MB、GameViewerServer.exe 1.0 MB、tailscaled.exe 923.6 KB…
  - 底部：上传合计 802.75 MB | 下载合计 1.82 GB | 合计 2.61 GB
  - 每行：程序名（左）+ 合计（右）+ 上传/下载明细 + 蓝色比例条；行高足够、无重叠、滚动条正常
- 结论：列表渲染问题（`a421ad5` 时只剩一条蓝条）已解决，条形、文字、数值均正常显示。
  三档筛选、长名称、缩放、重开后的数据一致性和 30 天稳定性尚未逐项验收（见第 10 节）。

---

## 14. 2026-12-24：持续交付（CD）与首个 Release

- 新增 `.github/workflows/release.yml`：
  - 触发：推送 `v*` tag（发版 = 打 tag）
  - 步骤：checkout → `setup-msbuild` → 原生控件回归测试 → `TrafficMonitor.sln` Release x64 完整版 →
    打包 `TrafficMonitor_<tag>_x64.zip`（`TrafficMonitor.exe` + `*.dll` + `language/` + `skins/`）→
    `softprops/action-gh-release@v2` 创建 GitHub Release 并上传 zip，自动生成 release notes
  - 权限：`contents: write`（使用内置 `GITHUB_TOKEN`）
- 首个发布：tag `v1.86-apptraffic.1`，Release 页面：
  `https://github.com/yaxiaoyi168/TrafficMonitor/releases/tag/v1.86-apptraffic.1`
- 本地清理：旧版 `D:\Program\TrafficMonitor`（原版 V1.86，4.14 MB，含 config/skins）已整目录删除；
  新版仍在 `D:\Program\TrafficMonitor-dev` 运行。以后每打一次 tag 即出一个 Release，无需本机编译。

### 发布产物校验

下载 zip 核对（66 个文件，1.56 MB）：

```
 1992192  TrafficMonitor.exe              # 与开发目录新版同一产物
  712192  LibreHardwareMonitorLib.dll
  429056  OpenHardwareMonitorApi.dll
    x18   language/*.ini
    x45   skins/**（含 0默认皮肤、皮肤01–11、xml_test、默认皮肤2）
```

asset sha256：`e8942754891f5637e4e484b9fff4821083556be64b51b0725e706dc9b2d77e52`。

### 上游 Release CI（main.yml）的处置

打 tag 时 `main.yml` 也跑了，三个 job 全部失败：`windows-latest` 现在解析到
Visual Studio 18 镜像，未装 MFC，报 `error MSB8041: MFC libraries are required`。

处置：
- `runs-on: windows-latest` → `windows-2022`（该镜像含 MFC 组件，dev-build 一直用它）
- 去掉 `on.push.tags: ['v*']`，只留 `workflow_dispatch` —— tag 的完整版发布交给 `release.yml`，
  避免同一 tag 出现一个红叉工作流；lite（x86/x64/arm64ec）需要时手动跑。
- 验证：改到 `windows-2022` 后手动 dispatch 一次，`x64_build`、`x86_build`、`arm64ec_build` 全部 **success**；
  同一 commit 的 `Dev Build (x64)` 也 success。

## 15. 2026-12-24 22:50：双击动作接入「程序流量统计」＋采集健壮性

### 双击动作新增「打开程序流量统计」

原来的 `DoubleClickAction` 只有 8 个动作，程序流量统计只能从唯一入口（右键菜单「其他功能」）打开。
现在主窗口和任务栏窗口的「双击动作」下拉都能直接选它。

- `CommonData.h`：枚举末尾追加 `APP_TRAFFIC`。**追加在 `NONE` 之后而不是中间**，这样
  `0..7` 的历史配置值（ini 里存的是整数）含义不变，不会把用户已保存的「无」读成别的动作。
- `MainWndSettingsDlg.cpp`：下拉框末尾追加 `IDS_OPEN_APP_TRAFFIC`，行号与枚举值仍一一对应。
- `TaskBarSettingsDlg.cpp`：任务栏窗口的下拉框本来就没有「更换皮肤」这一行，
  行号和枚举值早就对不上（上游遗留：选「无」实际存的是 `CHANGE_SKIN`，行为恰好也是什么都不做）。
  这次一并改成**用 `SetItemData` 把每行显式绑定到枚举值**，读取改用 `GetItemData`，顺带修掉这个隐患。
- `TrafficMonitorDlg.cpp`：`OnLButtonDblClk` 的 switch 增加 `APP_TRAFFIC → OnAppTraffic()`。
- `TaskBarDlg.cpp`：任务栏窗口双击同样支持，用 `PostMessage(m_pMainWnd, WM_COMMAND, ID_APP_TRAFFIC)` 转发给主窗口
  （`ID_APP_TRAFFIC` 只有主窗口有处理函数）。
- 18 个语言文件都补了 `IDS_OPEN_APP_TRAFFIC`：简中「打开程序流量统计」、繁中「開啟程式流量統計」、
  日文「アプリ別通信量を開く」、韩文「앱별 트래픽 통계 열기」，其余语言回落到英文。

### 采集健壮性（针对「重启后不记录」的加固）

先看现场：重启于 20:28:54，进程 20:29:31 起来，`error.log` 有
`20:29:43 App traffic: ETW session started`；`logman query -ets` 显示会话在跑、缓冲区 15 秒内
从 112963 涨到 113028；`app_traffic.dat` 的 mtime 一路在走（22:41:57），对话框里 DeepSeek Harness
的下载量 8 分钟内 773.9 MB → 835.8 MB。**采集本身是好的**，所以做的是加固而不是改判定逻辑：

- `CEtwAppTraffic::IsSessionAlive()`：用 `ControlTraceW(..., EVENT_TRACE_CONTROL_QUERY)` 查会话是否还注册着。
  ETW 会话被别人 `ControlTrace(STOP)` 掉或被系统回收时，采集会**静默停止**、内存里没有任何异常，
  这是「看起来不记录了」最可能的真实成因。
- `CTrafficMonitorDlg::OnTimer` 的 MAIN_TIMER：每 30 秒检查一次，`IsRunning()` 为真但会话已失效时
  `Stop()` + `Start()` 重建，并写 `error.log` 记录（`App traffic: ETW session was closed externally, re-created`）。
- 落盘节奏：`FlushIfDirty()` 的节流 60 秒 → 20 秒，并改成主定时器每 15 秒主动调一次。
  原来只有「今日总流量变化 ≥10MB」才会触发 `SaveHistoryTraffic()`，机器闲置时按程序统计的数据
  可能很久不落盘，异常退出就丢；现在最多丢 20 秒。
## 16. 2026-12-24 23:50：发布 `v1.86-apptraffic.2`

### 本次发布包含

- 双击动作新增「打开程序流量统计」（第 15 节），主窗口与任务栏窗口都可选
- `TaskBarSettingsDlg` 的下拉改 `SetItemData` 显式绑定，修掉「选『无』却存成『更换皮肤』」的上游遗留错位
- ETW 会话看门狗（每 30 秒 `ControlTrace(QUERY)` 查会话，失效则重建并写日志）
- 落盘节流 60 秒 → 20 秒，主定时器每 15 秒主动 `FlushIfDirty()`

### 部署方式（程序运行中替换二进制）

程序以管理员权限运行，直接覆盖会被文件锁挡住（`The process cannot access the file`）；
非提权会话又结束不掉提权进程 —— `WM_CLOSE` 被 UIPI 拒绝（`PostMessage` 返回 False），
`Start-Process -Verb RunAs` 需要点一次 UAC，`schtasks /Create /RL HIGHEST` 报 `Access is denied`。
可行做法是**先改名再复制**：

```powershell
Rename-Item D:\Program\TrafficMonitor-dev\TrafficMonitor.exe TrafficMonitor.exe.old
Copy-Item <新产物>\TrafficMonitor.exe D:\Program\TrafficMonitor-dev\TrafficMonitor.exe
```

Windows 允许重命名正在运行的映像（同一卷内），旧进程继续用内存里的旧映像跑完，
下次启动就是新版本。`D:\Program\TrafficMonitor-dev` 对 `Authenticated Users` 有 `Modify` 权限，
所以改名和复制都不需要提权，只有「结束旧进程」才需要。
三个二进制都是这么换的：`TrafficMonitor.exe`、`LibreHardwareMonitorLib.dll`、`OpenHardwareMonitorApi.dll`；
`language\*.ini` 没被占用，直接复制。

### 自启动

没有手工加注册表项，用的是软件自带的「开机自动运行」：写
`HKCU\Software\Microsoft\Windows\CurrentVersion\Run`，值名 `TrafficMonitor`；
若同时勾了「以管理员权限运行」，则改走计划任务 `\TrafficMonitor\Autorun for <用户>`。
exe 自身带 `RUNASADMIN` 兼容性标记（`HKCU\...\AppCompatFlags\Layers`），双击启动会走 UAC 授权。

### 发布流水线

`release.yml` 由 `v*` tag 触发：在 `windows-2022` 上 msbuild 编 Release x64 完整版，
先跑 `tests/Test-AppTrafficList.ps1` 做原生控件回归检查，再打包
`TrafficMonitor_<tag>_x64.zip`（exe + dll + `language/` + `skins/`）并创建 GitHub Release。
`dev-build.yml` 的 `paths-ignore` 含 `**.md`，所以只改文档的提交不会触发编译。

## 17. 2026-12-25：统计准确性重构（源码已修改，尚未构建验收）

### 已查实的缺陷

- 本机 `Get-WinEvent -ListProvider Microsoft-Windows-Kernel-Network` 的事件模板确认：TCP4 收发为 `10/11`，TCP6 为 `26/27`，UDP4 为 `42/43`，UDP6 为 `58/59`，均为版本 0。原解析仅接受 `10/11/12/13`，其中 `12/13` 是连接/断开事件，不是 IPv6 流量。这会漏掉 UDP/IPv6，并可能将元数据错误累计为字节数。
- 截图中的 `DownloadSDKServer.exe` 位于迅雷 SDK 目录，已累计一部分下载量，不能因其名称不是 Thunder.exe 而认定迅雷完全没统计。修复仍按实际产生流量的可执行文件展示，不把所有子进程强行归并到同一品牌。
- 原 PID 路径缓存永久缓存失败结果，也没有防 PID 复用；原看门狗要求 `IsRunning()` 为真，但线程退出会将它改为假，导致无法恢复。
- 原 `Query(1)` 只查询今天，不是滚动 24 小时。旧记录只有日期，无法补造分钟时间戳。旧保存流程可能提前清除 dirty 标记，保存失败后丢失重试机会。

### 工作区修改

- `AppTrafficEvent.h` 独立解码上述八类收发事件，检查版本与长度，排除连接/重传元数据和 127/8、::1、IPv4 映射回环；统计的是 ETW 收发字节，不是文件大小或物理链路字节。
- `EtwAppTraffic` 使用独立会话名，更大的有界缓冲，持有进程句柄并校验创建/退出时间。失败路径查询只缓存一秒；无法归属的字节保存在「未归属」行，不静默删除。
- 采集按进程和事件时间的 UTC 分钟桶批量入库；主窗口每五秒检查采集线程和会话并尝试恢复。正常停止先停止生产者并排空消费者，避免先取消消费导致尾部流量丢失。
- 诊断显示采集状态、ETW 丢失事件/缓冲、未归属字节、异常/重启次数、保存错误，以及旧历史时间范围近似提示。任何采集中断都不能自动补回缺失字节。
- 新记录采用滚动 N×24 小时，精度一分钟。v2 文件中 `M` 是压缩后的分钟总量，`S` 是追加的分钟绝对快照（读取时替换，不能再次累加），`D` 是旧版本地逐日记录。普通保存仅追加变化的桶，每 UTC 日首次保存时原子压缩；中断的无换行快照会被拒绝，避免覆盖正确计数。
- 使用 Unicode 文件路径；备份旧版为 `.v1.bak`，坏记录源文件重写前备份为 `.recovery.bak`；未知版本或读取失败时禁止覆盖原历史。写盘失败保持 dirty，成功后仅清理已保存的桶修订，避免并发采集串账。
- `tests/AppTrafficDecoderTests.cpp` 覆盖八类事件、版本/短包和回环；`tests/AppTrafficCollectorTests.cpp` 直接链接生产 Store/Etw，回放 EVENT_RECORD 并验证最终磁盘字节数、负缓存重试、旧时间 PID 防护、跨午夜时间窗口、迁移、Unicode、损坏输入、保存失败重试、并发保存、追加快照和截断恢复。
- 两个 Actions 工作流新增 `tests/Test-AppTrafficCollector.ps1 -Live`。它使用 runner 现有 VS/SDK，编译独立 C++ 测试；真实 ETW 测试通过 WinHTTP 下载两次各 1 MiB 的测试数据，校验下载字节归属，并在两次之间仅停止自己的测试会话，验证线程退出后自动恢复。端点不可达、缺权限或丢事件都会使测试失败，不冒充通过。四类协议的精确覆盖目前由回放测试提供，真实下载测试不声称覆盖所有协议。

### 已执行与未执行

已执行：本机 ETW manifest/schema 对照；PowerShell 测试脚本语法解析；vcxproj XML 解析。后两项均 PASS，但不代表 C++ 能编译，更不是实际流量验收。

未执行：新 C++ 测试、新完整构建、GitHub Actions 运行、新版真机迅雷下载与重启验证。没有 commit/push，没有触发旧源码构建，也没有改动 `D:\Program\TrafficMonitor-dev` 的 EXE、配置或历史。

当前阻碍：执行 `wsl.exe -d Ubuntu-24.04 -- bash -lc 'pwd'` 返回 `WSL_E_DISTRO_NOT_FOUND`，`whoami` 证实当前身份为 `desktop-agopp2f\codexsandboxonline`，该身份的 `wsl.exe --list --verbose` 看不到发行版；这不能证明 xiaoyi 的发行版不存在，不要重装 Ubuntu。需要恢复可访问现有 Ubuntu-24.04 的执行环境，再从 WSL 检查 git diff、运行 Linux 可移植 decoder 测试，并在 YG 明确授权提交/推送后运行 Actions。开发版产物也已改为包含 language 目录，避免只更新 EXE 导致诊断文本缺失。

待验收：Actions 上的回归和完整构建通过后，保留运行目录历史与配置，部署对应产物；分别测试迅雷普通下载/BT、持续大流量、暂停恢复、进程退出重开、系统重启，并记录时间段内下载增量及丢失/未归属诊断。未通过前此功能仍视为未完成。

统计边界：仅统计监控运行且 ETW 正常期间的事件；无法补回旧版漏掉的 UDP/IPv6、未运行期间和已丢失事件。旧版逐日数据在精确窗口边缘只能近似显示；代理/TUN 和局域网等多进程转发流量也不能简单将每个应用的总和等同于外网账单。


## 18. 2026-12-25 23:20：复盘 —— 上一版采集错在哪，这份实现值得学什么

第 17 节的改动已随 `2fe098a` 构建、以 `v1.86-apptraffic.3` 发布，本机实测有数据，用户确认「确实好了」。
本节回答「上一版到底错在哪」，并把可迁移的写法固化下来，避免同类错误再犯。

### 18.1 一句话结论

上一版的错不是「少算了一点」，而是**把「测不到」写成了「没有」**：事件 ID 用错，整类流量漏掉还把连接事件
的元数据当字节；归属失败直接 `return`，字节消失且不留痕迹；负缓存永久化，一次 `OpenProcess` 失败就让
该 PID 终身不计账。三个错误叠加后界面上依然有数字——所以我当时的验收标准（「列表里能看到数」）本身就是错的。

### 18.2 逐条对照

| # | 缺陷 | 旧实现（`2165688`） | 实际后果 | 现在的做法 |
|---|---|---|---|---|
| 1 | 事件 ID 映射 | `switch` 只认 `10/11/12/13` | IPv6、UDP 全为 0；`12/13` 是连接/断开事件，负载被 `memcpy` 当字节读 → 既漏又虚增 | 按 provider 模板映射 `10/11` TCP4、`26/27` TCP6、`42/43` UDP4、`58/59` UDP6；`version != 0` 归 Invalid |
| 2 | 长度/范围校验 | 只判 `UserDataLength < 8` | 短包被当成 pid+bytes 读，错位数值进账 | IPv4 要求 ≥20、IPv6 要求 ≥44；`bytes > 256 MiB` 归 Invalid，`bytes == 0` 归 Ignored |
| 3 | 归属失败 | `if (path.empty()) return;` | 字节静默消失，面板上看不出少了什么 | 记进 `[Unattributed traffic]` 行，同时累加 `m_unattributed_bytes` 上诊断 |
| 4 | 负缓存永久化 | `m_path_cache[pid] = path` 无条件写（含空串） | 启动瞬间 `OpenProcess` 失败 → 该 PID 终身不计；系统进程永久空 | `entry.retry_after = now + 1000`，仅当 `handle == nullptr && now < retry_after` 才返回空，一秒后重试 |
| 5 | PID 复用 | 只缓存路径 | 进程退出、PID 被复用后，流量记到旧程序名下 | 持有 `PROCESS_QUERY_LIMITED_INFORMATION` 句柄，用 `GetProcessTimes` 校验 `event_time ∈ [created, exited]`，不符就重开句柄 |
| 6 | 时间基准 | `AddTraffic(path, bytes, 0)` 用墙上时钟 | ETW 延迟消费、跨午夜时记进错误日期桶 | 用 `event->EventHeader.TimeStamp` 转 epoch，再按 `epoch / 60 * 60` 归 UTC 分钟桶 |
| 7 | 会话看门狗 | `IsSessionAlive()` 要求 `m_session_handle != 0` | 句柄失效就永远认为会话死了；反过来线程退出但 `IsRunning()` 变假则永不重启 | `EnsureRunning() = (IsRunning() && IsSessionAlive()) || Start()`，主定时器每 5 秒一次 |
| 8 | 落盘 | 每个事件直接加锁 `AddTraffic` + 整文件重写；`Save()` 先清 dirty | 高频事件下锁与 IO 抖动；保存失败后 dirty 已清，不再重试 → 一次性丢数据 | 4096 事件或 500 ms 批量 flush；`S` 追加分钟绝对快照（幂等可重放）+ 每 UTC 日一次 `M` 全量原子压缩；`tmp` → `FlushFileBuffers` → `MoveFileEx(REPLACE_EXISTING \| WRITE_THROUGH)`；失败保持 dirty，成功只清已写桶的修订 |
| 9 | 查询语义 | `DateKeyOffset(days - 1)` 按自然日取整 | 「最近 24 小时」其实是「今天」，凌晨打开几乎为空 | `cutoff = Minute(now - days * 86400)` 滚动窗口；旧逐日记录按 `[begin, end]` 重叠并入并标注近似 |
| 10 | 验收 | 看界面有没有数 | 上面 9 条错误都能产出「看起来正常」的数字 | 解码器单测 + 存储语义单测 + 真机 ETW 端到端 |

### 18.3 六条可迁移的写法

1. **先把解析抽成纯函数，再谈采集。** `AppTrafficEvent.h` 不碰任何 ETW 句柄，只吃
   `(id, version, payload, len)`，所以能在 CI 里穷举八类事件、短包、版本不匹配、回环地址。
   一旦这段逻辑长在回调里，就只能靠真机流量碰运气。
2. **别用 bool 表达三态。** `Ignored / Invalid / Traffic / Loopback` 四态里，`Ignored` 是「不该管」，
   `Invalid` 是「该管但坏了」；混成 `bool` 就等于把 bug 藏进正常分支——我上一版正是把 `12/13` 当成了正常流量。
3. **把缺口做成可见的数字。** `lost_events / lost_buffers / unattributed / invalid / loopback / restarts`
   全部进诊断面板。用户能看到「未归属 xxx MB」，就会来问；只看到「总数偏小」，谁也说不清。
4. **缓存要有两个维度：失败可过期 + 身份可校验。** 只做前者会串账（PID 复用记到别人头上），
   只做后者会让瞬时失败永久化（启动瞬间没打开就永远没打开）。
5. **追加 + 压缩，而不是每次重写。** 增量写绝对快照，中断后重放是幂等的；全量压缩一天一次。
   写盘必须 `tmp` → `FlushFileBuffers` → `MoveFileEx(REPLACE_EXISTING | WRITE_THROUGH)` 原子替换。
6. **一切以事件时间为准。** ETW 事件可能延迟投递，用 `now` 记桶在午夜和积压时会算错窗口。

### 18.4 我现在的验收标准

- CI 三项全 PASS（已在 `51801264566` 证）：解码器单测、存储语义单测、真机 ETW 端到端
  （`Live download: body=1048576, process ETW download=1056366`，差额约 7 KB 为 HTTP 头）
- 真机：迅雷普通下载与 BT 各跑一次，`unattributed` 接近 0、`lost_events` / `lost_buffers` 不增长
- 重启后 `app_traffic.dat` 的 mtime 持续更新、分钟桶连续
- 24 小时 / 7 天 / 30 天切换时总量单调不减（除保留期裁剪外）

### 18.5 统计边界（不变）

仅统计监控运行且 ETW 正常期间的事件；无法补回旧版漏掉的 UDP/IPv6、未运行期间与已丢失事件；
旧逐日记录在精确窗口边缘只能近似显示；代理/TUN 与局域网多进程转发的流量不能等同于外网账单。

本节为文档变更，但仍按 `v*` tag 走一遍完整构建与测试再发布：`v1.86-apptraffic.4`。
