# 電表事件規範（草案）與 Demo 對照

本文件整理台電「次世代模組化低壓 AMI 電子式電表」規範草案中的**電表事件（Event）**項目，標註目前 `apps/metering_demo` 可對應的程度，並針對尚未納入的事件（含 **記憶體錯誤 / 韌體錯誤 / 電表晶片錯誤 / 電表硬體錯誤**）提出加入事件流程的判斷設計。

> 第 3–6 節的技術主張已經過三鏡頭交叉審查（正確性 / 失效模式 / 簡潔性），審查結論與修正已折回本文；差異與未驗項目列於第 8 節。

## 0. 依據文件與版本

| 來源 | 版本 | 本文引用章節 |
| :--- | :--- | :--- |
| `01_次世代模組化低壓AMI電子式電表(草案)` | V1.1.2 / 1140318 | 4.2.1.7.7 與表 4.6「事件顯示代號及說明」（45 項 EI 代號） |
| `02-2_附錄一之二 計量單元Interface Object(草案)` | V1.4.1 / 1140723 | 2.21.4 Event（Event code / Record number / Event data / Event enable-disable / 開蓋清除 / 自我診斷設定） |
| `02-3_附錄一之三 電表韌體遠端更新(草案)` | V1.2.0 / 1140318 | 韌體更新事件（code 26 / 28 / 29）之觸發狀態 |

> **假設（Orient）**：使用者所提 4 項「新增事件」—— 記憶體錯誤、韌體錯誤、電表晶片錯誤、電表硬體錯誤 —— 在規範中**已存在**（Event code 3、5、6、11），屬規範既有項目；對本專案而言是「**demo 事件框架尚未涵蓋、需新增偵測與上報路徑**」。本文以此理解撰寫；若實際需求是自訂規範外的廠內事件，需另開 private event code 區段討論。

---

## 1. 事件模型（規範面）

### 1.1 相關 COSEM 物件

| 物件 | OBIS | class_id | 用途 |
| :--- | :--- | :--- | :--- |
| Event code | `0.0.96.11.0.255` | 1 | 最近一次事件代碼（long-unsigned）。發生時以 **EventNotification** 主動通知 Management client |
| Record number of event data | `0.0.96.15.0.255` | 3 | 事件累計次數，超過 65535 歸零續累加；具 `reset()` |
| Event data | `0.0.99.98.0.255` | 7 | 事件歷史 buffer，**profile_entries = 180 筆**，FIFO，`entries_in_use` 於 code/record number 更新後 +1 |
| Event enable/disable | `0.0.97.98.10.255` | 1 | array of bit-string(6)，每個事件一組設定（見 1.2） |
| 電表開蓋清除事件 | `0.0.97.98.11.255` | 1 | 0=無開蓋、1=開蓋；清除條件：曾發生開蓋 + 現為關蓋 + 指令為 0 |
| 電表自我診斷設定 | 2.21.4.6 | — | 要求電表立即自我診斷，診斷項目由 enable/disable 的 **bit3** 指定 |

### 1.2 Event enable/disable 的 bit 定義（規範 2.21.4.4）

| bit | 意義 |
| :--- | :--- |
| bit0 | 事件啟用（0=停用，停用時其餘 bit 無作用；1=啟用） |
| bit1 | 錯誤代碼顯示於 LCD（0=不顯示，1=顯示） |
| bit2 | LCD 顯示方式（0=鎖定，1=捲動） |
| bit3 | 是否為自我診斷項目（1=是） |
| bit4~5 | Level：`00`=L、`01`=M、`10`=H、`11`=D |

### 1.3 Level 的通知節奏

| Level | 行為 |
| :--- | :--- |
| H | 每 **5 分鐘**發送一次事件通知，直到事件消失 |
| M | 每 **60 分鐘**發送一次，直到事件消失 |
| L | 只發送一次 |
| D | 每 **24 小時**發送一次，直到事件消失 |

> 重複通知**不重複寫入** Event data；重送時的日期時間必須填**第一次發生**的時間，而非通知時間。Level 被切換時立即套用（例：L→H，切換後 5 分鐘再送一次）。

### 1.4 偵測週期與清除規則（規範 2.21.4.4 註 1–23，實作必讀）

| 類別 | 規則 |
| :--- | :--- |
| 偵測週期 | 電壓低電位 ≤3s；開蓋/關蓋 ≤3s；**其餘事件 ≤60s**；停電/送電、校時、Relay、認證錯誤、Unprogram 為**發生當下立即產生** |
| 電池 | 每日 **00:00:00** 偵測一次（避免耗電） |
| 互斥清除 | 電池正常/低電壓/無電量三者互相清除；停電↔送電；校時前↔校時後；Relay 斷電↔復電 |
| 單向 | 關蓋→開蓋時清除關蓋事件；開蓋→關蓋**不清除**開蓋事件，須由 `0.0.97.98.11.255` 下令清除 |
| 條件清除 | 需量重置事件於產生一筆需量後清除；韌體更新前事件於更新完成時清除；未程式化事件於程式化完成後清除；認證錯誤於正確登入後清除 |
| 啟用切換 | 事件由啟用改停用時，須清除相關事件 |

---

## 2. 事件總表（45 項）與 Demo 對照

**對照狀態圖例**

- **A｜可直接對應**：demo 既有訊號/狀態可直接產生事件，只缺「包成事件 + 上報」。
- **B｜需補判斷邏輯**：demo 有底層資料，但缺門檻、計時、設定物件或狀態機。
- **C｜缺模組/硬體**：demo 無對應硬體或軟體模組（多為 DLMS/Relay/通訊端）。

預設 bit 欄位格式：`bit0 bit1 bit2 bit3 / Level`（取自規範 2.21.4.4 預設表）。

| code | EI 代號 | 名稱 | m/o | 預設 bit / Level | 規範觸發條件（摘要） | Demo 對照 | 現有依據 |
| :--- | :--- | :--- | :--- | :--- | :--- | :--- | :--- |
| 1 | EI-000001 | 電池電壓過低 Low Battery | m | 1 1 1 1 / H | 每日 00:00 偵測 | **B** | `APP_DISPLAY_ShowLowPowerMode()` 只點 `CL010_ICON_BATTERY_LOW`，無電池量測與每日排程 |
| 2 | EI-000002 | 電池沒電 Running down of Battery | m | 1 1 0 1 / H | 同上，與 code 1 互斥 | **B** | 同上 |
| 3 | EI-000003 | **記憶體錯誤 Memory Error** | m | 1 1 0 1 / H | 自我診斷項目，須顯示於 LCD | **C→延後**（見 §4.1） | 無 RAM/Flash 自檢，且 linker 無保留測試區 |
| 4 | EI-000004 | 非揮發記憶體資料錯誤 NVM Data Error | m | 1 1 0 1 / H | 自我診斷項目，須顯示於 LCD | **A**（需包裝） | `APP_DATALOG_DataIsValid()` 比對 NVM key；`APP_DATALOG_STATE_ERROR` |
| 5 | EI-000005 | **韌體錯誤 Firmware Error** | o | 0 0 1 0 / L | 預設停用、預設不顯示於 LCD | **A→新增**（見 §4.2） | ICM region0 digest mismatch → `metBinMismatch`（`app_metrology.c:383`） |
| 6 | EI-000006 | **電表晶片錯誤 Meter Chip Error** | o | 0 0 1 0 / L | 預設停用、預設不顯示於 LCD | **A→新增**（見 §4.3） | `DRV_METROLOGY_Open/Start` 失敗（`app_metrology.c:684`、`:712`）、`APP_METROLOGY_STATE_ERROR` |
| 7 | EI-000007 | 電壓低電位 Low Potential | m | 1 0 0 1 / H | 電壓 <70% 正常電壓持續 20s **且該相電流為零**（欠相），偵測週期 ≤3s | **B** | AFE `sagA/B/C` + `creepIA/IB/IC`（creep 旗標目前未使用）；缺 `Voltage_normal_v` 與 20s 計時 |
| 8 | EI-000008 | 需量過高 Demand Overload | o | 0 0 1 0 / L | 售電平均需量 kW > 售電契約容量 | **B** | `APP_ENERGY` 有 demand accumulator / maxDemand；缺契約容量設定物件 |
| 9 | EI-000009 | 需量告警 Demand Warning | o | 0 0 1 0 / L | > 契約容量警告值 | **B** | 同上 |
| 10 | EI-000010 | 需量重置 Demand Reset | o | 0 0 1 0 / L | 需量重置後產生，產生一筆需量後清除 | **B** | demo 有需量復歸流程，缺事件化 |
| 11 | EI-000011 | **電表硬體錯誤 Hardware Failure** | o | 0 0 1 0 / L | — | **A→新增**（見 §4.4） | `RSTC_ResetCauseGet()` 於 `app.c:255-306` 已逐一分類，目前僅印字串 |
| 12 | EI-000012 | 電表開蓋偵測（開啟） | m | 1 0 1 0 / M | 偵測週期 ≤3s，須持續顯示至清除指令 | **A** | `_APP_ENERGY_CheckTamperDetection()` 讀 `RTC_FSTR.TEVCNT` + `RTC_LastTimeStampGet()`，目前僅 console 列印 |
| 13 | EI-000013 | 電表開蓋偵測（關閉） | m | 1 0 1 0 / L | 關蓋時發送並紀錄；強制清除時不發送 | **B** | tamper 僅能知「發生過」，關蓋需另接 GPIO/比較 counter |
| 14 | EI-000014 | 停電 Primary Power Down | m | 1 0 1 0 / L | 各迴路電壓皆 <50V 且持續 >1s；同時送最後一口氣（/PF），不可主動斷 FAN AA | **B** | `_APP_ENERGY_SupplyMonitorCallback()`（SUPC VDD3V3SM）**callback 內為空**；AFE 可取三相電壓 |
| 15 | EI-000015 | 送電 Primary Power Up | m | 1 0 1 0 / L | 復電補送：7 天內未成功送出者，於 NRM 且 GUK/AK 有效時重送 | **C** | 需 FAN 通訊與金鑰狀態，DLMS 區塊目前為 loader |
| 16 | — | (reserved) | o | 0 0 0 0 / L | — | — | — |
| 17 | EI-000017 | 過電壓警示 Over Voltage | o | 0 0 1 0 / L | > `Voltage_threshold_upper_v` 持續 ≥20s | **B** | AFE `swellA/B/C`（已進事件表）；AFE 門檻 ≠ 規範門檻，需 20s 計時與設定物件 |
| 18 | EI-000018 | 欠電壓警示 Under Voltage | o | 0 0 1 0 / L | < `Voltage_threshold_lower_v` 持續 ≥20s | **B** | AFE `sagA/B/C`（已進事件表），同上 |
| 19 | EI-000019 | 光學埠認證錯誤 | o | 0 0 1 0 / L | 連續認證錯誤且 threshold >0，正確登入後清除 | **C** | DLMS/AA 未實作 |
| 20 | EI-000020 | 管理認證錯誤 | o | 0 0 1 0 / L | 同上 | **C** | 同上 |
| 21 | EI-000021 | HAN 認證錯誤 | o | 0 0 1 0 / L | 同上 | **C** | 同上 |
| 22 | EI-000022 | 校時前 | m | 1 0 0 0 / L | 事件時間用**校時前**的電表時間 | **B** | `RTC_TimeSet` 呼叫點（`app_console.c:1804`、`app_energy.c:444`）可掛，缺事件化 |
| 23 | EI-000023 | 校時後 | m | 1 0 0 0 / L | 事件時間用**校時後**時間；與 22 互斥清除 | **B** | 同上 |
| 24 | EI-000024 | RELAY 斷電（OPEN） | m | 1 1 0 0 / M | 僅斷/復電表型支援 | **C** | 無 relay 驅動 |
| 25 | EI-000025 | RELAY 復電（CLOSE） | m | 1 0 0 0 / L | 與 24 互斥；不得顯示於 LCD | **C** | 同上 |
| 26 | EI-000026 | 韌體更新成功 Image activation successful | m | 1 0 0 0 / L | `image_activate` 成功（status 6） | **A** | bootloader 安裝完成（`fwu_record_t` 擦除後）；需回報路徑 |
| 27 | EI-000027 | 過電流警示 | m | 1 0 0 0 / L | 任一相過電流持續 ≥20s，基準 `Current_normal_a` | **B** | AFE 有相電流量測，缺門檻與計時 |
| 28 | EI-000028 | 韌體更新初始化成功 Image transfer initiated | m | 1 0 0 0 / L | `image_transfer_initiate` 成功或傳輸中（status 1） | **A** | `fwu_session_handle()` 收到 `FWU_T_START` 且回 `FWU_ST_OK` |
| 29 | EI-000029 | 韌體更新失敗 Image activation failed | m | 1 0 0 0 / L | `image_activate` 失敗（status 7） | **A** | `FWU_ST_HASH` / `FWU_ST_FLASH`（傳輸/安裝階段失敗）、bootloader 目的端 SHA 驗證失敗 |
| 30 | EI-000030 | 每日瞬斷次數過大 | m | 1 0 0 0 / L | 瞬斷＝各迴路 <50V 且 ≤1s；日計數 > `0.0.96.128.5.255` | **C** | 無瞬斷計數器 |
| 31 | EI-000031 | 每月瞬斷次數過大 | m | 1 0 0 0 / L | 月計數 > `0.0.96.128.6.255` | **C** | 同上 |
| 32 | EI-000032 | 程式修改 | m | **0** 0 0 0 / L | **預設 disable**；參數監看物件（Parameter Monitor）內參數被改時發出 | **C** | 無 parameter monitor / 參數變更紀錄物件 |
| 33 | EI-000033 | 電表自行校時錯誤 | m | 1 0 0 0 / **D** | 誤差 >30s 且無法於 `Time adjust window limit` 內完成自行校時 | **C** | 需 client 定時校時流程 |
| 34 | EI-000034 | 電表溫度過高 | m | 1 1 0 0 / M | 溫度 > 電表溫度最大容許上限；須顯示於 LCD | **B** | metrology status 有 `STATUS_TEMPERATURE`，缺上限設定與比較 |
| 35 | EI-000035 | Reading 認證錯誤 | o | 0 0 1 0 / L | 同 19–21 | **C** | DLMS/AA 未實作 |
| 36 | EI-000036 | P5B Login successful | m | 1 0 0 0 / L | P5B 藍牙登入 | **C** | 無 P5B 模組 |
| 37 | EI-000037 | P5B Login failed | m | 1 0 0 0 / L | 同上 | **C** | 同上 |
| 38 | EI-000038 | Rollover: Load profile record number | m | 1 0 0 0 / L | 紀錄編號溢位 | **B** | datalog 有 LP，缺 rollover 判斷 |
| 39–44 | EI-000039~44 | Rollover: Del/Rec total kWh、kVArh Q1–Q4 | m | 1 0 0 0 / L | 累計值溢位歸零時 | **B** | `APP_ENERGY_ACCUMULATORS` 有對應累計值，缺溢位事件 |
| 100 | EI-000100 | 電表未被程式化 Meter Unprogram | m | 1 1 0 1 / H | Unprogram 完成後立即產生，程式化完成後清除；須顯示於 LCD | **C** | 無 Unprogram 流程 |

> **資料品質備註**：bit 預設值與陣列位置取自 PDF 文字層擷取（欄位順序 `m/o → bit0..bit3 → Level → 陣列位置`）。code 1、7 等少數列欄位對齊需再以原 PDF 表格目視複核後定稿。
> 交叉驗證：規範 4.2.1.7.7 要求必須顯示於 LCD 的項次為 1、2、3、4、34、45(EI-000100)，與 bit1=1 的列一致；**例外是 code 24（RELAY 斷電）在 2.21.4.4 預設表為 bit1=1，卻不在 4.2.1.7.7 的必顯清單**，屬規範內部差異，需一併確認。

### 2.1 Demo 覆蓋度小結

| 狀態 | 事件 code |
| :--- | :--- |
| A 可直接對應 | 4、5、6、11、12、26、28、29（5/6/11 需新增事件 ID） |
| B 需補判斷邏輯 | 1、2、7、8、9、10、13、14、17、18、22、23、27、34、38、39–44 |
| C 缺模組/硬體 | 3（無訊號）、15、19–21、24、25、30–33、35–37、100 |

**現有 demo 事件框架的落差（關鍵）**：`APP_EVENTS` 目前**只接受計量 AFE 事件**。
`APP_EVENTS_QUEUE_DATA` 的欄位是 `DRV_METROLOGY_AFE_EVENTS eventFlags`，`_APP_EVENTS_UpdateEvents()` 逐一硬寫 9 個 AFE 旗標（sag×3、swell×3、pDir×3），唯一生產者是 `app_metrology.c:734`。因此**任何非 AFE 來源的事件（含本次 4 項）都沒有進入事件表的路徑**，這是必須先處理的架構缺口。

---

## 3. 現有事件流程（demo 實況）與結構落差

```
AFE (Core1 metrology)
   └─ half-cycle → app_metrology.c: DRV_METROLOGY_GetEventsData()
        └─ mask 變動時 → APP_EVENTS_SendEventsData(flags, RTC time)   [queue 深度 5]
             └─ app_events.c APP_EVENTS_STATE_RUNNING（※只有此狀態會排空 queue）
                  └─ _APP_EVENTS_UpdateEvents() → _APP_EVENTS_RegisterEvent(id, enabled, time)
                       ├─ NO_EVENT + enabled   → 只記 startTime，status=EVENT_START，回傳 false
                       └─ EVENT_START + !enabled → 記 endTime，counter++，dataIndex 前進（環形 10 筆），回傳 true
                  └─ 僅回傳 true 才設 eventMask bit；距上次寫 NVM ≥900s 才 STATE_STORE_NVM
                       └─ APP_DATALOG (user=EVENTS, eventId, 每 id 0x400 bytes)
```

查詢介面：`APP_EVENTS_GetNumEvents()`、`APP_EVENTS_GetEventInfo(id, offset, info)`、`APP_EVENTS_GetLastEventFlags()`。

### 3.1 與規範的結構性差異

| 項目 | 規範要求 | demo 現況 | 影響 |
| :--- | :--- | :--- | :--- |
| 事件識別 | Event code（0–44、100），單一「最近事件」物件 | 自有 `APP_EVENTS_EVENT_ID`（9 項），無 code 對映 | 需加 code 對照表 |
| 歷史筆數 | Event data 共 **180 筆**（全事件 FIFO 共用） | **每 id 10 筆**獨立環形 | 結構不同，需轉換層或改結構（§7-1 未決） |
| 累計次數 | `Record number` 全域累計（65535 回捲） | 每 id `counter`（`uint16_t`），但查詢 API 為 `uint8_t *`（`app_events.h:280`）→ **第 256 次截斷為 0** | API 型別需改為 `uint16_t *`，並補全域計數 |
| 落地時機 | 事件發生時**立即**記錄一筆 | **只有事件結束（下降緣）才 counter++/落地**，且 NVM 每 900s 才寫 | 語意不相容，見 §3.2-① |
| 啟用/顯示/Level | 每事件 6-bit 設定 + Level 重送 | 無 | 需設定表與 notifier（建議後期，§5.4） |
| 通知 | EventNotification 主動上報 | 無（DLMS 區塊僅 loader，`dlms_platform_api_t` 只有 tick/port 讀寫） | 先落地本地紀錄 + LCD，通知待 DLMS |

### 3.2 必須先修的既有缺陷（已交叉審查確認）

**① `_APP_EVENTS_RegisterEvent()` 只在下降緣計數 → 持續性/一次性故障事件永遠不會落地**
`app_events.c:186-200`（進入緣）只寫 `startTime` 並回傳 `false`；`:202-227`（離開緣）才 `counter++`、`dataIndex++`、回傳 `true`。回傳 false → `eventMask` 不設 bit → `app_events.c:398` 的 `if (eventMask > 0)` 不成立 → **永遠不進 `STATE_STORE_NVM`**。
故 code 5/6/11 這類「進入後不會離開」的故障（`APP_METROLOGY_STATE_ERROR` 在 `app_metrology.c:751-759` 是終端狀態，無任何離開路徑）會停在 RAM 的 `EVENT_START`，`APP_EVENTS_GetNumEvents()` 回 0，斷電即消失。
→ **修法**：`RegisterEvent()` 改為**進入緣就 `counter++`、佔用一個紀錄槽並回傳 true**，`endTime` 回填該槽（需另存 `activeIndex`，不可再用 `dataIndex` 當游標）；`eventMask` 於**任何狀態翻轉**時設 bit。

**② EVENTS 的 NVM 區域與 MULTICAL / POWEROFFSET 重疊（現行即在發生，非潛在風險）**

```c
appDatalogNVMStartAddress[] = { ... 0x1000 /*EVENTS*/, 0x1400 /*MULTICAL*/, 0x1500 /*POWEROFFSET*/ };  // app_datalog.c:99-110
*nvmOffset = DATALOG_EVENTS_OFFSET (0x400) * pNewData->eventId;                                        // app_datalog.c:196-199
blockStart = appDatalogNVMStartAddress[userId] / blockSize + nvmOffset / blockSize;                     // :394-398, :473-477
```

位址語意已核對為**位元組位址**（`drv_sst26.c`：read_blockSize=1、write=`DRV_SST26_PAGE_SIZE`=256、erase=`DRV_SST26_ERASE_BUFFER_SIZE`=4096；`drv_memory.c` 以 `blockStart * blockSize + 0` 回算）。因此：

- **event id 1 的區塊 = 0x1400–0x17FF**，完整覆蓋 MULTICAL（0x1400）與 POWEROFFSET（0x1500）；反向 MULTICAL 寫入也會破壞 event id 1 的 key。
- 因所有 user **共用同一把 key**（`app_datalog.c:250-253`），被覆寫的區塊 key 檢查**仍會通過** → `APP_DATALOG_DataIsValid(MULTICAL)` 假通過，校正參數被當成事件資料載入。**驗收不可用 `DataIsValid`，必須回讀位元組比對。**
- 空白/換版 NVM 開機時，`app_events.c:346-369` 會對 key 不符的 id 逐一補寫 → **每次開機必然寫到 0x1400/0x1500**。
- `APP_EVENTS_ClearEvents()`（`app_events.c:476-492`，`app_console.c` 可觸發）以 `dataLen = sizeof(APP_EVENTS_EVENTS)` 推 sector 數，與實際跨距（`EVENTS_NUM_ID × 0x400`）不等 → 既擦掉 MULTICAL/POWEROFFSET，又**擦不到 event id 8**（0x3000–0x33FF）。

→ **修法**：(a) EVENTS 區起點 **4KB sector 對齊**，長度 `EVENTS_NUM_ID × 0x400` 向上取整到 sector，後續 user 排在其後；(b) ERASE 的 sector 數改由位址跨距計算，不用 `sizeof()`；(c) 補 `static_assert`（見 §5.3）。

**③ 事件 queue 只在 `STATE_RUNNING` 排空，且丟棄的邊緣無法恢復**
`_APP_EVENTS_ReceiveEventsData()` 只在 `APP_EVENTS_STATE_RUNNING` 被呼叫；開機載入期（需逐 id 讀 1KB）與 NVM 批次寫入期都不排空，queue 深度僅 5。生產者 `app_metrology.c:730-738` **在 push 之前就更新 `eventFlagsPrev`**，push 失敗只印 `"EVENTS Queue is FULL!!!"` → 該次邊緣永久遺失。
→ **修法**：push 失敗時不推進來源端的 prev/latch 狀態（下一輪重試）；診斷事件一律在來源端 latch。若 `APP_EVENTS_Report()` 允許從 ISR 呼叫，`appEventsQueue` 的 `dataSize++`/`dataWr` 無臨界區保護（`app_events.c:543-565`）→ **本設計限定只能由 task context 呼叫**。

**④ `appDatalogBuffer` 僅 1024 bytes，等於 `DATALOG_EVENTS_OFFSET`，且 memcpy 無邊界檢查**
`app_datalog.c:113`、`:443`（讀）、`:485`（寫）。目前 `sizeof(APP_EVENTS_EVENT_DATA) + 4 key` 仍在 1024 內，但只要加欄位或調高 `EVENT_LOG_MAX_NUMBER` 就**靜默溢出 static buffer**。EVENTS 寫入路徑不走「先讀再寫」，尾段寫入 flash 的是上一次操作的殘留內容 → 寫前應 `memset`。

**⑤ `APP_EVENTS_GetEventInfo(id, 0, ...)` 取到的是「下一個已清零的槽」**
`app_events.c:506-533` 以 `dataIndex - offset` 取索引，而 `dataIndex` 指向待寫入槽，且在離開緣被 `memset`（`:217-218`）→ offset 0 回全零。驗收案必須明定 offset 語意（建議改為 `offset 0 = 最近一筆已完成`，或另加 `GetActiveEvent()`）。

---

## 4. 新增事件的判斷流程設計

本次落地 **code 4、5、6、11** 四項（使用者指定 4 項中的 3 項 + demo 已具依據的 NVM 資料錯誤）；**code 3（記憶體錯誤）本版延後**，理由見 §4.1。

共同原則：
- 判斷放在**既有錯誤分支**上，各掛一行 `APP_EVENTS_Report()`（見 §5.2）；不新增週期性診斷模組。承載這些分支的狀態機（`APP_Tasks`、`APP_METROLOGY_Tasks`、`APP_DATALOG_Tasks`）每輪都被呼叫，天然滿足規範「≤60s」偵測週期。
- 來源端自己 latch（`static bool`），只在狀態翻轉時上報；上報失敗則不翻轉 latch，下一輪重試（§3.2-③）。
- 一次性事件（如 reset cause）在同一輪連續報 `true` → `false`，否則在修好 §3.2-① 之前永遠不會成為一筆完整紀錄。
- `APP_EVENTS_Report()` 僅能由 task context 呼叫；ISR 來源（ICM、SUPC、tamper）只設旗標，由 task 轉報（現行 ICM 回呼已是這種寫法）。

### 4.1 記憶體錯誤 Memory Error（code 3，EI-000003，H）— **本版延後**

| 項目 | 結論 |
| :--- | :--- |
| 現況 | demo **無任何可用訊號**，且 linker（`PIC32CX2051MTSH128.ld`）只有單一 `ram` region、沒有保留的測試區；heap/stack 在尾端 |
| 風險（已審查） | ① 週期性 SRAM pattern test 無合法 scratch 區，會踩 heap/stack；② canary 若寫死在 `0x2006FFF8`（stack 頂）開機第一次 push 就被覆蓋 → 永久誤報；③ 誤寫 ICM 監看區（`IRAM1`，`app_metrology.c:595`）或 DLMS RAM 會立刻觸發 digest mismatch，使計量進入不可逆 ERROR；④ 整塊 Flash 同步 hash 會超過 WDT0 餘裕（週期約 9.77s，餵狗在 `app_display.c:734`）→ 自我診斷製造硬體錯誤事件 |
| 本版做法 | 不實作。先把 code 3 的判定範圍（僅 RAM？含 Flash？）列入 §7 待確認 |
| 後續若要做 | (a) 在 linker 明確保留 `.diag_scratch (NOLOAD)` 與 stack guard 區，位址取 linker symbol 不可寫死；(b) 開機做一次 0x55/0xAA 寫入回讀；(c) 執行期只靠已有的 `CPU_FAIL_RST`/`WDT0_RST` 回報（歸 code 11）；(d) Flash 自檢必須分片增量（`fwu_sha256.c` 需可增量 API），並列「單次 tick 最壞耗時 < WDT 餘裕」為驗收條件；(e) 明列禁止存取位址表（IRAM1、DLMS RAM、Core1 共享區、PPB） |

### 4.2 韌體錯誤 Firmware Error（code 5，EI-000005，預設停用，L）

| 項目 | 設計 |
| :--- | :--- |
| 判斷來源（採用） | **ICM region0 digest mismatch**：`_APP_METROLOGY_ICMDigestMismatchCallback()`（`app_metrology.c:383-391`）設 `metBinMismatch`，由 `app_metrology.c:751-759` 的 `STATE_ERROR` 分支消費。掛點就放在該分支內（與既有 `"library has been corrupted"` 訊息同處） |
| 注意（已審查） | ① 該回呼註解寫「MCU reset」但**程式碼不會 reset**，計量會停在 `STATE_ERROR`、量測值不再更新 → code 5 必須連帶標記「計量資料不可信」，不能只記事件；② `metBinMismatch` 在 `STATE_ERROR` 分支**當場被清為 false**（生存期僅一輪 task loop）→ 任何週期性 poll 都看不到它，必須在消費點上報，或另加不被消費的 sticky latch 與 mismatch 計數；③ ICM 為 monitor+wrap 模式（`app_metrology.c:604-615`）會反覆觸發，需 latch 去抖，避免 console flood 與重複紀錄 |
| 不採用的來源（已排除） | ① `dlms_block_header_t.crc32` —— `dlms_block_if.h:67` 明寫為保留欄位，`app_dlms.c:58-77` 只驗 magic / if_version major / image_size / entry，**沒有任何 CRC/SHA 驗證** → 現階段驗它無意義；② DLMS 槽未燒錄（全 0xFF）與「區塊損壞」在 `app_dlms.c` 無法區分，照報會在所有未燒 DLMS 的板子上永久誤報；③ `FWU_ST_HASH`/`FWU_ST_FLASH` 是**下載到 staging 區的候選映像**驗證失敗（`fwu_proto.c`，`fwu_record_t.sha256` 描述 staging 副本且安裝後 record 被擦除），此時執行中的韌體完好 → 歸 **code 29**，不可歸 code 5 |
| 若要擴充「已安裝映像自檢」 | 需先由 build 工具在各 block header 寫入常駐 digest，開機增量驗證；此為獨立前置工作（§5.5） |
| 離開條件 | 韌體更新完成且自檢通過後清除（規範註 10） |

### 4.3 電表晶片錯誤 Meter Chip Error（code 6，EI-000006，預設停用，L）

| 項目 | 設計 |
| :--- | :--- |
| 判斷來源 | ① `DRV_METROLOGY_Open()` 失敗（`app_metrology.c:684`）；② `DRV_METROLOGY_Start()` 失敗（`:712`）；③ **half-cycle 看門狗**：`STATE_RUNNING` 內 `halfCycleFlag`（`:723`）連續 N 秒未置位（AFE 靜默停擺時狀態機仍停在 RUNNING，這是唯一沒有現成分支能捕捉的新訊號，實作為 3–5 行逾時計數） |
| 離開條件 | 進入 RUNNING（`:679`/`:708`）且連續 N 次 half-cycle 正常 |
| 限制（已審查） | `APP_METROLOGY_STATE_ERROR` 是終端狀態，`app_metrology.c` 無 ERROR→重新 INIT 的復原路徑 → 在補上復原路徑之前，**code 6 明文降級為 one-shot（不提供 inactive）**，由 §4 共同原則的「同輪 true→false」記成一筆 |
| 與 code 5 的區分 | ICM mismatch 同時會讓狀態機進 `STATE_ERROR` → 若只看狀態會 code 5/6 一起觸發。因此 code 6 的來源**只取 ①②③，不看 `STATE_ERROR` 本身**；需要更細分時加 `APP_METROLOGY_GetFaultCause()` |

### 4.4 電表硬體錯誤 Hardware Failure（code 11，EI-000011，預設停用，L）

| 項目 | 設計 |
| :--- | :--- |
| 判斷來源 | ① **Reset 原因**（`app.c:255-306` 的 switch 已逐項分類）：`WDT0_RST`(:266)、`CORE_SM_RST`(:281)、`CPU_FAIL_RST`(:286)、`SLCK_XTAL_RST`(:291) 各加一行上報；② 週邊初始化失敗：`DRV_MEMORY_Open()` 失敗 / `GeometryGet()` 回 NULL（`app_datalog.c:290`）、ICM 無法 enable |
| 排除 | **`WDT1_RST` 為死碼**：`plib_dwdt.c` 的 `WDT1_Initialize()` 直接 `WDT1_MR \|= WDDIS` 停用 WDT1 |
| 必要項（非備註） | reset cause 必須在 NVM/backup register 留 **latch + 計數**，否則重啟後資訊即消失；另需以 magic 標記 `app_display.c:830-837` 的「測試用故意不餵狗」所造成的人為 WDT reset，避免誤記 |
| 時間戳 | reset 類事件只能取得「發現時間」，非「發生時間」；`startTime` 定義為「重啟後第一次取得有效時間」，並在紀錄中標示為推論時間（§7-4 須先定案） |

### 4.5 非揮發記憶體資料錯誤 NVM Data Error（code 4，EI-000004，H）

| 項目 | 設計 |
| :--- | :--- |
| 判斷來源 | `APP_DATALOG_STATE_ERROR`（`app_datalog.c:596-600`，已有列印分支）、上游 `DRV_MEMORY_EVENT_COMMAND_ERROR`（`:136-141`）、`APP_DATALOG_DataIsValid(userId)` 任一 user 失敗 |
| 關鍵限制（已審查） | 此狀態一旦出現，**事件系統本身已無法運作**：`COMMAND_ERROR` 路徑不呼叫 `endCallback` → `APP_EVENTS` 的 `WAIT_DATA`/`WAIT_STORE_NVM` 永久等不到 `dataResponseFlag`；`STATE_ERROR` 每輪列印且無離開路徑。這是「診斷依賴被診斷對象」 |
| 修法 | ① ERROR 路徑**先回呼 `endCallback(RESULT_ERROR)`** 再進 ERROR 狀態，並加重試上限與降級運轉；② `WAIT_DATA` 的補寫路徑要有重試上限（如 3 次），超過標記該 id `NVM_BAD` 後繼續，不可原地打轉；③ code 4 的出口**不能只有 NVM**，必須同時走 LCD + console；④ ERROR 列印加 one-shot 保護 |

---

## 5. 架構變更建議（把非 AFE 事件接進流程）

> 原草案的 tagged union 佇列、獨立 `app_diag.c`、6-bit 屬性表與 Level 重送計時器，經簡潔性審查判定為目前階段的過度設計（約 450–550 行、1 個新檔）；已改為下列最小做法（約 50 行、0 個新檔），保留的部分見 §5.5。

### 5.1 事件 ID 擴充（`app_events.h`）

AFE 事件維持原順序與數值不變，新增自我診斷類接在其後：

```c
typedef enum
{
    /* --- 既有 AFE 事件（順序不可變） --- */
    SAG_UA_EVENT_ID = 0, SAG_UB_EVENT_ID, SAG_UC_EVENT_ID,
    SWELL_UA_EVENT_ID, SWELL_UB_EVENT_ID, SWELL_UC_EVENT_ID,
    POW_PA_EVENT_ID, POW_PB_EVENT_ID, POW_PC_EVENT_ID,
    /* --- 新增：自我診斷/系統事件 --- */
    DIAG_NVM_DATA_ERROR_EVENT_ID,   /* EI-000004  code 4  */
    DIAG_FW_ERROR_EVENT_ID,         /* EI-000005  code 5  */
    DIAG_CHIP_ERROR_EVENT_ID,       /* EI-000006  code 6  */
    DIAG_HW_FAILURE_EVENT_ID,       /* EI-000011  code 11 */
    EVENTS_NUM_ID,
    EVENT_INVALID_ID = 0xFF,
} APP_EVENTS_EVENT_ID;

static const uint16_t appEventsCode[EVENTS_NUM_ID] = { /* id → 規範 Event code */ };
```

> `app_events.c` 內以 `EVENTS_NUM_ID` 為上界的迴圈（`:353`、`:379`、`:496`、`:511`）會自動延伸；`app_console.c` 的事件指令是 `strcmp`/if-else 串、`app_display.c` 只用 `GetLastEventFlags()` 的 AFE bitfield，**兩者都不會因加 id 而越界**（但新 id 沒有 console 入口，需另補）。
> **注意**：§3.2-② 的位址重排會移動 EVENTS base → 舊紀錄的 key 一律不符，走「重建預設」路徑。「append-only 保持 NVM 相容」只在 base 不動時成立，兩者不可同時宣稱。

### 5.2 通用上報 API（佇列結構不動）

診斷事件沒有跨 context 需求（唯一 ISR 來源 ICM 已是「只設旗標、主迴圈消費」），因此不改 `APP_EVENTS_QUEUE_DATA`、不改 `app_metrology.c` 的生產者，只加一支：

```c
/* app_events.c — 僅可由 task context 呼叫 */
bool APP_EVENTS_Report(APP_EVENTS_EVENT_ID id, bool active)
{
    struct tm t;

    if (id >= EVENTS_NUM_ID)                            return false;
    if (app_eventsData.state != APP_EVENTS_STATE_RUNNING) return false;  /* 開機載入期會整塊覆寫 event[id] */

    RTC_TimeGet(&t);
    if (_APP_EVENTS_RegisterEvent(id, active, &t))
    {
        app_eventsData.eventMask |= (1UL << id);
    }
    return true;
}
```

- 回傳 false 時**來源端不可翻轉自己的 latch**，下一輪重試（開機期的一次性來源同樣用 latch 撐到 RUNNING）。
- 前提是 §3.2-① 的 `RegisterEvent()` 修正：否則 `active=true` 不會計數也不會落地。

### 5.3 必備的編譯期守門

```c
static_assert(EVENTS_NUM_ID <= 32, "eventMask is uint32_t");                                  /* app_events.h:190 */
static_assert(sizeof(APP_EVENTS_EVENT_DATA) + sizeof(uint32_t) <= DATALOG_EVENTS_OFFSET, "");  /* NVM 槽位 */
static_assert(sizeof(APP_EVENTS_EVENT_DATA) + sizeof(uint32_t) <= DATALOG_BUFFER_SIZE, "");    /* app_datalog.c:113 */
static_assert(EVENTS_NUM_ID * DATALOG_EVENTS_OFFSET <= <EVENTS 區容量>, "");                   /* §3.2-② */
```

### 5.4 事件屬性表與 Level 重送（**後期階段**，暫不實作）

規範 enable/disable 的 6-bit 設定與 H/M/L/D 重送，目前**沒有任何消費端**：DLMS 區塊只有 loader（無 EventNotification），LCD 的 EI 顯示也還沒做。本版只保留 §5.1 的 id→code 對照表；bit0 若照規範預設（code 5/6/11 = 停用）實作，會導致「使用者這次要求的三個事件什麼都不記」。
→ 本版決定：**code 4/5/6/11 一律記錄**（不受 bit0 控制），並在 §7-2 向台電確認出廠預設。日後導入屬性表時，bit0 只能管 Event data / EventNotification，**不可讓 bit0=0 等於什麼都不做**；本地必須保有不可清除的故障紀錄 + LCD 錯誤碼。

### 5.5 必須先解決的前置條件

1. **修 §3.2-① 的下降緣計數**（否則本案所有診斷事件都是空的）。
2. **修 §3.2-② 的 NVM 位址重疊**：這是與本案無關的既存 bug，必須先獨立修好並驗證（EVENTS 區 sector 對齊 + ERASE 改用位址跨距）。
3. **事件立即落地**：規範要求「發生即寫一筆」，現行 900s 批次對故障事件風險過高。但 SST26 的 RMW 寫入（讀 4096 → 擦 1 sector → 16 次 page write，`drv_memory.c`）代表**寫 1KB 事件就擦掉一個 4KB sector**，連同同 sector 的其他 event id 進入風險窗。因此：
   - 診斷事件走「立即落地」時，建議採 **append-only 小紀錄（≤1 page，含自身 CRC）**，不要 RMW 整個 event id 區塊；AFE 事件維持 900s 批次。
   - 來源端必須有 debounce/遲滯（進入需連續 N 輪，離開需連續 M>N 輪，N×週期 ≤60s）與寫入速率上限，並記錄「被抑制次數」。
   - `_APP_EVENTS_StoreEventsDataInMemory()` 目前不檢查 `APP_DATALOG_SendDatalogData()` 回傳值（`app_events.c:159-173`、`:428`）→ queue 滿時 `dataResponseFlag` 永不置位會死鎖；改為回傳 bool，失敗時保留 mask bit 並重試。
4. **`APP_EVENTS_GetNumEvents()` 改 `uint16_t *`**（§3.1）。
5. **LCD 顯示 EI 代碼**：`app_display.c` 需新增 EI 顯示項目與鎖定/捲動邏輯，以及 SCROLL 鍵「抄表後回到鎖定」（規範 4.2.1.7.15.1）。
6. **RTC 時間有效性**：`RTC_TimeGet()` 無回傳值與有效性檢查、不填 `tm_isdst`/`tm_yday`；若 `tm_year` 無效，`mktime()` 回 -1 會使 `app_events.c:400-412` 的 `difftime` 永遠不到 900s（靜默不寫 NVM），校時倒退也會讓判斷失效。建議加 `TimeIsValid()`、改用雙向比較或遞增 tick，並顯式初始化送進 `mktime()` 的結構。

---

## 6. 建議落地順序與驗收

| 階段 | 內容 | 驗收（fail-then-pass） |
| :--- | :--- | :--- |
| 0a | 修 §3.2-② NVM 位址重疊 | **寫 event id 1 後回讀 MULTICAL/POWEROFFSET 做位元組比對**（不可用 `DataIsValid`，共用 key 會假通過）；`ClearEvents()` 後確認 event id 最後一個區塊也被擦到 |
| 0b | 修 §3.2-① 進入緣計數 + §5.3 static_assert | 單元測試：`Report(id,true)` → `GetNumEvents` +1 且 `eventMask` 置位（修前應為 0，不進 STORE_NVM） |
| 1 | `APP_EVENTS_Report()` + ID 擴充 + `GetNumEvents` 改 uint16 | 測試：進入/離開各一次 → counter 正確、`GetEventInfo(offset 依 §3.2-⑤ 定義)` 取得正確 start/end；第 256 次事件不歸零 |
| 2 | 四個掛點各一行上報（§4.2–4.5）+ half-cycle 看門狗 | 以強制故障各觸發一次（ICM mismatch、Start 失敗、半週期停擺、NVM COMMAND_ERROR），驗證對應 id counter **只** +1（latch 去抖有效） |
| 3 | 立即落地 + 速率上限 | 負向測試：queue full 時邊緣不丟（來源端 latch 未翻轉，下輪重送）；寫入期斷電後重開機，舊事件不被歸零 |
| 4 | LCD EI 顯示 | 實機：強制 digest mismatch → LCD 顯示 `EI-000005`；確認故障紀錄在 bit0=0 情境下仍存在 |
| 5 | 對接 DLMS EventNotification + 屬性表/Level | DLMS 區塊提供四個 COSEM 物件後，由 P1/P2 讀回比對；H level 連續 active 時每 5 分鐘通知一次而 Event data 只有一筆 |

> 可在 host 編譯的部分（`app_events.c` 的環形/邊緣邏輯）比照 `fwu_proto.c` + `tests/fwu_host` 的做法寫單元測試；暫存器讀取留在目標板。另需加「單次診斷 tick 最壞耗時 < WDT0 餘裕（約 9.77s，餵狗在 `app_display.c:734`）」這條驗收。

---

## 7. 未決事項（需台電/系統端確認）

1. **Event data 180 筆共用 FIFO** 與 demo「每 id 10 筆」結構落差：改為共用 FIFO，或維持雙層（每 id 環形 + 轉換層輸出 180 筆視圖）？（本版維持現行結構，不重構）
2. code 5 / 6 / 11 規範預設為 **optional、bit0=0 停用且 bit1=0 不顯示於 LCD**（表 4.6 必須顯示者僅項次 1、2、3、4、34、45）。但這三項是韌體完整性、計量晶片與 MCU 硬體故障：出廠是否應提升為啟用並顯示？停用時是否仍須保留本地故障紀錄？（§5.4 的決定需此確認背書）
3. **記憶體錯誤（code 3）** 的判定範圍：僅 RAM，或含 Flash 完整性（Flash 歸 code 5）？本版因此延後實作。
4. WDT reset 造成的硬體錯誤事件，**時間戳基準**為事件時間或重啟時間？（§4.4 需此定案才能定稿）
5. 停電/送電（14/15）需 `/PF` 最後一口氣與 FAN 金鑰狀態，屬通訊模組介面，須與 FAN 廠商確認時序（規範 4.2.5.2.4、圖 4.25）。

---

## 8. 審查結果與未驗項目

| 主張 | 審查結論 |
| :--- | :--- |
| §3.2-② NVM 位址重疊 | **CONFIRMED**（三鏡頭一致；位址語意、驅動換算、ERASE 範圍均已核對） |
| §3.2-① 下降緣才計數 | **CONFIRMED**（原草案「`RegisterEvent()` 完全沿用」已修正） |
| 原草案 tagged union / `app_diag.c` / 屬性表 | **REFUTED**（過度設計，已改為最小做法） |
| 原草案以 `dlms_block_header_t.crc32`、`FWU_ST_HASH` 作 code 5 來源 | **REFUTED**（前者未實作、後者屬 code 29，已移除） |
| 原草案 code 3 的 RAM pattern test / canary | **REFUTED**（無保留區、canary 位址錯誤、可能誤觸 ICM，已延後） |
| `WDT1_RST` 作為 code 11 來源 | **REFUTED**（WDT1 已停用，死碼） |

**未驗、留待實機或編譯確認**

- `sizeof(struct tm)` 與 `sizeof(APP_EVENTS_EVENT_DATA)` 的實際值（`app.c:322-325` 開機已印部分結構大小，以該輸出為準）；本文的槽位計算需以實測值複核。
- 板上 SST26 實裝型號與容量（執行期由 JEDEC ID 取得）、sector 耐久次數。
- MTC 與 MTSH 兩份 config 的 `app_datalog.c` / `configuration.h` 是否一致（檔案路徑分開）。
- `APP_MULTI_CAL_PARAMETERS` / `APP_PWR_OFFSET_PARAMETERS` 的實際 sizeof（影響重排後的位址配置）。
- 以上皆為靜態推導，**尚未在實機或 host 模擬跑過寫入序列**。
- 第 2 節的 bit 預設值需以原 PDF 表格目視複核後定稿。
