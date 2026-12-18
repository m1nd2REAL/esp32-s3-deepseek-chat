# ESP32-S3 DeepSeek 串口对话终端

用一根 Type-C 数据线给 ESP32-S3 供电、烧录固件并输入中文问题。开发板通过 2.4 GHz Wi-Fi 连接云端，向 DeepSeek 的 OpenAI 兼容接口 `POST /chat/completions`，收到完整回复后从 UART0 输出。电脑只需提供串口终端，推理由云端完成。

固件把串口收行和 HTTPS 请求分到两个 FreeRTOS 任务。等待模型回复时，串口仍可接收下一条问题、查询内存或检查 Wi-Fi。请求和响应优先放在 8 MB OPI PSRAM，解析前释放连接和请求体，降低内置 SRAM 峰值与 `task_wdt` 复位风险。

**当前版本**支持单轮文本对话、断线重连、请求排队和内存诊断。`stream=false`，一次输出整条回复。多轮历史、屏幕、ASR 和 TTS 的接入点见[扩展指南](#扩展指南)。

> [!IMPORTANT]
> 仓库保留实测时的 `deepseek-chat` 配置。DeepSeek 在[更新日志](https://api-docs.deepseek.com/updates/)中公布了旧模型名的停用计划。首次部署请按[当前模型列表](https://api-docs.deepseek.com/quick_start/pricing/)核对 `appConfig::cModel`，可改为 `deepseek-flash` 后重新编译。下文的实测数据对应原始配置。

## 系统架构

```mermaid
flowchart LR
    UART["UART0 · 115200<br/>loop() 非阻塞收行<br/>UTF-8 退格"] -->|普通问题| Q["FreeRTOS 队列<br/>按值复制 · 深度 3"]
    UART -->|"/mem · /wifi"| Local["本地诊断"]
    Q --> Task["networkTask · Core 1<br/>16384 B 栈 · 检查 Wi-Fi"]
    Task --> Build["buildPayload<br/>ArduinoJson v7<br/>PsramJsonAllocator"]
    Build --> Req["PsramBuffer<br/>请求上限 32 KiB"]
    Req --> HTTP["DeepSeekConnection + HTTPClient<br/>连接 10 s · 空闲 60 s"]
    HTTP <-->|"HTTPS POST"| API["DeepSeek<br/>Chat Completions"]
    HTTP -->|"200 · writeToStream"| Body["PsramBuffer<br/>解分块 · 上限 64 KiB"]
    Body --> End["http.end()<br/>释放 TLS 和请求体"]
    End --> Parse["extractReply<br/>deserializeJson"]
    Parse --> Reply["ReplyHandler"]
    Reply --> Out["UART0 输出"]
    Local --> Out
```

| 模块 | 技术栈 | 职责 |
|---|---|---|
| [串口与调度](./ESP32-Invoking-Cloud-Based-AI/src/main.cpp) | Arduino `HardwareSerial`、FreeRTOS | 按行读取、处理本地指令、投递 `Question`、打印请求前后内存快照 |
| [网络接入](./ESP32-Invoking-Cloud-Based-AI/src/wifi_manager.cpp) | `WiFi`、STA | 关闭 Wi-Fi 省电，每次连接最多等 15 s，一轮最多尝试 2 次 |
| [消息与回调](./ESP32-Invoking-Cloud-Based-AI/include/deepseek_client.h) | `ChatMessage`、`ChatRequest`、`HttpResponse`、`ChatReply` | 定义消息历史、请求参数与回复文本的所有权边界 |
| [内存管理](./ESP32-Invoking-Cloud-Based-AI/include/psram_json_allocator.h) | `ArduinoJson::Allocator`、`Stream`、RAII | 为 JSON 文档分配内存，按需扩展请求和响应缓冲区 |
| [云端客户端](./ESP32-Invoking-Cloud-Based-AI/src/deepseek_client.cpp) | `WiFiClientSecure`、`HTTPClient`、ArduinoJson 7 | 构造请求、鉴权、处理超时和 HTTP 状态，提取 `choices[0].message.content` |

### 从按下回车到输出回复

1. `loop()` 读取当前可用字节，遇到 CR 或 LF 提交一行，忽略空行。退格会跳过 UTF-8 续字节，避免把一个汉字删成半个字符。`/mem` 与 `/wifi` 在本地执行。
2. `xQueueSend(..., 0)` 按值复制整条问题，串口可立即复用输入缓冲。队列可容纳 3 条等待中的问题，满时提示重发。单个网络任务按顺序处理请求。
3. `networkTask` 在 `xQueueReceive` 上阻塞等待。收到问题后先检查 Wi-Fi，再调用 `buildPayload`、`callDeepSeek` 和 `extractReply`。`loop()` 中不执行 `http.POST()`，两个任务在处理周期末均让出 10 ms 调度时间。
4. 成功时 `ReplyHandler` 接收回复。失败时输出当前阶段的错误，后续问题仍可继续处理。网络故障后重新提问会触发连接检查，不会自动重发上一条问题。

## 硬件与接线

测试板为 **ESP32-S3-DevKitC-1-N16R8V**，配备 16 MB QIO Flash 和 8 MB OPI 八线 PSRAM。按图中天线朝上、Type-C 接口朝下的方向辨认左右。使用板载 USB 转串口芯片时，无需另接跳线。

![ESP32-S3-DevKitC-1 引脚与接口图](./Docs/ESP32引脚图.png)

| 物理接口 | 数据路径 | 工程配置 |
|---|---|---|
| **左侧 UART，默认** | USB 转串口 → UART0，`GPIO43 / U0TXD`、`GPIO44 / U0RXD` | `-DARDUINO_USB_CDC_ON_BOOT=0`，`Serial` 绑定 `Serial0` |
| 右侧 USB-OTG | ESP32-S3 原生 USB，使用 USB CDC 串口 | 将同一宏替换为 `-DARDUINO_USB_CDC_ON_BOOT=1`，重新编译、烧录并选择新枚举的端口 |

> 图中右下角 USB 信号标注有偏差。原生 USB 的 **D− 为 GPIO19，D+ 为 GPIO20**，请以 [Espressif 硬件设计指南](https://docs.espressif.com/projects/esp-hardware-design-guidelines/en/latest/esp32s3/schematic-checklist.html)为准。切换到原生 USB 时可先通过左侧 UART 写入启用 CDC 的固件，再把数据线移到右侧。首次下载操作见 [Arduino-ESP32 USB CDC 指南](https://docs.espressif.com/projects/arduino-esp32/en/latest/tutorials/cdc_dfu_flash.html)。

## 快速开始

### 1. 获取工程并确认板卡支持

安装 PlatformIO Core 或 VS Code 的 PlatformIO IDE。以下命令在 PowerShell 中执行。仓库根目录包含文档，`platformio.ini` 位于子目录。

```powershell
git clone https://github.com/m1nd2REAL/esp32-s3-deepseek-chat.git
Set-Location .\esp32-s3-deepseek-chat\ESP32-Invoking-Cloud-Based-AI
pio boards esp32-s3-devkitc1-n16r8
```

本项目验证环境为 [pioarduino 55.03.39](https://github.com/pioarduino/platform-espressif32/releases/tag/55.03.39)、Arduino-ESP32 3.3.9、ESP-IDF 5.5.4 和 ArduinoJson 7.4.3。板卡定义提供 `qio_opi`、`BOARD_HAS_PSRAM` 和 `default_16MB.csv`。

提交的 `platformio.ini` 使用 `platform = espressif32`。若全新环境解析到了不包含该板卡的版本，出现 `UnknownBoard` 或框架版本不匹配，可将文件中的 `platform` 行替换为以下固定版本，保留其余配置。

```ini
platform = https://github.com/pioarduino/platform-espressif32/releases/download/55.03.39/platform-espressif32.zip
```

### 2. 配置 Wi-Fi、API Key 与模型

首次使用时复制模板。以下命令会保留已经存在的本地配置。

```powershell
if (-not (Test-Path -LiteralPath .\include\secrets.h))
{
    Copy-Item -LiteralPath .\include\secrets.example.h -Destination .\include\secrets.h
}
```

在本地 `include/secrets.h` 填写 `WIFI_SSID`、`WIFI_PASSWORD` 和 `DEEPSEEK_API_KEY`。选择 2.4 GHz 网络，Key 只填密钥本身。保留占位符时程序会输出配置提示，跳过联网与网络任务启动。

> [!WARNING]
> 当前 `USE_INSECURE_TLS=1` 调用 `setInsecure()`，跳过服务器身份校验。仅限隔离调试环境。使用真实密钥前，建议在 [app_config.h](./ESP32-Invoking-Cloud-Based-AI/include/app_config.h) 的 `DEEPSEEK_ROOT_CA` 中填写可信 PEM 根证书并将 `USE_INSECURE_TLS` 设为 `0`。证书为空时固件会拒绝请求。请勿公开本地配置和编译出的固件，固件中可能包含凭据。

### 3. 编译、烧录与监视

左侧 UART 口连接电脑，先检查串口列表。烧录前关闭其他占用该串口的程序。

```powershell
pio device list
pio run
pio run -t upload
pio device monitor
```

多串口环境可指定 `pio run -t upload --upload-port COM7` 和 `pio device monitor --port COM7`，将 `COM7` 换为实际端口。监视器配置为 `115200`、本地回显、`send_on_enter` 和 `esp32_exception_decoder`。打开监视器后按一下 RST 可重新查看启动日志。

### 4. 串口交互

以下为交互格式示例。`>` 表示用户输入，无需键入。IP、信号强度、堆内存及云端回复随环境变化。

```text
请输入问题，回车发送
> /wifi
[WiFi] IP 192.168.137.25, RSSI -48 dBm

> /mem
[当前] SRAM 剩余 … B，历史最低 … B，PSRAM 剩余 8376200 B

> 用一句话解释 PSRAM 的用途。
[请求前] SRAM 剩余 … B，历史最低 … B，PSRAM 剩余 8376200 B
[DeepSeek]
PSRAM 能为图像、音频和 JSON 等大块数据提供额外的外部内存。
[请求后] SRAM 剩余 … B，历史最低 … B，PSRAM 剩余 8376200 B
```

## 工程设计与实测

### PSRAM 分配与 TLS 释放顺序

ESP32-S3 的 512 KB 片内 SRAM 需要由系统、Wi-Fi、TLS、任务栈和应用共享。`PsramJsonAllocator` 在检测到 PSRAM 后使用 `ps_malloc`、`ps_realloc` 和 `free`。未检测到 PSRAM 时回退至 `malloc` 和 `realloc`，可用内存会更紧张。

- **构造请求**。`JsonDocument` 使用自定义分配器。`measureJson` 计算长度后，`serializeJson` 直接写入 `PsramBuffer`，避免反复构造大 `String`。
- **接收响应**。`PsramBuffer` 继承 `Stream`。服务器提供 `Content-Length` 时先预留空间，使用 `Transfer-Encoding: chunked` 时由 `HTTPClient::writeToStream` 解分块再写入缓冲。这里的 HTTP 分块与模型逐 token 输出是两件事。
- **控制峰值**。网络任务复用同一个 `DeepSeekConnection` 对象，`http.setReuse(false)` 关闭连接保活。读完响应体立即调用 `http.end()`，随后请求缓冲离开作用域，最后才执行 `deserializeJson()`。这样可避免 TLS 缓冲与解析工作区同时达到峰值。TLS 握手可按约 10–20 KB 的额外 SRAM 开销做初步估算，实际消耗随证书链和框架配置变化。

### 编译占用与实机水位

| 项目 | 记录值 | 如何解读 |
|---|---:|---|
| PlatformIO 静态 RAM | 48,488 / 327,680 B（14.8%） | 编译器报告的静态占用，不包含全部运行时分配 |
| PlatformIO Flash | 1,039,154 / 6,553,600 B（15.9%） | 分母为应用分区容量，整片 Flash 为 16 MB |
| 启动识别 PSRAM | 8,388,608 B | `ESP.getPsramSize()` |
| 连续请求前后 PSRAM 剩余 | 8,376,200 B | 本轮实测在请求完成后回到相同水位，未观察到持续泄漏 |
| TLS 请求期间内部堆历史最低余量 | 约 182 KB | `ESP.getMinFreeHeap()` 记录启动以来的最低值 |

复测时先发送一次问题完成联网预热，再连续发送同一问题。比较每轮 `[请求后]` 的 `ESP.getFreeHeap()` 和 `ESP.getFreePsram()`，观察空闲水位是否持续下降。历史最低值不会随内存释放而回升。上述记录仅覆盖本次测试负载，长时间运行及较长上下文需单独验证。

### 超时、鉴权与输入边界

| 参数 | 默认值 | 作用 |
|---|---:|---|
| `szRxBufferBytes` / `szMaxQuestionBytes` | 4096 / 2048 B | UART 接收缓冲与单行上限。按 UTF-8 字节计数，超长时丢弃整行 |
| `queueDepth` / `u32NetworkStackBytes` | 3 / 16384 B | 队列深度和 Core 1 网络任务栈大小 |
| `i32ConnectTimeoutMs` / `u16ReadTimeoutMs` | 10000 / 60000 ms | 建连与响应读取超时 |
| `szMaxPayloadBytes` / `szMaxResponseBytes` | 32 / 64 KiB | 请求与响应缓冲的独立上限 |
| `u32MaxTokens` / `fTemperature` / `bStream` | `256` / `0.7` / `false` | 回复长度、采样温度和模型输出方式 |

`DeepSeekConnection` 派生自 `WiFiClientSecure`。在 Arduino-ESP32 3.3.9 中，底层连接仍在但没有新数据时，`writeToStream` 可能持续轮询。开始读取响应体后，`available()` 有数据时刷新计时，无数据时让出调度，连续空闲 60 s 后调用 `stop()`。该阈值针对空闲间隔，完整请求的总耗时可能更长。

鉴权前对 Key 调用 `apiKey.trim()` 去除首尾空白和换行。用 `String authHeader = String("Bearer ") + apiKey;` 构造完整变量，再传给 `http.addHeader("Authorization", authHeader)`，确保 `Bearer` 后只有一个空格。

### Windows 中文路径与烧录进度条

[relative_map.py](./ESP32-Invoking-Cloud-Based-AI/scripts/relative_map.py) 由 `extra_scripts = post:scripts/relative_map.py` 自动加载，仅在 Windows 下调整构建环境。

- Xtensa `ld` 打不开含中文绝对路径的 `firmware.map` 时，脚本把 `-Wl,-Map` 改为项目相对路径，输出位置仍在对应的构建目录。
- `merge-bin` 子进程与系统首选编码保持一致。SCons 启动的 `esptool` 单独使用 `utf-8:replace`，避免 GBK 管道输出进度条字符 `\u2591` 时引发 `UnicodeEncodeError`。

## 常见问题

### 已连上 Windows 热点，为什么出现 `connect failed: -1`？

先输入 `/wifi` 看是否已取得地址。Windows 移动热点常用网关为 `192.168.137.1`。若电脑代理启用了 TUN 和 Fake-IP，热点客户端可能收到 `198.18.x.x` 虚拟地址。开发板的流量若未进入同一代理转发路径，就可能无法到达真实服务器。`-1` 本身不能确定故障原因。

1. 临时关闭 TUN，或改连普通 2.4 GHz 路由器后重试，确认问题是否跟随热点。
2. 若使用 Mihomo 默认 `blacklist` 模式，把 `api.deepseek.com` 加入现有 [DNS 的 fake-ip-filter](https://wiki.metacubex.one/config/dns/)。保留其他域名和规则，`rule` 模式需按相应语法配置。

```yaml
dns:
  fake-ip-filter-mode: blacklist
  fake-ip-filter:
    - "api.deepseek.com"
```

3. 重载代理配置并让开发板重新连接热点。若仍失败，继续检查 DNS、TCP 443 出站连通性及 TLS 证书。

### 中文提问返回 HTTP 400

先用纯文本短句重试。部分串口终端会把方向键作为以 `0x1B` 开始的 ANSI 转义序列发送。固件处理退格和换行，没有解析完整 ANSI 序列。若裸 ESC 进入 JSON 字符串，会违反 [RFC 8259 第 7 节](https://www.rfc-editor.org/rfc/rfc8259.html#section-7) 对控制字符转义的要求。使用按回车发送的终端，输入时避免方向键。仍报错时核对模型名和请求字段。

### 其他故障

| 现象 | 优先检查 |
|---|---|
| 串口无输出或乱码 | 左侧 UART 口、数据线、实际 COM 端口、`115200` 与 `ARDUINO_USB_CDC_ON_BOOT=0` |
| 提示网络任务未启动 | 复位查看占位符、队列或任务创建错误。修改本地配置后重新编译烧录 |
| PSRAM 不可用、响应超限 | 检查 N16R8V 板型与 `qio_opi`。先缩短问题或回复，再按需调整缓冲上限 |
| HTTP 401 / 402 / 429 | 分别检查 Key、账户余额和请求频率。排障时不要打印鉴权头 |
| HTTP 400 / 422 或模型不可用 | 对照官方模型列表和参数要求，检查 `cModel`、`max_tokens` 及输入控制字符 |
| 启用证书校验后握手失败 | 核对域名、可信根证书、系统时间和证书有效期。部署环境需提供可靠的时间同步 |

## 目录结构

```text
.
├── README.md
├── .gitignore                         工作区凭据、缓存及生成文件排除规则
├── Docs/
│   └── ESP32引脚图.png                板卡接口参考
└── ESP32-Invoking-Cloud-Based-AI/
    ├── platformio.ini                 板卡、依赖、构建参数与串口配置
    ├── .gitignore                     PlatformIO 本地文件排除规则
    ├── .vscode/extensions.json        编辑器扩展建议
    ├── include/
    │   ├── app_config.h               模型、超时、内存、队列与 TLS 配置
    │   ├── deepseek_client.h          消息结构与客户端接口
    │   ├── psram_json_allocator.h     JSON 分配器和有界字符缓冲
    │   ├── secrets.example.h          本地配置模板
    │   ├── wifi_manager.h             Wi-Fi 连接及状态查询接口
    │   └── README                     PlatformIO 头文件目录说明
    ├── src/
    │   ├── main.cpp                   初始化、UART 收行与 FreeRTOS 网络任务
    │   ├── deepseek_client.cpp        请求构造、HTTPS 通信与回复解析
    │   └── wifi_manager.cpp           STA 连接与重试
    ├── scripts/relative_map.py        Windows 路径与子进程编码适配
    ├── lib/README                     PlatformIO 私有库目录说明
    └── test/README                    PlatformIO 测试目录说明
```

## 扩展指南

### 多轮消息

在 `processQuestion` 中替换 `messages` 和 `request` 的定义，保留现有 `buildPayload(&request, &payload)` 调用。下例带入上一轮问答，实际应用应按会话保存并裁剪历史。

```cpp
ChatMessage messages[3];
messages[0].pRole = "user";
messages[0].pContent = "我的板卡有 8 MB PSRAM，适合存什么？";
messages[1].pRole = "assistant";
messages[1].pContent = "可以将大块 JSON 缓冲放在 PSRAM。";
messages[2].pRole = "user";
messages[2].pContent = pQuestion->cText;

const ChatRequest request
{
    messages,
    sizeof(messages) / sizeof(messages[0])
};
```

`buildPayload` 通过 `pRequest->pMessages` 和 `pRequest->szMessageCount` 遍历消息。`pRole` 与 `pContent` 是借用指针，其目标字符串须在构造请求期间有效。保存历史时复制文本，并按序列化后的字节数限制请求大小。

### 屏幕、TTS 与 ASR

当前 `printReply` 已符合 `ReplyHandler` 签名。可先在 `processQuestion` 中将原有的 `extractReply` 调用替换为下面两行，再把 `printReply` 换成自己的显示或语音分发函数。

```cpp
ReplyHandler onReply = printReply;
extractReply(&response, onReply);
```

回调中的 `pReply->pContent` 指向局部 JSON 文档，只在回调期间有效。异步 UI 或 TTS 任务应先复制文本再投递队列，并在消费完成后释放副本。ASR 可在识别完成后将 UTF-8 文本填入 `Question`，检查字节上限和结尾空字符后复用 `questionQueue`。
