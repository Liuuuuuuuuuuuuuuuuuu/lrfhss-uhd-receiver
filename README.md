# LR-FHSS C++ / UHD receiver

這是既有 MATLAB decoder 的 WSL2 C++20 移植版。檔案回放與 USRP B210 即時擷取共用同一條解碼路徑：

`cf32/UHD -> hop detector -> GMSK soft demod -> Header -> Payload FEC -> CRC -> dewhitening`

## 1. 在 WSL2 建置

Ubuntu 需要 CMake、C++ compiler、FFTW3f 與 UHD development package：

```bash
sudo apt update
sudo apt install -y build-essential cmake pkg-config libfftw3-dev libuhd-dev uhd-host
cd ~/lrfhss-uhd-receiver
bash scripts/build_wsl.sh
```

## 2. 先跑 MATLAB 對照樣本

```bash
./build/lrfhss_rx \
  --file /mnt/d/lrfhss_engineering/raw/g20.fh200.ch0 \
  --rate 2.5e6 --freq 923.2e6
```

正確結果應包含 Header CRC-8 `PASS (0xAF)`、Payload CRC-16 `PASS (0x5094)`，以及 32 bytes：

```text
B7 F8 00 C8 01 02 59 08 C9 23 9E 1A 32 C4 0F 2F
13 0B 2C 96 2F 2D 91 BE F1 80 87 D0 7C 32 3F 5B
```

## 3. 把 B210 接進 WSL2

WSL2 不會自動取得 USB 裝置。請在系統管理員 PowerShell 使用 Windows `usbipd`，先找出 B210 的 BUSID，再 attach 到目前 WSL：

```powershell
usbipd list
usbipd bind --busid <BUSID>
usbipd attach --wsl --busid <BUSID>
```

回到 WSL 確認：

```bash
uhd_find_devices
uhd_usrp_probe
```

若 `lsusb` 看得到 B210、但 UHD 顯示 `No UHD Devices Found`，可在 PowerShell 重新附掛已確認的 BUSID：

```powershell
usbipd detach --busid <BUSID>
usbipd attach --wsl --busid <BUSID>
```

如果 UHD 找到硬體但缺 FPGA image，可執行 `sudo uhd_images_downloader`。

本專案也支援不需 sudo 的 project-local images。若 `uhd_images/` 尚不存在：

```bash
mkdir -p uhd_images
uhd_images_downloader \
  --types 'b2xx_(b210_fpga|common_fw)_default' \
  --install-location "$PWD/uhd_images" --yes
```

`lrfhss_rx` 預設會使用目前目錄下的 `uhd_images/`；也可用 `--images <path>` 指定。

## 4. LR1121 -> B210 閉環

先以同軸線測試，LR1121 與 B210 中間必須加足夠衰減，避免發射端直接損壞接收端；也需確認所在地頻段與發射規範。兩端共用的起始設定為：

- B210 center frequency: `923.2 MHz`
- sample rate: `2.5 MS/s`
- antenna: `RX2`
- 初始 gain: `20–30 dB`（依衰減與訊號強度調整）
- LR1121: GMSK LR-FHSS、FCC grid、BW code 9；payload/CR 可變

單次擷取並保留 IQ：

```bash
./build/lrfhss_rx --uhd --device 'type=b200' --antenna RX2 \
  --channel 0 --freq 923.2e6 --rate 2.5e6 --gain 25 --duration 2 \
  --save last_capture.cf32
```

持續以兩秒視窗接收與解碼（Ctrl-C 停止）：

```bash
./build/lrfhss_rx --uhd --freq 923.2e6 --rate 2.5e6 \
  --channel 0 --gain 25 --duration 2 --repeat 0
```

不中斷 UHD 串流、動態 RF burst 組包與 autonomous payload 即時驗證：

```bash
./build/lrfhss_rx --uhd --stream --expect-autotx \
  --device 'type=b200,serial=8000304,num_recv_frames=256' \
  --channel 0 --antenna RX2 --freq 923.2e6 --rate 2.5e6 --gain 0 \
  --run-seconds 60 \
  --jsonl outputs/autotx/events.jsonl
```

UHD 在 decoder worker 執行時仍持續接收。頻譜 detector 找到 burst 後保留 60 ms 前置 guard；連續 200 ms 靜默後封包結束，再保留 60 ms 後置 guard 並只建立一個 decode job。這避免固定視窗切斷封包，也消除重複解碼。`num_recv_frames=256` 是目前 WSL2/B210 長時間試驗避免 USB receive overflow 的必要 bench 設定。

舊的固定視窗 packetizer 保留供失敗重現與回歸：

```bash
./build/lrfhss_rx --uhd --stream --expect-autotx --fixed-windows \
  --window 3.5 --step 1.5 [其他 UHD 參數]
```

B210 input 對應為 `--channel 0 --antenna RX2` 使用 RF A/RX2，`--channel 1 --antenna RX2` 使用 RF B/RX2。

### 目前雙板接線

- 板 B `/dev/ttyACM0` → fixed path0 / 30 dB → RF A/RX2 → `--channel 0`
- 板 A `/dev/ttyACM1` → fixed path1 / 20+10 dB → RF B/RX2 → `--channel 1`

單板、單包、同步 capture/TX/decode 的完整閉環命令：

```bash
# Board B -> RF A
/home/liuuu/LEO-LinkScope-dualrx/.venv/bin/python \
  scripts/closed_loop_once.py --port /dev/ttyACM0 --board B --channel 0 \
  --tx-power -9 --rx-gain 0

# Board A -> RF B
/home/liuuu/LEO-LinkScope-dualrx/.venv/bin/python \
  scripts/closed_loop_once.py --port /dev/ttyACM1 --board A --channel 1 \
  --tx-power -9 --rx-gain 0
```

腳本會先核對 board ID 與 `lrfhss_tx` capability，再 commit LR-FHSS configuration；只有在 UHD 回報開始取樣後才送一次 `TX`。預設 TX power 是 -9 dBm，經 30 dB 衰減後約 -39 dBm 到達 B210。

舊的 `--repeat` 模式仍是「擷取、解碼、再擷取」並保留作回歸測試；需要 realtime 時使用預設的 `--stream` 動態 packetizer。

## 5. 上電自主 LR1121 發射

`firmware/lr1121_autotx/` 是針對目前 LR1121DVK1TCKS + NUCLEO-L476RG pin map 的 autonomous firmware。它不等待 Serial，開機三秒後自動以 923.2 MHz、-9 dBm、BW 1574.2 kHz、CR 5/6 持續發送 32-byte 封包；包與包之間保留 500 ms 靜默供第一階段可靠性驗證。

每包包含 board ID、由 MCU UID 與 Flash boot counter 組成的 session ID、sequence、TX tick、12-byte deterministic PRBS 與 CRC32C。接收端會同時驗證 LR-FHSS CRC-16、CRC32C 及 PRBS，因此可以分辨遺失、重複、亂序與 silent corruption。

```bash
# 建立 A/B 兩份映像
bash scripts/build_autotx_firmware.sh

# 查詢、停止或重新開始已燒錄的板 B
python3 scripts/autotx_serial.py /dev/ttyACM0 --command STATUS
```

Serial 僅是診斷控制介面；拔除資料連線、重新供電後仍會自動開始。完整燒錄與安全注意事項見 `firmware/BUILD.md`。

有板端 TX counter 真值的 bounded conducted trial：

```bash
python3 scripts/run_autotx_trial.py --port /dev/ttyACM0 --board B \
  --channel 0 --seconds 60 --gain 0
```

定量長測改用板端 TX counter，不依賴推估時間：

```bash
python3 scripts/run_autotx_trial.py --port /dev/ttyACM0 --board B \
  --channel 0 --packets 10000 --gain 0
```

需要脫離目前終端長時間執行時：

```bash
bash scripts/start_qualification.sh 10000
bash scripts/qualification_status.sh
```

腳本會先 STOP、記錄 TX counter，等 UHD ready 後 START，在指定窗口結束後 STOP，最後輸出 JSONL、log 與 manifest。純上電 autonomous 行為與精確 PER 計量因此能分開驗證。

## 專案內容

GitHub/HOME 工作目錄中的 `matlab_reference/` 保留原始 MATLAB decoder，C++ 實作位於 `src/` 與 `include/`。大型 IQ capture、`build/` 與 UHD firmware images 不納入 Git；測試樣本可繼續從 `/mnt/d/lrfhss_engineering/raw/` 讀取。

## 判讀問題所在

- `no LR-FHSS-like signal`：先檢查頻率、接線/天線、gain、LR1121 是否真的發射，再降低 detector threshold。
- 找到 hops、找不到 sync：通常是 sample rate、中心頻率、IQ 格式或訊號過載。
- Header CRC PASS、Payload CRC FAIL：優先檢查 payload hop timing、漏樣/overflow 與 LR1121 的 CR/grid/BW 設定。
- CRC 都 PASS、hop sequence FAIL：多半是偵測到多個封包、capture 邊界切到封包，或 transmitter/receiver 的 hopping sequence 定義不同。
