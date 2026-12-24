# SmallAI — STM32F103C8T6 单片机本地手写字符识别（0-9 / a-z）

用鼠标在电脑上写一个字符 → 串口发给 STM32 → **单片机本地 int8 CNN 推理** → 回传 top-3 候选 → 上位机显示。
全部推理在 STM32F103C8T6（Cortex-M3 @72 MHz，64 KB Flash / 20 KB RAM，无 FPU、无 DSP）上完成，
**离线、不联网、不依赖上位机算力**。

```
鼠标笔画 ──栅格化 28×28──▶ 787 字节帧 ──CH340 / USART1 460800──▶ STM32F103C8T6
                                                                    │ int8 CNN（29.5K 参数，权重 29.4 KB）
上位机显示 top-3 + 推理耗时 ◀── 11 字节回包 ─────────────────────────┘
```

- 固件：纯裸机 C（无 HAL / 无 CubeMX 生成代码 / 无 TFLite Micro），CMake + Ninja + arm-none-eabi-gcc
- 模型：2 层卷积 + 1 层全连接的小 CNN，训练 / BN 折叠 / int8 量化 / 导出全部脚本化（PyTorch）
- 上位机：Python + tkinter（鼠标画板）+ pyserial，零第三方 UI 依赖

## 功能特性

- **36 类识别**：数字 0-9 + 26 个字母（模型只认字形，大小写由上位机决定：勾选「大写」或按住 Shift 输出大写）
- **多笔画输入**：i、t、x 等多笔画字符可直接连写；抬手 0.7 s 后自动识别（也可按 Enter 立即发送）
- **结果可视化**：大字结果 + top-3 候选及概率 + MCU 推理耗时（DWT 周期计数）+ 往返延迟 + 28×28 缩略图
- **双通信通道**：CH340 转 USART1（PA9/PA10，460800 8N1，默认）；固件里同样实现了板载 USB CDC 虚拟串口（PA11/PA12），二选一可用
- **两种烧录方式**：ST-Link（SWD）烧录 `prebuilt/smallai_f103.bin`，或按下面步骤自己编译
- **可复现**：提供训练脚本、量化导出脚本、PC 端 C 模型精度校验工具、数据集下载脚本

## 硬件要求

| 物品 | 说明 |
|---|---|
| STM32F103C8T6 最小系统板（Blue Pill 等） | 64 KB Flash / 20 KB RAM |
| CH340 USB 转串口模块 | 3.3V/5V 均可，TXD/RXD/GND/5V 四根线 |
| ST-Link V2（可选） | 仅烧录用（SWD） |

### 接线（CH340 → C8T6）

| CH340 | C8T6 | 说明 |
|---|---|---|
| TXD | **PA10** | USART1_RX |
| RXD | **PA9** | USART1_TX |
| GND | GND | 必须共地 |
| 5V (VCC) | 5V 排针 | 给板子供电（板上有 3.3V 稳压） |

- 波特率 **460800 8N1**（BRR=156，实际 461538，误差 +0.16%）。
- PA9 / PA10 为 5V 容忍（FT）引脚，CH340 的 5V 电平 TXD 可直接连 PA10。
- 用 ST-Link 烧录时建议只接 SWDIO / SWCLK / GND，不要和 CH340 的 5V 同时供电。

## 快速上手

### 方式 A：直接用预编译固件（不需要编译环境）

1. 用 STM32CubeProgrammer（GUI 或 CLI）或任意 ST-Link / 串口下载工具烧录 `prebuilt/smallai_f103.bin` 到 `0x08000000`：
   ```
   STM32_Programmer_CLI -c port=SWD -w prebuilt\smallai_f103.bin 0x08000000 -v -rst
   ```
   （`prebuilt/smallai_f103.hex` 为同版本 HEX。）
2. 按上表接 CH340，插到电脑。
3. 安装上位机依赖并运行（Python 3.9+）：
   ```
   pip install -r pc\requirements.txt
   python pc\pc_app.py        （或双击 pc\run_pc.bat）
   ```
4. 选 `USB-SERIAL CH340` 的 COM 口 → 点「连接」→ 状态栏显示 **单片机已就绪 ✓**，开始用鼠标写字。

### 方式 B：自己编译 / 修改固件

- 依赖：`arm-none-eabi-gcc`、CMake ≥ 3.20、Ninja。本项目默认自动使用本机 STM32Cube VS Code 扩展自带的工具链
  （`C:\Users\leyi\AppData\Local\stm32cube\bundles\...`），路径写死在 `project/cmake/gcc-arm-none-eabi.cmake` 与 bat 里，
  换机器时改成自己的路径或把工具链加入 PATH 即可。
- 编译：双击 `project\build.bat`，或 VS Code 任务 `SmallAI: Build firmware`，或：
  ```
  cmake -S project -B project/build -G Ninja -DCMAKE_BUILD_TYPE=Release
  cmake --build project/build
  ```
- 烧录：双击 `project\flash.bat`（STM32CubeProgrammer CLI，SWD），或 VS Code 任务 `SmallAI: Flash (ST-Link SWD)`。
- 资源占用：**Flash 36,676 B / 64 KB（56%），RAM 13,728 B / 20 KB（67%）**，其余留给栈。

## 如何使用上位机

1. 连接后，在白色画板上用鼠标写一个字符（0-9、a-z）。
2. 抬手 **0.7 秒**后自动识别；多笔画字符（i、t、x 等）接着写即可；按 `Enter` 立即发送，`Esc` /「清空」重来。
3. 右侧：识别结果大字、top-3 候选 + 概率、MCU 推理耗时（ms）、往返耗时（ms）、发给单片机前归一化后的 28×28 缩略图。
4. 字母默认小写；勾选「大写（Shift）」或按住左 Shift 输出大写。
5. 「重新发送」把上一次的 28×28 图像原样再发一次。
6. 写的时候尽量把字符写大一些、端正一些（程序按笔画包围盒归一化到 20×20 居中，太小的抖动会被放大）。

> 小提示：CH340 刚打开串口后的前 1-2 个字节可能丢失，程序连接时会每 250 ms 重发 `?` 探测、最多 3 s，看到「单片机已就绪 ✓」即可。

## 模型与量化

- **结构**（28×28×1 int8 输入）：

  | 层 | 说明 | 输出 |
  |---|---|---|
  | Conv1 | 1→8 通道，3×3，pad 1，ReLU，MaxPool 2×2 | 14×14×8 |
  | Conv2 | 8→16 通道，3×3，pad 1，ReLU，MaxPool 2×2 | 7×7×16 = 784 |
  | FC | 784→36，输出 logits | 36 |

  参数 **29,532**（int8 权重 29.4 KB + int32 bias + Q31 重缩放乘子）。

- **训练**：EMNIST ByClass 映射成 36 类（0-9 + 字母大小写合并，A/a→a 同一类）；
  每类 5000 张共约 18 万张；随机仿射（旋转 ±12°、缩放 ±14%、剪切 ±8°、平移 ±10%）+ 笔画加粗 + 高斯模糊增强；
  AdamW + OneCycle，14 epoch，BatchNorm 训练（导出时折叠进卷积）。
- **量化（PTQ）**：逐输出通道对称 int8 权重、逐张量激活（校准 4320 张平衡样本）；
  输入 `q = round((pix − 127.5) / 127.5 × 127)`（代码里用整数精确实现）；
  累加 int32，`int64` 乘法 Q31 定点重量化 `(t + 2^30) >> 31`；MaxPool 在 int8 域取最大；ReLU 钳到 [0,127]。
- **纯 C 推理**（`project/src/model.c`）：padded buffer + 展开的 3×3 卷积，无任何外部推理库。
- 所有权重/乘子由 `train/export.py` 自动生成到 `project/src/model_data.c/h`，改了网络自动重生成。

### 精度

| 验证 | 结果 |
|---|---|
| 浮点模型，EMNIST ByClass 全测试集 116,323 张（36 类 top-1） | **86.54%** |
| int8 量化后（Python 逐位模拟），5400 张平衡测试集 | **86.76%**（浮点 86.98%，量化损失 0.22%） |
| 同一份 C 推理代码在 PC 上跑 1800 张（`train/host_test.c`） | **87.61%**，与 Python 模拟**逐位一致**（证明 C 实现无 bug） |
| 固件经 CH340 实测串口回包（180 个测试样本） | 168/180 = **93.3%**（该批样本偏简单），0 丢帧、校验全对 |

> EMNIST 是纸笔手写数据集，与鼠标书写存在域差距；鼠标输入的实际表现合理预期在 80-88%。
> 上位机会显示 top-3 候选兜底；如需更高精度，可采集自己的鼠标样本对 `model.pt` 做几轮 fine-tune 后重新导出。

### 实测性能（STM32F103C8T6 @72 MHz）

- MCU 单次推理 **约 55-59 ms**（朴素三重循环 + 软浮点，未做汇编/SIMD 优化；后续可优化）
- 端到端往返（发 787 B + 推理 + 回 11 B）**约 76.7 ms**（串口 460800 发送占 17.1 ms）
- 烧录后串口实测：ping 探测、180 帧连续识别全部正常

## 串口协议（见 `project/src/proto.c`）

```
PC → MCU 识别帧（787 B）: A5 5A <784B 像素, 28×28 行优先, 0..255> <sum8>
                              sum8 = (A5 + 5A + Σpixels) & 0xFF
PC → MCU 探测（1 B）    : '?' (0x3F)
MCU → PC 识别回包（11 B）: 5A A5 id0 p0 id1 p1 id2 p2 t_lo t_hi sum8
                              id = 0..9 数字, 10..35 = a..z；p = softmax 百分比；t = MCU 推理 ms（小端）
MCU → PC 探测回包（6 B） : 5A A5 'P' 'O' 'N' 'G'
```

并发说明：PC 应等上一帧回包后再发下一帧（上位机已如此实现）。

## 重新训练 / 改模型

```
cd train
python download_data.py      # 首次：下载 EMNIST 并解压到 data/EMNIST/raw（约 536 MB）
python train.py --epochs 14 --per-class 5000      # 训练（断点 ckpt.pt，最优 model.pt；CPU 约 10-15 分钟）
python export.py             # BN 折叠 + int8 量化 + 生成 project/src/model_data.c/h + 校验
gcc -O2 -I../project/src host_test.c ../project/src/model.c ../project/src/model_data.c -o host_test.exe -lm
host_test.exe                # 可选：PC 上验证 C 推理精度（与 export.py 的模拟对比）
```

- 换容量：`python train.py --c1 8 --c2 20`（约 36.8K 参数，Flash 约 44 KB，仍 < 64 KB），`export.py` 自动适配。
- 改完模型后用 `project\build.bat` 重新编译固件，`flash.bat` 烧录。
- `train.py` 只用 CPU 也能跑（本仓库的模型就是 16 核 CPU 训练出来的）；有 GPU 可自行把张量 `.to("cuda")`。

## 目录结构

```
SmallAi/
├─ README.md  LICENSE(MIT)  .gitignore  .vscode/tasks.json
├─ pc/
│  ├─ pc_app.py            上位机：鼠标画板 + 栅格化 + 串口协议 + top-3 显示
│  ├─ run_pc.bat  requirements.txt
├─ project/                单片机固件（裸机 C）
│  ├─ CMakeLists.txt  build.bat  flash.bat  cmake/gcc-arm-none-eabi.cmake  ld/STM32F103C8Tx.ld
│  ├─ .vscode/tasks.json
│  └─ src/
│     ├─ main.c           时钟(72MHz HSE×9)/LED/主循环
│     ├─ startup.c        向量表 + 数据段初始化
│     ├─ stm32f103.h      最小寄存器定义
│     ├─ uart.c            USART1 460800 中断收发 + 环形缓冲
│     ├─ usb_cdc.c        裸机 USB CDC 虚拟串口（备用通道）
│     ├─ proto.c          帧协议 + softmax + 回包
│     ├─ model.c          int8 推理（conv/pool/fc，纯 C）
│     └─ model_data.c/h   量化权重（export.py 生成）
├─ train/
│  ├─ train.py            训练（EMNIST → 36 类 CNN）
│  ├─ export.py           BN 折叠 + 量化 + 生成 C 数组 + Python 量化模拟
│  ├─ download_data.py    下载/解压 EMNIST
│  ├─ host_test.c         用 gcc 在 PC 上跑同一份 C 模型验证精度
│  ├─ model.pt            训练好的浮点权重（123 KB，供复现/微调）
│  └─ requirements.txt
└─ prebuilt/              smallai_f103.bin / .hex（预编译固件）
```

## 常见问题

- **连不上 / 探测超时**：确认 CH340 的 TXD→PA10、RXD→PA9 交叉、共地；设备管理器看 COM 口；确认已烧录成功（`flash.bat` 末尾应显示 Download complete + Download verified successfully）。
- **识别率低**：字写大一点、端正一点、不要写得太潦草；鼠标写字的域差距是客观存在的，看 top-3。
- **串口被占用**：关掉 VS Code 的串口监视器 / 其他串口助手再连接。
- **MCU 推理耗时显示 0 ms**：早期固件忘了打开 DWT 的 CYCCNTENA 位，当前源码 / 预编译固件已修复。
- **想换成板载 USB 口（不接 CH340）**：把 PA11/PA12 接 USB 座，插上后系统会枚举出 `USB 串行设备 (COMx)`（VID 0x0483 / PID 0x5740，CDC ACM），上位机同样选这个 COM 口即可；固件无需改动。
- **没有 ST-Link**：可以用 CH340 的 DTR/RTS 做一键下载（需板子支持 BOOT0 电路），或先用 ST-Link 烧一次。

## 许可与致谢

- 代码：**MIT License**（见 `LICENSE`）
- 手写字符数据集：[EMNIST](https://www.nist.gov/itl/products-and-services/emnist-dataset)（NIST；数据文件不随仓库分发，用 `train/download_data.py` 自行下载）
- 参考：STM32F103 参考手册 RM0008（USB 外设寄存器细节）、libopencm3 的 ST USB-FS 驱动实现（寄存器 toggle 语义对照）
