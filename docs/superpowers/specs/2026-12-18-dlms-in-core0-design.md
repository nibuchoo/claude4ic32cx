# DLMS 併入 Core0：Flash 區段規劃

日期：2026-12-18
狀態：已核可（使用者：「可以，寫 spec 後，直接實作」）

## 1. 目標與決定

| 項目 | 決定（使用者選擇） |
|---|---|
| DLMS 實作位置 | 只寫在 `src/app_dlms.c`，與 Core0 同一個 MPLAB 專案編譯、連結 |
| Section 規劃 | Core0 image 內另切 `dlms` 區段，ld 以 `*app_dlms.o` 固定放到 `0x01070000` |
| 大小 | 位址不動：Core0 416 KB、DLMS 320 KB |
| RAM | 不再切 DLMS RAM；Core0 與 DLMS 共用 512 KB |
| 更新 | DLMS 不單獨更新；FWU `core0` 一次更新 Core0 + DLMS 兩段（736 KB） |
| 適用 | MTC（PIC32CX2051MTC128）與 MTSH（PIC32CX2051MTSH128） |

DLMS 與 Core0 直接互相呼叫（link-time 位址），所以 `dlms` 區段只是「固定位置 + 單獨看大小」，不是可獨立更新的區塊。

## 2. 記憶體配置

| region | 位址 | 大小 | 內容 |
|---|---|---|---|
| `bootldr` | `0x01000000` | 32 KB | Bootloader（`BOOTLOADER_PRESENT` 時 Core0 不放東西；否則 8-byte boot stub） |
| `rom` | `0x01008000` | 416 KB | Core0：向量表與 `app_dlms.o` 以外的所有程式 |
| `dlms` | `0x01070000` | 320 KB | `*app_dlms.o` 的 `.text`、`.text.*`、`.rodata`、`.rodata.*` |
| `core1img` | `0x010C0000` | 64 KB | Core1 MET1 header + `core1_metlib.bin` |
| （保留） | `0x010D0000` | 192 KB | 不連結 |
| `ram` | `0x20000000` | 512 KB | Core0 + DLMS 的 `.data` / `.bss` / heap / stack |
| staging | `0x01100000` | ≤ 736 KB | IFLASH1，執行期寫入，不連結 |
| 更新紀錄 | `0x011FC000` | 16 KB | IFLASH1，執行期寫入，不連結 |

- Core0 超過 416 KB 或 `app_dlms.o` 超過 320 KB 時 link 失敗；兩段不互借空間。
- `app_dlms.o` 的 `.data` / `.bss` 仍由 linker 放在 `ram`，初始值由 Core0 的 XC32 data init 處理。

## 3. 更新流程

- FWU 區塊只剩 `core0`（編號 0）與 `core1`（編號 2）；編號 1 一律拒絕。
- `core0`：目的 `0x01008000`，最大 `0xB8000`（736 KB），涵蓋 `rom` + `dlms`；`fwupdate.py` 從 hex 切出這一段。
- Staging 最大 = core0 = 736 KB，`0x01100000`–`0x011B7FFF`，不碰更新紀錄。
- Bootloader 位址、流程不變；安裝表移除 dlms。向量檢查的 Reset_Handler 範圍隨 `FWU_CORE0_SIZE` 變成 736 KB。

## 4. 移除項目

獨立 DLMS 區塊專用、改架構後不再使用：
- `apps/metering_demo/dlms/`（`dlms_app.c/.h`、`dlms_startup.c`、`dlms_block.ld`、`build.ps1`、build 輸出）
- `src/dlms_block_if.h`、`tests/test_dlms_block.ps1`
- `fwupdate.py --block dlms`、`mergehex.py` 的 DLMS 範例
- **PIC32CX1025 配置（`FWU_FLASH_1MB`、`--layout 1025`、`run.sh` 的 1025 測試）**：偏離原設計。合併後 1025 的 Core0 + DLMS 為 480 KB，但 IFLASH1 扣掉 Core1 與紀錄只剩 432 KB staging，放不下；目前也沒有專案使用 1025。

以上檔案不在 git 內，刪除前打包到 `C:\Microchip_Project\dlms_block_backup_<時間>.tar`（含修改前的 `fw_update_if.h`、`fwupdate.py` 等）。

## 5. `app_dlms.c`

- 保留 `APP_DLMS_Initialize()` / `APP_DLMS_Tasks()`（`app.c` 呼叫），移除 header 檢查與 `APP_DLMS_IsActive()`（無人使用）。
- DLMS 協定由使用者實作；optical / UART port 對應仍為 TODO。
- 可直接呼叫 Core0 函式與 libc。

## 6. 驗證

1. 先改 `tests/test_flash_partition.ps1`：`dlms` 區段只能有 `app_dlms.o` 的 section、且至少一個；`APP_DLMS_Initialize` / `APP_DLMS_Tasks` 位於 `0x01070000`–`0x010BFFFF`；`rom` 內不得有 `app_dlms.o` 的程式；Core0 RAM 上限 `0x20080000`。對修改前的 ELF 執行必須失敗。
2. 改兩個 ld 後重新編譯 MTC、MTSH，`test_flash_partition.ps1 -Target MTC|MTSH -BootloaderPresent` 全部通過。
3. 主機測試 `tests/fwu_host/run.sh`：dlms 案例改為「區塊 1 被拒絕」，新增「core0 736 KB 安裝」；全部通過。
4. 重新編譯 MTC / MTSH bootloader，`test_bootloader.ps1` 通過；重新產生 `demo_mtc.hex` / `demo_mtsh.hex`（bootloader + Core0）。
5. 更新 `docs/block_partition_design.md`。

未涵蓋：硬體上板（SEFC 擦寫、跳轉、FWU 傳輸）。
