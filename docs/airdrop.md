# 隔空投送 / AirDrop

[简体中文](#简体中文) · [English](#english)

## 简体中文

Z 7 II 可以把照片原文件直接发送到附近苹果设备的隔空投送，无需手机应用，也无需加入同一个 Wi‑Fi。

### 已测试的范围

一台搭配 `C 1.70` 的 Z 7 II，一台 macOS 27.3.1 的 Mac，一部 iPhone。完整发送的文件都是 JPEG 原图。除 iPhone 外，测试均由 USB 启动。

当前版本：

| 测试 | 结果 |
| --- | --- |
| 发送一张照片（10.6 MB）到 Mac 上的测试接收程序，由相机选择信道（149），ChaCha20 加密 | 两次分别用时 10.3 秒和 9.5 秒，1.0–1.1 MB/s |
| 一次发送 5 张照片（49.7 MB） | 三次分别用时 45.8 秒、49.0 秒和 53.0 秒，0.9–1.1 MB/s |
| 一次发送 16 张照片（223 MB） | 205 秒，1.1 MB/s |
| 在传输中途停止，以及在对方接受之前停止 | 共停止 12 次，其中一次是 5 张照片传到一半时。测试接收程序每次都在 0.4 秒内得知连接已结束，并在 1.1 秒内收到传输已取消的消息。在接受之前停止时，Mac 自带的隔空投送也正确识别了这条消息。 |
| 用相机菜单发送一张照片（10.6 MB）到 iPhone | 8.7 秒，1.2 MB/s |
| 用相机菜单一次发送 6 张照片（68.5 MB）到 iPhone | 60.1 秒，1.1 MB/s |
| 用相机菜单向 iPhone 发送 3 个文件，传到 52 MB 时在相机上取消 | iPhone 确认收到取消消息，并几乎立即显示传输已取消 |
| 查找 Mac 自带的隔空投送，不发送文件 | 4 次都找到，其中一次是相机刚重启之后 |

全部 16 张照片的 SHA‑256 都与卡上原图一致。由 USB 启动的测试期间，实时取景一直在运行，占用了主处理器约一半的时间。

较早的版本：

| 测试 | 结果 |
| --- | --- |
| 相机在信道 44 发送 AWDL 广播，用 ESP32‑C5 计数 | 发送 95 帧，收到 95 帧 |
| 发送到 Mac 自带的隔空投送，信道 149 | 117.8 秒。Mac 弹出接收提示，接受后系统报告传输成功。 |
| 以较高的优先级加密，发送一张照片到 Mac 上的测试接收程序 | ChaCha20 用时 7.4 秒和 7.3 秒，AES 用时 12.8 秒。但在实时取景运行时用 AES 连续加密 5 张照片，相机崩溃，因此降低了优先级。 |

尚未测试：降低优先级之后的 AES 加密、用当前版本把文件完整发送到 Mac 自带的隔空投送、iPad、在信道 44 或 6 上完成整个传输、NEF 和视频。加入隔空投送后，安卓互传、FTP 上传和浏览器相册也没有重新进行实机测试。

### 发送步骤

1. 在 Mac 上解锁屏幕，打开 Wi‑Fi 和蓝牙，将隔空投送的接收范围设为「所有人」。iPhone 和 iPad 选择「所有人（10 分钟）」。
2. 拔下相机的 USB 线。在回放中打开照片或视频，按 **i** 并选择「AirDrop」。多选时打开「设定菜单 → 手机传输 → AirDrop」，最多选择 16 个文件。发送 RAW＋JPEG 照片或多选之前，相机会询问使用 JPEG 还是 RAW（NEF）。
3. 在相机上选择接收设备，并在 60 秒内在对方设备上点「接受」。
4. 需要中止时，在相机上选择「取消」。这会结束整批文件的传输，而不只是当前的文件。

### 工作原理

1. **唤醒接收端。** Mac 只在听到发送方的蓝牙消息时才提供隔空投送服务，消息停止约 30 秒后就会关闭。相机启动尼康自带的蓝牙，在整个任务期间重复发送这条消息。其他设备无法通过它连接相机。
2. **AWDL。** 苹果设备之间使用 AWDL 通信，相机的 Wi‑Fi 芯片（CYW43455）本身不支持。尼康每次启动 Wi‑Fi 时，都会从内存把固件上传到芯片。扩展在上传前修改内存中的这份固件，上传后立即还原。修改后的芯片会把收到的 AWDL 帧交给驱动，并能发送扩展生成的帧。芯片断电后修改即失效，不写入闪存。
3. **查找接收设备。** 相机以 AWDL 设备的身份广播自己，通过 Bonjour 查找隔空投送服务，并向每台设备询问名称。
4. **发送。** 连接使用 IPv6、TCP 和 TLS 1.2。相机先请求对方同意，再把原文件打包成一个归档发送。主处理器负责读取和加密，无线处理器负责发送。相机优先提供 ChaCha20，因为它的加密速度是 AES 的三倍以上。密钥所用的随机数来自相机的蓝牙控制器，与安卓互传相同。
5. **结束。** 任务取消或失败时，相机先重置连接，再重新连接同一台设备，用隔空投送自己的错误消息告诉它传输已结束，对方因此不会一直等待剩余的文件。这通常需要约 1 秒，对方不再应答时最多 6 秒。最后，相机恢复并核对信道、芯片接收模式和驱动回调，再关闭 Wi‑Fi 和蓝牙。如果恢复失败，重启相机之前不再接受新任务。

### macOS 27.3.1 的要求

- Data Path State 字段必须包含国家代码和社交信道表。
- 如果对方没有声明 HT 能力，Mac 不会向它发送单播数据。
- Mac 只在信道 6 发送组播，包括 Bonjour 应答。因此相机在询问时要求直接应答。
- AWDL 数据头的序号中，最高四位是流量类别，其余部分由这台 Mac 的所有 Wi‑Fi 流量共用，不能用来识别重复帧。
- Mac 听到蓝牙消息后才启动隔空投送服务，因此它声明的服务常在相机查找期间发生变化。只要对方仍在范围内，相机就会保留已找到的接收设备。
- 发送方提前结束时，要在新的连接上发送 `/Error` 请求，写明 `TransferID` 和错误的 `domain`、`errorCode`、`debugDescription`。之前不需要先发送 `/Hello`。

### 对其他功能的影响

- 隔空投送有自己的线程，只在发送时运行。安卓互传的流程与原来相同，仍只发送 JPEG。
- 在主处理器上，隔空投送线程的优先级低于尼康自己的所有线程，因此加密不会抢占实时取景和菜单。实时取景运行时，发送速度会相应降低。
- 无线处理器默认不缓存扩展的代码，隔空投送因此会太慢。扩展为隔空投送、lwIP 和 BearSSL 增加了一个带缓存的地址窗口。FTP 上传、浏览器相册和 Wi‑Fi 设置不使用这个窗口，运行方式与原来相同。安卓互传与隔空投送共用 BearSSL，因此它的部分加密代码也会从这个窗口运行。
- 无线模块占用的共享内存从 1.10 MB 增加到 1.71 MB，在开机时分配。主功能镜像增大约 99 KB。

### 限制

- 相机只能在对方停留在同一信道时发送。测试用的 Mac 每 16 个时隙中只有 7 个停留在信道 149，因此速度也取决于接收设备自身的 Wi‑Fi 连接。
- 相机在 5 GHz 上以 86.7 Mb/s（802.11ac）发送，在信道 6 上以 54 Mb/s 发送。对方没有应答时，相机会逐级降低速率。
- 无法发送到设为「仅限联系人」的设备，相机没有苹果账户。
- 首次连接没有身份验证。相机显示的是对方自报的名称，之后只会发送给使用同一证书的设备。
- 相机所在地区允许时使用信道 149 或 44，否则使用信道 6。如果接收设备所在国家使用另一个 5 GHz 信道，可能找不到它。

### 文件

除另有说明外，均位于 `extensions/plugins/android_mta/`。

| 文件 | 用途 |
| --- | --- |
| `send_menu.c`、`send_photo.c`、`send_main.c`、`send_aux.c` | 菜单、读取文件和任务流程，与安卓互传共用 |
| `airdrop_job.c` | 无线处理器（ARM926）：隔空投送任务的线程 |
| `airdrop_wlan.c` | 主处理器：为一次任务启动和关闭供电、蓝牙和 Wi‑Fi |
| `airdrop_chip_r4.S`、`extensions/sdk/network/airdrop_chip.h`、`extensions/sdk/network/wireless_aux.c`、`extensions/tools/airdrop_chip.py` | 对 Wi‑Fi 芯片固件的修改，以及上传和还原的方法 |
| `airdrop_records.c` | 主处理器：加密照片，供无线处理器直接发送 |
| `airdrop_radio.c` | 无线处理器：信道、收发帧和蓝牙消息 |
| `extensions/sdk/network/wireless.c`、`extensions/sdk/module.ld` | 带缓存的地址窗口 |
| `awdl_sync.c`、`awdl_session.c`、`awdl_frame.c`、`awdl_data.c`、`awdl_link.c` | AWDL：广播、时间表和数据帧 |
| `airdrop_mdns.c`、`awdl_tcp.c`、`airdrop_tcp.c`、`airdrop_tls.c`、`airdrop_http.c`、`airdrop_plist.c`、`airdrop_wire.c` | Bonjour、TCP/IP（lwIP）、TLS（BearSSL）、HTTP、消息和归档格式 |
| `lwip_port/`、`third_party/`、`extensions/tools/airdrop_lwip.py` | lwIP 的设置、原始源码和解包 |
| `airdrop_sender.c` | 一次传输的完整流程 |
| `airdrop_usb.c`、`tools/airdrop_console.py` | 通过 USB 启动测试 |

### 通过 USB 测试

普通构建已包含隔空投送。要从电脑启动测试，构建时需加上 `--airdrop-console`。这样的版本只应连接到可信的电脑。

```sh
python3 -B extensions/build_modules.py --airdrop-console --output artifacts/airdrop/Z72APP.BIN --slave-output artifacts/airdrop/Z72SLV.BIN
python3 -B tools/z72_dev.py deploy artifacts/airdrop
python3 -B tools/z72_dev.py usb-run --task airdrop --expect PACKAGE_ID -- python3 -B tools/airdrop_console.py send
python3 -B tools/z72_dev.py restart
```

`send` 默认发送到运行命令的这台 Mac，照片为回放中显示的 JPEG，没有时使用卡上最后一张。`--photos 5` 一次发送 5 张，依次补上卡上最新的 JPEG，最多 16 张。`listen` 和 `announce` 只测试无线收发。任务在工具关闭 USB 会话后开始，任何程序打开新会话都会中止任务。请先退出「预览」「照片」「图像捕捉」等会访问相机的程序。[试用包的部署和回退](developer-mode.md)

结果中 `outcome` 为 0 表示成功，`radio_restored` 为 1 表示无线设置已全部恢复。

### 已排除的方法

- **原厂芯片固件的事件、计数器和驱动回调。** 未开启监听模式时，射频硬件直接丢弃 AWDL 帧，芯片固件也看不到。
- **仅开启监听模式。** 帧能到达驱动，但驱动把前面的接收状态当作以太网头，因无法识别而丢弃。
- **用尼康的配对模式启动蓝牙。** 连接 USB 时会被拒绝。
- **只使用 Wi‑Fi 芯片的随机数。** 它的数值与前面的数值关联过强。在 16,384 个 32 位数中，有 94 个与之前的重复，真正的随机数几乎不会重复。现在这些数值只混入蓝牙控制器的随机数中。

协议资料来自 [Owly](https://github.com/t4t5/owly/blob/main/docs/SPEC.md)、[Samara](https://github.com/TurcanS/samara/blob/main/docs/PROTOCOL.md)、[OpenDrop](https://github.com/seemoo-lab/opendrop) 和 [OWL](https://github.com/seemoo-lab/owl)，没有使用它们的代码。

## English

The Z 7II can send original files straight to AirDrop on a nearby Apple device, without a phone app or a shared Wi‑Fi network.

### What has been tested

One Z 7II with `C 1.70`, one Mac with macOS 27.3.1 and one iPhone. All files that were sent completely were original JPEGs. All tests except those with the iPhone were started over USB.

The current version:

| Test | Result |
| --- | --- |
| Send one photo (10.6 MB) to a test receiver on the Mac, channel chosen by the camera (149), encrypted with ChaCha20 | 10.3 s and 9.5 s in two runs, 1.0–1.1 MB/s |
| Send five photos at once (49.7 MB) | 45.8 s, 49.0 s and 53.0 s in three runs, 0.9–1.1 MB/s |
| Send 16 photos at once (223 MB) | 205 s, 1.1 MB/s |
| Stop in the middle of a transfer, and before the other device has accepted | 12 stops, one of them halfway through five photos. Every time, the test receiver learned within 0.4 s that the connection was over, and within 1.1 s that the transfer had been cancelled. Stopped before acceptance, the Mac’s own AirDrop understood the message too. |
| Send one photo (10.6 MB) to an iPhone from the camera’s menu | 8.7 s, 1.2 MB/s |
| Send six photos at once (68.5 MB) to an iPhone from the camera’s menu | 60.1 s, 1.1 MB/s |
| Send three files to an iPhone from the camera’s menu, and cancel on the camera after 52 MB | The iPhone confirmed the cancel message and showed almost at once that the transfer was cancelled |
| Search for the Mac’s own AirDrop without sending a file | Found in all 4 searches, one of them right after a restart of the camera |

All 16 photos had the same SHA‑256 as the originals on the card. During tests started over USB, live view keeps running and takes about half of the main processor’s time.

Earlier versions:

| Test | Result |
| --- | --- |
| Announce the camera on channel 44 and count with an ESP32‑C5 | 95 frames sent, 95 received |
| Send to the Mac’s own AirDrop, channel 149 | 117.8 s. The Mac asked for consent and, once accepted, reported a successful transfer. |
| Encrypt at a higher priority, one photo to the test receiver on the Mac | 7.4 s and 7.3 s with ChaCha20, 12.8 s with AES. With live view running, encrypting five photos with AES crashed the camera, so the priority was lowered. |

Not tested yet: AES at the lower priority, a complete transfer to a Mac’s own AirDrop with the current version, iPad, a complete transfer on channel 44 or 6, NEF and video. Android transfer, FTP upload and the browser gallery have not been tested again on a camera since AirDrop was added.

### How to send

1. On the Mac, unlock the screen, turn on Wi‑Fi and Bluetooth, and let AirDrop receive from **Everyone**. On an iPhone or iPad, choose **Everyone for 10 Minutes**.
2. Unplug the camera’s USB cable. Open a photo or movie in playback, press **i** and select **AirDrop**. To send up to 16 files, open **Setup Menu → Phone transfer → AirDrop**. For a RAW + JPEG photo, and before you select several files, the camera asks whether to use JPEG or RAW (NEF).
3. Choose the receiver on the camera, then accept on the other device within 60 seconds.
4. To stop, select **Cancel** on the camera. This ends the transfer of the whole batch, not only of the current file.

### How it works

1. **Wake the receiver.** A Mac only offers its AirDrop service while it hears a sender’s Bluetooth message, and for about 30 seconds after the last one. The camera starts Nikon’s own Bluetooth and repeats that message for the whole job. Nobody can connect to the camera through it.
2. **AWDL.** Apple devices talk to each other over AWDL, which the camera’s Wi‑Fi chip (CYW43455) does not support by itself. Nikon uploads the chip’s firmware from RAM each time Wi‑Fi starts. The extension changes that copy just before the upload and restores it right afterwards. The changed chip hands received AWDL frames to the driver and can send frames that the extension builds. The change is gone once the chip loses power. Nothing is written to flash.
3. **Find receivers.** The camera announces itself as an AWDL device, looks for AirDrop services through Bonjour and asks each device for its name.
4. **Send.** The connection uses IPv6, TCP and TLS 1.2. The camera asks for consent first, then sends the original files as one archive. The main processor reads and encrypts them, and the wireless processor sends them. The camera offers ChaCha20 first, which it encrypts more than three times as fast as AES. The random numbers for the keys come from the camera’s Bluetooth controller, as in Android transfer.
5. **Finish.** If a transfer is cancelled or fails, the camera resets the connection. It then connects to the same device once more and tells it with AirDrop’s own error message that the transfer is over, so that the other device does not keep waiting for the rest. This usually takes about a second, and at most 6 seconds if the device no longer answers. The camera then restores and checks the channel, the chip’s receive mode and the driver callback, and turns Wi‑Fi and Bluetooth off. If that fails, it refuses further jobs until it is restarted.

### What macOS 27.3.1 expects

- The Data Path State element needs a country code and a map of social channels.
- A Mac sends no unicast to a peer that does not announce HT capabilities.
- A Mac multicasts on channel 6 only, including its Bonjour replies. The camera therefore asks for a direct reply.
- In the sequence number of the AWDL data header, the top four bits are the traffic class. All Wi‑Fi traffic of that Mac shares the rest, so it cannot identify repeated frames.
- A Mac starts its AirDrop service because of the Bluetooth message, so its list of services often changes while the camera is searching. The camera keeps a receiver it has found for as long as the device is in range.
- A sender that stops early says so in a request to `/Error` on a new connection. It contains the `TransferID` and the error’s `domain`, `errorCode` and `debugDescription`. No `/Hello` is needed before it.

### Effect on other features

- AirDrop has its own thread, which only runs while it sends. Android transfer works as before and still sends JPEG files only.
- On the main processor, the AirDrop thread has a lower priority than all of Nikon’s own threads, so encryption takes no time away from live view or the menus. Transfers are slower while live view is running.
- The wireless processor does not cache the extension’s code by default, which would make AirDrop too slow. AirDrop, lwIP and BearSSL therefore run from an extra address window that is cached. FTP upload, the browser gallery and the Wi‑Fi settings do not use this window and run as before. Android transfer shares BearSSL with AirDrop, so part of its encryption code runs from this window too.
- The wireless module takes 1.71 MB of shared memory instead of 1.10 MB, allocated when the camera starts. The main feature image is about 99 KB larger.

### Limits

- The camera can only send while the receiver is on the same channel. The Mac in these tests visits channel 149 for 7 of every 16 time slots, so the speed also depends on the receiver’s own Wi‑Fi connection.
- The camera sends at 86.7 Mb/s (802.11ac) on 5 GHz and at 54 Mb/s on channel 6. It steps down to slower rates when the receiver does not answer.
- Devices set to **Contacts Only** cannot receive. The camera has no Apple account.
- The first contact is not authenticated. The camera shows the name that a device claims, then sends only to a device with the same certificate.
- The camera uses channel 149 or 44 if its region permits one of them, or else channel 6. It may not find a receiver in a country that uses the other 5 GHz channel.

### Files

In `extensions/plugins/android_mta/` unless noted.

| Files | Purpose |
| --- | --- |
| `send_menu.c`, `send_photo.c`, `send_main.c`, `send_aux.c` | Menus, reading files and running the job, shared with Android transfer |
| `airdrop_job.c` | Wireless processor (ARM926): the thread of an AirDrop job |
| `airdrop_wlan.c` | Main processor: turn power, Bluetooth and Wi‑Fi on and off for one job |
| `airdrop_chip_r4.S`, `extensions/sdk/network/airdrop_chip.h`, `extensions/sdk/network/wireless_aux.c`, `extensions/tools/airdrop_chip.py` | The changes to the Wi‑Fi chip’s firmware, and how they are uploaded and restored |
| `airdrop_records.c` | Main processor: encrypt the photos where the wireless processor sends them from |
| `airdrop_radio.c` | Wireless processor: channel, frames and the Bluetooth message |
| `extensions/sdk/network/wireless.c`, `extensions/sdk/module.ld` | The cached address window |
| `awdl_sync.c`, `awdl_session.c`, `awdl_frame.c`, `awdl_data.c`, `awdl_link.c` | AWDL: announcements, schedule and data frames |
| `airdrop_mdns.c`, `awdl_tcp.c`, `airdrop_tcp.c`, `airdrop_tls.c`, `airdrop_http.c`, `airdrop_plist.c`, `airdrop_wire.c` | Bonjour, TCP/IP (lwIP), TLS (BearSSL), HTTP, messages and the archive format |
| `lwip_port/`, `third_party/`, `extensions/tools/airdrop_lwip.py` | lwIP’s settings, its original source and how it is unpacked |
| `airdrop_sender.c` | The steps of one transfer |
| `airdrop_usb.c`, `tools/airdrop_console.py` | Tests started over USB |

### Tests over USB

Normal builds already contain AirDrop. To start tests from a computer, build with `--airdrop-console`. Connect such a build only to a computer you trust.

```sh
python3 -B extensions/build_modules.py --airdrop-console --output artifacts/airdrop/Z72APP.BIN --slave-output artifacts/airdrop/Z72SLV.BIN
python3 -B tools/z72_dev.py deploy artifacts/airdrop
python3 -B tools/z72_dev.py usb-run --task airdrop --expect PACKAGE_ID -- python3 -B tools/airdrop_console.py send
python3 -B tools/z72_dev.py restart
```

By default, `send` goes to the Mac that runs the command. It sends the JPEG shown in playback, or else the last one on the card. `--photos 5` sends five at once, adding the newest JPEGs on the card, and 16 is the maximum. `listen` and `announce` only test the radio. A job starts once the tool has closed its USB session, and stops when any program opens a new one. Quit programs that access the camera first, such as Preview, Photos or Image Capture. [Deploying and leaving a trial](developer-mode.md)

In the results, `outcome` 0 means success and `radio_restored` 1 means that every radio setting was restored.

### What does not work

- **Events, counters and driver callbacks with the original chip firmware.** Without monitor mode the radio hardware discards AWDL frames before the chip’s firmware sees them.
- **Monitor mode alone.** The frames reach the driver, but it takes the receive status in front of them for an Ethernet header and discards them.
- **Nikon’s pairing mode as a way to start Bluetooth.** The camera refuses it while a USB cable is connected.
- **Random numbers from the Wi‑Fi chip alone.** Each value depends too much on the ones before it. Of 16,384 numbers with 32 bits, 94 repeated an earlier one, which truly random numbers almost never do. They are now only mixed in with those of the Bluetooth controller.

The protocol work builds on [Owly](https://github.com/t4t5/owly/blob/main/docs/SPEC.md), [Samara](https://github.com/TurcanS/samara/blob/main/docs/PROTOCOL.md), [OpenDrop](https://github.com/seemoo-lab/opendrop) and [OWL](https://github.com/seemoo-lab/owl). None of their code is used here.
