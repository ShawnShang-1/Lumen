# Lumen

Windows 任务栏上的轻量性能监视器。平时嵌在时钟左侧，游戏全屏时改成屏幕顶部的一条细条。点击任务栏上的数字打开详情，五种布局都留在程序里，用数字键 `1` 到 `5` 或右键菜单切换，没有哪一种被写成最终版。

不需要管理员权限。温度在没有硬件传感器的机器上显示为「—」，不会显示成 0。

## 直接运行

`dist\Lumen.exe` 是便携程序，双击即可。配置写在 `%LOCALAPPDATA%\Lumen\config.ini`。

安装到当前用户并立即启动：

```powershell
powershell -ExecutionPolicy Bypass -File .\install.ps1
```

同时加入开机启动：

```powershell
powershell -ExecutionPolicy Bypass -File .\install.ps1 -Startup
```

卸掉快捷方式和副本（先正常退出，避免任务栏留下空位）：

```powershell
powershell -ExecutionPolicy Bypass -File .\install.ps1 -Uninstall
```

## 自己编译

需要带 `g++` 和 `windres` 的 MinGW-w64（本仓库在开发机上用的是 w64devkit）：

```bat
build.bat
```

产物是 `dist\Lumen.exe` 和用来做全屏验证的 `dist\LumenTestGame.exe`。

## 操作

- 左键任务栏上的数字：打开或关闭详情
- 右键：详情、游戏顶部条开关、布局、退出
- `Ctrl+Alt+L`：开关游戏顶部条
- `Ctrl+Alt+D`：开关详情
- 详情窗口里 `1`–`5` 换布局，`Esc` 关闭
- 再运行一次 `Lumen.exe --quit` 会通知已经在跑的实例退出，并把它让出来的任务栏位置还回去

## 布局

1. Stats 弹出面板
2. 侧栏详情
3. 卡片仪表盘
4. 单列堆叠
5. 横条抽屉

## 测试

```powershell
powershell -ExecutionPolicy Bypass -File .\tests\verify.ps1
```

逻辑规则也可以单独跑：`Lumen.exe --self-test result.txt`，最后一行是 `FAILED 0` 才算通过。
