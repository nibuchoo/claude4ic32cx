# 韌體區塊切割規格書

## 1. 背景與目標
本專案為 Microchip PIC32CX2051 雙核心計量韌體，包含：
- **Core 0**：主應用核心 (Application, Display, Crypto, Datalog, Comms)
- **Core 1**：計量核心 (Metrology Core，運行 `core1_metlib.bin`)

為了支援後續的「模組化區塊更新 (Block/Modular Firmware Update)」與計量法規獨立認證需求，必須將韌體進行區塊切分（Partitioning）。可獨立更新的 Core 1 區塊透過區塊開頭的 header 定位，不依賴 Core 0 的 link-time 位址。DLMS 寫在 `app_dlms.c`、與 Core 0 一起連結，只在 ld 中固定放在自己的區段（見第 6 節）。

---

## 2. Flash 記憶體區塊規劃 (Partition Map)

PIC32CX2051 具備雙 Bank 2MB Flash，目前使用 IFLASH0 (1024 KB，`0x01000000` ~ `0x010FFFFF`)：

| 區塊 (Block) | 起始位址 | 大小 | Linker region | 內容與用途 |
| :--- | :--- | :--- | :--- | :--- |
| **Block 0: Bootloader** | `0x01000000` | 32 KB | `bootldr` | Bootloader 預留區（見第 3 節）。尚無 bootloader 時放 8 bytes boot stub（SP + Reset_Handler，見 `app_boot_stub.c`）；有 bootloader 後以 `-DBOOTLOADER_PRESENT` 連結，stub 會被丟棄 |
| **Block 1: Core 0 平台** | `0x01008000` | 416 KB (`0x68000`) | `rom` | Core 0 向量表（`__svectors`）、週邊、計量驅動、電能/顯示、wolfCrypt、libc（目前約 280 KB）。啟動時 `Reset_Handler` 會設定 VTOR |
| **Block 1b: DLMS 區段** | `0x01070000` | 320 KB (`0x50000`) | `dlms`（output section `.dlms`） | `*app_dlms.o` 的程式與常數；與 Core 0 是同一個 image，一起更新，見第 6 節 |
| **Block 2: Core 1 Metrology** | `0x010C0000` | 64 KB | `core1img` | 32-byte image header + `core1_metlib.bin`（payload 位於 header + 0x20） |
| **Block 3: 保留** | `0x010D0000` | 192 KB | - | 參數 / 後續擴充（未連結） |

RAM：Core 0 與 DLMS 共用 `0x20000000`–`0x2007FFFF`（512 KB，stack 頂端約 `0x2007FFF8`）。

IFLASH1 (`0x01100000`，1 MB) 未使用，可作為 FOTA 下載暫存 / A-B 區。
每個區塊各自是獨立的 MEMORY region；XC32 best-fit allocator 只會把程式碼放進名為 `rom` 的 region，所以 Core 0 不會溢入其他區塊（超出時 link 直接失敗），`dlms` region 只放 ld 明確指定的 `*app_dlms.o`。兩段不互借空間：Core 0 超過 416 KB 或 `app_dlms.o` 超過 320 KB 都會 link 失敗。所有邊界皆 16 KB 對齊。

---

## 3. Bootloader 區塊（32 KB）

Bootloader 只負責：驗證映像（SHA-256）、決定跳轉位置、設定 MSP / VTOR 後跳到 Core 0（`0x01008000`）。
- 實作完成後約 2.8 KB（DFP 預設啟動碼 + RAM 中執行的 SEFC 擦寫 + 軟體 SHA-256 + 安裝邏輯），詳見 7.3。
- 預留 32 KB 是為了保留餘量：bootloader 一旦出貨就無法遠端更新，`BOOT_LENGTH` 與 Core 0 的起點（`ROM_ORIGIN`）從此固定。之後若要加上**簽章驗證**（ECDSA P-256，可用 CPKCC 硬體），仍放得下。
- 雜湊值只能偵測傳輸/寫入錯誤，無法防止被竄改的映像；遠端更新建議至少採用簽章驗證。MD5 已不建議使用。

---

## 4. Core 1 Metrology 獨立切塊設計

1. **二進位儲存**：`met_bin.S` 將 header + `core1_metlib.bin` 放在 `.core1_metrology` section，連結到 `0x010C0000`。
   - Header（32 bytes）：word0 Magic `0x4D455431` "MET1"、word1 Version、word2 Payload size、word3 CRC32（尚未實作，現為 0）、word4-7 保留。
   - Payload 固定位於 header + 0x20（`met_bin.S` 內有 `.error` 檢查）。
2. **開機載入**：`DRV_METROLOGY_Initialize()` / `Reinitialize()` 透過 linker 符號 `__core1_block_start` 讀取 header，檢查 magic，且 size 不超過區塊與 IRAM1（32 KB）大小，再把 payload 複製到 `IRAM1`。不再使用 Core 0 編譯時的 `met_bin_end`，因此 Core 1 區塊可以單獨替換。
3. **獨立升級**：只需擦寫 `0x010C0000` ~ `0x010CFFFF`。

---

## 5. 區塊分割驗證

`tests/test_flash_partition.ps1 [-Target MTSH|MTC] [-BootloaderPresent]` 以 `xc32-readelf` / `xc32-nm` / `xc32-objdump` 檢查 ELF：
- 所有 flash section 都完整落在自己的區塊內（不跨界、不溢入其他區塊）
- `__svectors = 0x01008000`、`core1_image_header = 0x010C0000`、`met_bin_start = header + 0x20`，且不存在 `g_api_table`
- Boot stub 內容 = `{ _stack, Reset_Handler | 1 }`；以 `-BootloaderPresent` 執行時則確認沒有 stub

## 6. DLMS 區段（與 Core 0 一起連結）

設計紀錄：`docs/superpowers/specs/2026-12-18-dlms-in-core0-design.md`。

- **實作位置**：DLMS 通訊協定只寫在 `src/app_dlms.c`，與 Core 0 同一個 MPLAB 專案編譯、連結；可直接呼叫任何 Core 0 函式與 libc。`app.c` 在 `APP_Initialize()` 呼叫 `APP_DLMS_Initialize()`，每圈呼叫 `APP_DLMS_Tasks()`（必須 non-blocking）。
- **Flash 位置**：兩個 Core 0 ld（MTC、MTSH）都有 `dlms` region（`0x01070000`，320 KB）與 output section `.dlms`，內容為 `*app_dlms.o(.text .text.* .rodata .rodata.*)`。只有 `app_dlms.o` 會放進這一段，所以協定要放在這一個檔案；拆成多檔就要改 ld 的檔名樣式。
- **RAM**：`app_dlms.o` 的 `.data` / `.bss` 由 linker 放在共用的 `ram`，初始值由 Core 0 啟動程式處理。
- **更新**：DLMS 與 Core 0 直接互相呼叫（link-time 位址），因此不能單獨更新；FWU 的 `core0` 一次更新 `0x01008000`–`0x010BFFFF`（736 KB）。
- **目前狀態**：`app_dlms.c` 是骨架，optical / UART port 對應尚未實作（TODO），收到的資料原樣送回。
- **驗證**：`tests/test_flash_partition.ps1` 檢查 `.dlms` 存在、所有 `APP_DLMS_*` / `lAPP_DLMS_*` 函式位於 `0x01070000`–`0x010BFFFF`、RAM 不超出 IRAM0。

## 7. 區塊更新（Demo：FLEXCOM0）

### 7.1 流程
```
PC: tools/fwupdate.py ──FLEXCOM0 115200──▶ Core0 console 指令 FWU
    START(block, size, SHA-256) → 先擦更新請求紀錄，再擦 staging
    DATA(offset, ≤512 B) × N    → 寫入 IFLASH1 staging（0x01100000，最大 736 KB）
    END [flags]                 → 讀回 staging 算 SHA-256，一致才寫入更新請求紀錄（0x011FC000）
core0（預設熱更新，END flags = HOT）→ Core0 不重開機、直接跳到 bootloader，安裝後啟動新 Core0，Core1 不重設（見 7.6）
core1 / --no-hot              → 重開機後 Bootloader 依紀錄安裝（見 7.3）
```
- 通訊協定：`src/fwu_proto.h`（frame = `0xA5 | type | len | payload | CRC16`，一問一答，逾時重送）。
- `FWU` 指令執行期間由它獨佔 FLEXCOM0，console 不會吃掉二進位資料；閒置 10 秒自動退出。傳輸期間其他 Core0 task 暫停（中斷與 Core1 計量照常）。
- 共用定義：`src/fw_update_if.h`（區塊位址、staging、紀錄格式）；`src/fwu_sha256.c` 為不依賴其他程式庫的 SHA-256，bootloader 可直接使用。

### 7.2 使用方式
```
pip install pyserial
python tools/fwupdate.py --port COM5 --block core1 --image <MTSH ...production.hex>
python tools/fwupdate.py --port COM5 --block core0 --image <MTSH ...production.hex>            # 熱更新（預設）
python tools/fwupdate.py --port COM5 --block core0 --no-hot --image <MTSH ...production.hex>   # 只暫存，重開機才安裝
```
core0 熱更新時，工具送出 END 後會等新的 Core0 印出 `FWU hot start: BL result 1, Core1 kept running` 才算完成（預設最多等 120 秒）。`BL result` 不是 1（0 沒有請求、2 拒絕）時工具回報錯誤，表示仍在跑舊的 Core0。core1 一律只暫存，需重開機（新的計量映像必須重新啟動 Core1）。
`.hex` 會依區塊位址自動切出（core0：`0x01008000`–`0x010BFFFF`，含 DLMS 區段，不含 boot stub 與 core1；core1：`0x010C0000` 起）。FWU 區塊只有 `core0`（0）與 `core1`（2），編號 1（舊的獨立 DLMS 區塊）一律拒絕。

### 7.3 Bootloader（`apps/metering_demo/bootloader/`）
參考 `C:\Microchip_Project\20251201_MTSH_BL` 的跳轉方式（讀 SP / reset vector 後跳轉），但改為不依賴 Harmony 的獨立小程式：使用 DFP 預設的 startup 與 linker script（`ROM_ORIGIN=0x1000000`、`ROM_LENGTH=0x8000`），目前約 2.8 KB。
1. `bl_install_pending()`（`bl_install.c`，不依賴硬體，可在電腦上測試）：
   - 讀 `FWU_RECORD_ADDR` 的紀錄；`magic`、`version`、區塊編號與目的位址、大小、staging 位址都要正確，且 staging 的 SHA-256 相符，否則清除紀錄、不動任何區塊。
   - 擦除**整個**目標區塊 → 逐頁複製 → 對目標區塊再算一次 SHA-256 → 相符才清除紀錄。
   - 任何擦寫或驗證失敗都保留紀錄，下次開機重做（staging 一直保持完整）。
2. `bl_main.c`（硬體端）：
   - IFLASH0 / IFLASH1 的擦寫命令（解鎖 CLB、EPA 32 頁、WP）與等待都在 RAM 中執行（`__longramfunc__`），因為 bootloader 自己就在 IFLASH0。
   - 長時間步驟之間重新啟動看門狗（WDT0/WDT1）；不鎖定看門狗設定，Core 0 之後仍可設定。
   - 檢查 `0x01008000` 的初始 SP 與 reset vector 後，設定 VTOR、MSP 並跳轉。沒有合法的 Core 0 時：若安裝失敗則重開機重試，否則停在 bootloader。
3. Core 0 已改為以 `BOOTLOADER_PRESENT` 連結（兩個專案的 linker 巨集），不再產生 boot stub。**只燒 Core 0 而沒有 bootloader 時將無法開機**，請改燒 7.5 的合併檔。

建置：`bootloader/build.ps1 -Device MTSH`（或 `MTC`），輸出在 `bootloader/build/<device>/`。

**Flash 擦除單位**：依 DFP（ATDF）對 EPA 命令的描述「Erase pages (8, 16, 32, 64)」，plib 的 `PageErase`（FARG 低 2 位元 = 2）一次擦除 32 頁 = 16 KB，因此 `FWU_ERASE_UNIT` 為 16 KB、紀錄位於 IFLASH1 最後 16 KB（`0x011FC000`）。Lock region 推估為 8 KB，擦除前逐一解鎖。上述仍需對照 datasheet 或上板確認。

### 7.4 驗證
- `tests/fwu_host/run.sh`（在 WSL 執行）：
  - 接收端：SHA-256 標準測試向量、CRC、frame、session 正常/異常流程、擦除順序。
  - Bootloader 安裝：core1、core0（含跨過 `0x01070000` 的 Core 0 + DLMS image）各安裝一次（整個區塊擦除、不殘留舊程式）、區塊 1 被拒、各種不合法紀錄被拒、複製中斷後下次開機重做、向量表檢查、接收後安裝的端對端流程。
  - PC 工具與合併工具：對裝置模擬器的端對端傳輸（含 frame 損毀重送）、hex 切割、合併時的重疊與 RAM 內容檢查。
- `tests/test_bootloader.ps1 -Device MTSH|MTC`：bootloader 只在自己的 32 KB 內、向量表正確、flash 命令函式位於 RAM 且不呼叫 flash 中的任何函式。
- `tests/test_flash_partition.ps1 -Target MTSH|MTC -BootloaderPresent`：Core 0 不再含 boot stub，其餘區塊配置不變。
- 尚未在硬體上驗證：SEFC 擦寫（EPA 32 頁、解鎖）、IFLASH0 由 RAM 擦寫、跳轉、FLEXCOM0 實際傳輸、看門狗預設狀態。

### 7.5 Demo 燒錄與操作
1. 建置：Core 0（MPLAB）、`bootloader/build.ps1 -Device MTSH`（或 `MTC`）。
2. 合併成單一 hex 後燒錄：
```
python tools/mergehex.py -o apps/metering_demo/bootloader/build/demo_mtsh.hex ^
  apps/metering_demo/bootloader/build/mtsh/bootloader.hex ^
  apps/metering_demo/MTSH_metering_demo_v2_20260630.X/dist/pic32cxmtsh_db/production/MTSH_metering_demo_v2_20260630.X.production.hex
```
3. 更新：
   - core0：`python tools/fwupdate.py --port COMx --block core0 --image ...`，熱更新，不需重開機，Core 1 持續計量（7.6）。
   - core1（或 core0 加 `--no-hot`）：傳完後重開機，bootloader 會安裝並啟動新的 Core 0。

### 7.6 Core 0 熱更新（Core 1 不重設、持續計量）

**流程**
```
fwupdate.py ── START / DATA×N ──▶ Core0 (FWU)：寫入 staging
            ── END(flags=HOT) ──▶ Core0：SHA-256 正確 → 寫更新請求紀錄 → 回 RESP
                                 Core0 lAPP_FWU_HotJump()：
                                   關中斷、停 SysTick、清除所有 NVIC enable/pending、
                                   停 ICM（它會讀 IFLASH0）、關 CMCC，
                                   GPBR5 = "HOT0"、GPBR6 = ~"HOT0"，
                                   VTOR = 0x01000000，MSP = bootloader SP，跳到 bootloader Reset_Handler
                                 （沒有任何 reset：Core1、PLL、Core1 週邊、IPC 照常運作）
Bootloader：hot = 旗標正確 且 RSTC_MR.CPROCEN = 1（Core1 確實在跑）
            關 CMCC → bl_run()：驗證 staging → 擦除整個 core0 區塊 → 複製 → 驗證 → 清除紀錄
            擦寫失敗：hot 時原地重做，最多 BL_HOT_ATTEMPTS（3）次，不重開機；
                      仍失敗才清除 hot 旗標並重開機（冷開機，Core1 會重啟），之後照 7.3 重做安裝
            成功 / 沒有請求 / 請求被拒：保留 hot 旗標，跳到 Core0
新 Core0：main() 第一步 APP_FWUPDATE_HotStartLatch() 讀取並清除 GPBR5/6
            → 與 WDT0 重開機相同的路徑：
              RSTC_PMCResetStatusGet() = false → CLOCK_Initialize() 不重設 PLL，RSTC_Initialize() 不寫 RSTC_MR（否則會清掉 CPROCEN、停掉 Core1）
              DRV_METROLOGY_Initialize(…, WDT0) → 不重設 Core1、不重新載入 IRAM1
              APP_METROLOGY：DRV_METROLOGY_START_SOFT → 直接進 RUNNING
            APP_Tasks 印出 "FWU hot start: BL result N, Core1 kept running"（工具等這一行）
```

**協定**：END 可帶 1 byte flags（`FWU_END_FLAG_HOT` = 0x01）。只有 core0 能帶 HOT，core1 帶 HOT 或未知 flag 一律 `BAD_PARAM`，不寫任何紀錄。不帶 flags 時與原本相同（只暫存）。熱更新的 END 只送一次（Core0 回應後就跳走，重送會送到 bootloader 或新 Core0 的 console），工具同時等 END 回應與 hot start 那一行；END 回應遺失但 hot start 出現仍算成功。

**防呆**
- 旗標放在 GPBR（backup 區，跳轉時保留）。只有在 Core1 確實還在跑（`CPROCEN = 1`）時才算熱啟動；安裝期間斷電或任何會停掉 Core1 的 reset 之後，旗標視為過期並清除，回到一般冷開機（bootloader 依紀錄照常安裝）。
- 新 Core0 讀到旗標後立即清除，所以下一次 reset 一定是一般流程。
- Bootloader 的向量表不合法時 Core0 不會跳，印出 `FWU: no valid bootloader, reset to install`。
- GPBR0 bit 16 = 本次 bootloader 是否為熱進入（app.c 的 BL 診斷行）；GPBR4 累計失敗的複製次數。

**限制與待確認（尚未上板）**
- **電能缺口**：Core0 停止期間（傳輸結束 → 擦寫 736 KB → 新 Core0 開到 metrology RUNNING，估計數秒）Core1 仍在量測，但 Core0 沒有讀取每個積分週期的累加值，這段時間的電能不會累計；RAM 中尚未存進 datalog 的電能也會遺失（與 WDT0 重開機相同）。若要零缺口，需先存檔、或由 Core1 端累計後補回，目前未實作。
- 跳轉時 Core0 自己的週邊（FLEXCOM0、TC、QSPI、SLCDC、TRNG、RTC 中斷設定等）沒有被硬體重設，依賴各 Harmony `*_Initialize()` 完整重寫設定。WDT0 重開機時這些週邊會被重設，這是兩條路徑唯一的差別，需上板確認。
- 若跳轉當下 QSPI / SST26（datalog）正在寫入，該筆寫入會中斷；SST26 內部的寫入週期會自己完成，新 Core0 重新初始化。
- `RSTC_MR.CPROCEN` 在各種 reset 後的值、bootloader 在 200 MHz（Core0 已設定的時脈與 flash wait state）下的擦寫，需對照 datasheet 或上板確認。
- 手動修改的產生檔（MCC 重新產生時要保留）：`peripheral/rstc/plib_rstc.c`（`RSTC_PMCResetStatusGet`）、`initialization.c`（`DRV_METROLOGY_Initialize` 的 reset cause），MTC 與 MTSH 兩份 config 都有。

**驗證**（`tests/fwu_host/run.sh`）
- 協定：core0 + HOT 成功並要求熱更新；core1 + HOT、未知 flag 被拒且不寫紀錄；SHA 錯誤時不要求熱更新；新 session 不殘留熱更新要求。
- 旗標：`fwu_hot_start_valid()` 只在 magic、check 正確且 Core1 在跑時成立。
- Bootloader `bl_run()`：冷開機擦寫失敗 → 重開機；熱更新第一次失敗 → 原地重做成功、不重開機；持續失敗 → 3 次後重開機且保留紀錄；沒有請求 / 被拒 → 直接啟動 Core0。
- PC 工具對模擬器端對端：core0 熱更新完成後紀錄已清除、目標區塊為新映像；END 回應遺失仍完成；`--no-hot` 只暫存不安裝；core1 不允許熱更新。
