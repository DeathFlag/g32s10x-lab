# 外部 SDK 差異契約

主 SDK 固定於 `eda9f7a63947cd0d3c09c1bfe8185b89afa5a866` 加 27 個受控路徑。外部 Git 差異包 的 SHA-256 為 `fc8de36966173cb7e215f97f80a3012bcd3c4df08438f29fe47655272c39e39b`。僅在獨立的授權 SDK 工作副本上準備輸入。從對應提交取出這些檔案，執行 `git apply --check` 後再在該副本套用，逐檔對 `inputs.json`。若現有外部 SDK 已吻合，直接只讀使用。M1 以乾淨的 27 檔基底重放成功。補丁和 SDK 實作僅保存在本地受控來源與交付證據中。另需獨立子倉、LVGL 9、IMDE 內建工具與所列 TNPU fixtures。

`hub.json` 鎖定另一份已配套的 792 SDK。該樹沒有可核對的 Git HEAD，不能把這份 patch 當作兩個 SDK 間的全部差異。缺少多頁註冊或標準 HID 的舊 SDK 不能代替它。`deps-inputs.json` 與 `deps-hub.json` 在 strict 模式按實際使用方再鎖定編譯與標頭依賴。表內範圍按路徑在兩個配置族的編譯閉包或 Kconfig 關聯列出，代表可能受影響，不代表每個函式都在板上執行。配套 SDK 的同名檔以自身清單為準。

## SDK_PATCH_REQUIRED

|主 SDK 路徑|使用範圍|差異|
|---|---|---|
|`code/common/src/newlib_port.c`|全 15 目標|以 _sbrk 同一上下界回報 Newlib heap 和 RAM disk 可用區|
|`code/devices/lcd/tft050_v30a05t/Kconfig`|全部 V1|面板更新率配置，原範圍 25–50，需 60 時才在私有視圖放寬|
|`code/devices/lcd/tft050_v30a05t/lcd_tft050_v30a05t.c`|全部 V1|設定 TFT050 DSI 開屏時序及刷新率|
|`code/drivers/g32s10/cpm/hal_cpm_core.c`|全 15 目標|時鐘變更後刷新派生時鐘頻率|
|`code/drivers/g32s10/dpu/hal_dpu_clock.c`|全部 V1|LCD 時鐘源 MPLL 切換及像素時鐘設定|
|`code/drivers/g32s10/dsi/hal_dsi.c`|全部 V1|DPHY 速率分級、依實際 DPI 計算時序、命令排空與超時|
|`code/drivers/g32s10/tnpu/hal_tnpu_ctl.c`|anime_gen、graphics_showcase、graphics_squad、llm_chat、mountain、plant_life|TNPU PMA 記憶體區域設定|
|`code/include/common/newlib_port.h`|全 15 目標|Newlib heap 統計結構及查詢宣告|
|`code/include/drivers/g32s10/cpm/hal_cpm.h`|全 15 目標|CPU 時鐘樹刷新介面|
|`code/include/drivers/g32s10/dpu/hal_dpu_clock.h`|全部 V1|MPLL 選擇和 LCD 時鐘介面|
|`code/include/drivers/g32s10/dsi/hal_dsi.h`|全部 V1|DSI 模式及時序契約說明，屬同組文件差異|
|`code/middleware/fb/Kconfig`|全部 V1|TFT 掃描 IRQ 等待開關與提交策略|
|`code/middleware/fb/include/fb_dpu.h`|全部 V1|多緩衝註冊與掃描介面宣告|
|`code/middleware/fb/src/fb_dpu_g32s10.c`|全部 V1|多頁註冊、掃描結束、提交與退休等待，兩套 SDK 能力不同|
|`code/middleware/filesystem/dfs/core/filesystem_init.c`|anime_gen、mountain、plant_life、usb_display|DFS 初始化條件及啟動期檔案系統診斷|
|`code/middleware/lvgl/lvgl9/lv_conf.h`|anime_gen、llm_chat、plant_life|LVGL 9 中文字庫與大型文字字型格式|
|`code/middleware/msc/core/msc_ctrl.c`|anime_gen、mountain、plant_life、usb_display|MSC SDMA 跨邊界位址處理|
|`code/middleware/msc/device/im_msc_device.c`|anime_gen、mountain、plant_life、usb_display|MSC 裝置 DMA 模式設定及傳輸|
|`code/middleware/msc/include/im_msc_device.h`|anime_gen、mountain、plant_life、usb_display|MSC DMA 模式宣告|
|`code/middleware/sfc/include/im_sfc.h`|全部 V1|SFC DMA 快取責任標記|
|`code/middleware/sfc/include/im_sfc_nand.h`|全部 V1|NAND 批次及串接讀取 API|
|`code/middleware/sfc/src/im_sfc.c`|全部 V1|SFC DMA 快取處理與可選 I/O 計時|
|`code/middleware/sfc/src/im_sfc_nand.c`|全部 V1|NAND 多頁串接讀取及快取維護|
|`code/middleware/usb/gadget/display_uac1_hid/f_uac1.c`|usb_display|UAC1 播放串流、取樣率及配置|
|`code/os/freertos/port/heap_newlib.c`|全部 V1|FreeRTOS 與 Newlib heap 統計銜接|
|`code/third_party/fatfs/ff.c`|mountain、plant_life、usb_display|FatFs 程式及磁碟 I/O 介面版本|
|`code/third_party/fatfs/ff.h`|anime_gen、mountain、plant_life、usb_display|與 ff.c 配套的 FatFs 標頭及配置版本|

## LIFTABLE

* `app` 的自研應用、三個圖形庫、測試、LLM 與 DSI 實驗分別由 `apps`、`libs`、`benchmarks` 管理。私有字模、表、底圖和模型資料留在外部。索引裡的四項 graphics3d 以統一的公開線及測試為準。
* `ports/im_sdk` 使用 SDK_APP_DIR 的 include 語義，提供音訊板級轉接和 Lab 應用分派。`cmake` 管理跨應用依賴根、身分與可重定位的檔名。`targets` 固定配置組合、時鐘和 V0。Kconfig 僅在獨立視圖對明確要求的 60 Hz 放寬。推幣及彈球的 SDK 預設為 50 Hz，遊戲各自將面板設為 60 Hz。
* 已驗證 SPL 從私有資源注入獨立視圖，保留 32 KiB 及內容校驗。原 SDK 同名 SPL 不符合本輪身份，禁止替換原件。

## UNRELATED_LOCAL

排除 .gitignore、main/core_v1/init.c 與 exception_freertos.c 純權限變動、其他 SPL、boot-rootcause、CAN 備份、LVGL 8 demo 素材、未引用的第三方示例和非目標應用變更。每個未提交路徑的歸類、狀態碼和摘要另見本地 M1 交付 private/status-categories.json.gz。LVGL 9 是外部供應的依賴，已使用的檔案按實際散列鎖定，未將其源碼搬入 Lab。
