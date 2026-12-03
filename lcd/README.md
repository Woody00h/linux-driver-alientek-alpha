# ALPHA i.MX6ULL：ATK-MD0700R 1024×600 LCD

适用于本工作区 Linux 7.2.6、ALPHA V2.4 底板和 40P RGB 接口。
采用内核 DRM/KMS 显示栈：`drivers/gpu/drm/mxsfb/` 驱动 LCDIF，
`drivers/gpu/drm/panel/panel-simple.c` 的 panel-dpi 支持屏幕时序，
`drivers/video/backlight/pwm_bl.c` 控制背光。设备树是本屏的板级驱动适配，
无需另外 insmod 一个占用 LCDIF 寄存器的模块。提供 `/dev/dri/card*`，并通过
DRM fbdev 仿真提供 `/dev/fb0`，供控制台和本目录彩条程序使用。

## 硬件与时序

依据同目录模块手册 V1.2 第 4～6 页和 driver 目录底板 V2.4 原理图第 1、5 页。
模块原理图 MODE 通过 4.7k 上拉，采用 DE 模式。

| 信号 | 板级连接 |
| --- | --- |
| 电源 | 40P pin 1、2：固定 5V，IO 3.3V |
| R0～R7 | LCD_DATA16～23 |
| G0～G7 | LCD_DATA08～15 |
| B0～B7 | LCD_DATA00～07 |
| CLK / DE / HSYNC / VSYNC | LCD_CLK / LCD_ENABLE / LCD_HSYNC / LCD_VSYNC |
| BL，pin 34 | GPIO1_IO08 复用 PWM1，20kHz，正极性 |
| RESET，pin 40 | 板级 RESET，不是 SNVS_TAMPER9 |
| CS，pin 35 | SNVS_TAMPER9 是触摸复位，本适配不占用 |

24 位 RGB888 总线；fbdev 的内存通常是 32 位 XRGB8888，二者无需位数相同。
DATA7/15/23 的 ID 模拟开关连接由底板 VSYNC 控制，不在驱动中读取 ID。

LCDIF 时钟父源显式选择 PLL5_VIDEO_DIV，由 DRM 按显示模式设置像素时钟，
避免依赖 U-Boot 遗留的时钟选择。像素时钟 51.2MHz，水平 1024 + 160（前肩）+ 20（同步）+ 140（后肩）= 1344，
垂直 600 + 12 + 3 + 20 = 635，刷新率约 59.99Hz。
水平/垂直消隐分别为 320 像素、35 行，符合手册 DE 模式典型值。
这些前后肩分配用于 DE 模式，不能直接当成手册 HV 表的前后肩。
DE 高有效，同步低有效，控制器下降沿输出像素、屏幕上升沿采样。
手册没有完整规定采样边沿；该边沿作为初始适配值，仍需实屏验证。
如果你的模块改成了 HV 模式，需要重新核对完整同步时序。

触摸为独立 I2C 输入设备，现已增加 FT5446 / GT911 配置，选择方法见末尾。

## 文件与编译

- `alpha-lcd.dtsi`：屏幕、电源、LCDIF、PWM 背光和引脚配置。
- `lcd.config`：需要的内核配置。
- `lcd_test.c`：无第三方库依赖的 fbdev 八色彩条，支持 16/24/32bpp、stride 和偏移。
- `Makefile`：交叉编译并同步设备树片段，输出测试程序和 DTB。

已经在内核 `arch/arm/boot/dts/nxp/imx/imx6ull-alientek-alpha-v27-emmc.dts`
末尾 include 片段，保留现有板级配置。驱动目录中的 dtsi 是维护源，`make dtb`
将其同步到内核。主 DTS 仍沿用已有 v27 文件名，描述的硬件是 V2.4。

```sh
cd /home/woody/alpha/woody/driver/lcd
make                    # lcd_test 和 imx6ull-alientek-alpha-v27-emmc.dtb
# 当前 out/.config 已包含所需显示选项；换配置时才执行：
make config             # 合并 lcd.config 并 olddefconfig
make kernel             # 输出 ../../linux-7.2.6/out/arch/arm/boot/zImage
```

可覆盖 `KERNEL_SRC`、`KDIR`、`ARCH`、`CROSS_COMPILE`。
测试程序默认 armhf 动态链接，板端需要 `/lib/ld-linux-armhf.so.3` 和 libc。
如板端 libc 不匹配：`make -B lcd_test CC='arm-linux-gnueabihf-gcc -static'`。
不要使用旧版 Linux 4.1.15 的 `display0`/`fsl,lcdif` framebuffer 节点替代本片段。

## 部署和测试

1. 将 DTB 复制到 U-Boot 实际加载的位置，保留旧 DTB 以便回退。
2. 使用具有上述配置的匹配内核；如果板端配置不同，同步新 zImage 和匹配模块。
   所有显示驱动在当前 out 配置中均为内建，无需单独加载 lcd.ko。
3. 将 `lcd_test` 复制到板端，使用新 DTB 启动。

在板端 root shell 执行：

```sh
dmesg | grep -Ei 'mxsfb|lcdif|panel|backlight|drm|fb0'
ls /dev/dri /dev/fb*
cat /sys/class/graphics/fb0/name
cat /sys/class/graphics/fb0/virtual_size
ls /sys/class/backlight
# 本设备树的背光名称是 backlight-lcd，最大亮度索引应为 11。
cat /sys/class/backlight/backlight-lcd/max_brightness
echo 8 > /sys/class/backlight/backlight-lcd/brightness
chmod +x ./lcd_test
./lcd_test /dev/fb0
```

预期从左至右白、黄、青、绿、品红、红、蓝、黑八条色带。程序会覆盖当前画面。
如果控制台光标或文字覆盖彩条，可先停止使用该 framebuffer 的应用；需要时通过串口
临时解绑 fbcon，测试后重新绑定。亮度 `0` 关闭背光，`11` 最亮。

若无 `/dev/fb0`，先查 LCDIF/panel/PWM 的 probe 日志、内核配置、实际 DTB
和 bootargs 中是否禁用了显示或 fbdev。`/dev/dri/card*` 的编号不保证固定。
若背光亮但无图，确认排线、实际加载的 DTB、LCD_PCLK 约 51.2MHz、
HSYNC 约 38.1kHz、VSYNC 约 60Hz，以及屏幕 MODE。
若花屏或闪点，先测时钟和采样边沿；可尝试将 `pixelclk-active` 改为 `1` 后
重新编译 DTB 验证。若颜色错位，检查 RGB 数据线映射，勿直接假设 16bpp 内存布局。
DRM 的 “assuming MEDIA_BUS_FMT_RGB888_1X24” 日志是通用 panel-dpi 的格式回退，
本硬件总线即 RGB888。

## 验证范围

已交叉编译测试程序、构建设备树，并核对当前内核启用所需驱动。
全内核 zImage 重编译已手动停止，本次未生成新的内核镜像；本次变更仅需重编译 DTB。
尚未连接开发板，实际亮屏、PWM 极性和像素采样边沿需要上板验证。

## 纯色检查与控制台光标

将最新的 lcd_test 复制到板端后执行（无需更换 DTB）：

```sh
printf '\033[?25l' > /dev/tty1  # 隐藏 fbcon 光标
./lcd_test /dev/fb0 green     # 全绿
./lcd_test /dev/fb0 magenta   # 全品红
./lcd_test /dev/fb0 bars      # 恢复八色彩条
printf '\033[?25h' > /dev/tty1  # 需要时恢复光标
```

纯色还支持 white、yellow、cyan、red、blue、black。不传颜色保持原来的彩条行为。
用纯色检查原绿色/品红交界位置是否仍有黑线；控制台输出仍可能覆盖测试画面。

## 电容触摸（FT5446 / GT911）

`alpha-touch.dtsi` 已接入当前板级 DTS。由于模块有两种控制器，必须与实物匹配。
已通过实物芯片丝印确认本屏为 **GT911**，默认 `ALPHA_TOUCH_GT911=1`。
`make dtb` 生成的 `imx6ull-alientek-alpha-v27-emmc.dtb` 已包含 GT911 配置，
直接使用默认 DTB 即可。另存的 `imx6ull-alientek-alpha-v27-emmc-gt911.dtb`
也为 GT911；以后重新构建时以默认 DTB 为准。
若未来更换为 FT5446 模块，将 `ALPHA_TOUCH_GT911` 改为 `0` 后重新执行
`make dtb`。这不是自动识别，同一 DTB 只生成一种控制器节点，避免争用复位引脚。

| 信号 | 40P 接口 | CPU |
| --- | --- | --- |
| SDA | 36 | UART5_RX_DATA / I2C2_SDA |
| SCL | 38 | UART5_TX_DATA / I2C2_SCL |
| INT | 39 | GPIO1_IO09 |
| 触摸 RESET | 35 | SNVS_TAMPER9 / GPIO5_IO09 |

FT5446 使用地址 0x38 和内核 edt-ft5x06 通用五点协议，compatible 使用该驱动
支持的 `edt,edt-ft5406`；本内核没有 `focaltech,ft5446` 匹配项。
GT911 使用地址 0x5d，内核 Goodix 驱动通过 INT/RESET 完成地址选择。
Goodix 的 reset-gpios 使用 ACTIVE_HIGH，是因为本内核驱动直接输出物理电平，
不是声明芯片的硬件复位高有效；不要照搬 FT5446 的 ACTIVE_LOW。
模块自行从 5V 产生触摸电源，本设备树不虚构可控电源。

当前 out/.config 已内建 INPUT_EVDEV、I2C_IMX、TOUCHSCREEN_GOODIX 和
TOUCHSCREEN_EDT_FT5X06，因此使用同配置的板端内核时仅需更新 DTB。
若板端使用其他配置，需要合并 lcd.config 并编译部署内核。

```sh
# 主机
cd /home/woody/alpha/woody/driver/lcd
make touch_test dtb
```

将新 DTB 放到 U-Boot 实际加载的位置，复制 touch_test 到板端，然后重启。
在板端执行：

```sh
dmesg | grep -Ei 'goodix|edt|ft5|touch|i2c'
cat /proc/bus/input/devices
# 找到 Goodix 或 EDT 触摸设备段落内的 Handlers=... eventN
chmod +x ./touch_test
./touch_test /dev/input/eventN  # 用实际编号替换 N，不要假设 event0
```

测试程序打印设备名、坐标范围和触摸事件，不修改 LCD 或独占输入设备。
EV_ABS 的 code 47 为触点槽位、53/54 为 X/Y、57 为 tracking ID（-1 表示抬起），
EV_KEY 的 code 330 为触摸按下状态。支持的坐标范围应为 X 0..1023、Y 0..599。
驱动只有在值变化时才上报对应坐标，静止按压时不一定重复输出所有字段。

若显示正常而触摸 probe 失败，先确认芯片版本、DTB 是否更新及 I2C 地址：FT 为
0x38，GT 为 0x5d。不要在驱动工作时运行 i2cset、强制 i2cdump 或操作复位 GPIO。
若设备存在但触摸无事件，检查 /proc/interrupts 对应中断是否随触摸增长。
若坐标方向不符，可在触摸节点添加 touchscreen-inverted-x、touchscreen-inverted-y
或 touchscreen-swapped-x-y 后重编译；交换轴时也应交换 size-x / size-y。
触摸上报的是输入事件，fbcon 字符终端本身不会因此自动获得鼠标光标或点击功能。

已上板确认 GT911（ID 911，version 1060）识别成功，注册为 Goodix Capacitive TouchScreen，
当前输入节点为 /dev/input/event0。具体编号仍以 /proc/bus/input/devices 为准。

### SNVS 复位引脚修正

i.MX6ULL 的 iomuxc_snvs 必须使用 `MX6ULL_PAD_SNVS_TAMPER9__GPIO5_IO09`，
其 mux/pad 偏移是 0x2c/0x70。不能使用 i.MX6UL 宏的 0x40/0x2cc；后者会导致
`2290000.pinctrl: failed to get pin(16) name`，在进入 Goodix probe 前绑定即失败。
遇到该错误请更新修正后的 DTB 并重启，无需因此重新编译内核。

## 触摸描点 / 画线

主机执行 `make touch_draw`，将生成的 `touch_draw` 复制到开发板，无需更换 DTB 或内核：

```sh
chmod +x ./touch_draw
./touch_draw /dev/input/event0 /dev/fb0
```

使用实际 Goodix event 编号；目前板端为 event0。推荐从串口启动，启动前抬起所有手指。
程序清屏为黑底，在触摸位置绘制白色圆点，滑动连接为连续轨迹，支持多指独立绘制。
按 `c` 清屏，按 `q` 或 Ctrl+C 退出；按键无需回车。退出时保留绘图缓冲，恢复
原 tty1 显示模式及启动终端的输入设置。若 tty1 原为文字模式，fbcon 恢复后会重画文字。
程序会覆盖原 framebuffer 画面，不保存原画面；测试期间不要同时运行其他绘图程序。

兼容 16/24/32bpp 真彩 framebuffer，按实际颜色位域、stride 和可见区域偏移写入。
触摸坐标按内核上报的轴范围映射到 LCD，不额外旋转或反转；如位置不对应，应核对
设备树坐标方向。程序支持 Type-B 多点触摸，发生事件丢失时退出，避免绘制错误连线。
默认临时将 `/dev/tty1` 切到 KD_GRAPHICS，避免控制台光标/文字覆盖；正常退出、
SIGINT/SIGTERM/SIGHUP 时恢复。若被 kill -9 或异常崩溃导致文字未恢复，可从串口执行
`printf '\033[?25h' > /dev/tty1` 恢复光标；显示模式仍为 graphics 时需重启或用工具恢复
KD_TEXT（单纯显示光标不能切换 KD_GRAPHICS）。

已完成 ARM 交叉编译和主机绘图逻辑检查；实际描点效果需上板验证。
