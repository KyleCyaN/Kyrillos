<div align="center">

# Kyrillos

**Game Module & Injector for Modern Combat 5**
**《现代战争 5》(Modern Combat 5) 游戏模块与注入器**

[English](#english) · [简体中文](#简体中文)

</div>

---

## English

> ⚠️ **Disclaimer**
> Kyrillos is an educational reverse-engineering / game-modification project targeting *Modern Combat 5* (the Windows Store build). It injects a DLL into the running game process to alter the game's local behavior.
> Use it only on your own device, for learning and research, in single-player or offline settings. Using tools like this in online multiplayer generally violates a game's Terms of Service and may get your account banned. **You alone are responsible for how you use it.** The project is provided AS IS under the MIT License, with no warranty of any kind.

**Community:** Join the [Discord server](https://discord.gg/ekpgEnF3mR) for releases, help, bug reports and feature ideas.

### What it is

Kyrillos has two main executables:

| Component | File | Role |
|---|---|---|
| **Injector** | `Kyrillos.exe` | The small GUI app you run directly. It detects the game process and injects the feature module. |
| **Feature module** | `Kyrillos.dll` | The part that actually implements the features. It is not a standalone file — it is encrypted and packed *inside* `Kyrillos.exe`, and only extracted into the game at injection time. |

In short: **you only ever run `Kyrillos.exe`.** It injects the features into the game, and you control them through an in-game overlay menu.

### How it works (plain version)

1. Launch `Kyrillos.exe`. It continuously watches for the game process `WindowsEntryPoint.Windows_W10.exe`.
2. Once the game is running, click **Inject** in the injector.
3. The injector decrypts the embedded `Kyrillos.dll` and loads it with **manual mapping** — a technique that bypasses the OS's normal loader, so the module does not appear in the game's module list.
4. Inside the game, the module installs an overlay menu built with [Dear ImGui](https://github.com/ocornut/imgui).
5. Press **`Insert`** in-game to show/hide the menu and toggle features.

### Main features

Features are grouped into tabs (exact names are shown in the in-game menu):

- **Combat / Rage**: aimbot, silent aim, auto-trigger (triggerbot), rapid fire, custom fire rate, no-recoil, perfect accuracy, double-tap, teleport-to-head, spinbot, and more.
- **Visuals (ESP)**: player boxes, skeletons, health bars, distance, direction arrows, through-wall Chams, radar, thermal vision — colors and styles are configurable.
- **Movement**: speed hack, fast movement, fly hack, no-clip, third person, under-map, and more.
- **Protection / Match**: anti-crash, anti-freeze, in-place revive (auto-triggered by health / ammo / grenade conditions), team switch, change map, etc.
- **Misc / Account**: unlock items and camos, unlock Battle Pass points, unlock core slots, core-property editor, zombie-mode weapon unlock, global-channel chat, etc.
- **Interface**: 10 languages, 6 color themes, adjustable opacity and scaling, a draggable in-game status indicator panel.

> The feature set reflects the current source. Some features depend on signatures specific to a game version; on a mismatch the menu reports "signature not found / version unsupported".

### Supported languages

The app auto-selects by system language and can be changed manually under **Settings → Language**:

Simplified Chinese, Traditional Chinese, English, Russian, Japanese, French, Spanish, Brazilian Portuguese, Korean, Arabic.

### Building from source

#### Requirements

- Windows x64
- Visual Studio 2022 with the **Desktop development with C++** workload (MSVC v143 + Windows SDK)
- CMake 3.21 or newer
- Git (needed with internet access on the first configure, to fetch dependencies)

> [Dear ImGui](https://github.com/ocornut/imgui) and [zstd](https://github.com/facebook/zstd) are cloned automatically into `include/` by CMake on the first configure — no manual setup needed; [MinHook](https://github.com/TsudaKageyu/minhook) is vendored in the repo under `include/minhook/`.

#### Option 1: Visual Studio

From a developer command prompt in the project root:

```powershell
cmake --preset vs2022-x64
```

Then open the generated solution `cmake-build-vs2022\Kyrillos.sln` in Visual Studio, pick a configuration (e.g. `Release` / `x64`) and build. The default startup project is `Injector`.

Or build straight from the command line:

```powershell
cmake --build --preset vs2022-release
```

#### Option 2: Ninja / CLion

Open the project root directly in CLion, or run:

```powershell
cmake -S . -B cmake-build-release -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build cmake-build-release --target Injector
```

#### Build output

- **`Release` / `RelWithDebInfo` / `MinSizeRel`**: `Kyrillos.dll` is encrypted and packed into `Kyrillos.exe`; the final `bin/` holds just `Kyrillos.exe` and `config.ini` — this is the distributable product.
- **`Debug`**: keeps the loose `Kyrillos.dll` and tools for debugging.
- Every build copies the root `config.ini` next to the exe as the default configuration.

### config.ini

- The `config.ini` in the repo root is the **default template**; it is exported into the output directory on every build.
- At runtime the app saves your menu changes to the `config.ini` **next to the exe**.
- ⚠️ Because every build overwrites the output `config.ini` with the root copy, edit the root file for defaults you want to keep, and back up any per-run settings before rebuilding.

### Project layout

```
Kyrillos/
├─ Injector/      Injector (Kyrillos.exe): GUI, process detection, injection & manual mapping
├─ DLLCore/       Feature module (Kyrillos.dll): feature implementations, in-game ImGui menu
│  └─ src/features/   grouped into common / legit / rage / visuals / misc / configs
├─ Encrypto/      Crypto & packing library, plus the Packer tool that embeds the DLL into the EXE
├─ Shared/        Shared data structures (ABI) between injector and module
├─ languages/     JSON strings for 10 languages
├─ cmake/         Packaging and language-header generation scripts
├─ config.ini     Default configuration template
└─ CMakeLists.txt Build entry point
```

### Support

If Kyrillos is useful to you, you can support its development with a USDT donation — thank you!

<img src="assets/usdt-trc20.png" alt="USDT (TRC20) deposit" width="300">

```
TKYJPBaETtCQthFSb962BnJSNZRP8Q7wLh
```

> ⚠️ Send only USDT on the **Tron (TRC20)** network to this address. Sending another asset, or using another network, may cause permanent loss.

### License

Released under the [MIT License](LICENSE), Copyright © 2026 KyleCyaN.

---

## 简体中文

> ⚠️ **免责声明**
> Kyrillos 是一个面向游戏《现代战争 5》(Modern Combat 5, Windows 商店版) 的学习性逆向工程 / 游戏修改项目。它会把一个 DLL 注入到正在运行的游戏进程中，以此修改游戏的本地行为。
> 请仅在你自己的设备、单机或离线环境中用于学习和研究。在联机对战中使用此类工具通常违反游戏的服务条款，可能导致账号封禁等后果。**使用后果完全由使用者自行承担。** 本项目以 MIT 协议原样 (AS IS) 提供，不附带任何担保。

**交流社区：** 欢迎加入 [Discord 服务器](https://discord.gg/ekpgEnF3mR)，获取新版本、寻求帮助、反馈问题和提出建议。

### 这是什么

Kyrillos 由两个主要程序组成：

| 程序 | 文件名 | 作用 |
|---|---|---|
| **注入器** | `Kyrillos.exe` | 你直接运行的那个带图形界面的小程序。它负责检测游戏进程，并把功能模块注入进去。 |
| **功能模块** | `Kyrillos.dll` | 真正实现各种功能的部分。它不是单独的文件，而是被加密打包进了 `Kyrillos.exe` 内部，注入时才释放到游戏里。 |

简单来说：**你只需要运行 `Kyrillos.exe` 这一个文件**，它会把功能注入游戏，然后你在游戏里通过一个覆盖菜单来操作。

### 工作原理（通俗版）

1. 你打开 `Kyrillos.exe`，它会一直检测游戏进程 `WindowsEntryPoint.Windows_W10.exe` 是否在运行。
2. 游戏运行后，点注入器上的「注入」按钮。
3. 注入器把内部的 `Kyrillos.dll` 解密出来，用「手动映射」(Manual Mapping) 的方式加载进游戏——这种方式不走系统常规的加载流程，所以模块不会出现在游戏的模块列表里。
4. 模块进入游戏后，会挂上一个基于 [Dear ImGui](https://github.com/ocornut/imgui) 的覆盖菜单。
5. 你在游戏里按 **`Insert`** 键呼出 / 隐藏这个菜单，在里面开关各种功能。

### 主要功能

模块的功能按标签页分类（具体名称以游戏内菜单为准）：

- **战斗 / 暴力**：自瞄、静默自瞄、自动扳机、无间隔射击、自定义射速、无后坐力、百发百中、一键双射、瞬移到敌人头顶、反瞄准 (Spinbot) 等。
- **透视 (ESP)**：人物方框、骨骼、血条、距离、朝向箭头、穿墙染色 (Chams)、雷达、热成像等，颜色和样式均可自定义。
- **移动**：变速齿轮、快速移动、飞天、无碰撞、第三人称、遁地等。
- **防护 / 对局**：阻止崩溃、阻止冻结、原地复活（可按血量 / 弹药 / 手雷等条件自动触发）、切换队伍、更换地图等。
- **杂项 / 账户**：解锁物品与迷彩、解锁战斗通行证积分、解锁核心槽位、核心属性修改、僵尸模式武器解锁、全球频道聊天等。
- **界面**：10 种语言、6 套配色主题、可调透明度与缩放、可拖动的游戏内状态指示面板。

> 功能列表以当前源码为准，部分功能依赖特定游戏版本的特征码，版本不符时会在菜单内提示“未找到特征码 / 当前版本不受支持”。

### 支持的语言

程序会根据系统语言自动选择，也可在菜单「设置 → 语言设置」里手动切换：

简体中文、繁体中文、英语、俄语、日语、法语、西班牙语、巴西葡萄牙语、韩语、阿拉伯语。

### 从源码构建

#### 环境要求

- Windows x64
- Visual Studio 2022，勾选「使用 C++ 的桌面开发」工作负载（含 MSVC v143 和 Windows SDK）
- CMake 3.21 或更新版本
- Git（首次配置时需要联网，用于自动下载依赖）

> 依赖库 [Dear ImGui](https://github.com/ocornut/imgui) 和 [zstd](https://github.com/facebook/zstd) 由 CMake 在首次配置时自动下载到 `include/` 目录，无需手动准备；[MinHook](https://github.com/TsudaKageyu/minhook) 已随仓库附带在 `include/minhook/` 中。

#### 方式一：Visual Studio

在项目根目录的开发者命令行里执行：

```powershell
cmake --preset vs2022-x64
```

然后用 Visual Studio 打开生成的解决方案 `cmake-build-vs2022\Kyrillos.sln`，选择配置（如 `Release` / `x64`）后生成即可。默认启动项目是 `Injector`。

也可以直接用命令行构建：

```powershell
cmake --build --preset vs2022-release
```

#### 方式二：Ninja / CLion

CLion 直接打开项目根目录即可，或在命令行执行：

```powershell
cmake -S . -B cmake-build-release -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build cmake-build-release --target Injector
```

#### 构建产物

- **`Release` / `RelWithDebInfo` / `MinSizeRel`**：会把 `Kyrillos.dll` 加密打包进 `Kyrillos.exe`，最终 `bin/` 目录里只保留 `Kyrillos.exe` 和 `config.ini`——这就是可以单独分发的成品。
- **`Debug`**：保留独立的 `Kyrillos.dll` 和工具，方便调试。
- 每次构建都会把项目根目录的 `config.ini` 复制到 exe 所在目录，作为默认配置。

### 配置文件 config.ini

- 根目录的 `config.ini` 是**默认配置模板**，每次构建都会导出到成品目录。
- 程序运行时，会把你在菜单里的修改保存到 **exe 同级目录**的 `config.ini`。
- ⚠️ 注意：由于每次构建都会用根目录的版本覆盖成品目录的 `config.ini`，想长期保留的默认设置请改根目录那份；想保留某次运行里的个人设置，请在重新构建前自行备份。

### 项目结构

```
Kyrillos/
├─ Injector/      注入器（Kyrillos.exe）：GUI、进程检测、注入与手动映射
├─ DLLCore/       功能模块（Kyrillos.dll）：各功能实现、游戏内 ImGui 菜单
│  └─ src/features/   按 common / legit / rage / visuals / misc / configs 分类
├─ Encrypto/      加密与打包库，以及把 DLL 嵌入 EXE 的 Packer 工具
├─ Shared/        注入器与模块之间共享的数据结构（ABI）
├─ languages/     10 种语言的 JSON 文案
├─ cmake/         打包与语言头文件生成脚本
├─ config.ini     默认配置模板
└─ CMakeLists.txt 构建入口
```

### 赞助支持

如果 Kyrillos 对你有帮助，欢迎通过 USDT 赞助支持开发，感谢！

<img src="assets/usdt-trc20.png" alt="USDT（TRC20）收款" width="300">

```
TKYJPBaETtCQthFSb962BnJSNZRP8Q7wLh
```

> ⚠️ 请只向此地址转入 **波场 (TRC20)** 网络的 USDT。转入其他币种或使用其他网络可能导致资金永久丢失。

### 许可证

本项目基于 [MIT License](LICENSE) 发布，版权所有 © 2026 KyleCyaN。
