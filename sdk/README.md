# Lab 外部構建

在 Linux 或 WSL 的 Lab 根目錄使用 Python 3.8+、Git、bubblewrap 和 SDK 隨附的 Python、CMake、Ninja、RISC-V GCC。主機測試另需 C/C++ 編譯器、CMake、make、binutils、ASan 和 UBSan。SDK 視圖使用 Linux 符號連結與可執行檔，輸出宜用有餘量的可執行 tmpfs，或獨立 Linux 格式磁碟。Lab、SDK、私有資源與輸出彼此分離。構建流程不連網、不燒錄。

```bash
export IM_SDK_ROOT="$HOME/g32s10x/im_sdk_playground/proj"
export IM_HUB_SDK_ROOT="$HOME/g32s10x/im_sdk_playground/graphics-792/proj"
export LAB_PRIVATE_ASSETS_ROOT="$(realpath ../private)"
export LAB_OUT="/dev/shm/g32-lab-$(id -u)"
python3 tools/lab.py list
python3 tools/lab.py build graphics_showcase --board g32s107_evb --profile production
python3 tools/lab.py build mountain --board g32s107_evb --profile production
python3 tools/lab.py build usb_display --jobs 4
python3 tools/lab.py test --host
```

* [正式矩陣](../targets/g32s107_evb.json)有 10 個 V1 與 3 個 V0 目標。只有明列 `"sdk": "hub"` 的三個目標使用第二套 SDK。未提供第二路徑時，在主路徑按選定模式檢查配套輸入，缺件即失敗。各自的原始輸入見 [補丁清單](patches.md)。graphics_showcase 需要主 SDK 產出的 image_accel_v0。Mountain 和 Squad 另配專用 worker，入口會依序處理。同一目標由檔案鎖序列化。
* [外部私有資源](../targets/private.json)依相對路徑放在 LAB_PRIVATE_ASSETS_ROOT，不能放進應用。V1 必須有 board 組的已驗證 SPL，V0 可獨立構建。請向素材持有人取用對應版本，禁止以空圖或其他版本替代。主機測試另用 [host.json](../targets/host.json)。本配置不含另選的 music_cn.h，出現未登記的字模會拒絕。LLM、Anime 的執行期模型及儲存佈局由用戶另備。
* 進入 `$LAB_OUT/g32s107_evb/production/<目標>/` 查閱 `manifest.json`、`sdk/.config` 與 `build/artifacts/`。V1 檢查 `spl_with_zero.bin` 等於固定 32768 B SPL 加 `g32s10_v1.bin`，V0 取 `g32s10_v0.bin`。清單使用 LAB、SDK、ASSETS、BUILD 邏輯根，內含來源與私有輸入 SHA、工具輸入摘要、配置、ABI、worker、映像、段大小和連結指令碼摘要。原始命令、依賴、ELF、map、符號資料留在本機輸出供排查。
* 切換 SDK／Lab／私有根路徑時改用新的 `--out`。同路徑的 C 及標頭可增量重建。更換 SDK 版本、移除輸入或改變矩陣請建立新輸出。每個目標保有獨立的 sdk、build、home、tmp 和 .config。暫存空間有限時，先存證並釋放已完成的獨立輸出。勿在共享 SDK 執行清除。
* IMDE 的 `SDK_APP_DIR` 指向 `ports/im_sdk`。頂層 include 以 `CMAKE_CURRENT_LIST_DIR` 取得 Lab 根。視圖複製 Kconfig、CMake、Python 等控制檔，排除 app、舊圖形庫和 llm_bench。SDK 葉節點只讀，寫入限單一輸出。原 SDK Git 狀態和 .config 在前後比對。所有依賴由本地受信任輸入供應。
* 過往文件中的 SDK 目錄對照僅供歷史查閱。現行入口為 `tools/lab.py`。Windows 可從 WSL 執行同一命令。原有主機最小回歸仍可單獨使用 `bash tools/run-host-tests.sh`。

## SDK 鎖定與舊入口

在 `build <目標>` 後使用 `--sdk-lock strict|patches|off`。每個目標與自動構建的 worker 都記錄 `sdk_lock`、`sdk_pinned_files`、實際執行編譯器與來源雜湊。`tool_inputs` 摘要只覆蓋本次強制鎖定的 SDK 項目。

|選擇|SDK 檢查|
|---|---|
|`strict`|稽核用。核對配套的 inputs.json 或 hub.json，連同 deps-*.json 內屬於該目標的全部依賴。|
|`patches`（預設）|鎖定主樹 27 個補丁路徑或 792 樹對應的 32 個驅動與補丁路徑，另鎖定根 CMakeLists.txt、Kconfig、imde.json 與 SDK SPL。其餘已登記的本目標檔案檢查存在性及型別。|
|`off`|適用於已信任的開發 SDK。跳過 SDK 雜湊比對，仍檢查基本檔案。|

三種模式都強制驗證私有資源和 V1 實際打包的 SPL，保留 bwrap 唯讀及網路隔離、SDK 前後快照和舊庫檢查。放寬 SDK 鎖定後，使用者須自行確認其他廠商變動的行為。切換輸入版本時請選新輸出目錄。

舊 build.sh 會轉交參數。環境變數由 Lab 入口按目標解析，沙盒只接收經驗證的配置。變更配置請以新的 `--out` 分隔。八個舊入口遵循下表。

|入口|production 支援範圍|
|---|---|
|Plant Life|`GARDEN_LCD_HZ` 可選 25–50，`GARDEN_IMAGE_ACCEL` 僅接受 OFF，實驗診斷 ON 會拒絕。|
|Showcase、Squad|`LAB_LCD_HZ` 可選 25–50。|
|Squad、Mountain|792 配套的 `SQUAD_CLOCK_PROFILE` 固定 0。|

舊的 `CPR_PROJ` 改用 `IM_HUB_SDK_ROOT`。輸出路徑統一用 `LAB_OUT` 或 `--out`。原 `CPR_BUILD`、`NPD_BUILD`、`GARDEN_BUILD`、`MTN_BUILD`、`LAB_BUILD` 皆會遭對應入口拒絕。原 `LAB_V0_BIN` 或 `GARDEN_ACCEL_V0_BIN` 不可插入 production。接受 `IMAGE_ACCEL_V0_SHARED_PSRAM` 的舊入口僅允許 OFF。其他命令列參數會由參數解析器檢查。

## 遊戲映像核驗

推幣和彈球的外部構建會將應用、共享庫與端口輸入摘要寫入清單。使用 tools/lab_package.py 的核驗介面檢查正式包。舊基線內的裝置燒錄與遠端腳本不屬於本補丁，不應用它們核驗或燒錄新包。
