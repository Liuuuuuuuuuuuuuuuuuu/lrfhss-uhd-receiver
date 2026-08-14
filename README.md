# LR-FHSS SDR receiver research for Direct-to-LEO IoT

這個專案研究如何以 commodity LR1121 transmitters、USRP B210 與可重現的
C++20 software-defined receiver，在單一 RF input 中逐步建立盲辨識、追蹤與恢復
多個非同步 LR-FHSS IoT uplinks 的能力。collision-aware、Doppler-aware、
resource-bounded realtime gateway 是研究目標，不是目前已完成的通用能力。

目標資料路徑是：

~~~text
asynchronous LR1121 users
    -> one RF channel / one B210 input
    -> UHD continuous complex-IQ stream
    -> blind multi-peak time-frequency detection
    -> CFO/grid/Doppler user-track discovery
    -> Header-conditioned hop association
    -> LR-FHSS GMSK/FEC/CRC decoder workers
    -> verified payloads + collision/resource/window metrics
~~~

目前已完成單一發射端 conducted／bench OTA qualification，以及一份單一 B210
input 的 A+B simultaneous retained-IQ：兩板各 10 包均完整恢復，合計 20/20。
control-assisted baseline 與 mixture-only blind discovery 均已恢復 20/20；後者
只用前 4.5 秒估計兩條匿名 CFO lattices，之後開始的 18 包形成未參與估計的
suffix gate。hop-level truth 進一步確認本錄音雖有 5 次 nominal same-grid
coincidence，實際 CFO 仍讓中心頻率至少相隔 2.595 kHz。下一個研究 gate 是以
shared candidate graph/global association 取代兩份完整 IQ，並建立 0–1 kHz CFO
separation 的受控碰撞矩陣。研究問題、貢獻邊界與投稿證據規格見
<code>RESEARCH_DIRECTION.md</code>。

目前證據分級如下：

- **已證明**：real LR1121 → B210 → software bare-PHY decode、Header/Payload
  FEC/CRC/dewhitening、單使用者 qualification、既有條件式雙使用者 trace，以及
  已記錄的 Doppler replay 座標。
- **有條件**：兩個使用者具有持續且足以建立不重疊 CFO masks 的頻率 signature
  時，本錄音可恢復 20/20。
- **尚未證明**：任意 blind multi-user gateway、equal-CFO association、
  same-carrier collision recovery、near-far PHY recovery、持續滿載 realtime、SIC、
  通用 LEO receiver 或完整 LoRaWAN gateway。

完整 receiver prior、application-truth leakage、single-max/silence/erasure/Header
acquisition 稽核見 <code>RECEIVER_ASSUMPTION_AUDIT.md</code>。

### MATLAB reference 的定位

專案起點是先前測試 LR1121 LR-FHSS 功能時保留的 IQ：最初只想觀察時域與
頻域特徵，之後才逐步完成 MATLAB decoder，再移植成 C++。MATLAB 現在只保留
為歷史 ground truth、known-vector regression 與必要時的演算法交叉檢查；它
不是 runtime dependency，也不是目前研究主軸或預期論文貢獻。新功能應直接
圍繞 blind acquisition、multi-user association、collision recovery、LEO
dynamics 與 resource-bounded realtime evidence 設計。

> **重要定位：本專案目前是 LR-FHSS 裸 PHY（bare-PHY）實驗鏈，不是完整 LoRaWAN end device 或 gateway。**
>
> LR1121 確實使用硬體內建的 LR-FHSS frame builder 產生 GMSK、跳頻、Header、FEC、whitening 與 PHY CRC。repository 同時保留與原 MATLAB 樣本一致的 legacy profile，並新增 RP002 waveform profile（CR 1/3 + 3 Headers、CR 2/3 + 2 Headers）；32-byte 內容仍是自訂驗證資料而非 LoRaWAN MAC frame。詳細邊界見「與官方 LoRaWAN LR-FHSS 的差異」。

## 系統邊界：每一層實際負責什麼

| 層級 | 本專案負責 | RadioLib / LR1121 負責 | USRP / UHD 負責 |
|---|---|---|---|
| 應用測試資料 | 建立 32-byte、不重複且可驗證的 payload；統計遺失、重複、亂序與 silent corruption | 將這 32 bytes 當成 PHY payload | 不解析內容 |
| LR-FHSS 發射 PHY | 選擇 frequency、power、BW、CR、grid 與韌體發送節奏 | 建立 Header、Header CRC、payload CRC、whitening、FEC、interleaving、fragment、hop sequence 與 GMSK RF waveform | 不參與發射 |
| RF 接收 | 選擇 B210 channel、center frequency、sample rate、gain 與 RX2 port | 不參與；LR1121 本身沒有在本專案中接收 LR-FHSS | 將 RF 下變頻並取樣，透過 UHD 交付連續複數 IQ |
| IQ 組包 | 實作頻譜 activity detector、前後 guard、silence-based packet boundary 與 decode queue | 不參與 | 持續提供 IQ，回報 overflow / timeout |
| LR-FHSS 接收 PHY | 完整 C++ 軟體解碼：hop detection、GMSK soft demod、sync、Header/Payload FEC、CRC、dewhitening、hop-sequence validation | 不參與接收解碼 | 不解析 LR-FHSS |
| 結果判定 | 同時要求 PHY CRC、hop sequence、自訂 CRC32C 與 PRBS 全部正確 | 提供發射端 TX counter 與 radio status | 提供接收 sample 與 transport health counters |

~~~mermaid
flowchart LR
    A["STM32 firmware<br/>32-byte test payload"] --> B["RadioLib 7.6.0<br/>LR_FHSS_BUILD_FRAME"]
    B --> C["LR1121<br/>GMSK + FEC + hopping + RF"]
    C --> D["30 dB conducted path"]
    D --> E["USRP B210<br/>RF to sc16"]
    E --> F["UHD<br/>fc32 continuous stream"]
    F --> G["SpectralBurstAssembler<br/>dynamic packet boundary"]
    G --> H["C++ LR-FHSS decoder"]
    H --> I["PHY CRC + hop check"]
    I --> J["32-byte app verifier<br/>CRC32C + PRBS + sequence"]
    J --> K["JSONL / PER / diagnostics"]
~~~

## 1. 目前實驗硬體與接線

### 1.1 硬體

- 兩套 Semtech LR1121DVK1TCKS + NUCLEO-L476RG。
- 一台 Ettus USRP B210，serial <code>8000304</code>。
- WSL2 Ubuntu 執行 transmitter control、UHD capture 與 C++ decoder。
- conducted 階段使用固定 RF path 與總衰減 30 dB。

目前接線固定為：

| 發射板 | Linux serial | RF path | 衰減 | B210 input | UHD 參數 |
|---|---|---|---:|---|---|
| Board B | <code>/dev/ttyACM0</code> | path0 | 30 dB | RF A / RX2 | <code>--channel 0 --antenna RX2</code> |
| Board A | <code>/dev/ttyACM1</code> | path1 | 20 + 10 dB | RF B / RX2 | <code>--channel 1 --antenna RX2</code> |

Board B 用於 autonomous profile 測試，Board A 可透過既有 bench serial protocol 做單次閉環。repository 可建立 A/B 的 legacy、random-gap 與兩種 RP002 waveform images；實驗紀錄以板端 <code>STATUS</code> 回報的 profile、sync、CR、Header count、BW code 與 build tag 為準，不能只因 image 已產生就假設板上已燒錄該版本。

### 1.2 安全與法規

conducted 測試時，LR1121 與 B210 之間必須維持足夠衰減，避免直接將發射功率灌入 B210。切換成天線前，必須另行確認所在地可用頻段、功率、占空比、天線增益與 channel plan；本專案的 <code>923.2 MHz</code> bench 設定不等於宣告通過任何地區的 LoRaWAN 或射頻法規要求。

## 2. 發射端實作

發射端主要程式是 <code>firmware/lr1121_autotx/lr1121_autotx.ino</code>。目標板為 LR1121DVK1TCKS shield 搭配 NUCLEO-L476RG，已驗證 pin map：

| LR1121 signal | NUCLEO pin |
|---|---|
| NSS | D7 |
| IRQ | D5 |
| RESET | A0 |
| BUSY | D3 |
| RF switch | DIO5 / DIO6 |

建置環境固定為 Arduino CLI 1.5.1、STM32 Arduino core 2.12.0、RadioLib 7.6.0；詳見 <code>firmware/BUILD.md</code>。

### 2.1 我們設定給 LR1121 的 PHY 參數

韌體呼叫 RadioLib 的 <code>beginLRFHSS(...)</code>；三種主要 PHY profile 如下：

| Profile | Sync word | CR | Headers | BW code / OCW | 用途 |
|---|---|---:|---:|---|---|
| <code>legacy</code> | <code>0x12AD101B</code> | 5/6 | 3 | 9 / 1574.2 kHz | MATLAB bit-exact 基準與既有長測 |
| <code>rp002-cr13</code> | <code>0x2C0F7995</code> | 1/3 | 3 | 8 / 1523.4 kHz | RP002 高冗餘 waveform 測試 |
| <code>rp002-cr23</code> | <code>0x2C0F7995</code> | 2/3 | 2 | 8 / 1523.4 kHz | RP002 較高 throughput waveform 測試 |

共同參數如下：

| 參數 | 目前值 | 來源與意義 |
|---|---:|---|
| RF center frequency | 923.2 MHz | 與原始 MATLAB IQ 樣本及 B210 center frequency 對齊 |
| TX power | -9 dBm | conducted bench 的保守發射功率 |
| Modulation | GMSK | RadioLib frame builder 固定使用 LR-FHSS GMSK |
| Gaussian shaping | BT = 1.0 | RadioLib / LR1121 LR-FHSS modulation setting |
| Raw modulation bit rate | 約 488.28 bit/s | LR1121 LR-FHSS 固定 physical modulation rate |
| Grid | FCC / wide grid | <code>narrowGrid=false</code>，間距 25.390625 kHz |
| Hop sequence ID | fixed profile：0x13A；random/RP002 profiles：每包由 0–383 選擇 | BW code 8/9 的 FCC grid 都有 384 個有效 sequences；Header 仍是 9-bit 欄位 |
| Frequency hopping | enabled | RadioLib 在 <code>LR_FHSS_BUILD_FRAME</code> 中啟用 |
| Device frequency offset | 0 | frame-builder 參數 |
| Reference clock | XTAL | 此 E655V01A board 使用 XTAL，因此 <code>tcxoVoltage=0.0</code> |

C++ decoder 使用 <code>488.28125 bit/s = 2.5 MS/s / 5120</code>，以便與原 MATLAB timing model 完全一致；更換 CR 只改變 coded-bit 總數，不改變 raw modulation bit rate。RadioLib 常數以約 488.282 bit/s 表示；兩者相差約 1.8 ppm，conducted 實測不影響 32-byte packet decoding。

### 2.2 RadioLib 與 LR1121 底層替我們完成什麼

MCU 並沒有自行逐 bit 合成 RF waveform。<code>radio.transmit(payload, 32)</code> 的關鍵路徑是：

1. RadioLib 將目前的 Header count、CR、grid、hopping flag、BW、hop sequence ID、device offset 與 32-byte payload 組成 <code>LR_FHSS_BUILD_FRAME</code> SPI command。
2. LR1121 內部 frame builder 建立 LR-FHSS PHY frame。
3. LR1121 產生 PHY Header 與 Header CRC-8。
4. LR1121 對 payload 加上 LR-FHSS CRC-16、whitening、convolutional FEC、puncturing 與 interleaving。
5. LR1121 將 coded payload 切成 hopping fragments，依 pseudo-random hopping sequence 選頻。
6. LR1121 以 GMSK / BT=1.0 發射各 Header replica 與 payload fragment。
7. RadioLib blocking transmit 等待 TX_DONE 或 timeout，再將 radio status 回傳韌體。

所以 README 中提到的 FEC、interleaving 與 PHY CRC，在「發射端」是由 LR1121 frame builder 產生；我們的 MCU 韌體負責的是參數、32-byte 內容、發送節奏、錯誤計數與控制狀態。

### 2.3 Autonomous 發送狀態機

板子不需要 USB serial data 才能工作：

1. 上電後初始化 LR1121。
2. 等待 3 秒，讓供電與 RF path 穩定。
3. 建立下一個 32-byte payload。
4. 呼叫 blocking <code>radio.transmit</code>。
5. 只有 TX 成功時才增加 <code>tx_ok</code> 與 sequence。
6. TX 結束後依 firmware profile 保留固定 500 ms，或在該 image 編譯時指定的範圍內保留均勻偽隨機 RF silence；目前 Board B 為 60–150 ms。
7. 重複 3–6。

LR-FHSS PHY / RP002 沒有為「一般獨立新 uplink」規定單一固定 packet interval；應用排程、Class A receive windows、重傳 backoff、Regional Parameters 與所在地法規是不同層次的限制。LoRaWAN 的 1–3 秒隨機 <code>RETRANSMIT_TIMEOUT</code> 適用於特定 confirmed retransmission 流程，不能誤寫成所有 LR-FHSS 新封包的固定間隔。

fixed profile 的 500 ms 與所有 random ranges 都只是 conducted receiver 實驗參數。測試先由 300–900 ms 開始，再依序推進至 250–500、220–400、180–350、150–300、120–240、90–180 與目前的 60–150 ms；packetizer end-silence 也由 200 ms 逐階降至 35 ms。每次縮短都以 TX counter、decode job 數、PHY/application checks 與 UHD health counters 判定，不能把某次成功直接外推成任意更短間隔皆可行。

韌體啟用 10 秒 independent watchdog。Serial 115200 baud 僅是可選的診斷控制面：

| 指令 | 行為 |
|---|---|
| <code>START</code> | 啟用發送，下一包立即排程 |
| <code>STOP</code> | 禁止排程新封包；不能中斷已開始的 blocking TX |
| <code>STATUS</code> | 回報 board、build、session、next sequence、TX 成功/錯誤、random-hop/gap profile、最後 hop 與 radio/config/TX code |
| <code>PING</code> | 檢查 serial control path |

Serial command 只在 transmission 之間處理；它不是空中協議，也不參與 LR-FHSS payload。

### 2.4 自訂 32-byte application payload

為了讓每個 packet 都能獨立判斷來源、遺失與內容正確性，我們沒有一直送同一串 bytes。decoder 保留版本 1 相容性；random-profile firmware 使用版本 2，把發射端選定的 hop ID 與本包之後的 gap 一併放入 32 bytes。所有多位元整數皆使用 big-endian：

| Byte offset | 長度 | 欄位 | 說明 |
|---:|---:|---|---|
| 0–1 | 2 | magic | ASCII <code>LF</code> |
| 2 | 1 | version | fixed 舊紀錄為 1；目前 random profile 為 2 |
| 3 | 1 | board ID | ASCII <code>A</code> 或 <code>B</code> |
| 4–7 | 4 | session ID | MCU UID、Flash boot counter 與 board ID 混合後的 32-bit session |
| 8–11 | 4 | sequence | 每次成功 TX 後遞增；同一 session 從 0 開始 |
| 12–15 | 4 | TX tick | 建立 payload 時的 MCU <code>millis()</code> |
| 16–17 | 2 | hop sequence | v2：本包 LR-FHSS Header 應宣告的 hop ID |
| 18–19 | 2 | gap after packet | v2：本包 TX 完成後排定的 RF silence，ms |
| 20–27 | 8 | deterministic PRBS | v2：由 board/session/sequence seed 的 xorshift32 pattern；v1 則使用 bytes 16–27 |
| 28–31 | 4 | CRC32C | 對 bytes 0–27 計算，Castagnoli reflected polynomial <code>0x82F63B78</code> |

session ID 的目的只是區分 reboot 前後的 sequence space，不是密碼學身分或防偽機制。PRBS 讓不同 bit pattern 都能被覆蓋；CRC32C 則是 PHY CRC 之外的 application-level end-to-end check。

接收成功必須同時滿足：

- LR-FHSS Header CRC-8 正確。
- LR-FHSS payload CRC-16 正確。
- 實測 hop frequencies 符合 Header 宣告的 sequence。
- v2 payload 的 hop truth 與 PHY Header hop ID 完全一致。
- application magic、version、deterministic PRBS 與 CRC32C 正確。

sequence 搭配 board ID 與 session ID，可分辨 packet loss、duplicate、out-of-order 與 reboot，避免把重複解碼誤算成新資料。

## 3. 空中 LR-FHSS frame：目前實際送了什麼

### 3.1 Generic LR-FHSS physical structure

接收器依照目前 LR1121 輸出的 frame model 解碼：

~~~text
Header replica 1
Header replica 2
Header replica 3
Payload fragment 1
...
Payload fragment 7
~~~

每個 physical Header 是 114 bits：

~~~text
2-bit preamble
+ 40 interleaved convolutional-coded Header bits
+ 32-bit sync word
+ 40 interleaved convolutional-coded Header bits
= 114 bits
~~~

Header 的 40 information bits 由 32-bit PHDR 與 8-bit CRC 組成。下表列出完整 40-bit decoded Header word；前 32 bits 是 PHDR，最後 8 bits 是 PHDR CRC：

| 位元數 | 欄位 | 本次值 |
|---:|---|---:|
| 8 | payload length | 32 |
| 3 | modulation | 0 = GMSK |
| 2 | coding rate | 0 = 5/6 |
| 1 | grid | 0 = FCC / 25.390625 kHz |
| 1 | hopping enabled | 1 |
| 4 | bandwidth code | 9 = 1574.2 kHz |
| 9 | hop sequence ID | fixed profile 為 314 / 0x13A；random profile 每包為 0–383 的有效值 |
| 2 | sync index / Header-count encoding | 2；目前 decoder 依此推得 3 replicas |
| 2 | future use | 0 |
| 8 | Header CRC-8 | 對前 32 bits 計算；目前向量為 0xAF |

Header 使用 rate-1/2 tail-biting convolutional code 與固定 interleaver。接收端會嘗試所有 16 個 tail-biting 起始 state，再以 Header CRC 與 path metric 選出最佳候選。

Payload 的 physical processing model是：

~~~text
32 application bytes
-> LR-FHSS whitening
-> append 2-byte LR-FHSS CRC-16
-> append 6 zero tail bits
-> rate-1/3 convolutional encoding
-> CR 5/6 puncturing
-> payload interleaving
-> split into fragments, up to 48 coded bits per fragment
-> prepend 2 guard/preamble bits to each fragment
-> hop and GMSK transmit
~~~

對目前 32 bytes / CR 5/6：

- FEC input：<code>(32 + 2) * 8 + 6 = 278 bits</code>。
- Rate-1/3 mother code：<code>278 * 3 = 834 bits</code>。
- CR 5/6 puncturing 後：334 coded bits。
- 每 fragment 最多 48 coded bits，因此需要 7 個 payload fragments。
- 加上 3 個 Header replicas，接收器預期共偵測 10 個 hops。
- 依實際有效 bits 計算，RF airtime 約 1.41 秒；fixed 500 ms gap 的週期約 1.9 秒，random 300–900 ms profile 實測 200 包 TX window 為 404.2 秒。

### 3.2 與官方 LoRaWAN LR-FHSS 的差異

LoRa Alliance RP002-1.0.5 定義 LR-FHSS 僅用於 uplink，標準 LoRaWAN profile 使用 488 Hz instantaneous bandwidth、102.4 ms payload fragment、233.472 ms PHY Header，並指定可互通的 sync、CR、Header repetition、regional bandwidth 與 hopping rules。

本專案不宣稱完整 LoRaWAN compliance。legacy 與新增 waveform profiles 的邊界如下：

| 項目 | Legacy profile | RP002 waveform profiles | 完整 LoRaWAN 還缺什麼 |
|---|---|---|---|
| PHY 類型 | LR1121 generic LR-FHSS frame | LR1121 frame builder 的 RP002 參數組 | 仍需 regional channel/data-rate 與 MAC integration |
| Sync word | <code>0x12AD101B</code> | <code>0x2C0F7995</code> | 已對齊 waveform |
| Payload CR / Headers | 5/6 / 3 | 1/3 / 3，或 2/3 / 2 | 已對齊 waveform |
| Hopping BW | code 9 / 1574.2 kHz | code 8 / 1523.4 kHz | 已對齊 1523 kHz OCW waveform |
| Grid | 25.390625 kHz FCC-like | 25.390625 kHz FCC-like | 必須配合實際 region |
| Hop sequence | fixed baseline 或每包隨機 0–383 | 每包隨機 0–383 並在 Header 宣告 | 已對齊每次 transmission 隨機選擇的行為 |
| 32-byte 上層內容 | 自訂 LF/version/session/sequence/PRBS/CRC32C | 同左，方便得到可觀測 ground truth | 需替換或包入合法 LoRaWAN PHYPayload/MAC/MIC |
| LoRaWAN MAC / security | 無 | 無 | 仍缺 MHDR、FHDR、FCnt、MIC、keys、join 與 network-server 流程 |
| Channel / duty rules | 固定 923.2 MHz；受控 random gaps | 同左，僅限 conducted waveform 測試 | 需選 RP002 實際定義 LR-FHSS 的 region 並符合所在地法規 |

因此更精確的描述是：

- **相同之處**：使用 LR1121 硬體提供的 LR-FHSS frame builder、GMSK、frequency hopping、redundant Headers、convolutional FEC、interleaving、whitening 與 PHY CRC。
- **新增進展**：<code>rp002-cr13</code> 與 <code>rp002-cr23</code> 已把 sync、CR、Header repetition、OCW 與 per-transmission random hop 對齊 RP002 waveform。
- **仍不同之處**：32 bytes 不是 LoRaWAN MAC frame；923.2 MHz bench center 也不是已宣告的 LR-FHSS regional data rate/channel plan。
- **目前可以驗證的事**：SDR 是否能從 raw IQ 還原此 LR1121 waveform、找出每一 hop、解出 32 bytes，並量測 packet-level correctness。
- **目前不能宣稱的事**：不能直接送進標準 LoRaWAN gateway/network server，不能宣稱 LoRaWAN certification、regional compliance、加密或網路互通。

選擇 legacy profile 的主要原因不是要另創 PHY，而是既有 MATLAB ground truth 就是 <code>0x12AD101B / CR 5/6 / BW code 9 / hop 0x13A</code>。先讓 C++ 與 MATLAB 在同一 waveform 上 bit-exact 對齊，再一次只替換 sync、CR/Header 與 BW，可以把「decoder 錯誤」與「profile 改變」分成可控制變因。2026-08-10 的兩條 20-packet conducted smoke tests 已證實兩種 RP002 waveform 都能完成 32-byte realtime 閉環。

RP002-1.0.5 的 AS923 data-rate table 將 DR8–DR11 列為 RFU，沒有定義 AS923 LR-FHSS data rate。因此本專案在 923.2 MHz 同軸路徑上的 <code>rp002-*</code> 結果應稱為「RP002 waveform-conformant conducted test」，不能稱為「AS923 LoRaWAN LR-FHSS compliance」。要做完整 regional profile，必須改到 RP002 明確配置 LR-FHSS 的 region/channel plan，並重新審查頻率、功率、duty-cycle 與 OTA 法規。

遷移清單目前進度：

1. **已完成（waveform）**：transmitter 使用 <code>0x2C0F7995</code>。
2. **已完成（waveform）**：CR 1/3 配 3 Headers、CR 2/3 配 2 Headers。
3. **部分完成**：1523.4 kHz OCW 已完成；regional channel/data-rate plan 尚未完成。
4. **已完成（bench）**：每次 transmission 隨機選有效 hop sequence。
5. **已完成**：C++ receiver 用 <code>--phy-profile legacy|rp002</code> 選 sync；CR、BW 與 Header count 由解出的 Header 驅動。
6. **未完成**：合法 LoRaWAN PHYPayload/MAC/MIC 與 security context。
7. **未完成**：相容 gateway/network-server ingress 與互通測試。

## 4. 接收端實作：從 RF 到 32 bytes

### 4.1 B210 與 UHD continuous stream

<code>src/uhd_source.cpp</code> 使用 UHD 設定：

- B210 serial <code>8000304</code>。
- Center frequency <code>923.2e6</code>。
- Sample rate <code>2.5e6 complex samples/s</code>。
- Conducted qualification gain <code>0 dB</code>。
- RF A/RX2 或 RF B/RX2 對應 UHD channel 0 或 1。
- Host format <code>fc32</code>，wire format <code>sc16</code>。
- Continuous streaming；每次 <code>recv</code> 都檢查 metadata。
- <code>num_recv_frames=512</code> 增加 WSL2 USB receive buffering；256-frame 歷史基準仍保留在 validation 紀錄。

B210 在 FPGA / driver 中完成 RF downconversion、ADC、數位下變頻與 sc16 streaming；UHD 再把 sc16 轉成 C++ <code>std::complex&lt;float&gt;</code>。本專案不從 USB packet 邊界推測 LR-FHSS packet boundary，因為 USB/UHD buffer 邊界與 RF packet 沒有語意關係。

RP002 定義的是空中 waveform，不規定 SDR ADC/sample rate；接收取樣率是實作者的選擇。本專案保留 2.5 MS/s，因為它同時滿足：

- B210 在 2.5 MS/s 實測自動選定 40 MHz master clock，<code>40 MHz / 2.5 MHz = 16</code>，是精確硬體 decimation。
- <code>2.5 MHz / 488.28125 Hz = 5120</code> raw samples/bit。
- decoder 再整數 decimate 320 倍到 7812.5 S/s，得到精確 16 samples/bit。
- 2.5 MHz complex bandwidth 可涵蓋 1523.4 kHz OCW，conducted 測試仍保有頻帶邊緣餘量。

因此更換 CR 1/3 或 2/3 不需要更換 sample rate。4 MS/s 與 5 MS/s 也各完成 20-packet smoke：UHD 分別自動選 32 MHz 與 40 MHz master clock，硬體 ratio 都是 8；它們對 LR-FHSS 也分別是精確 8192 與 10240 samples/bit。較高 rate 可增加 1523.4 kHz OCW 的濾波/Doppler edge margin，但 USB、RAM 與 FFT/decoder 負載也增加，且尚未通過長測，所以 2.5 MS/s 仍是預設。紀錄於 <code>validation/board-b-sample-rate-smoke.json</code>。

receiver 分成 producer 與 decoder worker：

- producer 必須持續呼叫 UHD <code>recv</code>，避免 decoder 計算期間停止接收。
- producer 將完整 RF burst 放入 bounded decode queue。
- worker 從 queue 取出 burst 執行 PHY decode。
- queue 預設深度 3；滿時記錄 dropped decode job，而不是阻塞 UHD receive。
- UHD overflow、timeout、received samples 與 queue drop 都列入 summary，不能只看 CRC PASS。

### 4.2 動態 IQ packetizer：如何避免切斷封包

原本的 realtime path 每 1.5 秒切一個固定 3 秒 IQ window。即使相鄰 window 重疊，window 邊界仍可能落在 packet 中間；長測曾出現 5 個非尾端 sequence gaps，全部對應 <code>packet burst is truncated</code>，同時 UHD overflow、TX error 與 application corruption 都是 0。

目前預設改用 <code>SpectralBurstAssembler</code>：

| detector 參數 | 值 | 在 2.5 MS/s 下的時間尺度 |
|---|---:|---:|
| FFT size | 32768 | 13.1072 ms |
| FFT step | 8192 | 3.2768 ms |
| window | Hann | — |
| activity score | FFT peak power / median-bin power | — |
| threshold | 35 dB（預設，可用 <code>--detector-score-db</code> 調整） | — |
| minimum frame RMS | 0（預設關閉，可用 <code>--packetizer-min-rms</code> 調整） | — |
| pre-guard | 60 ms | 150,000 samples |
| end silence | 200 ms（預設，可調） | 500,000 samples |
| post-guard | 60 ms | 150,000 samples |
| minimum burst | 500 ms | 1,250,000 samples |

每個 FFT frame 的處理如下：

1. 對 IQ 乘 Hann window。
2. FFT 後計算每個 bin 的 power。
3. 以最高 bin power 除以所有 bin power 的 median，得到窄頻 carrier 相對 noise floor 的 score。
4. score 超過 35 dB，且 frame RMS 不低於選配門檻，才視為 active LR-FHSS-like carrier；RMS 門檻為 0 時行為與原版相同。
5. 第一個 active frame 出現時，burst start 回溯 60 ms。
6. 每次 active frame 都更新 <code>last_active_end</code>。
7. 若從最後 active frame 起已連續達到設定的 end-silence 沒有 activity，封包結束；預設 200 ms。
8. 輸出到 <code>last_active_end + 60 ms</code>，建立一個 decode job。

因為 LR-FHSS packet 內的 hop transition 幾乎連續，closing threshold 可以把一整包的多個 frequencies 組在一起。它同時必須低於最短 inter-packet gap，並為 13.1072 ms FFT window 與 3.2768 ms detector step 保留餘量；否則相鄰封包會黏成同一個 decode job。60 ms guards 則吸收 FFT frame、threshold crossing 與 filter edge 的不確定性。

預設 200 ms 保留供既有 500 ms 與 gap 至少 220 ms 的測試使用。tight-gap conducted sweep 已驗證以下配對：180–350 ms gap 搭配 150 ms threshold，以及 150–300 ms gap 搭配 120 ms threshold，兩者皆為 100/100。設定方式：

~~~bash
./build/lrfhss_rx --uhd --stream --expect-autotx \
  --packetizer-end-silence 0.12 [其他 UHD 參數]
~~~

這個參數不會由 RF 自動推斷；實驗 manifest 必須記錄它，並且要和發射端最短 gap 一起解讀。完整失敗/修正對照在 <code>validation/board-b-tight-gap-sweep.json</code>。

這個 packetizer 是 activity-based，不知道 Header 或 sequence。它能處理單一發射端的明確 inter-packet silence；在雙使用者離線流程中，必須先依 CFO lattice 分離，再用非零 minimum-RMS 排除低能量 transition residue。它本身不是 blind multi-user separator，也不等同 SIC。

舊 fixed-window slicer 保留供 regression：

~~~bash
./build/lrfhss_rx --uhd --stream --expect-autotx --fixed-windows \
  --window 3.5 --step 1.5 [其他 UHD 參數]
~~~

### 4.3 Burst 內的 hop detection

<code>src/decoder.cpp</code> 對 packetizer 輸出的單一 burst 再做較完整的 hop detection：

1. 使用相同的 32768-point Hann FFT 與 8192-sample step。
2. 每 frame 找出最大 power bin，估計 carrier frequency offset。
3. 使用相鄰三個 frame 的 median 平滑 frequency。
4. score 大於 35 dB 的 frames 才保留。
5. 若 active frames 不連續，或相鄰 carrier 改變超過 10 kHz，就開啟新的 hop segment。
6. segment duration 大於 160 ms 分類成 Header；較短者分類成 payload fragment。
7. 相鄰 hops 之間的 midpoint 用來估計 demodulation time boundary。
8. 若 burst 中仍包含超過 200 ms 的 RF silence，再分成獨立 packet candidates。

若 CRC-valid Header 宣告的 total hops 少於候選數，decoder 不再直接取最前面的 payload segments。它先由 hop-sequence ID 產生理論 RF 軌跡，以 Header 頻率估 common CFO，再依預期 Header/payload 時刻、頻率誤差、segment duration 與時間單調性，選出 Header 宣告數量的 track。候選仍必須在 1.5 kHz 頻率 gate 與 75 ms payload／140 ms Header 時間 gate 內；最後仍由 payload CRC 與 1 kHz hop residual gate 決定是否通過。這個 association 不讀 application sequence、PRBS 或 CRC 正解。

目前 profile 的 Header 約 233.47 ms，payload fragment 約 102.4 ms，因此 160 ms threshold 能區分兩者。

### 4.4 GMSK soft demodulation 與 timing recovery

對每個要解調的 hop：

1. 以 hop detector 估計的 frequency offset 將 IQ complex-mix 到 0 Hz。
2. 由 2.5 MS/s anti-alias decimate 到 7812.5 samples/s。
3. 7812.5 / 488.28125 = 16 samples/bit。
4. 使用相隔四個 samples 的 complex phase difference 建立 frequency/bit soft metric：
   <code>arg(x[n+4] * conj(x[n-4])) / 8</code>。
5. 估計 metric 的 DC offset，以吸收 residual carrier frequency offset。
6. Header 搜尋全部 16 個 sampling phases與兩種 GMSK polarity。
7. Payload 依預測 fragment start，再做 ±8 個 demod samples 的 fine timing search，約 ±1.024 ms；每個 fragment 預設保留局部評分最高的 3 個候選。
8. soft values 不先硬判 0/1，而是直接送入 Viterbi metric。

這裡的 residual CFO 估計是每 hop 的局部修正。hop-sequence check 會把每個觀測 hop 與 Header 重建的理論頻率相比，並以 hop 時間擬合「共同 frequency offset + 線性 Doppler rate」兩個 nuisance parameters，再對 detrended residual 套用 1 kHz 門檻。它可以避免合法線性 Doppler 被誤判為 hop-sequence failure，但不是完整軌道 tracker：單一 Header/fragment 內仍以固定頻率 demod，且尚未加入二次 Doppler、clock drift 分離或跨 packet trajectory tracking。

<code>--save-first-valid path.cf32</code> 可從 realtime stream 保留第一個通過 PHY 與 application validation 的完整 spectral burst。<code>scripts/apply_iq_impairment.py</code> 再以可重現 seed 對 cf32 注入 CFO、線性 Doppler、Doppler acceleration、amplitude 與 complex-sample AWGN；每個輸出旁都寫入參數、phase model 與 input/output SHA-256。這讓 CR、Doppler 與 SNR sweep 能重播同一份 IQ，避免每個條件使用不同 RF realization。

### 4.5 Sync、Header 解碼與 CRC-8

Header decoder 在 demodulated soft stream 中搜尋 <code>0x12AD101B</code>：

- 允許最多 4 / 32 sync bit errors。
- normalized correlation 至少 0.35。
- 由 sync physical position 回推 114-bit Header 起點。
- 擷取 sync 前後各 40 個 convolutional-coded bits。
- 使用固定 Header deinterleaver 還原 80 coded bits。
- 對 16-state、rate-1/2 tail-biting trellis 嘗試全部起始/結束 state。
- 優先選擇 CRC-8 PASS 的候選，再比較 Viterbi cost、sync mismatch 與 correlation。

Header CRC-8 的實作參數為：

- initial value <code>0xFF</code>。
- MSB-first polynomial <code>0x2F</code>。
- 對 32-bit PHDR 計算。

CRC PASS 後才解析 payload length、CR、grid、hopping、BW、hop sequence 與 Header count，並計算應有的 payload fragments / total hops。若偵測到的 hops 少於 Header 宣告值，直接判定 <code>packet burst is truncated</code>，不以部分 payload 冒充成功；若候選較多，則使用上一節的 Header-guided track association 選取，不把 surplus hops 直接塞入 payload 次序。

### 4.6 Payload fragments 到 FEC bitstream

Header 解出後，decoder 用最後一個 Header replica 的 sync 再精修時間，並預測第一個 payload fragment 緊接在最後 Header 之後。

每個 payload hop：

1. 依該 hop 的 frequency downconvert 與 decimate。
2. 在預測時間附近搜尋最佳 timing。
3. 取出 50 個 soft bits。
4. 檢查前兩個 guard/preamble soft bits及 cluster quality。
5. 丟棄 2 個 guard bits。
6. 從該 fragment 取最多 48 個 coded payload soft bits。
7. 最後 fragment 只取 Header 所推導的剩餘 bit 數。
8. 依空中順序串接所有 fragments。

局部 timing 評分結合 soft-bit cluster separation、guard-bit polarity 與偏離預測起點的幅度。正常路徑先取每個 fragment 的最高分 timing，組成一條完整 bitstream。若這條主要路徑的 payload CRC-16 失敗，decoder 才啟用有界的 CRC-aided list recovery：一次只將一個 fragment 換成第二或第三名 timing，重新做完整 deinterleave、depuncture 與 Viterbi，最多檢查 <code>1 + 7 * (3 - 1) = 15</code> 條完整路徑。備選路徑必須同時通過 PHY CRC-16 與六個 zero tail bits；若不只一條通過，選 Viterbi cost 最低者。

這個選擇不讀取預期 sequence、PRBS、application CRC32C 或其他已知明文，因此不是用測試答案倒推 PHY bytes。stream JSONL 會記錄是否使用 recovery、嘗試候選數、被替換的 fragment、timing delta 與 primary CRC；summary 另外統計 recovery 次數。若設定 <code>--failure-dir</code>，通過 application validation 的 recovered IQ 也會以 <code>timing-recovered_*.cf32</code> 保留，供後續 primary/list A/B replay。<code>--payload-timing-list-size 1</code> 可關閉 fallback，重現 primary-only 結果；預設值為 3。

CRC-aided selection 必須和一般單一路徑 CRC 檢查分開報告。若把額外 14 條路徑粗略視為互相獨立的隨機錯誤，僅以 16-bit CRC 計算的 union upper estimate 為 <code>14 / 65536 ≈ 2.14e-4</code>；這不是正式的獨立性證明。實際實驗還要求 convolutional tail、hop sequence，以及 recovery 後獨立的 application CRC32C/PRBS，但投稿時仍應公開 list size 與 recovery count，不能把 CRC-aided packet 無註記地當成 primary decode。

接著反轉 transmitter processing：

~~~text
physical fragment order
-> payload deinterleave
-> depuncture to rate-1/3 mother code
-> 64-state soft Viterbi
-> require trellis final state 0
-> verify six zero tail bits
-> recover whitened payload + 2-byte LR-FHSS CRC
~~~

Payload convolutional mother code是 rate 1/3、constraint length 7，generator masks 為 <code>0x6D</code>、<code>0x4F</code>、<code>0x57</code>。CR 5/6 透過固定 puncture mask 從 834 mother-code bits 保留 334 bits；被 puncture 的位置在 Viterbi 中標為 unknown，不當作數值 0。

### 4.7 LR-FHSS payload CRC、dewhitening 與 32 bytes

Viterbi 輸出的前 34 bytes 由 32-byte whitened payload 與 2-byte PHY CRC 組成。

CRC-16 實作：

- initial value <code>0xFFFF</code>。
- MSB-first polynomial <code>0x755B</code>。
- 對 32-byte whitened payload 計算。
- 收到的 CRC 以 high byte、low byte 組成 16-bit value。

主要或有界備選路徑通過上述 PHY checks 後，才對 32 payload bytes 做 LR-FHSS dewhitening。現有 MATLAB/C++ reference 的逆運算為：

1. 每個 whitened byte 先交換 high/low nibble。
2. XOR 8-bit LFSR，初值 <code>0xFF</code>。
3. LFSR feedback 由 bits 7、5、4、3 XOR 產生。

到這一步輸出的才是 MCU 原先交給 <code>radio.transmit</code> 的 32 application bytes。

### 4.8 Hop sequence regeneration

只靠 CRC PASS 還不足以證明 hops 被正確歸到同一 packet。decoder 會從 Header 的 BW、grid、Header count 與 9-bit sequence ID 重建 theoretical hopping frequencies：

1. 依 BW code 與 grid 決定 <code>Ngrid</code>。
2. 依 sequence ID 選擇 LFSR polynomial 與 seed。
3. 套用 Header count 對應的 initial skip。
4. 產生每個 Header/payload hop 的理論 frequency。
5. 將觀測 frequency 減去理論 frequency。
6. 以所有差值的 median 當成 transmitter/receiver common CFO。
7. 移除 common CFO 後，檢查每 hop residual。
8. 最大 absolute residual 必須小於等於 1 kHz。

目前 <code>BW code 9 / FCC grid / sequence 0x13A / 3 Headers</code> 對應 <code>Ngrid=62</code>、polynomial <code>0x36</code>、seed <code>0x3A</code> 與 initial skip 1。

### 4.9 Application verifier 與統計

stream mode 在 PHY 成功後解析自訂 payload，使用 <code>(board ID, session ID, sequence)</code> 作唯一鍵：

- 第一次看到 sequence：unique packet。
- 同一 key 再次出現：duplicate。
- observed minimum 到 maximum 之間沒有出現的 sequence：missing inside range。
- magic/version/PRBS/CRC32C 任一錯誤：application failure。
- decoder exception：decode failure，可選擇保存該 burst 的 cf32。
- Header/Payload/hop validation 沒通過：PHY rejected；JSONL 記錄三個 validation flags、收發 CRC 與 hop residual，bounded trial 並保存該 burst 的 cf32 供離線重播。
- decode queue 滿：dropped decode job。
- UHD metadata overflow/timeout：transport failure signal。

packet-counted qualification 另外在 trial 前後讀 Board B 的 <code>tx_ok</code>，以：

~~~text
transmitted = after.tx_ok - before.tx_ok
lost = transmitted - received_unique
PER = lost / transmitted
~~~

這比用測試秒數除以推估週期更嚴謹，也不會把板子尚未完成或 STOP 邊界的封包算錯。

### 4.10 雙使用者 retained-IQ 離線路徑

目前完成的多對一方法是 control-assisted offline replay，不在 UHD producer thread 內執行：

~~~text
A-only / B-only controls
-> 估計各板相對 RP002 grid 的 common CFO
-> 對 A+B IQ 做兩遍 STFT 時頻活動分析
-> 依 25.390625 kHz 重複格點、CFO offset 與 persistence 重建 A/B derived IQ
-> spectral score + minimum frame RMS 各自 packetize
-> CRC-valid Header 解出 hop ID / Header count / payload fragment count
-> Header-guided time-frequency track association
-> 原有 GMSK / FEC / CRC-16 / hop residual / application CRC32C 全驗證
~~~

本次資料集先保留上述 fixed-control baseline。後續 blind gate 不使用預設的
CFO offset，而只從 simultaneous mixture 的前 4.5 秒估計格點 residual：

~~~bash
python3 scripts/discover_cfo_lattices.py \
  outputs/ota/dual-cr13-iq/dual-ab-20260810T064943Z.cf32 \
  --train-duration-sec 4.5 \
  --output outputs/ota/dual-cr13-iq/blind-cfo-prefix4p5s.json

python3 scripts/separate_cfo_lattices.py \
  outputs/ota/dual-cr13-iq/dual-ab-20260810T064943Z.cf32 \
  --output-a outputs/offline-multiuser/blind-prefix4p5s-track0.cf32 \
  --output-b outputs/offline-multiuser/blind-prefix4p5s-track1.cf32 \
  --discovery-json outputs/ota/dual-cr13-iq/blind-cfo-prefix4p5s.json \
  --activation-db 6 --mask-half-width-hz 500 --min-active-frames 15

./build/lrfhss_rx \
  --file outputs/offline-multiuser/blind-prefix4p5s-track0.cf32 --stream \
  --rate 2.5e6 --freq 923.2e6 --phy-profile rp002 --expect-autotx \
  --packetizer-end-silence 0.2 --packetizer-min-rms 0.001 \
  --jsonl outputs/offline-multiuser/blind-prefix4p5s-track0.jsonl
~~~

對 track1 使用相同 receiver 參數。discovery 得到 -2258.30 Hz 與
+381.47 Hz；兩條軌跡在分離時只以 offset 排序，直到解碼後才由獨立的 32-byte
內容驗證辨認為 A 與 B。前 4.5 秒包含兩板各自的 sequence 0；此後開始的
A1–A9、B1–B9 共 18 包為嚴格 suffix，18/18 全部通過，總結果為 20/20。
source IQ 永遠以 read-only memmap 開啟；derived IQ、JSONL 與嘗試失敗檔留在
ignored outputs，Git 只保存 source、方法、SHA-256 與 compact validation
manifest。

### 4.11 Hop-level collision truth

「兩包時間重疊」不等於兩個 GMSK hop 真正在相同窄頻載波碰撞。receiver 因此
在 validated packet JSONL 中輸出每個 hop 的理論／觀測時間、hop-sequence
nominal RF、觀測 RF，以及由每包 CFO + linear Doppler fit 得到的 modeled RF。
RF 值使用 15 位有效數字；一般 iostream 的 6 位預設會在 923 MHz 把數值量化
到約 1 kHz，不能用於這項判定。

~~~bash
python3 scripts/analyze_hop_collisions.py \
  outputs/offline-multiuser/blind-prefix4p5s-track0-hops.jsonl \
  outputs/offline-multiuser/blind-prefix4p5s-track1-hops.jsonl \
  --output outputs/offline-multiuser/dual-ab-hop-collision-analysis.json
~~~

本 recording 有 16 組 active-packet overlap、344 組 hop-time overlap，合計
20.7684092 秒。當忽略板端 CFO/Doppler 時，有 5 組 payload/payload hop 使用
完全相同的 nominal center，合計 0.320052 秒；但加入兩板實測 nuisance terms
後，最近的一組仍相差 2594.59 Hz。以明確列出的 488.28125 Hz 與 1 kHz
center-separation analysis coordinates 判定時，兩者皆為 0 events／0 秒。

因此 20/20 證明本資料上的 blind two-user discovery/recovery，不證明
same-narrowband-carrier collision recovery。完整 event table 留在 ignored output，
精簡結果與限制在
<code>validation/dual-ab-hop-collision-truth.json</code>。下一步須使用真實 isolated
waveform 建立 CFO separation 0–1 kHz × time overlap × near-far 的條件式矩陣。

## 5. Realtime 的精確含義

本專案的 realtime 是「不中斷接收的 streaming、packet-level near realtime」，不是逐 sample 立即輸出 bytes：

- UHD 從開始到結束保持 continuous streaming。
- decoder 工作時，另一條執行路徑仍持續收 IQ。
- 必須等完整約 1.41 秒 packet 結束。
- packetizer 還需確認設定的 silence；一般預設為 200 ms，目前 A3 profile 經驗證使用 35 ms。
- 之後才執行 FFT、demod、FEC 與驗證。
- 因此最小結構性 latency 約為 packet airtime + configured end-silence + decode time。

這對 LEO uplink 的意義是：發射排程可以接近連續，但接收端完整 packet confirmation 天生落後一個 packet。若未來要做 closed-loop rate adaptation 或 ARQ，必須把 propagation delay、packet airtime、decode latency 與短 pass window 一起納入，而不能假設 instant ACK。

## 6. 建置與執行

### 6.1 WSL2 dependency 與 C++ build

~~~bash
sudo apt update
sudo apt install -y build-essential cmake pkg-config libfftw3-dev libuhd-dev uhd-host

cd ~/lrfhss-uhd-receiver
bash scripts/build_wsl.sh
ctest --test-dir build --output-on-failure
~~~

### 6.2 先用 MATLAB ground-truth IQ 回歸

~~~bash
./build/lrfhss_rx \
  --file /mnt/d/lrfhss_engineering/raw/g20.fh200.ch0 \
  --rate 2.5e6 --freq 923.2e6
~~~

預期：

- 10 hops。
- Header CRC-8 <code>0xAF</code> PASS。
- Payload CRC-16 <code>0x5094</code> PASS。
- Hop sequence PASS。
- 32 bytes：

~~~text
B7 F8 00 C8 01 02 59 08 C9 23 9E 1A 32 C4 0F 2F
13 0B 2C 96 2F 2D 91 BE F1 80 87 D0 7C 32 3F 5B
~~~

<code>matlab_reference/</code> 保留原始演算法與相同 test vector，方便逐階段比較。

若本機仍保留 2026-08-09 A3 長測的兩份 reject IQ，可用同一個目前 binary 做 primary-only / CRC-aided A/B replay：

~~~bash
bash scripts/replay_crc_aided_failures.sh
~~~

script 先以 <code>--payload-timing-list-size 1</code> 確認兩份 capture 仍分別得到原本的 CRC FAIL 與錯誤 bytes，再以預設 list size 3 要求 CRC、tail 與完整 32 bytes 全部符合紀錄。大型 IQ 不納入 Git；其 SHA-256 與原始位置記錄於 <code>validation/board-b-a3-qualification-10000.json</code>。

### 6.3 將 B210 attach 到 WSL2

在系統管理員 PowerShell：

~~~powershell
usbipd list
usbipd bind --busid <BUSID>
usbipd attach --wsl --busid <BUSID>
~~~

在 WSL：

~~~bash
uhd_find_devices
uhd_usrp_probe
~~~

若缺少 FPGA image：

~~~bash
mkdir -p uhd_images
uhd_images_downloader \
  --types 'b2xx_(b210_fpga|common_fw)_default' \
  --install-location "$PWD/uhd_images" --yes
~~~

### 6.4 單次 capture / decode

~~~bash
./build/lrfhss_rx --uhd \
  --device 'type=b200,serial=8000304' \
  --images "$PWD/uhd_images" \
  --channel 0 --antenna RX2 \
  --freq 923.2e6 --rate 2.5e6 --gain 0 \
  --duration 2 --repeat 1 --save last_capture.cf32
~~~

### 6.5 Continuous realtime decode

~~~bash
./build/lrfhss_rx --uhd --stream --expect-autotx \
  --device 'type=b200,serial=8000304,num_recv_frames=512' \
  --images "$PWD/uhd_images" \
  --channel 0 --antenna RX2 \
  --freq 923.2e6 --rate 2.5e6 --gain 0 \
  --run-seconds 60 \
  --jsonl outputs/autotx/events.jsonl \
  --failure-dir outputs/autotx/failed_iq
~~~

<code>--run-seconds 0</code> 或省略可持續到 Ctrl-C / SIGTERM。

### 6.6 Autonomous firmware

~~~bash
# 建立 A/B images
bash scripts/build_autotx_firmware.sh

# 依 firmware/BUILD.md 驗證 ST-Link identity 後燒錄
bash scripts/flash_autotx_firmware.sh B

# 查詢目前 Board B
python3 scripts/autotx_serial.py /dev/ttyACM0 --command STATUS
~~~

Board B 只接電源、不連 serial data 也會在上電 3 秒後自行發送；serial 是 diagnostics，不是必要資料來源。

### 6.7 Bounded qualification

~~~bash
python3 scripts/run_autotx_trial.py \
  --port /dev/ttyACM0 --board B --channel 0 \
  --packets 10000 --gain 0 \
  --packetizer-end-silence-ms 200 \
  --num-recv-frames 512
~~~

需要脫離目前 terminal：

~~~bash
# 第二個參數是 packetizer end-silence，單位 ms
bash scripts/start_qualification.sh 10000 200
bash scripts/qualification_status.sh
~~~

trial controller 的時序是：

1. STOP board。
2. 讀取 before TX counter。
3. 啟動 UHD receiver。
4. 等待 receiver 回報 locked settings。
5. 保留 lead time 後 START。
6. 以板端 <code>tx_ok</code> 輪詢到指定 packet count。
7. 在 inter-packet gap 送 STOP。
8. 讀取 after counter。
9. 保留 tail time，讓最後 packet decode 完成。
10. SIGINT receiver，使其 flush queue 與寫出 summary/manifest。
11. 比對 transmitted 與 received unique。

trial manifest v2 會在啟動前固定記錄 receiver Git commit、工作目錄 dirty flag、實際執行 binary 的 SHA-256 與完整 command；Board STATUS 也保留 firmware build tag。dirty flag 不會自動判定失敗，但 publication-quality run 應使用乾淨 commit，避免 source revision 與 executable 無法對應。

## 7. 已完成的驗證

詳細紀錄在 <code>VALIDATION.md</code> 與 <code>validation/</code>。
後續的 conducted、Doppler、OTA 與 multi-user promotion gates 定義在
<code>EXPERIMENT_PLAN.md</code>。

目前重要結果：

- MATLAB reference IQ 可在 C++ 解出相同 Header、CRC、hop sequence 與 32 bytes。
- Board A、Board B 均完成過單次 conducted LR1121 -> B210 -> C++ decode。
- Board B autonomous 60 秒與 105-packet soak 驗證過 sequence / CRC32C / PRBS。
- fixed-window 長測暴露 packet boundary truncation，確認不是 UHD overflow 或板端 TX error。
- dynamic spectral packetizer 150-packet phase-coverage regression：150 TX、150 decode attempts、150 unique、0 loss、0 duplicate、0 decode failure、0 application corruption、0 UHD overflow、0 queue drop。
- Board B 10,000-packet conducted qualification：10,000 TX、10,000 decode attempts、9,998 unique valid、2 PHY rejects、PER 0.02%；TX error、UHD overflow/timeout、queue drop、duplicate 與 application corruption 均為 0。缺號為 1973、6715；完整證據與可追溯限制記錄於 <code>validation/board-b-qualification-10000.json</code>。
- Board B random-hop/random-gap regression：200 TX、200 decode attempts、200 unique valid、0 loss；涵蓋 161 個 hop IDs（觀測 5–382）與 304–898 ms gaps，payload/Header hop mismatch、PHY reject、TX/UHD/queue/application error 全為 0。紀錄於 <code>validation/board-b-random-hop-gap-200.json</code>。
- tight random-gap packetizer sweep：200 ms threshold 在 250–500 與 220–400 ms gap 均為 100/100；降到 180–350 ms 時因 burst 合併僅 72/100。只把 receiver threshold 改成 150 ms 後恢復 100/100，進一步以 120 ms threshold 接收 150–300 ms gap 亦為 100/100（實測最短 153 ms）。所有成功組合均為 0 PHY reject、0 UHD/queue/application error；紀錄於 <code>validation/board-b-tight-gap-sweep.json</code>。
- low-gap promotion：120–240/90 ms、90–180/60 ms、60–150/35 ms 三個短 gate 均為 200/200。A3 第一個 1,000 包長測因兩次 UHD overflow 集中遺失 5 包；同條件 256-frame replicate 與 512-frame A/B 均為 1000/1000、全錯誤計數為 0。負面結果、失敗 IQ 分類與吞吐比較完整保留於 <code>validation/board-b-low-gap-campaign.json</code>；後續長測預設 512 receive frames。
- A3 10,000 包 qualification：10,000 TX、10,000 decode jobs、9,998 primary valid、2 payload-CRC rejects，as-run PER 0.02%；TX/UHD/queue/application errors 全為 0，384 個合法 hop IDs 全部被覆蓋。兩份 reject IQ 均保留，定位為單一 payload fragment 的局部 timing 誤選；有界 CRC-aided list decoder 離線精確恢復 2/2。原始線上結果仍報告為 9,998/10,000，不以離線結果回填；完整 hashes、byte 差異與方法限制在 <code>validation/board-b-a3-qualification-10000.json</code>。
- 修正後 A3 live regression：1,000 TX / 1,000 unique valid，所有 system/application error 為 0；其中 sequence 13798 在線上實際啟用 CRC-aided timing recovery（fragment 3，+8 → 0），之後通過 PHY CRC、hop check 與獨立 CRC32C/PRBS。0/1,000 的 exact one-sided 95% upper bound 為 0.2991%，因此記為「未觀測到 loss」，不宣稱真實 PER 等於 0。
- manifest v2 provenance smoke：一輪 100/100 正確標出刻意存在的 dirty tree，修正 ignore 規則後另一輪 20/20 正確標為 clean，兩者都記錄 commit、binary SHA、firmware build、完整 command 與 list size；它們只驗證證據管線，不併入主要 PER。
- RP002 waveform smoke（2026-08-10）：CR 2/3 + 2 Headers 與 CR 1/3 + 3 Headers 各完成 20 TX / 20 unique realtime decode；兩輪均為 0 PHY reject、0 application error、0 UHD overflow/timeout、0 queue drop、0 CRC-aided recovery，並驗證 <code>0x2C0F7995</code>、BW code 8、Ngrid 60 與 per-packet random hop。紀錄於 <code>validation/board-b-rp002-waveform-smoke.json</code>；這是 923.2 MHz conducted waveform test，不是 AS923 regional compliance。
- RP002 clean qualification：由乾淨 commit <code>891f3e3</code> 重建後，CR 2/3 與 CR 1/3 各通過 100/100，兩輪所有 PHY/system/application 錯誤計數均為 0。CR 2/3 的 100-packet TX window 為 199.914 秒、gross goodput 124.313 bit/s；CR 1/3 為 308.262 秒、81.456 bit/s。高 SNR 下尚未量出 coding-gain 差異，但已量出 1.542 倍 TX-window 成本；紀錄於 <code>validation/board-b-rp002-waveform-qualification-100.json</code>。
- 首次 official-waveform Doppler replay：CR 1/3 baseline 與注入 +20 kHz CFO、200/500/1000 Hz/s 的版本均通過 Header/Payload/application/hop validation；linear fit 分別估得 206.9、501.9、997.7 Hz/s，detrended maximum residual 皆小於 68 Hz。2000 Hz/s 在 Header CRC 階段失敗，顯示目前 intra-hop fixed-frequency demod 的邊界；完整紀錄於 <code>validation/board-b-rp002-doppler-replay.json</code>。
- AWGN acquisition exploration：預設 35 dB detector 在 −5/−6 dB replay 座標間先失效；降低 threshold 可把共同通過點推到 30 dB/−10 dB、25 dB/−15 dB。15 dB threshold、−20 dB 時 CR 1/3 完整 PASS，CR 2/3 則在 Header/hop PASS 後 payload CRC FAIL；這只是單 packet/seed 的假說生成結果，不是 coding gain 或 sensitivity 數字。紀錄於 <code>validation/board-b-rp002-awgn-exploration.json</code>。
- Multi-seed AWGN replay：固定各 profile 的一包成功 IQ、使用獨立 noise seeds，在 −18/−19/−20/−21/−22 dB replay 座標分別得到 CR 1/3 的 10/10、20/20、30/30、16/20、3/10，以及 CR 2/3 的 10/10、17/20、4/30、0/20、0/10。−20 dB 的 26 個 CR 2/3 failures 全部是 payload CRC，顯示 acquisition 移開後可觀測 FEC 差異；但固定 waveform、不同 baseline 且非 Eb/N0，因此仍不宣稱 coding gain 或獨立封包 PER。紀錄於 <code>validation/board-b-rp002-awgn-seed-sweep.json</code>。
- B210 rate smoke：2.5 MS/s / 40 MHz master clock 已有 CR 2/3 100/100；4 MS/s / 32 MHz 與 5 MS/s / 40 MHz 各完成乾淨版本 20/20，均無 UHD/queue/PHY/application error。三者均為硬體整數 decimation，且對 LR-FHSS 分別是 5120/8192/10240 samples/bit；4/5 MS/s 尚未長測，不取代 2.5 MS/s 預設。紀錄於 <code>validation/board-b-sample-rate-smoke.json</code>。
- Board A 首次天線路徑 promotion：排除一輪因 Board B USB reset 自動重啟造成的雙通道污染後，RF B/RX2、channel 1、B210 gain 20 dB 依序通過 20/20 與 100/100；100 包序號 45–144 完整，0 PHY reject、0 application error、0 UHD overflow/timeout、0 queue drop，涵蓋 89 個 hop IDs。TX power 仍為 -9 dBm；20 dB 是接收增益。紀錄於 <code>validation/board-a-ota-rp002-cr23.json</code>，目前只宣告單發射端 bench OTA gate，不宣告 range、sensitivity、法規或 AS923 compliance。
- 首次 A/B 同時發送、單一 RF input IQ retention：A、B 各用 RP002 CR 1/3 + 3 Headers 發送 10 包，兩個 START command 相差 63.467 us，板端各自確認 10 TX / 0 error；RF A/RX2 以 0 dB gain、2.5 MS/s 完整保留 48 秒／120M complex samples／960 MB IQ。三點為邊長 15 cm 正三角形。大型 IQ 留在 WSL，不進 Git；hash、session、sequence 與 noise-only pretrial 記於 <code>validation/dual-ab-ota-cr13-iq-10.json</code>。此階段只宣告資料完整保留，尚未宣告 multi-user decode rate。
- 相同幾何 individual controls：保持三點位置與所有 RX/PHY 設定不變，另錄 A-only、B-only 各 10 包／48 秒／960 MB；兩輪皆由另一塊板 before/after counter 證明 0 TX。加上 noise-only 與 A+B simultaneous，形成四條件 IQ matrix。隨機 hop/gap 與 sequence 不可能 bitwise 重現，因此 individual IQ 用於 CFO／通道／身分模板，不可直接從 mixture 做 sample-wise subtraction。完整 inventory 在 <code>validation/ab-ota-cr13-iq-dataset-matrix.json</code>。
- A/B simultaneous offline decode：以 individual controls 估計兩板相差約 2.63 kHz 的 CFO lattice，經 500 Hz half-width、15-frame persistence 的兩通道 STFT 分離，再用 CRC-valid Header 所定義的時間／頻率軌跡做 hop association；packetizer 額外使用 0.001 frame-RMS gate。單一 RF A/RX2 的 48 秒 mixture 最終恢復 A 0–9 與 B 0–9 共 20/20，0 missing／PHY reject／application failure。共有 16 組跨使用者 packet overlap、合計 22.1313 秒，A0/B0 完整重疊 2.63003 秒仍雙方全驗證通過。這是 control-assisted offline 結果，尚非 blind/realtime multi-user receiver；完整 hashes 與限制在 <code>validation/dual-ab-ota-cr13-offline-decode.json</code>。
- Mixture-only blind prefix/hold-out gate：只讀 A+B source 的 0–4.5 秒，以多峰 STFT 觀測對 25.390625 kHz grid 取 residual，盲估出 -2258.30 與 +381.47 Hz 兩條匿名 lattice；不讀 isolated controls、board count/identity、session/sequence、payload 或 decoder truth。凍結估值後，邊界後才開始的 A1–A9、B1–B9 共 18 包通過 18/18，完整 trace 為 20/20，0 PHY/application/decode failure。這只提升本 recording 的 blind discovery，不代表跨錄音 generalization 或 realtime；完整 leakage boundary 與 hashes 在 <code>validation/dual-ab-blind-prefix-holdout.json</code>。
- Hop-level collision truth：20 包共形成 16 組 active-packet overlap、344 組 hop-time overlap／20.7684092 秒。當不加入 CFO/Doppler 時有 5 組 payload hop nominal center 完全相同（0.320052 秒），但 modeled RF 最近仍差 2594.59 Hz；488.28125 Hz 與 1 kHz 門檻均為 0 events。因此現有 20/20 不宣稱 same-carrier collision recovery；紀錄於 <code>validation/dual-ab-hop-collision-truth.json</code>。

Unit tests 覆蓋：

- CRC-16 / dewhitening known vector。
- application CRC32C standard check vector。
- autonomous payload round-trip 與 corruption rejection。
- non-aligned chunk boundaries 的 spectral burst assembly。
- aggregate activity 不產生 semantic packet boundary 的 regression。
- single-max 與 multi-peak simultaneous/near-far candidate regression。
- 135 點 CFO × near-far × overlap mixture harness regression。
- Header CRC-8 vector。
- CR 5/6、2/3、1/3 puncture sizing。
- payload interleaver permutation。

## 8. Repository 導覽

| 路徑 | 內容 |
|---|---|
| <code>firmware/lr1121_autotx/</code> | Board A/B autonomous transmitter source |
| <code>firmware/BUILD.md</code> | build、flash identity 與 RF 安全流程 |
| <code>src/uhd_source.cpp</code> | B210/UHD capture 與 continuous stream |
| <code>src/burst_assembler.cpp</code> | 動態 spectral activity packetizer |
| <code>src/decoder.cpp</code> | 完整 LR-FHSS C++ PHY decoder |
| <code>src/autotx_payload.cpp</code> | 32-byte application protocol 與 CRC32C |
| <code>src/main.cpp</code> | CLI、producer/worker queue、JSONL 與 statistics |
| <code>matlab_reference/</code> | MATLAB ground-truth decoder |
| <code>scripts/closed_loop_once.py</code> | 舊 bench-control firmware 的單包同步閉環 |
| <code>scripts/run_autotx_trial.py</code> | bounded autonomous qualification |
| <code>scripts/run_dual_iq_capture.py</code> | 控制 A-only、B-only 或同步 A+B bounded TX，並保留單一 B210 input 的完整連續 IQ與 inactive-board counter truth |
| <code>scripts/discover_cfo_lattices.py</code> | 只從 mixture prefix 將多峰觀測折回 RP002 grid，盲估 active CFO lattices 與支持度 |
| <code>scripts/separate_cfo_lattices.py</code> | 依 fixed-control 或 blind-discovered CFO lattice 與時頻持續性，產生兩條匿名可重播衍生 IQ |
| <code>scripts/analyze_hop_collisions.py</code> | 從 validated per-hop trajectory 分離統計 packet、hop-time、nominal-grid 與 modeled-RF proximity |
| <code>scripts/apply_iq_impairment.py</code> | cf32 CFO / Doppler / acceleration / AWGN 可重現注入與 hashes |
| <code>scripts/adversarial_mixture.py</code> | isolated IQ 的 135 點 CFO × near-far × overlap mixture；透過指定的 <code>lrfhss_rx</code> 產生 shared/single-max candidate metrics，並記錄 binary SHA-256 |
| <code>scripts/run_awgn_sweep.py</code> | bounded multi-seed replay、failure-stage classification 與 Wilson intervals |
| <code>scripts/start_qualification.sh</code> | detached 10k runner |
| <code>scripts/replay_crc_aided_failures.sh</code> | retained reject IQ 的 primary/list A/B regression |
| <code>tests/test_vectors.cpp</code> | C++ unit vectors |
| <code>tests/test_blind_discovery.py</code> | grid folding 與多使用者 residual-mode discovery regression |
| <code>tests/test_hop_collisions.py</code> | hop interval、nominal collision 與 CFO-separated modeled collision accounting |
| <code>tests/test_adversarial_mixture.py</code> | 完整 matrix coordinates、single-max loss 與 same-carrier ambiguity regression |
| <code>tests/test_evidence_integrity.py</code> | source/receiver provenance snapshot、hostile IQ 與 bounded FFT workload regression |
| <code>RECEIVER_ASSUMPTION_AUDIT.md</code> | receiver priors、hidden assumption、application-truth leakage 與 claim boundaries |
| <code>RESEARCH_DIRECTION.md</code> | 研究問題、非貢獻邊界、baselines、metrics 與投稿證據階層 |
| <code>VALIDATION.md</code> | 實測紀錄與已知問題 |
| <code>validation/</code> | 精簡、可納入 Git 的 validation manifests |

大型 cf32、build outputs、UHD images 與長測 live outputs 不應當成 source commit；repository 只保留必要的 source、small vectors 與 curated manifests。

## 9. 已知限制與下一階段

### 9.1 目前已知限制

- decoder 可用 <code>--phy-profile legacy|rp002</code> 切換 sync，CR/BW/Header count 由 PHY Header 驅動；尚未加入完整 regional channel-plan abstraction。
- activity packetizer 假設 packet 間存在可觀測 silence，且 closing threshold 必須小於最短 gap；目前最緊實測配對為 60–150 ms gap / 35 ms threshold。可選的 <code>--packetizer-min-rms</code> 能排除低總能量但高 peak/median score 的分離殘留，預設 0 表示不啟用。
- 已能從一份兩板同時發送 IQ，以 mixture-only 4.5 秒 prefix 盲估兩條 CFO lattice，並在匿名分離後離線恢復兩條 10/10 stream；shared multi-peak candidate pool 已不依賴 CFO identity 或 global silence，但尚未連接 multi-Header/global association、erasure FEC、realtime bounded windows、coincident-CFO recovery／三使用者以上或一般化 SIC。
- queue depth 是保護 UHD continuity 的 bounded resource；CPU 跟不上時會明確 drop job。
- hop validator 已擬合整包 common CFO 與線性 Doppler rate；單一 hop 內仍用 fixed-frequency demod，尚無 acceleration 或跨 packet trajectory model。
- 沒有 LoRaWAN MAC、join、keys、MIC、network server 或 gateway forwarder。
- 沒有 RF channel emulator；conducted path 目前是固定 attenuation。
- 已完成 Board A 單發射端 100-packet bench OTA gate，但尚未量測校正後 EIRP、接收功率、距離／方向／環境 sweep，也沒有宣告 OTA 法規、LoRaWAN compliance 或 satellite-link certification。

### 9.2 建議實驗順序

1. 在另一時間點重複 Board B 10,000-packet qualification，並使用新的 reject JSONL/IQ retention 判斷任何失敗的精確 PHY 子原因。
2. 掃描 RX gain、attenuation、frequency offset 與 SNR，建立 PER waterfall。
3. 由已通過的 random-gap 300 ms 下限繼續縮短，找出 packetizer 與 decoder throughput 極限。
4. 加入可控 CFO、Doppler rate、amplitude fade、短 pass window 與 burst traffic model。
5. 以已通過的 Board A 100-packet OTA 為基準，補記天線型號／增益、距離、方向與環境，掃描 RX gain 和距離並附信賴區間。
6. Board A/B time-division 多對一，先避免碰撞並防止 USB reset 導致非預期 autonomous TX。
7. 使用已完成的 hop-level collision truth 作為 baseline，以 isolated packet mixer 擴充部分／完全重疊、0–1 kHz CFO separation 與 near-far matrix。
8. 將 blind discovery 接到共同 candidate graph，以 Header-conditioned global association 取代兩份 full-file 分離，再搬入 bounded paced-realtime path。
9. 另開 LoRaWAN-compliant profile，不與目前 ground-truth profile 混在同一驗證步驟。
10. 最後才做 LEO window 中的 goodput maximization、排程與可能的 retransmission policy。

## 10. 問題判讀

| 現象 | 優先檢查 |
|---|---|
| <code>no LR-FHSS-like signal</code> | LR1121 enabled、center frequency、channel/RX2、接線/天線、attenuation、gain、detector threshold |
| UHD overflow | WSL2 USB attach、<code>num_recv_frames=512</code>、CPU/USB contention、其他 USRP process |
| 找到 hops 但找不到 sync | sync profile、sample rate、IQ polarity/format、overload、CFO |
| Header CRC PASS / payload CRC FAIL | fragment timing、missing samples、CR/puncture mismatch、burst truncation |
| <code>packet burst is truncated</code> | packetizer boundary、run termination tail、RF dropout；先看 UHD overflow 與 TX counter |
| CRC PASS / hop sequence FAIL | 多包或多使用者 hops 混合、BW/grid/seed 不一致、frequency track 錯配 |
| PHY PASS / application FAIL | 不是 autonomous payload、版本不符、silent corruption、firmware/host field definition 不一致 |
| sequence gap | 先比較板端 TX counter，再查 decode failure、PHY reject、queue drop、UHD overflow |
| duplicate | fixed-window overlap、同一 burst 重複入列，或 transmitter 真正重送同一 sequence |
| Board STOP 不立即生效 | command 只能在 blocking transmission 完成後處理，屬預期行為 |

## 11. 主要規格與實作參考

- [LoRa Alliance RP002-1.0.5 Regional Parameters](https://resources.lora-alliance.org/technical-specifications/rp002-1-0-5-lorawan-regional-parameters)：LR-FHSS uplink physical structure、LoRaWAN sync/CR/Header repetition、regional grid 與 bandwidth。
- [LoRa Alliance TS001-1.0.4 Link Layer](https://resources.lora-alliance.org/technical-specifications/ts001-1-0-4-lorawan-l2-1-0-4-specification)：Class A receive timing、frame 與 retransmission behavior；不能把重傳 timeout 當成一般新 uplink interval。
- [Semtech retransmitting uplinks](https://learn.semtech.com/mod/book/view.php?chapterid=153&id=173)：confirmed retransmission 的 1–3 秒 random delay 與 unconfirmed retransmission randomization 說明。
- [Semtech LR1121 product and documents](https://www.semtech.com/products/wireless-rf/lora-connect/lr1121)：LR1121 datasheet 與 LR-FHSS application notes。
- [RadioLib 7.6.0](https://github.com/jgromes/RadioLib/tree/7.6.0)：本專案 transmitter 使用的 library version。
- [RadioLib LR11x0 implementation](https://github.com/jgromes/RadioLib/blob/7.6.0/src/modules/LR11x0/LR11x0.cpp)：<code>beginLRFHSS</code>、default sync/config 與 <code>LR_FHSS_BUILD_FRAME</code> 呼叫路徑。
- [Ettus UHD manual](https://files.ettus.com/manual/)：B210 device args、stream formats、metadata 與 overflow semantics。

所有「目前值」應以 repository source、validation manifest 與實際 board <code>STATUS</code> 為準；外部規格連結用來界定標準與互通要求，不取代本專案的可重現 test vectors。
