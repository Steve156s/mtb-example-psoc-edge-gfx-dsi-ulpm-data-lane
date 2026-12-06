# E84 AI Kit 藍牙連骨傳導耳機（無螢幕配對）

讓 **KIT_PSE84_AI**（PSOC Edge E84＋板載 CYW55513）當 **A2DP Source**，主動配對、連線 **SHOKZ OpenRun Pro 2** 這類 Classic 藍牙骨傳導耳機並播放聲音。板子沒有螢幕，所以配對改用 **SW1 按鍵＋LED 閃法＋UART 指令＋耳機自己的語音提示** 完成。

> 狀態：2026-12-06 已在 KIT_PSE84_AI 上用 ModusToolbox 3.9＋GCC 14.2.1 編譯並燒錄成功（需第 3.2 節的 flash 放大）；耳機配對實測中。純邏輯部分有 PC 單元測試（`tests/`，已通過）。

---

## 1. 做法一句話

官方 A2DP Source 範例已經處理好 SBC 編碼、AVRCP、SSP 配對與 link key 存 flash，只是它要你在 UART 輸入裝置編號，而且官方清單沒列 AI Kit。這裡做兩件事：

1. **移植到 KIT_PSE84_AI**：換 BSP、改掉 AI Kit 沒有的 SW2/BTN2。
2. **加一個無螢幕的連線管理員 `headset_link`**：長按 SW1 自動搜尋名稱含 `OpenRun`／`Shokz` 的耳機並選訊號最強的那支連上；記住最後一支耳機，開機和斷線後自動重連；LED 用不同閃法表示狀態；UART 指令保留給開發除錯。

配對安全模式：**SSP Just Works**（E84 宣告 IO 能力 NoInputNoOutput，耳機本來也沒有螢幕和鍵盤），所以不需要輸入或比對 PIN。舊式耳機要 PIN 時自動回 `0000`。

## 2. 需要的東西

| 項目 | 說明 |
|---|---|
| KIT_PSE84_AI | USB-C **J1**（KitProg3）接電腦，供電＋燒錄＋UART |
| ModusToolbox 3.6 以上 | 含 Project Creator、Library Manager、GCC_ARM 14.2 |
| 終端機 | Tera Term／PuTTY／VS Code Serial Monitor，**115200 8N1** |
| 骨傳導耳機 | SHOKZ OpenRun Pro 2（BT 5.3、A2DP/AVRCP/HFP、SBC）或其他 A2DP 耳機 |

## 3. 建立專案（約 15 分鐘）

### 3.1 用官方範例建立專案

官方範例清單只有 EVAL/E846 Kit，先用 EVAL 建立再換 BSP：

```bash
project-creator-cli --board-id KIT_PSE84_EVAL_EPC2 \
  --app-id mtb-example-psoc-edge-btstack-a2dp-source \
  --user-app-name E84_Headset_Link --target-dir C:/mtb_projects
```

（GUI 也可以：Project Creator → 選 KIT_PSE84_EVAL_EPC2 → 勾 *Bluetooth Classic A2DP Source with AVRCP*。）

### 3.2 換成 KIT_PSE84_AI 的 BSP

1. 在專案資料夾開 **Library Manager** → *Add BSP* → 選 `KIT_PSE84_AI` → 設為 Active BSP → Update。這會產生 `bsps/TARGET_APP_KIT_PSE84_AI/`，並把 `common.mk` 的 `TARGET` 改成 `APP_KIT_PSE84_AI`。
2. 從官方 **Find Me** 範例（已正式支援 AI Kit 的 BTSTACK 範例）取得 AI Kit 的藍牙設定：
   ```bash
   git clone --depth 1 https://github.com/Infineon/mtb-example-psoc-edge-btstack-findme
   cp mtb-example-psoc-edge-btstack-findme/templates/TARGET_KIT_PSE84_AI/config/* \
      E84_Headset_Link/bsps/TARGET_APP_KIT_PSE84_AI/config/
   ```
   這份 `design.modus` 已設好 AI Kit 的 BT HCI UART（SCB4，P10.0–10.3）、BT_REG_ON（P11.0）、Debug UART（SCB2）、SW1、RGB LED 的 PWM（`CYBSP_PWM_LED_CTRL` → P20.5 藍）。
3. **把 CM33 NS 的 flash 區放大到 3 MB**（2026-12-06 上板實測必做）：A2DP 範例（SBC 編碼器＋內建測試 WAV）的 CM33_NS 映像約 2.37 MB，Find Me 的 AI Kit 設定只給 `m33_nvm` 2 MB，連結時會出現 `region m33_nvm_C overflowed`。用 Device Configurator 開 `bsps/TARGET_APP_KIT_PSE84_AI/config/design.modus` → Memory（SMIF0MEM1），照官方 A2DP 範例 EPC2 template 調整：

   | 區域 | 原本 | 改成 |
   |---|---|---|
   | m33_nvm size | 0x00200000 | 0x00300000 |
   | m33_trailer offset | 0x00540000 | 0x00640000 |
   | m55_nvm offset | 0x00580000 | 0x00680000 |
   | m55_trailer offset | 0x00840000 | 0x00940000 |

   改完約用掉 m33_nvm 的 76%。kv-store 在 RRAM，不受影響。
4. `make getlibs`

### 3.3 放入本資料夾的程式並套 patch

```bash
# Windows clone 可能把 .patch 轉成 CRLF，官方原始碼是 LF：先轉回 LF 再套
#   dos2unix bt_headset/patches/0001-headless-headset-link.patch
cp bt_headset/source/headset_link*.{c,h}  E84_Headset_Link/proj_cm33_ns/source/
cd E84_Headset_Link
git apply /path/to/bt_headset/patches/0001-headless-headset-link.patch
```

patch 改了三個官方檔案：

| 檔案 | 修改 |
|---|---|
| `a2dp_source.c` | 藍牙啟動後不再自動掃描，交給 `hl_on_bt_enabled()`（有記憶就重連）；搜尋結果、連線成功／失敗、斷線、配對完成都轉給 `headset_link`；修掉原本配對完成後用「從未設定的位址」再連一次的問題 |
| `main.c` | 拿掉阻塞式「輸入裝置編號」選單，改在 BT stack 初始化前啟動 `hl_init()`；開機時按住 SW1 會清除配對後繼續開機（原本會停住） |
| `board.c` | AI Kit 沒有 BTN2，用 `#ifdef` 包起來；按鍵中斷不再直接切換播放（改由 `headset_link` 判斷短按／長按） |

### 3.4 編譯與燒錄

```bash
make build -j
make program
```
或 VS Code / Eclipse 的 *Program (KitProg3_MiniProg4)*。燒完打開 KitProg3 的 COM port（115200 8N1）。

## 4. 第一次配對（照著做）

1. **耳機進配對模式**：OpenRun Pro 2 先**關機**，再**長按「音量＋」**，直到聽到 “Pairing”、指示燈**紅藍交替閃**。
   - 配對時先把手機藍牙關掉，避免耳機被手機搶先連走。
2. **E84 進配對模式**：**長按 SW1 約 3 秒後放開**（終端機會提示「Release now…」），藍燈變成**快閃（5 Hz）**。
3. E84 每輪搜尋約 10 秒，找到名稱含 `openrun`、`shokz`、`e-epa273`（E-books SS67 的藍牙名稱）、`ss67` 或 `e-books` 的耳機就自動選 RSSI 最強的那支，燈變 **2 Hz 閃** 代表連線中，同時做 Just Works 配對。
4. 連上後耳機會自己說 **“Connected”**，E84 藍燈**恆亮**。
5. **短按 SW1**（或輸入 `play`）開始播放範例內建的測試音檔，燈變成「亮著、每 2 秒短暫熄一下」。再按一次暫停。耳機上的播放鍵也能控制（AVRCP）。

終端機會看到類似：

```
[HL] No headset paired yet. Hold SW1 3 s (or type 'auto').
[HL] IDLE -> SCANNING(PAIRING)
[HL] Scan finished, 4 device(s):
  1) 20:74:CF:xx:xx:xx  RSSI  -48  AUDIO  OpenRun Pro 2 by Shokz  <= match
  2) 5C:E9:1E:xx:xx:xx  RSSI  -62         Pixel 9
[HL] Auto-selected 1) OpenRun Pro 2 by Shokz
[HL] SCANNING(PAIRING) -> CONNECTING
[HL] Paired (link key saved): 20:74:CF:xx:xx:xx
[HL] Headset connected: 20:74:CF:xx:xx:xx
```

找不到時會自動再掃，最多 6 輪（約 1 分鐘），之後燈快速閃 3 秒表示失敗。

## 5. 之後每天的使用

- **開機自動重連**：E84 會記住最後一支耳機（kv-store 鍵 `hl_last`，存在 QSPI flash），開機先直接連一次，失敗則以 2、4、8、16、30 秒…的間隔重試，最多 10 次。
- **耳機後開機也可以**：E84 一直維持可被連線（page scan），耳機開機時會主動連回上次的裝置。
- **斷線（走遠、耳機沒電）**：自動進入重連（藍燈 1 Hz 慢閃）。

## 6. 按鍵、LED、UART 對照

**SW1**

| 動作 | 功能 |
|---|---|
| 短按（< 3 秒） | 播放／暫停測試音 |
| 長按 3 秒放開 | 配對模式（已連線時會先斷開，改配新耳機） |
| 長按 10 秒 | 清除所有配對並重開機 |
| 按住 SW1 再按 Reset | 開機時清除所有配對 |

**藍色 LED**

| 閃法 | 狀態 |
|---|---|
| 每 3 秒閃一下 | 待機，沒有耳機 |
| 1 Hz 慢閃 | 重連上次的耳機 |
| 5 Hz 快閃 | 配對模式（搜尋中） |
| 2 Hz | 連線／配對進行中 |
| 恆亮 | 已連線 |
| 亮著、每 2 秒熄一下 | 播放中 |
| 極快閃 3 秒 | 失敗（逾時、配對被拒） |

> AI Kit 的 LED 由 TCPWM 互補輸出驅動 P20.5。如果你看到的亮滅剛好相反，在 Makefile 加 `DEFINES+=HL_LED_INVERT=1`。

**UART 指令**（輸入後按 Enter，`help` 會列出全部）

| 指令 | 功能 |
|---|---|
| `auto` | 同長按 SW1：掃描後自動連最佳符合者 |
| `scan`／`list` | 只掃描並列出結果／再列一次 |
| `pair 2`（或直接 `2`） | 手動連第 2 個裝置 |
| `connect` | 重連上次的耳機 |
| `disconnect` | 斷線（不自動重連） |
| `play` | 播放／暫停 |
| `filter openrun,cardo` | 改名稱篩選（存 flash）；`filter *` = 任何音訊類耳機 |
| `forget` | 清除所有配對並重開機 |
| `status` | 顯示狀態、篩選字、記住的耳機 |

自動選擇的規則：名稱要符合篩選字；`filter *` 時則要求裝置類別是 Audio/Video，手機或電腦永遠不會被自動選到。

## 7. 為什麼這樣設計

- **不用螢幕也能確認狀態**：耳機本身會播 “Pairing / Connected” 語音，搭配 E84 的燈號就夠用；UART 只是開發時看細節。
- **長按才進配對**：避免滑雪時誤觸；正式產品的雪鏡／Tracker 可沿用同一套（SW1 換成產品的功能鍵）。
- **只用名稱篩選＋RSSI**：OpenRun Pro 2 的藍牙名稱是 “OpenRun Pro 2 by Shokz”。雪場有很多人同款耳機時，RSSI 最強通常就是戴在自己頭上的；有疑慮時用 `scan`＋`pair N` 手動選。
- **Just Works 的取捨**：沒有防中間人保護，但耳機端本來就沒有螢幕可比對數字，這是業界耳機的標準做法。

## 8. 常見問題

| 狀況 | 處理 |
|---|---|
| 一直掃不到耳機 | 耳機只有在「紅藍交替閃」時才可被搜尋；先關手機藍牙；試 `filter *` |
| 連上又馬上斷 | 耳機可能還記著舊配對：耳機配對模式下同時長按「多功能＋音量＋＋音量－」到嗶聲（重置耳機），E84 端 `forget` 後重配 |
| 想同時連手機 | OpenRun Pro 2 支援多點（2 台）。先讓 E84 配好，再照 SHOKZ 多點步驟（配對模式下長按「多功能＋音量＋」到嗶聲）加入手機 |
| 冷天測試 | OpenRun Pro 2 官方工作溫度 0～40 °C，雪場低溫可能斷線或電池掉很快 |
| 編譯錯 `CYBSP_USER_BTN2_PIN` | patch 沒套到 `board.c`，確認 `git apply` 成功 |
| 燈號相反 | `DEFINES+=HL_LED_INVERT=1` |

## 9. 下一步

1. **HFP AG（雙向語音，對講／問 AI）**：官方已有 `mtb-example-psoc-edge-btstack-hfp-ag`，但支援清單沒有 AI Kit，移植方式和本篇相同（換 BSP＋複製 Find Me 的 AI Kit 設定）。A2DP 和 HFP 共存要另外整合。
2. **用耳機播提示音／預錄語音**：把範例的 `wav_1_test.h` 換成提示音 PCM（可沿用 TLV320DAC3100 那份 PR 的預錄繁中語音）。
3. **併入雪鏡主程式**：本範例的藍牙跑在 CM33_NS，CM55 空著，之後可和 DSI 顯示（CM55）放同一個專案。

## 10. 檔案

```
bt_headset/
├─ source/headset_link_core.[ch]   純邏輯：EIR 名稱解析、COD、挑選、按鍵分類、LED、指令、退避
├─ source/headset_link.[ch]        FreeRTOS task＋BTSTACK 介接（放進 proj_cm33_ns/source/）
├─ patches/0001-headless-headset-link.patch   對官方範例 2.2.0 的修改
└─ tests/                          PC 端單元測試：make -C bt_headset/tests
```

參考：Infineon [mtb-example-psoc-edge-btstack-a2dp-source](https://github.com/Infineon/mtb-example-psoc-edge-btstack-a2dp-source)、[mtb-example-psoc-edge-btstack-findme](https://github.com/Infineon/mtb-example-psoc-edge-btstack-findme)（AI Kit 設定來源）、[SHOKZ OpenRun Pro 2 使用指南](https://shokz.com/blogs/guides/openrun-pro-2-using-guides)。
