Mate X6 · Panel 920 0.5.6 实验版 USB 启动测试

适用于型号 ICL-AL20 的华为 Mate X6。手机上需已有 Panel 920 及准备好的 iPhone 固件。此次测试在应用里启用「CPU 软件模拟（实验）」，使用手机的 CPU 运行虚拟机。测试结束后，这个选项会保持开启。

1. 在 Windows 电脑上，将 ZIP 内的 Panel920-MateX6-CPU-Test 文件夹完整解压到你之前使用的 platform-tools 目录。保持手机解锁，连接 USB，并在手机上允许这台电脑进行 USB 调试。
2. 双击 Panel920-CPU-Test.cmd。若手机询问是否允许更新应用，请确认。工具会原位更新 Panel 920 并保留现有固件和数据。如果已有虚拟系统在运行，工具会立即显示 ALREADY_RUNNING，并保留该会话。
3. 让手机保持连接，在窗口显示结果前请勿再次运行。工具会通过手机上的 Panel 920 请求一次软件模拟启动，观察最多约 11 分钟。结果保存在本次运行独立的 Panel920-CPU-run-… 文件夹中的 Panel920-CPU.txt。需要诊断时，只需发这个文本文件。

BOOT_CONFIRMED　软件模拟器进程仍在运行，本次启动有虚拟机串口记录，iOS 桌面服务已新写入就绪标记。请在手机上确认能看到桌面并能触控。
ALREADY_RUNNING　Panel 920 已有活动的虚拟系统。要保留当前会话，可以继续在手机上使用。
VM_EXITED　模拟器进程已退出，或其启动日志报告了本次退出。报告中的 DETAIL 可帮助判断原因。
BOOT_TIMEOUT　观察期限内还未确认进入主屏；较慢的手机可能仍在启动。可继续在手机上观察。
NOT_STARTED 或 REQUEST_PENDING　未确认模拟器启动或应用尚未处理请求。先解锁手机并打开 Panel 920，查看是否有系统提示，再决定是否重试。
REQUEST_REJECTED 或 ACTIVITY_FAILED　应用未接受此次请求或 Android 未能打开主界面。
SETUP_REQUIRED　请检查工具是否完整解压，之前使用的 adb 是否可用，并确认 Panel 920 已准备好正常 iPhone 固件。
DEVICE_UNAVAILABLE 或 WRONG_DEVICE　请检查 USB 授权、连接和机型，只保留一台已授权的 USB 手机。
APK_MISMATCH、APP_MISMATCH 或 UPDATE_FAILED　请查看本次报告中的校验、版本或更新信息。
PRIVATE_STATE_UNAVAILABLE 或 LOG_UNAVAILABLE　无法读取验证所需的应用状态，本次未确认启动。

要切回原生运行，请长按 Panel 920 应用图标，打开「设置」，关闭「CPU 软件模拟（实验）」并确认重启。

供开发者使用的对应源码
项目分支　https://github.com/duowcas-oss/iDroid/tree/experiment/matex6-software-cpu
Android 端模拟器源码　@HOST_SOURCE_URL@
Linux 内核源码　@LINUX_SOURCE_URL@
只有重建或查看源码时才需要这些开发资料。
