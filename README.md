# SkyproWin

Windows 适配版 **Skypro** 完整工程：在 **x64 Windows 10 / 11** 上实现与 macOS 原版对齐的 **零目标进程注入、免 EV 签名证书、免关 Secure Boot** 保护能力，让 AI Computer Use 模拟键鼠在目标应用中呈现为真实物理外设输入，并可选开启实验性防截屏窗口底层镜像。

> 对应原项目：[tu95/Skypro](https://github.com/tu95/Skypro)

---

## 核心特性

- **纯虚拟 HID 输入（`SkyproWin.VHID`）**：基于 **UMDF2 + Microsoft VHF (`Vhf.sys`)** 构建，由管理员脚本签发本机自签根证书安装，**免 EV 证书、免开 `testsigning`、免重启**。
- **低延迟 Hook 分流（`SkyproWin.Core`）**：`TIME_CRITICAL` 线程挂载 `WH_MOUSE_LL` / `WH_KEYBOARD_LL`，吞掉带 `LLMHF_INJECTED` / `LLKHF_INJECTED` 的软件模拟事件并转为内核虚拟 HID 上报；物理键鼠与中文/IME（`VK_PACKET`）直接放行。
- **三重防卡键保护**：物理点击或按 `Esc` 立即复位；鼠标 `1.5s` / 键盘 `3.0s` 空闲自动释放；驱动句柄关闭自动归零。
- **实验性防截屏窗口穿透镜像（`SkyproWin.Mirror`）**：通过 `DwmGetDxSharedSurface` + D3D11 抓取 `WDA_EXCLUDEFROMCAPTURE` 窗口纹理并垫于目标窗口正下方，拖拽自动隐藏防露边。
- **托盘主程序 & 内置对比测试台（`SkyproWinApp.exe` / `SkyproWinTester.exe`）**：包含三道准入门槛校验、一键安装/卸载驱动、随机 UUID 命名管道控制接口（写入 `HKCU\Software\SkyproWin\ControlPipe`），以及实时监测 `INJECTED` 与 `WM_INPUT` 硬件信息的测试窗口。

---

## 目录结构

```text
SkyproWin/
├── .github/workflows/build.yml   # GitHub Actions 云端自动编译打包 (Windows x64 + WDK)
├── build.ps1                     # 一键本地编译、单元测试与打包 ZIP 脚本
├── CMakeLists.txt                # SkyproWinApp / SkyproWinCore / SkyproWinTester / Tests
├── scripts/
│   ├── install_vhid.ps1          # 生成本机受信任证书 + 创建 Root\SkyproVHID 并安装驱动
│   └── uninstall_vhid.ps1        # 卸载设备节点、清理 DriverStore 与临时证书
├── src/
│   ├── common/                   # HID 复合描述符、IOCTL 协议、VK->HID 键码表
│   ├── driver/                   # UMDF2 + VHF 虚拟键鼠驱动 (.c/.h/.inf/.vcxproj)
│   ├── core/                     # Hook 拦截、DPI v2 坐标归一、看门狗与随机控制管道
│   ├── mirror/                   # 实验性 DwmGetDxSharedSurface + D3D11 下层镜像窗
│   └── ui/                       # SkyproWinApp 托盘控制面板 + SkyproWinTester 诊断对比窗
└── tests/
    └── test_vk_mapping.cpp       # 键位映射、多屏 DPI 坐标与滚轮缩放单元测试
```

---

## 获取成品安装包（两种方式）

### 方式 A：GitHub Actions 云端自动编译（本机无需装 VS/WDK）
将本目录推送至 GitHub 仓库后，Actions 会自动触发 `.github/workflows/build.yml`，在云端使用 VS 2022 + WDK 完成驱动与全部程序编译，并产出现成的 **`SkyproWin-win64.zip`**。

### 方式 B：本地编译打包
需要本机已安装 **Visual Studio 2022（C++ 桌面开发）** 与 **Windows Driver Kit (WDK 10/11)**，在项目根目录运行：

```powershell
Set-ExecutionPolicy -Scope Process Bypass
.\build.ps1
```

产物将自动打包至 `dist\SkyproWin-win64.zip`（解压到任意目录使用即可）。

---

## 安装与使用

1. **安装虚拟 HID 驱动**（右键管理员启动 PowerShell，或在 `SkyproWinApp.exe` 面板中点击 **Install VHID Driver**）：
   ```powershell
   .\scripts\install_vhid.ps1 -DriverDir ".\driver"
   ```
2. **启动 `SkyproWinApp.exe`**（默认请求管理员权限以穿透 UIPI），确认三项准入门槛均为 `READY`，勾选开启内核虚拟 HID 保护。
3. **打开内置对比测试台 `SkyproWinTester.exe`**：
   - 点击 **Simulate SendInput Click (500ms)**；
   - 未开启保护：`DETECTED SOFTWARE INJECTED (LLMHF_INJECTED=1)`；
   - 开启保护后：`CLEAN HARDWARE / VHID (INJECTED=0)`，且 `WM_INPUT` 识别为真实硬件路径（`VID_046D&PID_C077`）。
4. **一键完整卸载**：点击面板 **Uninstall Driver** 或管理员执行 `.\scripts\uninstall_vhid.ps1`。
